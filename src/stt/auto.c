/* Stateless adapter for FreeType's no-HarfBuzz auto-fitter. The shared
   algorithms see a local facade, never a published mutable FT_Face. */
#define FT_MAKE_OPTION_SINGLE_OBJECT
#define FT2_BUILD_LIBRARY
#include <freetype/internal/ftobjs.h>
#include <freetype/internal/ftcalc.h>
#include <freetype/internal/fthash.h>
#include <freetype/ftadvanc.h>
#include <freetype/fttrigon.h>
#include <freetype/ftglyph.h>
#include <freetype/ftoutln.h>
#include "raster.h"
#include "fixed_math.h"
#include <limits.h>

#include "stt_ranges.h"
#undef FT_CALLBACK_TABLE
#undef FT_CALLBACK_TABLE_DEF
#define FT_CALLBACK_TABLE static
#define FT_CALLBACK_TABLE_DEF static
#define af_shaper_get_coverage stt_af_shaper_get_coverage
#define af_shaper_buf_create stt_af_shaper_buf_create
#define af_shaper_buf_destroy stt_af_shaper_buf_destroy
#define af_shaper_get_cluster stt_af_shaper_get_cluster
#define af_shaper_get_elem stt_af_shaper_get_elem
#define af_writing_system_classes stt_af_writing_system_classes
#define af_script_classes stt_af_script_classes
#define af_style_classes stt_af_style_classes
#define af_blue_strings stt_af_blue_strings
#define af_blue_stringsets stt_af_blue_stringsets
#include "../autofit/afglobal.h"
#include "../autofit/afloader.h"
#include "../autofit/afmodule.h"
#include "../autofit/aflatin.h"
#include "../autofit/afcjk.h"

typedef union {
    AF_StyleMetricsRec base;
    AF_LatinMetricsRec latin;
    AF_CJKMetricsRec cjk;
} style_data;

typedef struct {
    const stt_font *font;
    FT_FaceRec face;
    FT_Face_InternalRec internal;
    FT_SizeRec size;
    FT_Size_InternalRec size_internal;
    FT_GlyphSlotRec slot;
    FT_GlyphSlot_InternalRec slot_internal;
    FT_GlyphLoaderRec loader;
    struct FT_MemoryRec_ memory;
    AF_FaceGlobalsRec globals;
    AF_ModuleRec module;
    stt_memory decode;
    FT_Vector *vectors;
    size_t capacity;
    uint8_t *pool;
    size_t left;
    stt_status failure;
    FT_BBox bounds;
} worker;

static void *grow(FT_Memory memory, FT_Long unit, FT_Long old_count,
                  FT_Long count, void *old, FT_Error *error)
{
    worker *w = memory->user;
    if (unit <= 0 || count < 0 || (size_t)count > w->left / (size_t)unit) {
        w->failure = STT_SCRATCH_FULL;
        *error = FT_Err_Out_Of_Memory;
        return old;
    }
    size_t bytes = (size_t)count * unit, pad = (bytes + 7) & ~(size_t)7;
    size_t keep = old ? (size_t)(old_count < count ? old_count : count) * unit : 0;
    uint8_t *block = w->pool;
    w->pool += pad;
    w->left -= pad;
    if (keep) memcpy(block, old, keep);
    memset(block + keep, 0, bytes - keep);
    *error = 0;
    return block;
}
#define ft_mem_alloc(m,n,e) grow(m,1,0,n,NULL,e)
#define ft_mem_qalloc ft_mem_alloc
#define ft_mem_realloc grow
#define ft_mem_qrealloc grow
#define ft_mem_free(m,p) ((void)(m),(void)(p))

static FT_UInt lookup(FT_Face f, FT_ULong cp)
{
    return stt_glyph_index(((worker *)f->memory->user)->font->face, (uint32_t)cp);
}

static FT_ULong next_in_range(FT_Face f, FT_ULong cp, FT_ULong last, FT_UInt *gid)
{
    while (cp < last) {
        *gid = lookup(f, ++cp);
        if (*gid) return cp;
    }
    *gid = 0;
    return 0;
}

static FT_Error load_design(FT_Face f, FT_UInt id, FT_Int32 flags)
{
    worker *w = f->memory->user;
    const stt_glyph *g;
    (void)flags;
    stt_status rc = stt_unscaled(w->font, id, w->decode, &g);
    if (rc || g->points > w->capacity) {
        w->failure = rc ? rc : STT_SCRATCH_FULL;
        return FT_Err_Invalid_Outline;
    }
    const stt_point *points = (const stt_point *)(g + 1);
    FT_UShort *ends = (FT_UShort *)(points + g->points);
    for (unsigned i = 0; i < g->points; ++i)
        w->vectors[i] = (FT_Vector){points[i].x, points[i].y};
    w->slot.format = FT_GLYPH_FORMAT_OUTLINE;
    w->slot.metrics.horiAdvance = g->metrics.advance_x;
    w->slot.outline = (FT_Outline){g->contours,g->points,w->vectors,
                                    (unsigned char *)(ends + g->contours),ends,(int)g->flags};
    w->loader.base.outline = w->slot.outline;
    return 0;
}

