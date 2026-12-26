/* OpenType CFF and CFF2. The face borrows INDEX data. The font owns the
   resolved private dictionaries and variation weights. No stream cursor
   or decoder is shared by glyph loads. */
#include "variation.h"
#define FT2_BUILD_LIBRARY
#include <freetype/internal/ftobjs.h>
#include <freetype/internal/ftcalc.h>
#include <freetype/fttrigon.h>
#include <freetype/ftglyph.h>
#include <freetype/internal/psaux.h>
#include <freetype/internal/services/svcfftl.h>
#include "raster.h"
#include "fixed_math.h"
#include "../psaux/psobjs.h"
#include "../psaux/t1decode.h"
#undef FT_LOCAL
#define FT_LOCAL(t) static inline t
#include "../psaux/psfont.h"
#include "../psaux/psread.h"

typedef struct stt_subfont {
    CFF_PrivateRec priv;
    stt_index locals;
    CF2_BluesRec blues;
    int32_t matrix[6];
    unsigned upem;
} subfont;

static void cache_zones(const stt_font *font, subfont *dict);

static uint32_t offset_at(stt_ptr p, unsigned width)
{
    uint32_t v = 0;
    while (width--) v = (v << 8) | *p++;
    return v;
}

static int read_index(const stt_cff *c, size_t *pos, stt_index *idx)
{
    unsigned width = c->version == 2 ? 4 : 2;
    stt_ptr p = span(c->table, *pos, width);
    if (!p) return 0;
    *pos += width;
    *idx = (stt_index){0};
    idx->count = offset_at(p, width);
    if (!idx->count) return 1;
    p = span(c->table, *pos, 1);
    if (!p || !*p || *p > 4) return 0;
    idx->width = width = *p;
    ++*pos;
    if (idx->count >= (c->table.bytes - *pos) / width) return 0;
    idx->offsets = p + 1;
    if (offset_at(p + 1, width) != 1) return 0;
    unsigned end = offset_at(p + 1 + (size_t)idx->count * width, width);
    *pos += ((size_t)idx->count + 1) * width;
    if (!end) return 0;
    idx->data.bytes = end - 1;
    idx->data.data = span(c->table, *pos, end - 1);
    if (!idx->data.data) return 0;
    *pos += end - 1;
    return 1;
}

static int element(const stt_index *idx, unsigned id, stt_bytes *out)
{
    if (id >= idx->count) return 0;
    stt_ptr p = idx->offsets + (size_t)id * idx->width;
    unsigned a = offset_at(p, idx->width), b = offset_at(p + idx->width, idx->width);
    if (!a || a > b) return 0;
    out->bytes = b - a;
    out->data = span(idx->data, a - 1, b - a);
    return out->data != NULL;
}

/* DICT real numbers use decimal nibbles, including a signed exponent.
   Retain extra precision for BlueScale (stored at 1000x). */
static int number(stt_bytes data, size_t *pos, unsigned op, double *out)
{
    if (op == 30) {
        double v = 0;
        int sign = 1, fraction = 0, exp = 0, exp_sign = 1, decimal = 0, exponent = 0;
        for (int j = 0; j < 32; ++j) {
            if (*pos >= data.bytes) return 0;
            unsigned byte = ((stt_ptr)data.data)[(*pos)++];
            for (int k = 4; k >= 0; k -= 4) {
                unsigned d = (byte >> k) & 15;
                if (d == 15) {
                    exp = exp * exp_sign - fraction;
                    if (exp < -100 || exp > 100) return 0;
                    while (exp > 0) { v *= 10; --exp; }
                    while (exp < 0) { v /= 10; ++exp; }
                    *out = sign * v;
                    return 1;
                }
                if (d == 14) sign = -1;
                else if (d == 10) decimal = 1;
                else if (d == 11 || d == 12) { exponent = 1; exp_sign = d == 11 ? 1 : -1; }
                else if (d > 9) return 0;
                else if (exponent) {
                    if (exp > 100) return 0;
                    exp = exp * 10 + (int)d;
                } else { v = v * 10 + d; fraction += decimal; }
            }
        }
        return 0;
    }
    if (op >= 32 && op <= 246) { *out = (int)op - 139; return 1; }
    unsigned bytes = op == 28 ? 2 : op == 29 ? 4 : 1;
    stt_ptr p = span(data, *pos, bytes);
    if (!p || op == 255 || op == 31) return 0;
    *pos += bytes;
    if (op == 28) *out = s16(p);
    else if (op == 29) *out = s32(p);
    else if (op <= 250) *out = (op - 247) * 256 + *p + 108;
    else *out = -((int)op - 251) * 256 - *p - 108;
    return 1;
}

