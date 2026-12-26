/* VARC 1.0. Reuse FreeType's record, condition, delta and transform math.
   Only the per-call traversal knows about coordinates or component state. */
#define FT2_BUILD_LIBRARY
#include <freetype/internal/ftobjs.h>
#include <freetype/internal/ftcalc.h>
#include <freetype/fttrigon.h>
#include <freetype/ftoutln.h>
#include "../truetype/ttvarc.h"
#include "variation.h"
#include "raster.h"
#include "fixed_math.h"

typedef struct {
    stt_memory free;
    int full;
} pool;

static void *reserve(pool *p, size_t count, size_t unit)
{
    if (count > (SIZE_MAX-7)/unit) { p->full = 1; return NULL; }
    size_t bytes = (count*unit + 7) & ~(size_t)7;
    if (bytes > p->free.bytes) { p->full = 1; return NULL; }
    void *result = p->free.data;
    p->free.data = (uint8_t *)result + bytes;
    p->free.bytes -= bytes;
    return result;
}

static void *zero_array(pool *p, size_t count, size_t unit)
{
    void *a = reserve(p, count, unit);
    if (a) memset(a, 0, count*unit);
    return a;
}

/* Release all parser temporaries together at the end of each component. */
#define STT_VARC_CORE
#undef FT_NEW_ARRAY
#undef FT_FREE
#define FT_NEW_ARRAY(a,n) (error = ((a) = zero_array(memory->user, (n), sizeof(*(a)))) ? 0 : FT_Err_Out_Of_Memory)
#define FT_FREE(a) ((a) = NULL)
#include "../truetype/ttvarc.c"

typedef struct {
    const stt_font *font;
    TT_VarcRec table;
    TT_VarcContextRec path;
    TT_FaceRec reader;
    struct FT_MemoryRec_ memory;
    pool arena;
    unsigned axes, visits, capacity, n, contours;
    int design;
    stt_point *points;
    uint16_t *ends;
    uint8_t *tags;
} traversal;

size_t stt_varc_scratch(const stt_face *face)
{
    if (!face->varc.data) return 0;
    stt_face local = *face;
    local.axes += face->private_axes;
    unsigned points = face->max_points < 1024 ? 1024 : face->max_points;
    return 65536 + 64u*points + 192u*local.axes +
           sizeof(int32_t)*stt_weight_count(&local) + stt_cff_bytes(face);
}

/* Component overrides are already normalized. They must not be remapped
   through avar or published as new user-visible fvar coordinates. */
static stt_status leaf(traversal *t, unsigned id, FT_Fixed *coords,
                       FT_Matrix matrix, FT_Vector delta)
{
    stt_font f = *t->font;
    stt_face local;
    f.program = NULL;
    f.scan_flags = 0;
    f.settings.hint = STT_HINT_NONE;
    if (t->design) f.x_scale = f.y_scale = 65536;
    if (coords != t->path.font_coords) {
        local = *f.face;
        local.axes = (uint16_t)t->axes;
        local.private_axes = 0;
        f.face = &local;
        f.varied = 0;
        for (unsigned i = 0; i < t->axes; ++i)
            if (coords[i]) { f.varied = 1; break; }
        size_t bytes = t->axes*(sizeof(long)+sizeof(int32_t)) +
                       sizeof(int32_t)*stt_weight_count(&local);
        f.normalized = reserve(&t->arena, bytes, 1);
        if (!f.normalized) return STT_SCRATCH_FULL;
        memcpy(f.normalized, coords, t->axes*sizeof(long));
        if (f.varied) {
            stt_status rc = stt_cache_weights(&f);
            if (rc) return rc;
        }
        if (local.cff.version) {
            void *subs = reserve(&t->arena, stt_cff_bytes(&local), 1);
            if (!subs) return STT_SCRATCH_FULL;
            stt_status rc = stt_cff_init(&f, subs);
            if (rc) return rc;
        }
    }
    const stt_glyph *g;
    stt_status rc = stt_base_load(f.face, &f, t->design, id, t->arena.free, &g);
    if (rc) return rc;
    if (t->n + g->points > UINT16_MAX) return STT_OVERFLOW;
    if (t->n + g->points > t->capacity) return STT_SCRATCH_FULL;
    const stt_point *p = (const stt_point *)(g + 1);
    const uint16_t *ends = (const uint16_t *)(p + g->points);
    if (delta.x < INT32_MIN || delta.x > INT32_MAX || delta.y < INT32_MIN || delta.y > INT32_MAX ||
        f.x_scale > INT32_MAX || f.y_scale > INT32_MAX) return STT_OVERFLOW;
    int64_t dx = (delta.x*f.x_scale + 0x200000) >> 22;
    int64_t dy = (delta.y*f.y_scale + 0x200000) >> 22;
    for (unsigned i = 0; i < g->points; ++i) {
        int64_t x = dx + FT_MulFix(p[i].x, matrix.xx) + FT_MulFix(p[i].y, matrix.xy);
        int64_t y = dy + FT_MulFix(p[i].x, matrix.yx) + FT_MulFix(p[i].y, matrix.yy);
        if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) return STT_OVERFLOW;
        t->points[t->n+i] = (stt_point){(stt_px)x, (stt_px)y};
    }
    for (unsigned i = 0; i < g->contours; ++i)
        t->ends[t->contours++] = (uint16_t)(ends[i]+t->n);
    memcpy(t->tags+t->n, ends+g->contours, g->points);
    t->n += g->points;
    return STT_OK;
}

