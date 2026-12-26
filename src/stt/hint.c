#include "hint.h"
#include "variation.h"
#include "tt_core.h"
#include <limits.h>
#include <string.h>

/* Read-only after initialization. The driver and face records supply
   properties queried by the v40 interpreter. */
typedef struct stt_program {
    TT_FaceRec face;
    GX_BlendRec blend;
    TT_DriverRec driver;
    TT_SizeRec size;
    TT_ExecContextRec initial;
    TT_CallRec calls[32];
    stt_ptr widths;
} stt_program;

struct stt_session {
    TT_ExecContextRec exec;
    TT_CallRec calls[32];
    const stt_program *program;
    TT_GlyphZoneRec zone;
};

static size_t pad(size_t n) { return (n + 7) & ~(size_t)7; }
static size_t zone_bytes(unsigned n) { return pad(n * (3 * sizeof(FT_Vector) + 1)); }

static void bind_zone(TT_GlyphZone z, void *memory, unsigned n)
{
    z->org = memory;
    z->cur = z->org + n;
    z->orus = z->cur + n;
    z->tags = (FT_Byte *)(z->orus + n);
    z->n_points = (FT_UShort)n;
    z->n_contours = z->first_point = 0;
    z->contours = NULL;
}

/* maxp 0.5 has no interpreter limits. FreeType reads them as zero, which
   still permits glyph programs without functions or storage. */
static stt_ptr limits(const stt_face *f)
{
    static const uint8_t none[32] = {0};
    return f->maxp.bytes >= 32 && u32(f->maxp.data) >= 0x10000 ? f->maxp.data : none;
}

static inline void stt_tt_policy(TT_Face face, FT_UInt ppem, FT_Bool *smooth, FT_Bool *fit)
{
    const stt_face *f = face->root.generic.data;
    int grid = u16(limits(f) + 26) != 0;
    int symmetric = !grid || ppem > 20;
    stt_ptr gasp = span(f->gasp, 0, 4);
    if (gasp && u16(gasp) == 1 && u16(gasp + 2) <= (f->gasp.bytes - 4) / 4) {
        for (unsigned i = 0; i < u16(gasp + 2); ++i) {
            stt_ptr r = gasp + 4 + 4 * i;
            if (ppem <= u16(r)) {
                symmetric = !!(u16(r + 2) & 8);
                grid = !!(u16(r + 2) & 4);
                break;
            }
        }
    }
    if (smooth) *smooth = (FT_Bool)symmetric;
    if (fit) *fit = (FT_Bool)grid;
}

static stt_ptr device_widths(const stt_face *f, unsigned ppem)
{
    stt_ptr p = span(f->hdmx, 0, 8);
    if (!p || f->fixed_pitch || u16(p)) return NULL;
    size_t stride = u32(p + 4);
    if (stride < 2u + f->glyphs || u16(p + 2) > (f->hdmx.bytes - 8) / stride)
        return NULL;
    for (unsigned i = 0; i < u16(p + 2); ++i) {
        stt_ptr row = p + 8 + i * stride;
        if (*row == ppem) return row + 2;
    }
    return NULL;
}

static unsigned stack_count(stt_ptr m)
{
    unsigned n = u16(m + 24);
    return n + (n / 2 > 128 ? n / 2 : 128);
}

static unsigned twilight_count(stt_ptr m)
{
    unsigned n = u16(m + 16) + 4u;
    return n > 65535 ? 65535 : n;
}

static unsigned functions(stt_ptr m)
{
    if (!u32(m)) return 0;
    return u16(m + 20) < 64 ? 64 : u16(m + 20);
}

static size_t words(const TT_ExecContextRec *e)
{
    return pad(((size_t)e->stackSize + e->storeSize + e->cvtSize) * sizeof(FT_Long));
}

size_t stt_program_bytes(const stt_face *f, stt_font_config cfg)
{
    if (!f->glyf.data ||
        (cfg.hint != STT_HINT_NATIVE && cfg.hint != STT_HINT_DEFAULT)) return 0;
    stt_ptr m = limits(f);
    size_t defs = functions(m) + u16(m + 22);
    size_t cvt = f->cvt.bytes / 2;
    if (cvt > 65536) cvt = 65536;
    return pad(sizeof(stt_program)) + pad(defs * sizeof(TT_DefRecord)) +
           pad((stack_count(m) + u16(m + 18) + cvt) * sizeof(FT_Long)) +
           zone_bytes(twilight_count(m));
}

static stt_status run_setup(stt_program *p, stt_bytes code, int range)
{
    TT_ExecContext e = &p->initial;
    e->twilight = p->size.twilight;
    e->metrics = p->size.hinted_metrics;
    e->tt_metrics = p->size.ttmetrics;
    if (!code.bytes) return STT_OK;
    TT_Set_CodeRange(e, range, (FT_Byte *)code.data, (FT_Long)code.bytes);
    if (TT_Run_Context(e, &p->size)) return STT_INVALID_FONT;
    TT_Save_Context(e, &p->size);
    return STT_OK;
}