static int fixed(double x, int32_t *out)
{
    x *= 65536;
    if (x < INT32_MIN || x > INT32_MAX) return 0;
    *out = (int32_t)(x + (x < 0 ? -0.5 : 0.5));
    return 1;
}

static int blend_vector(const stt_font *font, unsigned index, int32_t *weights, unsigned *length)
{
    stt_bytes store = font->face->cff.store;
    stt_ptr h = span(store, 0, 8);
    if (!h || index >= u16(h + 6) || !span(store, 8, 4u * u16(h + 6))) return 0;
    size_t pos = u32(h + 8 + 4 * index);
    stt_ptr row = span(store, pos, 6);
    if (!row || u16(row + 4) > 512 || !span(store, pos + 6, 2u * u16(row + 4))) return 0;
    *length = 1u + u16(row + 4);
    weights[0] = 65536;
    for (unsigned i = 1; i < *length; ++i) {
        unsigned id = u16(row + 4 + 2 * i);
        if (id >= font->face->cff.regions) return 0;
        weights[i] = font->cff_weights[id];
    }
    return 1;
}

typedef struct {
    uint32_t chars, array, select, charset, store, pos, bytes, locals;
    int32_t matrix[6];
    double unit;
} dictionary;

static stt_status parse(stt_bytes data, dictionary *dict, const stt_font *font, CFF_Private priv)
{
    double args[513];
    unsigned n = 0;
    for (size_t pos = 0; pos < data.bytes;) {
        unsigned op = ((stt_ptr)data.data)[pos++];
        if (op >= 28) {
            if (n == 513 || !number(data, &pos, op, args + n) ||
                args[n] < INT32_MIN || args[n] > INT32_MAX) return STT_INVALID_FONT;
            ++n;
            continue;
        }
        if (op == 12) {
            if (pos == data.bytes) return STT_INVALID_FONT;
            op = 256 + ((stt_ptr)data.data)[pos++];
        }
        /* An empty delta array (e.g. OtherBlues) is a valid private DICT value. */
        if (!n && priv && ((op >= 6 && op <= 9) || op == 0x10c || op == 0x10d)) continue;
        if (!n) return STT_INVALID_FONT;
        int32_t v = (int32_t)args[0];
        /* CFF2 blends leave fractional standard stems on the DICT stack.
           FreeType rounds these integer operands before darkening. */
        if (priv && (op == 10 || op == 11) && args[0] > 0 && args[0] < INT32_MAX)
            v = (int32_t)(args[0] + 0.5);
        if (!priv) {
            switch (op) {
            case 15: dict->charset = v; break;
            case 17: dict->chars = v; break;
            case 18:
                if (n != 2) return STT_INVALID_FONT;
                dict->bytes = v;
                dict->pos = (uint32_t)(int32_t)args[1];
                break;
            case 24: dict->store = v; break;
            case 0x106: if (v != 2) return STT_UNSUPPORTED;
                break;
            case 0x107:
                /* Normalize relative to the vertical axis before rounding
                   to 16.16. The SFNT head supplies the external UPEM. */
                if (n != 6) return STT_INVALID_FONT;
                {
                    double unit = args[3] ? args[3] : args[1];
                    if (unit < 0) unit = -unit;
                    if (unit < 1.0 / INT32_MAX) return STT_INVALID_FONT;
                    dict->unit = unit;
                    for (unsigned k = 0; k < 6; ++k)
                        if (!fixed(args[k] / unit, dict->matrix+k)) return STT_OVERFLOW;
                    FT_Matrix check = {dict->matrix[0],dict->matrix[2],dict->matrix[1],dict->matrix[3]};
                    if (!FT_Matrix_Check(&check)) return STT_INVALID_FONT;
                }
                break;
            case 0x124: dict->array = v; break;
            case 0x125: dict->select = v; break;
            }
        } else if (op >= 6 && op <= 9) {
            FT_Fixed *blues[] = {priv->blue_values, priv->other_blues,
                                 priv->family_blues, priv->family_other_blues};
            FT_Byte *counts[] = {&priv->num_blue_values, &priv->num_other_blues,
                                 &priv->num_family_blues, &priv->num_family_other_blues};
            if (n > (op & 1 ? 10u : 14u)) return STT_INVALID_FONT;
            int64_t total = 0;
            for (unsigned i = 0; i < n; ++i) {
                int32_t value;
                if (!fixed(args[i], &value)) return STT_INVALID_FONT;
                total += value;
                if (total < INT32_MIN || total > INT32_MAX) return STT_INVALID_FONT;
                blues[op - 6][i] = (FT_Fixed)total;
            }
            *counts[op - 6] = (FT_Byte)(n & ~1u);
        } else {
            switch (op) {
            case 10: priv->standard_width = v; break;
            case 11: priv->standard_height = v; break;
            case 19: dict->locals = v; break;
            case 20: priv->default_width = v; break;
            case 21: priv->nominal_width = v; break;
            case 22: priv->vsindex = (unsigned)v; break;
            case 23: {
                int32_t weights[513];
                unsigned len;
                if (!blend_vector(font, priv->vsindex, weights, &len) ||
                    args[n - 1] < 1 || args[n - 1] > (n - 1) / len) return STT_INVALID_FONT;
                unsigned count = (unsigned)args[--n], start = n - count * len, j = start + count;
                for (unsigned i = start; i < start + count; ++i) {
                    for (unsigned k = 1; k < len; ++k)
                        args[i] += args[j++] * weights[k] / 65536;
                    if (args[i] < INT32_MIN || args[i] > INT32_MAX) return STT_INVALID_FONT;
                }
                n = start + count;
                continue;
            }
            case 0x109:
                if (!fixed(args[0] * 1000, &v)) return STT_INVALID_FONT;
                priv->blue_scale = v;
                break;
            case 0x10a: priv->blue_shift = v >= 0 && v <= 1000 ? v : 7; break;
            case 0x10b: priv->blue_fuzz = v >= 0 && v <= 1000 ? v : 1; break;
            case 0x111: priv->language_group = v; break;
            }
        }
        n = 0;
    }
    return n ? STT_INVALID_FONT : STT_OK;
}