static stt_status component(traversal *t, FT_Byte **cursor, FT_Byte *end,
                            FT_Fixed *parent, FT_Matrix matrix, FT_Vector offset);

static stt_status expand(traversal *t, unsigned id, FT_Fixed *coords,
                         FT_Matrix matrix, FT_Vector offset)
{
    if (++t->visits > 65536) return STT_BAD_GLYPH;
    /* A VARC glyph can refer to its own underlying glyf or CharString.
       Match the reference driver's fallback on a cycle or depth limit. */
    if (tt_varc_get_coverage(&t->table, id) < 0 || tt_varc_context_push(&t->path, id))
        return leaf(t, id, coords, matrix, offset);
    FT_Byte *p;
    FT_UInt length;
    stt_status rc = STT_OK;
    if (tt_varc_get_glyph_record(&t->table, id, &p, &length)) rc = STT_INVALID_FONT;
    else {
        FT_Byte *end = p + length;
        while (p < end) {
            stt_memory mark = t->arena.free;
            rc = component(t, &p, end, coords, matrix, offset);
            t->arena.free = mark;
            if (t->arena.full) rc = STT_SCRATCH_FULL;
            if (rc) break;
        }
    }
    tt_varc_context_pop(&t->path);
    return rc;
}

static stt_status component(traversal *t, FT_Byte **cursor, FT_Byte *end,
                            FT_Fixed *parent, FT_Matrix matrix, FT_Vector offset)
{
    TT_VarcComponentRec c;
    TT_Varc v = &t->table;
    TT_Face face = &t->reader;
    if (tt_varc_parse_component(face, v, cursor, end, &c, NULL, 0)) return STT_INVALID_FONT;
    if (c.flags & VARC_HAVE_CONDITION) {
        FT_Byte *limit = (FT_Byte *)v->table + v->table_size;
        FT_Byte *cond = tt_varc_get_condition(v, c.condition_index, limit);
        if (cond && !tt_varc_eval_condition(face, v, cond, limit, parent, t->axes, 0))
            return STT_OK;
    }
    if (c.flags & VARC_AXES_HAVE_VARIATION)
        tt_varc_apply_axis_deltas(face, v, &c, parent, t->axes);
    if (c.flags & VARC_TRANSFORM_HAS_VARIATION)
        tt_varc_apply_transform_deltas(face, v, &c, parent, t->axes);
    if (t->arena.full) return STT_SCRATCH_FULL;
    FT_Fixed *coords = (c.flags & VARC_RESET_UNSPECIFIED_AXES) ? t->path.font_coords : parent;
    if (t->axes && c.num_axis_values && v->axis_indices_list) {
        FT_UInt *indices = reserve(&t->arena, c.num_axis_values, sizeof(*indices));
        FT_Fixed *child = reserve(&t->arena, t->axes, sizeof(*child));
        if (!indices || !child) return STT_SCRATCH_FULL;
        if (tt_varc_get_axis_indices(v, c.axis_indices_index, c.num_axis_values, indices))
            return STT_INVALID_FONT;
        memcpy(child, coords, t->axes*sizeof(*child));
        for (unsigned i = 0; i < c.num_axis_values; ++i)
            if (indices[i] < t->axes)
                child[indices[i]] = (FT_Fixed)(nearest(c.axis_values[i],4)*4);
        coords = child;
    }
    FT_Matrix m;
    FT_Vector d;
    tt_varc_build_transform(&c, &m, &d);
    FT_Matrix_Multiply(&matrix, &m);
    int64_t x = (int64_t)offset.x + FT_MulFix(d.x,matrix.xx) + FT_MulFix(d.y,matrix.xy);
    int64_t y = (int64_t)offset.y + FT_MulFix(d.x,matrix.yx) + FT_MulFix(d.y,matrix.yy);
    if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) return STT_OVERFLOW;
    return expand(t, c.gid, coords, m, (FT_Vector){(long)x,(long)y});
}