static unsigned scan_flags(const TT_GraphicsState *gs);

stt_status stt_program_init(stt_font *font, void *memory)
{
    const stt_face *f = font->face;
    const stt_font_config cfg = font->settings;
    if (f->cvt.bytes / 2 > 65536 || f->prep.bytes > INT_MAX || f->fpgm.bytes > INT_MAX)
        return STT_OVERFLOW;
    stt_ptr m = limits(f);
    stt_program *p = memory;
    memset(p, 0, stt_program_bytes(f, cfg));
    p->driver.interpreter_version = TT_INTERPRETER_VERSION_40;
    p->face.root.driver = (FT_Driver)&p->driver;
    p->face.root.generic.data = (void *)f;
    p->face.root.num_glyphs = f->glyphs;
    if (font->varied) {
        p->face.blend = &p->blend;
        p->blend.num_axis = f->axes;
        p->blend.normalizedcoords = font->normalized;
    }
    if (f->tricky) p->face.root.face_flags |= FT_FACE_FLAG_TRICKY;
    TT_Size size = &p->size;
    TT_ExecContext e = &p->initial;
    e->face = &p->face;
    e->size = size;
    e->interpreter = (TT_Interpreter)TT_RunIns;
    e->callStack = p->calls;
    e->callSize = 32;
    e->maxFDefs = functions(m);
    e->maxIDefs = u16(m + 22);
    e->stackSize = stack_count(m);
    e->storeSize = u16(m + 18);
    e->cvtSize = (FT_ULong)(f->cvt.bytes / 2);
    uint8_t *next = (uint8_t *)memory + pad(sizeof(*p));
    e->FDefs = (TT_DefArray)next;
    e->IDefs = e->FDefs + e->maxFDefs;
    next += pad((e->maxFDefs + e->maxIDefs) * sizeof(TT_DefRecord));
    e->stack = (FT_Long *)next;
    e->storage = e->stack + e->stackSize;
    e->cvt = e->storage + e->storeSize;
    next += words(e);
    bind_zone(&size->twilight, next, twilight_count(m));

    FT_Size_Metrics *metrics = &size->hinted_metrics;
    metrics->x_ppem = (FT_UShort)((cfg.ppem_x + 32) / 64);
    metrics->y_ppem = (FT_UShort)((cfg.ppem_y + 32) / 64);
    if (!metrics->x_ppem || !metrics->y_ppem) return STT_INVALID_ARGUMENT;
    if (cfg.target == STT_LCD_H && !f->tricky) {
        FT_Bool fit;
        stt_tt_policy(e->face, metrics->y_ppem, NULL, &fit);
        if (!fit) return STT_OK;
    }
    if (f->head_flags & 8) {
        font->x_scale = ((int64_t)metrics->x_ppem * 4194304 + f->upem / 2) / f->upem;
        font->y_scale = ((int64_t)metrics->y_ppem * 4194304 + f->upem / 2) / f->upem;
    }
    if (font->x_scale > INT32_MAX || font->y_scale > INT32_MAX) return STT_OVERFLOW;
    metrics->x_scale = (FT_Fixed)font->x_scale;
    metrics->y_scale = (FT_Fixed)font->y_scale;
    TT_Size_Metrics *tt = &size->ttmetrics;
    int wide = metrics->x_ppem >= metrics->y_ppem;
    tt->ppem = wide ? metrics->x_ppem : metrics->y_ppem;
    tt->scale = wide ? metrics->x_scale : metrics->y_scale;
    tt->x_ratio = FT_DivFix(metrics->x_ppem, tt->ppem);
    tt->y_ratio = FT_DivFix(metrics->y_ppem, tt->ppem);
    e->pointSize = tt->ppem * 64L;
    size->GS = tt_default_graphics_state;
    stt_status rc = run_setup(p, f->fpgm, tt_coderange_font);
    if (rc) return rc;

    static const FT_Render_Mode modes[] = { FT_RENDER_MODE_NORMAL, FT_RENDER_MODE_LIGHT,
        FT_RENDER_MODE_MONO, FT_RENDER_MODE_LCD, FT_RENDER_MODE_LCD_V };
    e->mode = modes[cfg.target];
    size->GS = tt_default_graphics_state;
    memset(size->twilight.org, 0, 2 * size->twilight.n_points * sizeof(FT_Vector));
    memset(e->storage, 0, e->storeSize * sizeof(FT_Long));
    int vary_cvt = font->varied && f->cvar.data && e->cvtSize;
    if (vary_cvt) {
        rc = stt_cvar(font, e->cvt, (unsigned)e->cvtSize);
        if (rc) return rc;
    }
    for (unsigned i = 0; i < e->cvtSize; ++i) {
        long value = s16((stt_ptr)f->cvt.data + 2 * i);
        if (vary_cvt) value = (value * 64 + (((int64_t)e->cvt[i] + 512) >> 10)) / 64;
        e->cvt[i] = FT_MulFix(value, tt->scale);
    }
    rc = run_setup(p, f->prep, tt_coderange_cvt);
    if (rc) return rc;
    if (size->GS.instruct_control & 1) {
        font->scan_flags = scan_flags(&e->GS);
        return STT_OK;
    }
    if (size->GS.instruct_control & 2) size->GS = tt_default_graphics_state;
    if (cfg.target != STT_MONO && !f->tricky)
        e->backward_compatibility = (size->GS.instruct_control & 4) ^ 4;
    if (!font->varied && !e->backward_compatibility) p->widths = device_widths(f, metrics->x_ppem);
    e->tt_metrics = size->ttmetrics;
    e->twilight = size->twilight;
    font->program = p;
    return STT_OK;
}