stt_status stt_cff_open(stt_face *face)
{
    stt_cff *c = &face->cff;
    if (!stt_table(face, STT_TAG('C','F','F','2'), &c->table)) c->version = 2;
    else if (!stt_table(face, STT_TAG('C','F','F',' '), &c->table)) c->version = 1;
    else return STT_OK;
    stt_ptr h = span(c->table, 0, c->version == 2 ? 5 : 4);
    if (!h || *h != c->version || h[2] < 4) return STT_INVALID_FONT;
    size_t pos = h[2];
    stt_bytes top;
    if (c->version == 2) {
        top.bytes = u16(h + 3);
        top.data = span(c->table, pos, top.bytes);
        if (!top.data) return STT_INVALID_FONT;
        pos += top.bytes;
    } else {
        stt_index idx;
        if (!read_index(c, &pos, &idx) || idx.count != 1 ||
            !read_index(c, &pos, &idx) || !element(&idx, 0, &top) ||
            !read_index(c, &pos, &idx)) return STT_INVALID_FONT;
    }
    dictionary d = {0};
    stt_status rc = parse(top, &d, NULL, NULL);
    if (rc) return rc;
    if (!read_index(c, &pos, &c->globals)) return STT_INVALID_FONT;
    pos = d.chars;
    if (!pos || !read_index(c, &pos, &c->chars)) return STT_INVALID_FONT;
    /* Trust the CharStrings count over maxp. VARC can define more glyphs. */
    if (!face->varc.data || c->version != 2 || c->chars.count > face->glyphs)
        face->glyphs = (uint16_t)(c->chars.count < 65535 ? c->chars.count : 65535);
    if (!face->glyphs) return STT_INVALID_FONT;
    memcpy(c->matrix,d.matrix,sizeof(d.matrix));
    c->matrix_upem = d.unit ? (unsigned)(1.0/d.unit+0.5) : face->upem;
    if (!c->matrix_upem) return STT_INVALID_FONT;
    c->select = d.select;
    c->charset = d.charset;
    c->private_pos = d.pos;
    c->private_bytes = d.bytes;
    if (d.array) {
        pos = d.array;
        if (!read_index(c, &pos, &c->dicts) || !c->dicts.count || c->dicts.count > 65535 ||
            (c->dicts.count > 1 && !d.select)) return STT_INVALID_FONT;
    }
    if (d.store) {
        stt_ptr s = span(c->table, d.store, 2);
        if (!s) return STT_INVALID_FONT;
        size_t bytes = c->table.bytes - d.store - 2;
        if (u16(s) != 65535) {
            if (u16(s) > bytes) return STT_INVALID_FONT;
            bytes = u16(s);
        }
        c->store = (stt_bytes){s + 2, bytes};
        if (bytes < 8 || u16(s + 2) != 1) return STT_INVALID_FONT;
        size_t start = u32(s + 4);
        stt_ptr r = span(c->store, start, 4);
        if (!r) return STT_INVALID_FONT;
        if (face->varc.data && !face->axes) face->private_axes = u16(r);
        /* Without public axes only the default design is reachable. */
        unsigned axes = face->axes + face->private_axes;
        if (!axes) axes = u16(r);
        if (u16(r) != axes) return STT_INVALID_FONT;
        c->regions = u16(r + 2);
        if (axes && c->regions > (bytes - start - 4) / (6u * axes))
            return STT_INVALID_FONT;
    }
    return STT_OK;
}