static FT_Error auto_advance(FT_Face f, FT_UInt id, FT_Int32 flags, FT_Fixed *out)
{
    FT_Error err = load_design(f,id,flags);
    *out = err ? 0 : f->glyph->metrics.horiAdvance;
    return err;
}

static FT_Orientation orientation(FT_Outline *o)
{
    uint64_t area = 0;
    unsigned first = 0;
    for (unsigned c = 0; c < o->n_contours; ++c) {
        unsigned last = o->contours[c];
        FT_Vector a = o->points[last];
        for (; first <= last; ++first) {
            FT_Vector b = o->points[first];
            area += ((uint64_t)b.y - a.y) * ((uint64_t)b.x + a.x);
            a = b;
        }
    }
    if (!area) return o->n_points ? FT_ORIENTATION_NONE : FT_ORIENTATION_TRUETYPE;
    return area >> 63 ? FT_ORIENTATION_TRUETYPE : FT_ORIENTATION_POSTSCRIPT;
}

static void translate_outline(FT_Outline *o, FT_Pos x, FT_Pos y)
{
    for (unsigned i = 0; i < o->n_points; ++i) {
        o->points[i].x += x;
        o->points[i].y += y;
    }
}

static void box(worker *w, FT_Outline *o, FT_BBox *b)
{
    *b = (FT_BBox){0};
    for (unsigned i = 0; i < o->n_points; ++i) {
        FT_Vector p = o->points[i];
        if (!i || p.x < b->xMin) b->xMin = p.x;
        if (!i || p.x > b->xMax) b->xMax = p.x;
        if (!i || p.y < b->yMin) b->yMin = p.y;
        if (!i || p.y > b->yMax) b->yMax = p.y;
    }
    w->bounds = *b;
}

#define FT_Get_Char_Index lookup
#define FT_Get_Next_Char(f,c,g) next_in_range(f,c,range->last,g)
#define FT_Select_Charmap(f,e) (((worker *)(f)->memory->user)->font->face->cmap.data ? 0 : FT_Err_Invalid_CharMap_Handle)
#define FT_Load_Glyph load_design
#define FT_Get_Advance auto_advance
#define FT_Outline_Get_Orientation orientation
#define FT_Outline_Get_CBox(o,b) box((worker *)face->memory->user,o,b)
#define FT_Outline_Translate translate_outline
/* This adapter always disables slot transforms and darkening. */
#define FT_Outline_Transform(o,m) ((void)(o),(void)(m))
#define FT_Vector_Transform(v,m) ((void)(v),(void)(m))
#define FT_Outline_EmboldenXY(o,x,y) ((void)(o),(void)(x),(void)(y))

#define STT_AUTOFIT
#include "../autofit/ft-hb.c"
#include "../autofit/afadjust.c"
#include "../autofit/afblue.c"
#include "../autofit/afcjk.c"
#include "../autofit/afdummy.c"
#include "../autofit/afglobal.c"
#include "../autofit/afhints.c"
#include "../autofit/afindic.c"
/* Without optional HB analysis every script shares one inverse cmap. */
static FT_Error af_reverse_character_map_new(FT_Hash *map, AF_StyleMetrics metrics)
{
    worker *w = metrics->globals->face->memory->user;
    *map = (FT_Hash)w->font->reverse;
    return 0;
}
static FT_Error af_reverse_character_map_done(FT_Hash map, FT_Memory memory)
{
    (void)map;
    (void)memory;
    return 0;
}
#define ft_hash_num_lookup(id,map) (((size_t *)(map))[id] ? &((size_t *)(map))[id] : NULL)
#include "../autofit/aflatin.c"
#include "../autofit/afloader.c"
#include "../autofit/afranges.c"
#include "../autofit/afshaper.c"
/* Style metrics point here after setup. Never retain the setup worker,
   its allocator, loader, or temporary glyph. */
typedef struct {
    FT_FaceRec face;
    FT_SizeRec size;
    AF_FaceGlobalsRec globals;
} style_context;

static size_t align8(size_t n) { return (n + 7) & ~(size_t)7; }

static size_t auto_points(const stt_face *f)
{
    return f->cff.version ? 2048 : (f->max_points < 128 ? 128 : f->max_points);
}

static size_t analysis_bytes(const stt_face *f)
{
    return stt_varc_scratch(f) + (f->cff.version ? stt_cff_scratch() : 0) +
           auto_points(f) * (sizeof(FT_Vector) + 128) + 65536;
}