/* Glyph bytecode cannot define functions or instructions. The interpreter
   reads the shared definitions and switches to the worker's CVT and storage
   buffers on first write. The twilight zone is always private. */
size_t stt_session_bytes(const stt_font *font, unsigned points)
{
    if (!font->program) return 0;
    const TT_ExecContextRec *e = &font->program->initial;
    return pad(sizeof(stt_session)) + words(e) + zone_bytes(e->twilight.n_points)
           + zone_bytes(points + 4);
}

stt_session *stt_session_init(const stt_font *font, void *memory, unsigned points)
{
    stt_session *vm = memory;
    vm->program = font->program;
    vm->exec = vm->program->initial;
    TT_ExecContext e = &vm->exec;
    e->callStack = vm->calls;
    uint8_t *next = (uint8_t *)memory + pad(sizeof(*vm));
    e->stack = (FT_Long *)next;
    e->glyfStorage = e->stack + e->stackSize;
    e->glyfCvt = e->glyfStorage + e->storeSize;
    next += words(e);
    size_t bytes = zone_bytes(e->twilight.n_points);
    memcpy(next, e->twilight.org, bytes);
    bind_zone(&e->twilight, next, e->twilight.n_points);
    bind_zone(&vm->zone, next + bytes, points + 4);
    return vm;
}

int stt_round_x(const stt_session *vm)
{
    return vm->exec.mode == FT_RENDER_MODE_MONO || FT_IS_TRICKY(&vm->exec.face->root);
}


stt_status stt_hint_points(stt_session *vm, stt_point *points, uint8_t *tags,
                           uint16_t *ends, unsigned n, unsigned contours,
                           unsigned base, stt_phantoms *pp, stt_bytes code,
                           int composite, const stt_point *scaled)
{
    if (n > UINT16_MAX - 4u) return STT_OVERFLOW;
    TT_ExecContext e = &vm->exec;
    TT_GlyphZone z = &vm->zone;
    z->n_points = (FT_UShort)(n + 4);
    z->n_contours = (FT_UShort)contours;
    z->first_point = (FT_UShort)(composite ? base : 0);
    z->contours = ends;
    const FT_Size_Metrics *metrics = &vm->program->size.hinted_metrics;
    e->metrics.x_scale = composite ? 65536 : metrics->x_scale;
    e->metrics.y_scale = composite ? 65536 : metrics->y_scale;
    for (unsigned i = 0; i < n; ++i) {
        z->orus[i].x = points[i].x;
        z->orus[i].y = points[i].y;
        z->tags[i] = composite ? tags[i] & ~FT_CURVE_TAG_TOUCH_BOTH : tags[i];
    }
    int vertical_x = e->mode == FT_RENDER_MODE_NORMAL || e->mode == FT_RENDER_MODE_LIGHT
                     ? pp->advance / 2 : 0;
    z->orus[n] = (FT_Vector){ pp->origin, 0 };
    z->orus[n + 1] = (FT_Vector){ pp->origin + pp->advance, 0 };
    z->orus[n + 2] = (FT_Vector){ vertical_x, pp->top };
    z->orus[n + 3] = (FT_Vector){ vertical_x, pp->bottom };
    memset(z->tags + n, 0, 4);
    if (composite) {
        z->orus[n].x = (FT_Pos)pp->left;
        z->orus[n + 1].x = (FT_Pos)pp->right;
        for (unsigned i = n + 2; i < n + 4; ++i) {
            z->orus[i].x = FT_MulFix(z->orus[i].x, metrics->x_scale);
            z->orus[i].y = FT_MulFix(z->orus[i].y, metrics->y_scale);
        }
        memcpy(z->cur, z->orus, (n + 4) * sizeof(FT_Vector));
    } else if (scaled) {
        for (unsigned i = 0; i < n + 4; ++i) {
            z->cur[i].x = scaled[i].x;
            z->cur[i].y = scaled[i].y;
        }
    } else {
        for (unsigned i = 0; i < n + 4; ++i) {
            z->cur[i].x = FT_MulFix(z->orus[i].x, metrics->x_scale);
            z->cur[i].y = FT_MulFix(z->orus[i].y, metrics->y_scale);
        }
    }
    if (code.bytes) memcpy(z->org, z->cur, (n + 4) * sizeof(FT_Vector));
    z->cur[n].x = FT_PIX_ROUND(z->cur[n].x);
    z->cur[n + 1].x = FT_PIX_ROUND(z->cur[n + 1].x);
    z->cur[n + 2].y = FT_PIX_ROUND(z->cur[n + 2].y);
    z->cur[n + 3].y = FT_PIX_ROUND(z->cur[n + 3].y);
    if (code.bytes) {
        TT_Set_CodeRange(e, tt_coderange_glyph, (FT_Byte *)code.data, (FT_Long)code.bytes);
        e->is_composite = (FT_Bool)composite;
        e->pts = *z;
        /* Match the non-pedantic loader: keep the points even if a glyph
           program terminates early. Font and prep errors are fatal. */
        (void)TT_Run_Context(e, e->size);
        /* Composite programs preserve the first component scan mode. */
        if (!composite)
            z->tags[0] |= (FT_Byte)((e->GS.scan_type << 5) | FT_CURVE_TAG_HAS_SCANMODE);
    }
    if (!e->backward_compatibility) {
        pp->left = z->cur[n].x;
        pp->right = z->cur[n + 1].x;
    }
    for (unsigned i = 0; i < n; ++i) {
        points[i].x = (int32_t)z->cur[i].x;
        points[i].y = (int32_t)z->cur[i].y;
        tags[i] = z->tags[i];
    }
    return STT_OK;
}

