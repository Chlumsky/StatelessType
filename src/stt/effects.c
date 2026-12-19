/* Geometry on immutable prepared glyphs. Algorithms adapted from
   FreeType ftbbox.c and ftoutln.c, see LICENSE.TXT. */
#define FT_MAKE_OPTION_SINGLE_OBJECT
#define FT2_BUILD_LIBRARY
#include <freetype/internal/ftobjs.h>
#include <freetype/internal/ftcalc.h>
#include <freetype/fttrigon.h>
#include <freetype/ftoutln.h>
#include "raster.h"
#include "fixed_math.h"
#define STT_BBOX_CALLBACKS_ONLY
#include "../base/ftbbox.c"

static int bounds_segment(void *ctx, stt_verb op, const stt_point *p)
{
    if (op == STT_CLOSE) return 1;
    FT_Vector a = { p[0].x, p[0].y };
    if (op == STT_MOVE) BBox_Move_To(&a, ctx);
    else if (op == STT_LINE) BBox_Line_To(&a, ctx);
    else {
        FT_Vector b = { p[1].x, p[1].y };
        if (op == STT_QUAD) BBox_Conic_To(&a, &b, ctx);
        else {
            FT_Vector c = { p[2].x, p[2].y };
            BBox_Cubic_To(&a, &b, &c, ctx);
        }
    }
    return 1;
}

stt_status stt_glyph_outline_bounds(const stt_glyph *g, stt_box *out)
{
    if (!g || !out) return STT_INVALID_ARGUMENT;
    const stt_point *p = (const stt_point *)(g + 1);
    const uint8_t *tags = (const uint8_t *)(p + g->points) + g->contours * sizeof(uint16_t);
    TBBox_Rec state = { {0, 0}, {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN} };
    if (!g->points) {
        *out = (stt_box){0};
        return STT_OK;
    }
    for (unsigned i = 0; i < g->points; ++i)
        if ((tags[i] & 3) == STT_ON_CURVE) {
            FT_Vector v = {p[i].x, p[i].y};
            FT_UPDATE_BBOX((&v), state.bbox);
        }
    if (state.bbox.xMin > g->min.x || state.bbox.yMin > g->min.y ||
        state.bbox.xMax < g->max.x || state.bbox.yMax < g->max.y) {
        stt_status rc = stt_glyph_outline(g, bounds_segment, &state);
        if (rc) return rc;
    }
    *out = (stt_box){ {(stt_px)state.bbox.xMin, (stt_px)state.bbox.yMin},
                      {(stt_px)state.bbox.xMax, (stt_px)state.bbox.yMax} };
    return STT_OK;
}

static stt_status begin_copy(stt_memory dst, const stt_glyph *src, const stt_glyph **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    if (!src || !dst.data) return STT_INVALID_ARGUMENT;
    size_t bytes = stt_glyph_bytes(src);
    if (dst.bytes < bytes) return STT_TARGET_TOO_SMALL;
    uintptr_t a = (uintptr_t)dst.data, b = (uintptr_t)src;
    if ((a > b ? a - b : b - a) < bytes) return STT_INVALID_ARGUMENT;
    return stt_glyph_copy(dst, src) ? STT_OK : STT_MISALIGNED;
}

static stt_status finish(stt_glyph *g, const stt_glyph **out)
{
    if (g->points) {
        const stt_point *p = (const stt_point *)(g + 1);
        g->min = g->max = p[0];
        for (unsigned i = 1; i < g->points; ++i) {
            if (p[i].x < g->min.x) g->min.x = p[i].x;
            if (p[i].y < g->min.y) g->min.y = p[i].y;
            if (p[i].x > g->max.x) g->max.x = p[i].x;
            if (p[i].y > g->max.y) g->max.y = p[i].y;
        }
        g->metrics.bearing_x = g->min.x;
        g->metrics.bearing_y = g->max.y;
        stt_status rc = stt_raster_workspace(g);
        if (rc) return rc;
    }
    *out = g;
    return STT_OK;
}

/* Round each product independently as FT_Vector_Transform does, retaining
   wide intermediates so cancellation and overflow are well defined. */
static int64_t product(stt_px v, stt_fixed scale)
{
    int64_t n = (int64_t)v * scale;
    return (n + (n < 0 ? -32768 : 32768)) / 65536;
}

