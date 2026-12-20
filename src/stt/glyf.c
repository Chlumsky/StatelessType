/* TrueType glyf decoding. All per-call data is on the stack or in the
   supplied workspace. Composite children append into the root's arrays. */
#include "raster.h"
#include "hint.h"
#include "variation.h"
#include <limits.h>

enum {
    ARG_WORDS = 1, XY_ARGS = 2, SCALE = 8, MORE = 32, XY_SCALE = 64,
    MATRIX = 128, INSTRUCTIONS = 256, CHILD_METRICS = 512,
    COMPOUND_OVERLAP = 1024, SCALE_OFFSET = 2048, KEEP_OFFSET = 4096,
    MAX_DEPTH = 100
};

typedef struct {
    const stt_face *face;
    stt_session *vm;
    const stt_font *variation;
    stt_delta *work;
    stt_point *scaled, *offsets;
    unsigned remaining;
    int design;
    stt_point *points;
    uint16_t *ends;
    uint8_t *tags;
    unsigned capacity, n, contours, flags;
    int64_t sx, sy;
    uint32_t ancestors[MAX_DEPTH + 1];
    unsigned visits;
} decoder;

typedef stt_phantoms phantoms;

static stt_ptr take(stt_bytes *stream, size_t bytes)
{
    if (bytes > stream->bytes) return NULL;
    stt_ptr p = stream->data;
    stream->data = p + bytes;
    stream->bytes -= bytes;
    return p;
}

static int64_t mulfix(int32_t value, int64_t scale)
{
    int64_t x = value * scale;
    return (x + (x < 0 ? -32768 : 32768)) / 65536;
}

static int fits(int64_t x) { return x >= INT32_MIN && x <= INT32_MAX; }

static stt_status glyph_data(const stt_face *f, uint32_t id, stt_bytes *data)
{
    if (id >= f->glyphs) return STT_BAD_GLYPH;
    size_t width = f->loca_format ? 4 : 2;
    stt_ptr r = span(f->loca, id * width, 2 * width);
    if (!r || f->loca_format > 1) return STT_INVALID_FONT;
    uint32_t start = width == 4 ? u32(r) : 2u * u16(r);
    uint32_t end = width == 4 ? u32(r + 4) : 2u * u16(r + 2);
    if (start > end || end > f->glyf.bytes) return STT_INVALID_FONT;
    data->data = (stt_ptr)f->glyf.data + start;
    data->bytes = end - start;
    return STT_OK;
}

/* Phantom points are rounded independently, before the final translation.
   In particular the difference can differ from scaling the advance alone. */
static stt_status horizontal(decoder *d, uint32_t id, int xmin, int ymax, phantoms *pp)
{
    const stt_face *f = d->face;
    if (!f->hmetrics || f->hmetrics > f->glyphs) return STT_INVALID_FONT;
    unsigned advance_id = id < f->hmetrics ? id : f->hmetrics - 1u;
    size_t pos = 4 * advance_id;
    stt_ptr advance = span(f->hmtx, pos, 2);
    stt_ptr bearing = span(f->hmtx, pos + 2 + 2 * (id - advance_id), 2);
    if (!advance || !bearing) return STT_INVALID_FONT;
    int origin = xmin - s16(bearing);
    pp->origin = origin;
    pp->advance = u16(advance);
    pp->top = f->vertical_top;
    pp->bottom = f->vertical_bottom;
    if (d->vm && f->vmetrics) {
        unsigned vi = id < f->vmetrics ? id : f->vmetrics - 1u;
        stt_ptr va = span(f->vmtx, vi * 4, 2);
        stt_ptr vb = span(f->vmtx, vi * 4 + 2 + 2 * (id - vi), 2);
        if (!va || !vb) return STT_INVALID_FONT;
        pp->top = ymax + s16(vb);
        pp->bottom = pp->top - u16(va);
    }
    if (d->variation) {
        int32_t delta;
        if (f->hvar.data) {
            stt_status rc = stt_advance_delta(d->variation, f->hvar, id, &delta);
            if (rc) return rc;
            pp->advance += delta;
        }
        if (d->vm && f->vmetrics && f->vvar.data) {
            stt_status rc = stt_advance_delta(d->variation, f->vvar, id, &delta);
            if (rc) return rc;
            pp->bottom -= delta;
        } else if (!f->vmetrics) {
            pp->top += d->variation->asc_delta;
            pp->bottom += d->variation->desc_delta;
        }
    }
    pp->left = mulfix(origin, d->sx);
    pp->right = mulfix(origin + pp->advance, d->sx);
    return STT_OK;
}