size_t stt_auto_bytes(const stt_face *f)
{
    return align8(f->glyphs * (sizeof(size_t) + sizeof(uint16_t))) +
           align8(AF_STYLE_MAX * sizeof(style_data)) + align8(analysis_bytes(f));
}

size_t stt_auto_scratch(const stt_font *font)
{
    return analysis_bytes(font->face) + auto_points(font->face) * 256;
}

static void bind(worker *w, const stt_font *font, stt_memory mem)
{
    const stt_face *f = font->face;
    memset(w, 0, sizeof(*w));
    w->font = font;
    w->memory.user = w;
    w->face.memory = &w->memory;
    w->face.units_per_EM = f->upem;
    w->face.num_glyphs = f->glyphs;
    w->face.style_flags = f->italic ? FT_STYLE_FLAG_ITALIC : 0;
    w->face.face_flags = FT_FACE_FLAG_SCALABLE | (f->fixed_pitch ? FT_FACE_FLAG_FIXED_WIDTH : 0);
    w->face.ascender = (FT_Short)f->ascender;
    w->face.descender = (FT_Short)f->descender;
    w->face.height = (FT_Short)f->height;
    w->face.internal = &w->internal;
    w->internal.no_stem_darkening = 1;
    w->face.glyph = &w->slot;
    w->slot.face = &w->face;
    w->slot.internal = &w->slot_internal;
    w->slot_internal.loader = &w->loader;
    w->face.size = &w->size;
    w->size.face = &w->face;
    w->size.internal = &w->size_internal;
    w->size.metrics.x_ppem = (FT_UShort)((font->settings.ppem_x + 32) / 64);
    w->size.metrics.y_ppem = (FT_UShort)((font->settings.ppem_y + 32) / 64);
    w->size.metrics.x_scale = (FT_Fixed)font->x_scale;
    w->size.metrics.y_scale = (FT_Fixed)font->y_scale;
    w->face.autohint.data = &w->globals;
    w->globals.face = &w->face;
    w->globals.glyph_count = f->glyphs;
    w->globals.glyph_styles = (FT_UShort *)font->styles;
    w->globals.module = &w->module;
    w->module.default_script = AF_SCRIPT_DEFAULT;
    w->module.fallback_style = AF_STYLE_FALLBACK;
    w->module.no_stem_darkening = 1;
    mem.bytes &= ~(size_t)7;
    size_t n = auto_points(f);
    size_t extra = mem.bytes > analysis_bytes(f) ? mem.bytes - analysis_bytes(f) : 0;
    w->capacity = n + extra / 512;
    if (w->capacity > UINT16_MAX) w->capacity = UINT16_MAX;
    w->decode.data = mem.data;
    w->decode.bytes = align8(stt_varc_scratch(f) + (f->cff.version ? stt_cff_scratch() : n * 96) + extra / 4);
    w->vectors = (FT_Vector *)((uint8_t *)mem.data + w->decode.bytes);
    w->pool = (uint8_t *)(w->vectors + w->capacity);
    w->left = mem.bytes - (size_t)(w->pool - (uint8_t *)mem.data);
}

/* The analysis arena extends to the end of the block, so that a caller
   can retry STT_SCRATCH_FULL with more memory for complex outlines. */