static int assign(stt_point *p, int64_t x, int64_t y)
{
    if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) return 0;
    *p = (stt_point){(stt_px)x, (stt_px)y};
    return 1;
}

static int transform(stt_point *p, stt_matrix m, stt_offset d)
{
    return assign(p, product(p->x, m.xx) + product(p->y, m.xy) + d.x,
                     product(p->x, m.yx) + product(p->y, m.yy) + d.y);
}

stt_status stt_glyph_transform(stt_memory dst, const stt_glyph *src,
                               stt_matrix m, stt_offset d, const stt_glyph **out)
{
    stt_status rc = begin_copy(dst, src, out);
    if (rc) return rc;
    stt_glyph *g = dst.data;
    if (m.xx == 65536 && !m.xy && !m.yx && m.yy == 65536 && !d.x && !d.y) {
        *out = g;
        return STT_OK;
    }
    stt_point advance = {g->metrics.advance_x, g->metrics.advance_y};
    if (!transform(&advance, m, (stt_offset){0})) return STT_OVERFLOW;
    g->metrics.advance_x = advance.x;
    g->metrics.advance_y = advance.y;
    stt_point *p = (stt_point *)(g + 1);
    for (unsigned i = 0; i < g->points; ++i)
        if (!transform(p + i, m, d)) return STT_OVERFLOW;
    return finish(g, out);
}

static FT_Pos displacement(FT_Pos v, FT_Pos strength, FT_Pos len, FT_Pos q, FT_Pos d)
{
    return FT_MulFix(strength, q) <= FT_MulFix(len, d)
        ? FT_MulDiv(v, strength, d) : FT_MulDiv(v, len, q);
}

stt_status stt_glyph_embolden(stt_memory dst, const stt_glyph *src,
                              stt_px x, stt_px y, const stt_glyph **out)
{
    stt_status rc = begin_copy(dst, src, out);
    if (rc) return rc;
    stt_glyph *g = dst.data;
    x /= 2;
    y /= 2;
    if ((!x && !y) || !g->points) {
        *out = g;
        return STT_OK;
    }
    stt_point *p = (stt_point *)(g + 1);
    const uint16_t *ends = (const uint16_t *)(p + g->points);
    int sign = stt_winding(g, p, ends);
    if (!sign) return STT_BAD_GLYPH;
    /* Bound the fixed-point bisector products even at the sharpest turn. */
    if (x > 4194304 || x < -4194304 || y > 4194304 || y < -4194304) return STT_OVERFLOW;
    int first = 0;
    for (unsigned c = 0; c < g->contours; ++c) {
        int last = ends[c], anchor = -1;
        FT_Vector in = {0,0}, saved = {0,0};
        FT_Pos incoming = 0, saved_len = 0;
        /* Skip coincident vertices, moving each run together. Save the first
           incoming tangent before its endpoints are overwritten. */
        for (int i = last, j = first; j != i && i != anchor; j = j < last ? j + 1 : first) {
            FT_Vector next = saved;
            FT_Pos outgoing = saved_len;
            if (j != anchor) {
                next.x = p[j].x - p[i].x;
                next.y = p[j].y - p[i].y;
                outgoing = (FT_Pos)FT_Vector_NormLen(&next);
                if (!outgoing) continue;
            }
            if (!incoming) i = j;
            else {
                if (anchor < 0) {
                    anchor = i;
                    saved = in;
                    saved_len = incoming;
                }
                FT_Pos d = FT_MulFix(in.x, next.x) + FT_MulFix(in.y, next.y);
                FT_Pos dx = 0, dy = 0;
                if (d > -0xF000L) {
                    d += 0x10000L;
                    FT_Pos q = sign * (FT_MulFix(next.x, in.y) - FT_MulFix(next.y, in.x));
                    FT_Pos len = incoming < outgoing ? incoming : outgoing;
                    dx = displacement(sign * (in.y + next.y), x, len, q, d);
                    dy = displacement(-sign * (in.x + next.x), y, len, q, d);
                }
                for (; i != j; i = i < last ? i + 1 : first)
                    if (!assign(p + i, (int64_t)p[i].x + x + dx, (int64_t)p[i].y + y + dy))
                        return STT_OVERFLOW;
            }
            in = next;
            incoming = outgoing;
        }
        first = last + 1;
    }
    return finish(g, out);
}