static unsigned scan_flags(const TT_GraphicsState *gs)
{
    if (!gs->scan_control) return STT_IGNORE_DROPOUTS;
    switch (gs->scan_type) {
    case 0: return STT_INCLUDE_STUBS;
    case 1: return 0;
    case 4: return STT_SMART_DROPOUTS | STT_INCLUDE_STUBS;
    case 5: return STT_SMART_DROPOUTS;
    default: return STT_IGNORE_DROPOUTS;
    }
}

void stt_hint_finish(stt_session *vm, uint32_t id, unsigned *flags, stt_phantoms *pp)
{
    if (vm->program->widths) pp->right = pp->left + vm->program->widths[id] * 64;
    *flags |= scan_flags(&vm->exec.GS);
}

/* Share the upstream exception list without its mutable stream reader. */
#include "../truetype/tttricks.h"

static uint32_t checksum(stt_bytes table)
{
    uint32_t sum = 0;
    stt_ptr data = table.data;
    for (size_t i = 0; i < table.bytes; ++i)
        sum += (uint32_t)data[i] << (24 - 8 * (i % 4));
    return sum;
}

int stt_is_tricky(const stt_face *face)
{
    stt_bytes names;
    if (!stt_table(face, STT_TAG('n','a','m','e'), &names) && names.bytes >= 6) {
        stt_ptr h = names.data;
        unsigned count = u16(h + 2);
        if (count > (names.bytes - 6) / 12) count = 0;
        for (unsigned i = 0; i < count; ++i) {
            stt_ptr r = h + 6 + 12 * i;
            unsigned id = u16(r + 6);
            if (id != 1 && id != 16) continue;
            unsigned len = u16(r + 8);
            unsigned step = u16(r) == 1 ? 1 : 2;
            stt_ptr p = span(names, u16(h + 4) + u16(r + 10), len);
            if (!p || len > 512 || len % step) continue;
            char name[513];
            for (unsigned j = 0; j < len / step; ++j) {
                unsigned ch = step == 1 ? p[j] : u16(p + 2 * j);
                name[j] = ch < 128 ? (char)ch : '?';
            }
            name[len / step] = 0;
            for (unsigned j = 0; j < TRICK_NAMES_COUNT; ++j)
                if (strstr(name, trick_names[j])) return 1;
        }
    }
    for (unsigned i = 0; i < TRICK_SFNT_IDS_NUM_FACES; ++i) {
        const tt_sfnt_id_rec *ids = sfnt_id[i];
        if (face->cvt.bytes == ids[0].Length && face->fpgm.bytes == ids[1].Length &&
            face->prep.bytes == ids[2].Length && checksum(face->cvt) == ids[0].CheckSum &&
            checksum(face->fpgm) == ids[1].CheckSum && checksum(face->prep) == ids[2].CheckSum)
            return 1;
    }
    return 0;
}