static int rounded(int32_t delta)
{
    return (int)(((int64_t)delta + 32768) >> 16);
}

/* Keep fractional design positions until after scaling. The interpreter
   also needs the rounded, unscaled positions for its original zone. */
static stt_status vary(decoder *d, unsigned id, unsigned n, uint16_t *ends,
                       unsigned contours, phantoms *pp)
{
    stt_point *points = d->points + d->n;
    stt_status rc = stt_gvar(d->variation, id, d->work, points, n, ends, contours);
    if (rc) return rc;
    int vx = d->variation->settings.target <= STT_LIGHT ? pp->advance / 2 : 0;
    stt_point extra[4] = {{pp->origin, 0}, {pp->origin + pp->advance, 0},
                          {vx, pp->top}, {vx, pp->bottom}};
    for (unsigned i = contours ? 0 : n; i < n + 4; ++i) {
        stt_point *p = i < n ? points + i : extra + (i - n);
        stt_point delta = d->work[i].sum;
        int64_t x = (int64_t)p->x + rounded(delta.x), y = (int64_t)p->y + rounded(delta.y);
        if (!fits(x) || !fits(y)) return STT_OVERFLOW;
        if (contours && !d->design) {
            int64_t ux = (int64_t)p->x * 64 + (((int64_t)delta.x + 512) >> 10);
            int64_t uy = (int64_t)p->y * 64 + (((int64_t)delta.y + 512) >> 10);
            if (!fits(ux) || !fits(uy)) return STT_OVERFLOW;
            int64_t sx = (mulfix((int32_t)ux, d->sx) + 32) >> 6;
            int64_t sy = (mulfix((int32_t)uy, d->sy) + 32) >> 6;
            if (!fits(sx) || !fits(sy)) return STT_OVERFLOW;
            d->scaled[i] = (stt_point){(int32_t)sx, (int32_t)sy};
        }
        *p = i < n && !d->vm && !d->design ? d->scaled[i] :
             (stt_point){(int32_t)x, (int32_t)y};
    }
    pp->origin = extra[0].x;
    pp->advance = extra[1].x - extra[0].x;
    pp->top = extra[2].y;
    pp->bottom = extra[3].y;
    if (contours && !d->design && !(d->vm && d->face->hvar.data)) {
        pp->left = d->scaled[n].x;
        pp->right = d->scaled[n + 1].x;
    } else {
        pp->left = mulfix(extra[0].x, d->sx);
        pp->right = mulfix(extra[1].x, d->sx);
    }
    return STT_OK;
}