stt_status stt_varc_load(const stt_font *font, int design, unsigned id,
                         stt_memory mem, const stt_glyph **out)
{
    const stt_face *f = font->face;
    FT_Byte *h = (FT_Byte *)f->varc.data;
    traversal t = {0};
    t.table.table = h;
    t.table.table_size = (FT_ULong)f->varc.bytes;
    t.table.coverage = h + u32(h+4);
    t.table.var_composite_glyphs = h + u32(h+20);
    /* The remaining subtables are optional. Ignore offsets outside VARC. */
    if (u32(h+8) && u32(h+8) < f->varc.bytes) {
        t.table.multi_var_store = h + u32(h+8);
        t.table.multi_var_store_loaded = TRUE;
    }
    if (u32(h+12) && u32(h+12) < f->varc.bytes) t.table.condition_list = h + u32(h+12);
    if (u32(h+16) && u32(h+16) < f->varc.bytes) t.table.axis_indices_list = h + u32(h+16);
    if (tt_varc_get_coverage(&t.table, id) < 0) return STT_NOT_FOUND;
    if (!mem.data) return STT_INVALID_ARGUMENT;
    if ((uintptr_t)mem.data % sizeof(void *)) return STT_MISALIGNED;
    if (mem.bytes < sizeof(stt_glyph) + 128) return STT_SCRATCH_FULL;
    t.font = font;
    t.design = design;
    t.reader.root.num_glyphs = f->glyphs;
    t.reader.root.memory = &t.memory;
    t.memory.user = &t.arena;
    t.axes = f->axes + f->private_axes;
    size_t capacity = (mem.bytes - sizeof(stt_glyph))/44;
    if (capacity > UINT16_MAX) capacity = UINT16_MAX;
    t.capacity = (unsigned)capacity;
    t.arena.free = mem;
    stt_glyph *g = reserve(&t.arena, stt_outline_bytes((uint16_t)capacity,(uint16_t)capacity), 1);
    t.points = (stt_point *)(g+1);
    t.ends = (uint16_t *)(t.points + capacity);
    t.tags = (uint8_t *)(t.ends + capacity);
    t.path.font_coords = font->varied ? font->normalized : zero_array(&t.arena, t.axes, sizeof(long));
    if (!t.path.font_coords) return STT_SCRATCH_FULL;
    stt_status rc = expand(&t, id, t.path.font_coords, (FT_Matrix){65536,0,0,65536}, (FT_Vector){0});
    if (rc) return rc;
    stt_design_metrics metrics;
    rc = stt_glyph_design_metrics(f, id, &metrics);
    if (rc) return rc;
    int32_t advance = metrics.advance_width;
    if (font->varied && f->hvar.data) {
        int32_t delta;
        rc = stt_advance_delta(font, f->hvar, id, &delta);
        if (rc) return rc;
        /* SFNT get_metrics applies HVAR. The TrueType VARC branch of
           ttgload.c then calls tt_hadvance_adjust a second time. Preserve
           both adjustments and the driver's unsigned 16-bit conversion. */
        advance = (uint16_t)((int64_t)advance + (f->glyf.data ? 2LL : 1LL)*delta);
    }
    int64_t scaled = design ? advance : nearest(advance*font->x_scale,65536);
    if (scaled < INT32_MIN || scaled > INT32_MAX-32) return STT_OVERFLOW;
    stt_outline o = {t.points,t.tags,t.ends,(uint16_t)t.n,(uint16_t)t.contours,0};
    rc = stt_outline_prepare(&o,font->settings.target,mem,out);
    if (rc) return rc;
    g->metrics.advance_x = (stt_px)scaled;
    if (t.n && !design && font->settings.hint != STT_HINT_NONE) {
        g->metrics.advance_x = (g->metrics.advance_x + 32) & ~63;
        g->metrics.bearing_x &= ~63;
        g->metrics.bearing_y = (stt_px)(((int64_t)g->metrics.bearing_y + 63) & ~INT64_C(63));
    }
    return STT_OK;
}