stt_status stt_auto_init(stt_font *font, stt_memory mem)
{
    const stt_face *f = font->face;
    void *memory = mem.data;
    if (font->x_scale > INT32_MAX || font->y_scale > INT32_MAX) return STT_OVERFLOW;
    size_t *reverse = memory;
    font->reverse = reverse;
    memset(reverse, 0, sizeof(*reverse) * f->glyphs);
    for (size_t i = 0; i < AF_ADJUSTMENT_DATABASE_LENGTH; ++i) {
        uint32_t cp = adjustment_database[i].codepoint;
        unsigned id = stt_glyph_index(f, cp);
        if (id) reverse[id] = cp;
    }
    font->styles = (uint16_t *)(reverse + f->glyphs);
    style_data *metrics = (style_data *)((uint8_t *)memory +
        align8(f->glyphs * (sizeof(size_t) + sizeof(uint16_t))));
    font->auto_metrics = metrics;
    memset(metrics, 0, AF_STYLE_MAX * sizeof(*metrics));
    worker w;
    stt_memory work = {metrics + AF_STYLE_MAX,
                       mem.bytes - (size_t)((uint8_t *)(metrics + AF_STYLE_MAX) - (uint8_t *)memory)};
    bind(&w, font, work);
    if (af_face_globals_compute_style_coverage(&w.globals)) return STT_INVALID_FONT;
    for (unsigned i = 0; i < f->glyphs; ++i) {
        unsigned style = font->styles[i] & AF_STYLE_MASK;
        if (style >= AF_STYLE_MAX) return STT_INVALID_FONT;
        if (metrics[style].base.style_class) continue;
        bind(&w, font, work);
        AF_StyleMetrics m;
        FT_Error err = af_face_globals_get_metrics(&w.globals, i, AF_STYLE_NONE_DFLT, &m);
        /* As in FreeType a damaged reference glyph only loses its share of
           the analysis. Its own preparation still reports the error. */
        if (w.failure == STT_SCRATCH_FULL) return w.failure;
        if (err || !m) return STT_INVALID_FONT;
        style = font->styles[i] & AF_STYLE_MASK;
        AF_WritingSystemClass ws = af_writing_system_classes[m->style_class->writing_system];
        /* Match af_loader_load_glyph once, including the dummy style. */
        {
            AF_ScalerRec scaler = {0};
            scaler.face = &w.face;
            scaler.render_mode = (FT_Render_Mode)font->settings.target;
            scaler.x_scale = w.size.metrics.x_scale;
            scaler.y_scale = w.size.metrics.y_scale;
#ifdef AF_CONFIG_OPTION_TT_SIZE_METRICS
            scaler.x_scale = FT_DivFix(w.size.metrics.x_ppem << 6, f->upem);
            scaler.y_scale = FT_DivFix(w.size.metrics.y_ppem << 6, f->upem);
#endif
            if (ws->style_metrics_scale) ws->style_metrics_scale(m, &scaler);
            else m->scaler = scaler;
        }
        size_t bytes = ws->style_metrics_size;
        if (bytes > sizeof(style_data)) return STT_UNSUPPORTED;
        memcpy(metrics + style, m, bytes);
    }
    /* The analysis arena is now dead. Reuse its prefix for the read-only
       face properties consulted by hint callbacks. */
    if (work.bytes < sizeof(style_context)) return STT_SCRATCH_FULL;
    style_context *ctx = work.data;
    memset(ctx, 0, sizeof(*ctx));
    ctx->face.units_per_EM = f->upem;
    ctx->face.style_flags = w.face.style_flags;
    ctx->face.face_flags = w.face.face_flags;
    ctx->face.size = &ctx->size;
    ctx->size.face = &ctx->face;
    ctx->size.metrics = w.size.metrics;
    ctx->globals.face = &ctx->face;
    ctx->globals.glyph_count = f->glyphs;
    ctx->globals.glyph_styles = (FT_UShort *)font->styles;
    for (unsigned i=0; i<AF_STYLE_MAX; ++i) {
        metrics[i].base.globals = &ctx->globals;
        metrics[i].base.scaler.face = &ctx->face;
    }
    return STT_OK;
}

stt_status stt_auto_prepare(const stt_font *font, unsigned id, stt_memory mem,
                            const stt_glyph **out)
{
    if (id >= font->face->glyphs) return STT_BAD_GLYPH;
    if (!mem.data) return STT_INVALID_ARGUMENT;
    if ((uintptr_t)mem.data % sizeof(void *)) return STT_MISALIGNED;
    if (mem.bytes < analysis_bytes(font->face)) return STT_SCRATCH_FULL;
    worker w;
    bind(&w, font, mem);
    unsigned style = font->styles[id] & AF_STYLE_MASK;
    const style_data *metrics = font->auto_metrics;
    if (!metrics[style].base.style_class) return STT_INVALID_FONT;
    w.globals.metrics[style] = (AF_StyleMetrics)&metrics[style].base;
    AF_GlyphHintsRec hints;
    AF_LoaderRec loader;
    af_glyph_hints_init(&hints, &w.memory);
    af_loader_init(&loader, &hints);
    FT_Error err = af_loader_load_glyph(&loader, &w.module, &w.face, id,
                                       FT_LOAD_TARGET_(font->settings.target));
    if (w.failure) return w.failure;
    if (err) return STT_BAD_GLYPH;
    stt_glyph *g = mem.data;
    stt_point *points = (stt_point *)(g + 1);
    for (unsigned i = 0; i < g->points; ++i)
        points[i] = (stt_point){(int32_t)w.vectors[i].x, (int32_t)w.vectors[i].y};
    /* The fitter preserves point count, contours and tags in the already
       compact design outline. Reuse its exact pre-rounding control box. */
    if (!font->face->cff.version) g->flags &= ~STT_HIGH_PRECISION;
    g->min = (stt_point){(int32_t)w.bounds.xMin, (int32_t)w.bounds.yMin};
    g->max = (stt_point){(int32_t)w.bounds.xMax, (int32_t)w.bounds.yMax};
    if (g->points) {
        stt_status rc = stt_raster_workspace(g);
        if (rc) return rc;
    }
    g->metrics = (stt_metrics){(int32_t)w.slot.metrics.horiAdvance, 0,
        (int32_t)w.slot.metrics.horiBearingX, (int32_t)w.slot.metrics.horiBearingY};
    *out = g;
    return STT_OK;
}