static stt_status simple(decoder *d, unsigned id, stt_bytes s, unsigned contours, phantoms *pp)
{
    stt_ptr ends = take(&s, 2u * contours);
    stt_ptr length = take(&s, 2);
    if (!ends || !length) return STT_INVALID_FONT;
    stt_bytes code = { take(&s, u16(length)), u16(length) };
    if (!code.data) return STT_INVALID_FONT;
    unsigned first_contour = d->contours;
    unsigned count = 1u + u16(ends + 2 * (contours - 1));
    if (count < contours || count > UINT16_MAX - d->n) return STT_INVALID_FONT;
    if (count > d->capacity - d->n) return STT_SCRATCH_FULL;
    for (unsigned i = 0; i < contours; ++i) {
        unsigned end = u16(ends + 2 * i);
        if (end >= count || (i && end <= u16(ends + 2 * (i - 1)))) return STT_INVALID_FONT;
        d->ends[d->contours++] = (uint16_t)(d->n + end);
    }

    /* Use the eventual tag array to hold the expanded coordinate flags. */
    uint8_t *flags = d->tags + d->n;
    for (unsigned i = 0; i < count;) {
        stt_ptr flag = take(&s, 1);
        if (!flag) return STT_INVALID_FONT;
        unsigned run = 1;
        if (*flag & 8) {
            stt_ptr repeat = take(&s, 1);
            if (!repeat) return STT_INVALID_FONT;
            run += *repeat;
        }
        if (run > count - i) return STT_INVALID_FONT;
        memset(flags + i, *flag, run);
        i += run;
    }
    if (flags[0] & 64) d->flags |= STT_OVERLAP;
    for (unsigned axis = 0; axis < 2; ++axis) {
        int32_t coord = 0;
        for (unsigned i = 0; i < count; ++i) {
            unsigned bits = flags[i] >> axis;
            if (bits & 2) {
                stt_ptr p = take(&s, 1);
                if (!p) return STT_INVALID_FONT;
                coord += (bits & 16) ? *p : -(int)*p;
            } else if (!(bits & 16)) {
                stt_ptr p = take(&s, 2);
                if (!p) return STT_INVALID_FONT;
                coord += s16(p);
            }
            int64_t v = d->vm || d->variation ? coord : mulfix(coord, axis ? d->sy : d->sx);
            if (!fits(v)) return STT_OVERFLOW;
            if (axis) {
                d->points[d->n + i].y = (int32_t)v;
                flags[i] &= 1;
            } else d->points[d->n + i].x = (int32_t)v;
        }
    }
    if (d->vm || d->variation) {
        /* Simple zones use component-local indices during execution. */
        uint16_t *local = d->ends + first_contour;
        for (unsigned i = 0; i < contours; ++i) local[i] -= (uint16_t)d->n;
        if (d->variation) {
            stt_status rc = vary(d, id, count, local, contours, pp);
            if (rc) return rc;
        }
        if (d->vm) {
            stt_status rc = stt_hint_points(d->vm, d->points + d->n, flags, local, count,
                                            contours, 0, pp, code, 0, d->scaled);
            if (rc) return rc;
        }
        for (unsigned i = 0; i < contours; ++i) local[i] += (uint16_t)d->n;
    }
    d->n += count;
    return STT_OK;
}

/* Nearest integer length for scaled component offsets, in 16.16. */
static int32_t magnitude(int32_t a, int32_t b)
{
    uint64_t sum = (uint64_t)((int64_t)a * a + (int64_t)b * b);
    uint32_t r = 0;
    for (unsigned bit = 1u << 17; bit; bit >>= 1) {
        uint32_t n = r | bit;
        if ((uint64_t)n * n <= sum) r = n;
    }
    return (int32_t)(r + (sum - (uint64_t)r * r > r));
}

static stt_status translate(decoder *d, unsigned first, int64_t dx, int64_t dy)
{
    if (!dx && !dy) return STT_OK;
    for (unsigned i = first; i < d->n; ++i) {
        int64_t x = d->points[i].x + dx, y = d->points[i].y + dy;
        if (!fits(x) || !fits(y)) return STT_OVERFLOW;
        d->points[i] = (stt_point){ (int32_t)x, (int32_t)y };
    }
    return STT_OK;
}