size_t stt_cff_bytes(const stt_face *face)
{
    const stt_cff *c = &face->cff;
    if (!c->version) return 0;
    return (c->dicts.count ? c->dicts.count : 1) * sizeof(subfont) +
           ((c->regions * sizeof(int32_t) + 7) & ~(size_t)7);
}

stt_status stt_cff_init(stt_font *font, void *memory)
{
    const stt_cff *c = &font->face->cff;
    unsigned count = c->dicts.count ? c->dicts.count : 1;
    subfont *subs = memory;
    font->subfonts = subs;
    int32_t *weights = (int32_t *)(subs + count);
    font->cff_weights = weights;
    if (c->regions) {
        stt_ptr h = c->store.data;
        stt_ptr regions = h + u32(h + 2) + 4;
        for (unsigned i = 0; i < c->regions; ++i)
            weights[i] = font->varied ? stt_region_scalar(font, regions + (size_t)i * 6 * font->face->axes) : 0;
    }
    for (unsigned i = 0; i < count; ++i) {
        dictionary d = {0};
        if (c->dicts.count) {
            stt_bytes data;
            if (!element(&c->dicts, i, &data)) return STT_INVALID_FONT;
            stt_status rc = parse(data, &d, font, NULL);
            if (rc) return rc;
        } else {
            d.pos = c->private_pos;
            d.bytes = c->private_bytes;
        }
        subs[i] = (subfont){0};
        subs[i].upem = c->matrix_upem;
        if (d.unit) {
            /* The top dictionary is already normalized. Its linear
               part acts on both the FD basis and the FD translation. */
            double units = 1.0/d.unit;
            if (c->matrix[1] || c->matrix[3]) {
                int32_t *m = d.matrix;
                const int32_t *a = c->matrix;
                for (unsigned k=0; k<6; k+=2) {
                    int64_t x = (int64_t)FT_MulFix(a[0],m[k]) + FT_MulFix(a[2],m[k+1]);
                    int64_t y = (int64_t)FT_MulFix(a[1],m[k]) + FT_MulFix(a[3],m[k+1]);
                    if (x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX)
                        return STT_OVERFLOW;
                    m[k]=(int32_t)x;
                    m[k+1]=(int32_t)y;
                }
                int64_t norm = m[3] ? m[3] : m[1];
                if (norm < 0) norm = -norm;
                if (!norm || norm > INT32_MAX) return STT_INVALID_FONT;
                for (unsigned k=0; k<6; ++k)
                    m[k] = (int32_t)FT_DivFix(m[k],(FT_Long)norm);
                units *= c->matrix_upem * 65536.0 / norm;
            }
            if (units < 0.5 || units > INT32_MAX) return STT_INVALID_FONT;
            subs[i].upem = (unsigned)(units+0.5);
        }
        memcpy(subs[i].matrix,d.unit ? d.matrix : c->matrix,sizeof(d.matrix));
        CFF_Private priv = &subs[i].priv;
        priv->blue_scale = 2596864; /* 0.039625 in 16.16, multiplied by 1000 */
        priv->blue_shift = 7;
        priv->blue_fuzz = 1;
        stt_bytes data = {span(c->table, d.pos, d.bytes), d.bytes};
        if (!data.data) return STT_INVALID_FONT;
        stt_status rc = parse(data, &d, font, priv);
        if (rc) return rc;
        if (font->settings.hint == STT_HINT_DEFAULT || font->settings.hint == STT_HINT_NATIVE)
            cache_zones(font, subs + i);
        if (d.locals) {
            if (d.locals > c->table.bytes - d.pos) return STT_INVALID_FONT;
            size_t pos = (size_t)d.pos + d.locals;
            if (!read_index(c, &pos, &subs[i].locals)) return STT_INVALID_FONT;
        }
    }
    return STT_OK;
}