static stt_status decode(decoder *d, uint32_t id, unsigned depth, phantoms *pp)
{
    /* Bound empty-component expansion as well as recursive cycles. */
    if (depth > MAX_DEPTH || ++d->visits > 65536) return STT_INVALID_FONT;
    for (unsigned i = 0; i < depth; ++i)
        if (d->ancestors[i] == id) return STT_INVALID_FONT;
    d->ancestors[depth] = id;

    stt_bytes s;
    stt_status rc = glyph_data(d->face, id, &s);
    if (rc) return rc;
    if (!s.bytes) {
        rc = horizontal(d, id, 0, 0, pp);
        return rc || !d->variation ? rc : vary(d, id, 0, NULL, 0, pp);
    }
    stt_ptr header = take(&s, 10);
    if (!header) return STT_INVALID_FONT;
    int contours = s16(header);
    rc = horizontal(d, id, contours ? s16(header + 2) : 0, s16(header + 8), pp);
    if (rc) return rc;
    if (!contours) return d->variation ? vary(d, id, 0, NULL, 0, pp) : STT_OK;
    if (contours > 0) return simple(d, id, s, (unsigned)contours, pp);
    if (contours != -1) return STT_INVALID_FONT;

    unsigned base = d->n, start_contour = d->contours, flags;
    unsigned components = 0, index = 0;
    stt_point *offsets = d->offsets;
    if (d->variation) {
        /* Composite gvar points address components, not outline points.
           Keep only their translations live across recursive calls. */
        stt_bytes scan = s;
        do {
            stt_ptr r = take(&scan, 4);
            if (!r) return STT_INVALID_FONT;
            flags = u16(r);
            unsigned transform = flags & MATRIX ? 8 : flags & XY_SCALE ? 4 : flags & SCALE ? 2 : 0;
            if (!take(&scan, (flags & ARG_WORDS ? 4 : 2) + transform)) return STT_INVALID_FONT;
            ++components;
        } while (flags & MORE);
        if (components > d->capacity || components > d->remaining) return STT_SCRATCH_FULL;
        rc = vary(d, id, components, NULL, 0, pp);
        if (rc) return rc;
        for (unsigned i = 0; i < components; ++i) offsets[i] = d->work[i].sum;
        d->offsets += components;
        d->remaining -= components;
    }
    do {
        stt_ptr record = take(&s, 4);
        if (!record) return STT_INVALID_FONT;
        flags = u16(record);
        if (flags & COMPOUND_OVERLAP) d->flags |= STT_OVERLAP;
        stt_ptr args = take(&s, flags & ARG_WORDS ? 4 : 2);
        if (!args) return STT_INVALID_FONT;
        int a = flags & ARG_WORDS ? u16(args) : args[0];
        int b = flags & ARG_WORDS ? u16(args + 2) : args[1];
        if (flags & XY_ARGS) {
            a = flags & ARG_WORDS ? s16(args) : (a ^ 128) - 128;
            b = flags & ARG_WORDS ? s16(args + 2) : (b ^ 128) - 128;
            if (d->variation) {
                a = (int16_t)(a + rounded(offsets[index].x));
                b = (int16_t)(b + rounded(offsets[index].y));
            }
        }
        ++index;

        int xx = 65536, yy = 65536, xy = 0, yx = 0;
        unsigned transform = flags & (SCALE | XY_SCALE | MATRIX);
        if (transform) {
            if (transform & (transform - 1)) return STT_INVALID_FONT;
            unsigned bytes = transform == SCALE ? 2 : transform == XY_SCALE ? 4 : 8;
            stt_ptr matrix = take(&s, bytes);
            if (!matrix) return STT_INVALID_FONT;
            xx = s16(matrix) * 4;
            yy = s16(matrix + bytes - 2) * 4;
            if (transform == MATRIX) {
                yx = s16(matrix + 2) * 4;
                xy = s16(matrix + 4) * 4;
            }
        }
        unsigned first = d->n;
        phantoms child;
        rc = decode(d, u16(record + 2), depth + 1, &child);
        if (rc) return rc;
        if (flags & CHILD_METRICS) *pp = child;
        if (first == d->n) continue;
        if (transform) {
            for (unsigned i = first; i < d->n; ++i) {
                stt_point p = d->points[i];
                int64_t x = mulfix(p.x, xx) + mulfix(p.y, xy);
                int64_t y = mulfix(p.x, yx) + mulfix(p.y, yy);
                if (!fits(x) || !fits(y)) return STT_OVERFLOW;
                d->points[i] = (stt_point){ (int32_t)x, (int32_t)y };
            }
        }
        int64_t dx, dy;
        if (flags & XY_ARGS) {
            if (transform && (flags & SCALE_OFFSET) && !(flags & KEEP_OFFSET)) {
                a = (int)mulfix(a, magnitude(xx, xy));
                b = (int)mulfix(b, magnitude(yy, yx));
            }
            dx = mulfix(a, d->sx);
            dy = mulfix(b, d->sy);
            if (d->vm && (flags & 4)) {
                if (stt_round_x(d->vm)) dx = (dx + 32) & ~INT64_C(63);
                dy = (dy + 32) & ~INT64_C(63);
            }
        } else {
            if ((unsigned)a >= first - base || (unsigned)b >= d->n - first)
                return STT_INVALID_FONT;
            dx = (int64_t)d->points[base + a].x - d->points[first + b].x;
            dy = (int64_t)d->points[base + a].y - d->points[first + b].y;
        }
        rc = translate(d, first, dx, dy);
        if (rc) return rc;
    } while (flags & MORE);
    d->offsets = offsets;
    d->remaining += components;
    if (flags & INSTRUCTIONS) {
        stt_ptr length = take(&s, 2);
        if (!length) return STT_INVALID_FONT;
        stt_bytes code = { take(&s, u16(length)), u16(length) };
        if (!code.data) return STT_INVALID_FONT;
        if (d->vm && code.bytes && d->n > base)
            return stt_hint_points(d->vm, d->points + base, d->tags + base,
                                   d->ends + start_contour, d->n - base,
                                   d->contours - start_contour, base, pp, code, 1, NULL);
    }
    return STT_OK;
}

typedef struct { char pad; stt_glyph value; } glyph_alignment;

static unsigned capacity_hint(const stt_face *f)
{
    unsigned n = f->max_points < 64 ? 64 : f->max_points;
    if (f->axes && f->maxp.bytes >= 32) {
        unsigned components = u16((stt_ptr)f->maxp.data + 28);
        if (components > n) n = components;
    }
    return n;
}

static size_t workspace(const stt_font *font, unsigned n)
{
    size_t bytes = stt_outline_bytes((uint16_t)n, (uint16_t)n) + stt_session_bytes(font, n);
    if (font->varied)
        bytes += (n + 4) * (sizeof(stt_delta) + sizeof(stt_point)) +
                 (n + MAX_DEPTH) * sizeof(stt_point);
    /* The decoder rounds its usable input down to glyph alignment.
       Odd point counts can leave the variation arrays half a word short. */
    size_t alignment = offsetof(glyph_alignment, value);
    return (bytes + alignment - 1) / alignment * alignment;
}

size_t stt_font_scratch_bytes(const stt_font *font)
{
    if (font->settings.hint == STT_HINT_AUTO) return stt_auto_scratch(font);
    return stt_varc_scratch(font->face) + (font->face->cff.version ? stt_cff_scratch() :
           workspace(font, capacity_hint(font->face)));
}

stt_font_config stt_design_config(const stt_axis_value *axes, size_t count)
{
    return (stt_font_config){ .ppem_y = 64, .hint = STT_HINT_NONE, .axes = axes, .axis_count = count };
}

stt_status stt_path_scratch_layout(const stt_face *face, stt_layout *out)
{
    if (!face || !out) return STT_INVALID_ARGUMENT;
    unsigned n = capacity_hint(face);
    *out = (stt_layout){ stt_outline_bytes((uint16_t)n, (uint16_t)n),
                         offsetof(glyph_alignment, value) };
    if (face->axes || face->cff.version || face->varc.data) {
        stt_layout layout;
        stt_status rc = stt_font_layout(face, stt_design_config(NULL, 0), &layout);
        if (rc) return rc;
        stt_font temp = { .face = face, .varied = 1 };
        out->bytes = layout.bytes + stt_font_scratch_bytes(&temp);
        if (layout.alignment > out->alignment) out->alignment = layout.alignment;
    }
    return STT_OK;
}