/* FDSelect formats 0, 3 and 4. Search the immutable ranges directly. */
static const subfont *select_dict(const stt_font *font, unsigned id)
{
    const stt_cff *c = &font->face->cff;
    if (c->dicts.count <= 1) return font->subfonts;
    stt_ptr p = span(c->table, c->select, 1);
    if (!p) return NULL;
    size_t bytes = c->table.bytes - c->select;
    unsigned index;
    if (*p == 0) {
        if (bytes <= id + 1) return NULL;
        index = p[1 + id];
    } else {
        unsigned w = *p == 3 ? 2 : 4, step = w + w / 2;
        if ((*p != 3 && *p != 4) || bytes < 1 + 2 * w) return NULL;
        unsigned lo = 0, hi = offset_at(p + 1, w);
        if (!hi || hi > (bytes - 1 - 2 * w) / step) return NULL;
        p += 1 + w;
        if (id < offset_at(p, w) || id >= offset_at(p + (size_t)hi * step, w)) return NULL;
        while (lo + 1 < hi) {
            unsigned mid = lo + (hi - lo) / 2;
            if (id < offset_at(p + (size_t)mid * step, w)) hi = mid;
            else lo = mid;
        }
        index = offset_at(p + (size_t)lo * step + w, w / 2);
    }
    return index < c->dicts.count ? font->subfonts + index : NULL;
}

#include "cff_core.h"

/* Adobe's default non-darkened renderer aligns stems against a set of
   horizontal zones. These depend only on the resolved dictionary and size. */
static void cache_zones(const stt_font *font, subfont *dict)
{
    cff_worker w = {0};
    w.font = font;
    w.sub.private_dict = dict->priv;
    w.decoder.current_subfont = &w.sub;
    w.engine.decoder = &w.decoder;
    w.engine.unitsPerEm = font->face->upem;
    FT_Long scale = FT_MulDiv((FT_Long)font->y_scale, font->face->cff.matrix_upem, dict->upem);
    w.engine.innerTransform.d = (CF2_Fixed)(((int64_t)scale + 32) / 64);
    cf2_blues_init(&dict->blues, &w.engine);
}

/* CFF has no maxp point bound. Share the variable portion of scratch
   between the outline and CF2 arrays, growing both on a retry. */