stt_status stt_base_load(const stt_face *face, const stt_font *font, int design, uint32_t id,
                       stt_memory mem, const stt_glyph **out)
{
    if (id >= face->glyphs) return STT_BAD_GLYPH;
    if (face->cff.version) return stt_cff_load(font, design, id, mem, out);
    if (!face->glyf.data) return STT_UNSUPPORTED;
    if (!mem.data) return STT_INVALID_ARGUMENT;
    size_t alignment = offsetof(glyph_alignment, value);
    if ((uintptr_t)mem.data % alignment) return STT_MISALIGNED;
    size_t usable = mem.bytes - mem.bytes % alignment;
    if (usable < sizeof(stt_glyph)) return STT_SCRATCH_FULL;

    /* Reserve one contour per point. After decoding, compact only ends
       and tags. Points are already in their final location. */
    size_t capacity = (usable - sizeof(stt_glyph)) /
                      (sizeof(stt_point) + sizeof(uint16_t) + sizeof(uint8_t));
    if (capacity > UINT16_MAX) capacity = UINT16_MAX;
    stt_glyph *g = mem.data;
    decoder d;
    d.vm = NULL;
    d.design = design;
    d.variation = font && font->varied ? font : NULL;
    d.scaled = d.offsets = NULL;
    d.remaining = 0;
    if (font && (font->program || font->varied)) {
        unsigned max = capacity_hint(face);
        unsigned limit = (unsigned)capacity;
        /* Use the declared capacity on the common path. For a smaller
           block or a retry with extra room, partition it without trusting maxp. */
        if (usable == stt_font_scratch_bytes(font)) capacity = max;
        else {
            unsigned lo = 0, hi = limit;
            while (lo < hi) {
                unsigned mid = (lo + hi + 1) / 2;
                if (workspace(font, mid) <= usable) lo = mid;
                else hi = mid - 1;
            }
            if (!lo) return STT_SCRATCH_FULL;
            capacity = lo;
        }
        size_t prefix = stt_outline_bytes((uint16_t)capacity, (uint16_t)capacity);
        uint8_t *next = (uint8_t *)mem.data + prefix;
        if (font->program) {
            d.vm = stt_session_init(font, next, (unsigned)capacity);
            next += stt_session_bytes(font, (unsigned)capacity);
        }
        if (font->varied) {
            d.work = (stt_delta *)next;
            d.scaled = (stt_point *)(d.work + capacity + 4);
            d.offsets = d.scaled + capacity + 4;
            d.remaining = (unsigned)capacity + MAX_DEPTH;
        }
    }
    d.face = face;
    d.points = (stt_point *)(g + 1);
    d.ends = (uint16_t *)(d.points + capacity);
    d.tags = (uint8_t *)(d.ends + capacity);
    d.capacity = (unsigned)capacity;
    d.visits = d.n = d.contours = 0;
    d.flags = font && (font->settings.ppem_y + 32) / 64 < 24 ? STT_HIGH_PRECISION : 0;
    if (font) d.flags |= font->scan_flags;
    d.sx = !design ? font->x_scale : 65536;
    d.sy = !design ? font->y_scale : 65536;
    if (d.sx > INT32_MAX || d.sy > INT32_MAX) return STT_OVERFLOW;
    phantoms pp;
    stt_status rc = decode(&d, id, 0, &pp);
    if (rc) return rc;
    if (d.vm) stt_hint_finish(d.vm, id, &d.flags, &pp);
    if (!fits(pp.right - pp.left)) return STT_OVERFLOW;
    rc = translate(&d, 0, -pp.left, 0);
    if (rc) return rc;
    stt_outline outline = { d.points, d.tags, d.ends,
                            (uint16_t)d.n, (uint16_t)d.contours, d.flags };
    rc = stt_outline_prepare(&outline, font ? font->settings.target : STT_GRAY, mem, out);
    if (rc) return rc;
    g->metrics.advance_x = (stt_px)(pp.right - pp.left);
    if (font && font->settings.hint != STT_HINT_NONE) {
        g->metrics.advance_x = (stt_px)(((int64_t)g->metrics.advance_x + 32) & ~INT64_C(63));
        g->metrics.bearing_x &= ~63;
        g->metrics.bearing_y = (stt_px)(((int64_t)g->metrics.bearing_y + 63) & ~INT64_C(63));
    }
    return STT_OK;
}