size_t stt_cff_scratch(void)
{
    return sizeof(stt_glyph) + sizeof(cff_worker) + 2048 * 32;
}

stt_status stt_cff_load(const stt_font *font, int design, unsigned id,
                        stt_memory mem, const stt_glyph **out)
{
    const stt_face *face = font->face;
    const stt_cff *c = &face->cff;
    stt_bytes data;
    if (!mem.data) return STT_INVALID_ARGUMENT;
    if ((uintptr_t)mem.data % sizeof(void *)) return STT_MISALIGNED;
    if (mem.bytes < sizeof(stt_glyph) + sizeof(cff_worker) + 64) return STT_SCRATCH_FULL;
    if (!element(&c->chars, id, &data)) return STT_INVALID_FONT;
    if (font->x_scale > INT32_MAX || font->y_scale > INT32_MAX) return STT_OVERFLOW;
    size_t capacity = (mem.bytes - sizeof(stt_glyph) - sizeof(cff_worker)) / 32;
    unsigned limit = capacity > UINT16_MAX ? UINT16_MAX : (unsigned)capacity;
    size_t prefix = stt_outline_bytes((uint16_t)limit, (uint16_t)limit);
    cff_worker *w = (cff_worker *)((uint8_t *)mem.data + prefix);
    memset(w, 0, sizeof(*w));
    w->font = font;
    w->dict = select_dict(font, id);
    if (!w->dict) return STT_INVALID_FONT;
    int rescale = w->dict->upem != c->matrix_upem;
    stt_font adjusted;
    if (rescale) {
        adjusted = *font;
        adjusted.x_scale = FT_MulDiv(design ? 65536 : (FT_Long)font->x_scale,
                                     c->matrix_upem, w->dict->upem);
        adjusted.y_scale = FT_MulDiv(design ? 65536 : (FT_Long)font->y_scale,
                                     c->matrix_upem, w->dict->upem);
        font = w->font = &adjusted;
    }
    w->capacity = limit;
    stt_glyph *g = mem.data;
    w->points = (stt_point *)(g + 1);
    w->ends = (uint16_t *)(w->points + w->capacity);
    w->tags = (uint8_t *)(w->ends + w->capacity);
    prefix += sizeof(*w);
    w->next = (uint8_t *)mem.data + prefix;
    w->left = (mem.bytes - prefix) & ~(size_t)7;
    w->memory.user = w;
    w->sub.private_dict = w->dict->priv;
    w->sub.random = 0x9876543;
    /* The private blend service uses this opaque handle only to
       recover the worker in build_vector. No CFF_FontRec is accessed. */
    w->sub.blend.font = (CFF_Font)w;
    w->sub.blend.builtBV = 1;
    w->sub.blend.lastVsindex = w->sub.private_dict.vsindex;
    w->decoder.current_subfont = &w->sub;
    w->store.dataCount = c->store.data ? u16((stt_ptr)c->store.data + 6) : 0;
    CF2_Font engine = &w->engine;
    engine->memory = &w->memory;
    engine->decoder = &w->decoder;
    engine->cffload = &blend_service;
    engine->isCFF2 = c->version == 2;
    engine->unitsPerEm = face->upem;
    engine->outline.decoder = &w->decoder;
    engine->outline.root.memory = &w->memory;
    engine->outline.root.error = &engine->error;
    engine->outline.root.moveTo = move_to;
    engine->outline.root.lineTo = segment;
    engine->outline.root.cubeTo = segment;

    int hinted = !design && font->settings.hint != STT_HINT_NONE;
    int use_hints = hinted && font->settings.ppem_x <= 2000 * 64 &&
                              font->settings.ppem_y <= 2000 * 64;
    CF2_Matrix matrix = {0};
    int mul = 0;
    if (use_hints) {
        engine->renderingFlags = CF2_FlagsHinted;
        matrix.a = (int32_t)((font->x_scale + 32) / 64);
        matrix.d = (int32_t)((font->y_scale + 32) / 64);
        if (!matrix.a || !matrix.d) return STT_INVALID_ARGUMENT;
        /* Restore the size-dependent part of CF2's one-entry cache. */
        engine->lastSubfont = &w->sub;
        engine->ppem = cf2_getPpemY(&w->decoder);
        engine->currentTransform = engine->innerTransform = matrix;
        engine->outerTransform.a = engine->outerTransform.d = 65536;
        engine->blues = w->dict->blues;
    } else if (font->varied && !design) {
        /* Preserve fractional blend results at the largest safe CF2 scale. */
        int scale = 65536;
        while (face->upem * scale > 2000 * 65536) scale /= 2;
        matrix.a = matrix.d = scale;
        matrix.tx = matrix.ty = 512;
        mul = 65536 / scale;
    } else matrix.a = matrix.d = 1024;
    /* CFF darkening follows scaling even on unhinted VARC components. */
    if (!design && font->settings.cff_stem_darkening) {
        static const int params[8] = {500,400,1000,275,1667,275,2333,0};
        engine->renderingFlags |= CF2_FlagsDarkened;
        for (unsigned i=0; i<8; ++i) engine->darkenParams[i] = params[i];
    }
    CF2_BufferRec code = {&engine->error, data.data, (stt_ptr)data.data + data.bytes, data.data};
    CF2_Fixed width;
    FT_Error error = cf2_getGlyphOutline(engine, &code, &matrix, &width);
    if (w->full) return STT_SCRATCH_FULL;
    if (error) return STT_INVALID_FONT;
    const int32_t *m = w->dict->matrix;
    if ((m[1] || m[3]) && (m[0]!=65536 || m[3]!=65536 || m[1] || m[2] || m[4] || m[5])) {
        int factor = mul ? 64/mul : 1;
        for (unsigned i=0; i<w->n; ++i) {
            stt_point p = w->points[i];
            int64_t x = (int64_t)FT_MulFix(p.x,m[0]) + FT_MulFix(p.y,m[2]) + (m[4]>>16)*factor;
            int64_t y = (int64_t)FT_MulFix(p.x,m[1]) + FT_MulFix(p.y,m[3]) + (m[5]>>16)*factor;
            if (x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX) return STT_OVERFLOW;
            w->points[i] = (stt_point){(int32_t)x,(int32_t)y};
        }
    }
    if ((!design || rescale) && !use_hints) {
        for (unsigned i = 0; i < w->n; ++i) {
            stt_point p = w->points[i];
            if (mul) {
                w->points[i].x = (int32_t)((FT_MulFix(p.x * mul, font->x_scale) + 32) >> 6);
                w->points[i].y = (int32_t)((FT_MulFix(p.y * mul, font->y_scale) + 32) >> 6);
            } else {
                w->points[i].x = (int32_t)FT_MulFix(p.x, font->x_scale);
                w->points[i].y = (int32_t)FT_MulFix(p.y, font->y_scale);
            }
        }
    }

    int32_t advance = cf2_fixedToInt(width);
    if (face->hmetrics) {
        int32_t bearing;
        stt_read_metrics(face->hmtx, face->hmetrics, id, &advance, &bearing);
        if (font->varied && face->hvar.data) {
            int32_t delta;
            stt_status rc = stt_advance_delta(font, face->hvar, id, &delta);
            if (rc) return rc;
            advance += delta;
        }
    }
    unsigned flags = (font->settings.ppem_y + 32) / 64 < 24 ? STT_HIGH_PRECISION : 0;
    stt_outline outline = {w->points, w->tags, w->ends, (uint16_t)w->n, (uint16_t)w->contours, flags};
    stt_status rc = stt_outline_prepare(&outline, font->settings.target, mem, out);
    if (rc) return rc;
    g->metrics.advance_x = (stt_px)FT_MulFix(advance, font->x_scale);
    if (hinted) {
        g->metrics.advance_x = (stt_px)(((int64_t)g->metrics.advance_x + 32) & ~INT64_C(63));
        g->metrics.bearing_x &= ~63;
        g->metrics.bearing_y = (stt_px)(((int64_t)g->metrics.bearing_y + 63) & ~INT64_C(63));
    }
    return STT_OK;
}