static stt_status load(const stt_face *face, const stt_font *font, int design, unsigned id,
                       stt_memory mem, const stt_glyph **out)
{
    if (face->varc.data && id < face->glyphs) {
        stt_status rc = stt_varc_load(font, design, id, mem, out);
        if (rc != STT_NOT_FOUND) return rc;
    }
    return stt_base_load(face, font, design, id, mem, out);
}

stt_status stt_unscaled(const stt_font *font, unsigned id, stt_memory scratch, const stt_glyph **out)
{
    stt_font design = *font;
    design.settings.hint = STT_HINT_NONE;
    design.x_scale = design.y_scale = 65536;
    return load(font->face, &design, 1, id, scratch, out);
}

stt_status stt_glyph_prepare_design(const stt_font *font, stt_glyph_id id,
                                    stt_memory scratch, const stt_glyph **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    if (!font) return STT_INVALID_ARGUMENT;
    /* Borrow only immutable variation and CFF data. A hinted font may
       already have an initialized VM even after changing the hint mode. */
    stt_font design = *font;
    design.settings = stt_design_config(font->settings.axes, font->settings.axis_count);
    design.settings.ppem_x = design.settings.ppem_y;
    design.program = NULL;
    design.scan_flags = 0;
    design.x_scale = design.y_scale = 65536;
    stt_status rc = load(font->face, &design, 1, id, scratch, out);
    if (!rc) ((stt_glyph *)scratch.data)->units = STT_FONT_UNITS;
    return rc;
}

stt_units stt_glyph_units(const stt_glyph *g) { return g->units; }

stt_status stt_glyph_prepare(const stt_font *font, stt_glyph_id id,
                             stt_memory scratch, const stt_glyph **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    if (!font) return STT_INVALID_ARGUMENT;
    if (font->settings.hint == STT_HINT_AUTO) {
        /* Like FT_Load_Glyph, never run the auto-fitter on a VARC root. */
        if (font->face->varc.data && id < font->face->glyphs) {
            stt_status rc = stt_varc_load(font, 0, id, scratch, out);
            if (rc != STT_NOT_FOUND) return rc;
        }
        return stt_auto_prepare(font, id, scratch, out);
    }
    if (font->settings.hint != STT_HINT_NONE && font->face->glyf.data &&
        font->face->maxp.bytes < 32) return STT_INVALID_FONT;
    return load(font->face, font, 0, id, scratch, out);
}

stt_metrics stt_glyph_metrics(const stt_glyph *glyph) { return glyph->metrics; }

stt_status stt_design_path(const stt_face *face, const stt_axis_value *axes,
                           size_t count, stt_glyph_id id, stt_memory scratch,
                           stt_path_sink sink, void *user)
{
    if (!face || !sink || (count && !axes)) return STT_INVALID_ARGUMENT;
    const stt_font *font = NULL;
    if (count || face->cff.version || face->varc.data) {
        stt_font_config cfg = stt_design_config(axes, count);
        stt_layout layout;
        stt_status rc = stt_font_layout(face, cfg, &layout);
        if (rc) return rc;
        if (scratch.bytes < layout.bytes) return STT_SCRATCH_FULL;
        rc = stt_font_init(face, cfg, scratch, &font);
        if (rc) return rc;
        scratch.data = (uint8_t *)scratch.data + layout.bytes;
        scratch.bytes -= layout.bytes;
    }
    const stt_glyph *g;
    stt_status rc = load(face, font, 1, id, scratch, &g);
    return rc ? rc : stt_glyph_outline(g, sink, user);
}
