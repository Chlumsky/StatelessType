/* Private FreeType stroker core. Border arrays and the finished glyph
   share a caller block. No FT_Library, allocator or mutable handle. */
#define FT_MAKE_OPTION_SINGLE_OBJECT
#define FT2_BUILD_LIBRARY
#include <freetype/internal/ftobjs.h>
#include <freetype/internal/ftcalc.h>
#include <freetype/fttrigon.h>
#include <freetype/ftstroke.h>
#include <freetype/ftoutln.h>
#include "raster.h"
#include "fixed_math.h"

#define STT_STROKER_CORE
#define FT_Stroker_Set stt_core_set
#define FT_Stroker_Rewind stt_core_rewind
#define FT_Stroker_LineTo stt_core_line
#define FT_Stroker_ConicTo stt_core_conic
#define FT_Stroker_CubicTo stt_core_cubic
#define FT_Stroker_BeginSubPath stt_core_begin
#define FT_Stroker_EndSubPath stt_core_end
#define FT_Stroker_GetBorderCounts stt_core_border_counts
#define FT_Stroker_GetCounts stt_core_counts
#define FT_Stroker_ParseOutline stt_core_parse
static inline void stt_core_rewind(FT_Stroker stroker);
#include "../base/ftstroke.c"

/* Leave room for temporary closing vertices even at the 16-bit limit. */
#define MAX_BORDER 65544u
#define SLOT_BYTES (2 * (sizeof(FT_Vector) + 1 + sizeof(stt_point) + sizeof(uint16_t) + 1))
typedef union { FT_Vector vector; stt_glyph glyph; } stroke_word;
typedef struct { char pad; stroke_word value; } stroke_align;
#define ALIGNMENT offsetof(stroke_align, value)

size_t stt_glyph_stroke_scratch_bytes(const stt_glyph *g)
{
    if (!g) return 0;
    size_t slots = 32u + 8u*g->points + 16u*g->contours;
    if (slots > MAX_BORDER) slots = MAX_BORDER;
    return sizeof(FT_Vector)*g->points + stt_outline_bytes(0,0) +
           2*ALIGNMENT + slots*SLOT_BYTES;
}

static stt_status publish(const stt_glyph *src, FT_Stroker core, int side,
                          stt_memory dst, const stt_glyph **out)
{
    FT_UInt n, count;
    FT_Error err = side < 0 ? FT_Stroker_GetCounts(core, &n, &count)
        : FT_Stroker_GetBorderCounts(core, (FT_StrokerBorder)side, &n, &count);
    if (err) return STT_BAD_GLYPH;
    if (n > UINT16_MAX || count > UINT16_MAX) return STT_OVERFLOW;

    /* Native LP64 vectors cannot be aliased as public 32-bit points.
       Write compact arrays once and use the normal in-place preparation. */
    stt_glyph *g = dst.data;
    stt_point *points = (stt_point *)(g + 1);
    uint16_t *ends = (uint16_t *)(points + n);
    uint8_t *tags = (uint8_t *)(ends + count);
    unsigned i = 0, c = 0;
    for (int k = 0; k < 2; ++k) {
        if (side >= 0 && k != side) continue;
        FT_StrokeBorder border = &core->borders[k];
        for (unsigned j = 0; j < border->num_points; ++j, ++i) {
            FT_Vector v = border->points[j];
            if (v.x < INT32_MIN || v.x > INT32_MAX || v.y < INT32_MIN || v.y > INT32_MAX)
                return STT_OVERFLOW;
            points[i] = (stt_point){(stt_px)v.x, (stt_px)v.y};
            unsigned t = border->tags[j];
            tags[i] = (t & FT_STROKE_TAG_ON) ? STT_ON_CURVE :
                      (t & FT_STROKE_TAG_CUBIC) ? STT_CUBIC_CONTROL : STT_QUAD_CONTROL;
            if (t & FT_STROKE_TAG_END) ends[c++] = (uint16_t)i;
        }
    }
    stt_outline shape = {points, tags, ends, (uint16_t)n, (uint16_t)count, 0};
    stt_status rc = stt_outline_prepare(&shape, src->target, dst, out);
    if (rc) return rc;
    g->units = src->units;
    g->metrics.advance_x = src->metrics.advance_x;
    g->metrics.advance_y = src->metrics.advance_y;
    return STT_OK;
}

stt_status stt_glyph_stroke(stt_memory work, const stt_glyph *src,
                            stt_stroke style, const stt_glyph **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    if (!src || !work.data || style.radius < 0 ||
        (unsigned)style.cap > STT_CAP_SQUARE || (unsigned)style.join > STT_JOIN_MITER_FIXED ||
        (unsigned)style.border > STT_STROKE_INSIDE || (style.open && style.border))
        return STT_INVALID_ARGUMENT;
    if ((uintptr_t)work.data % ALIGNMENT) return STT_MISALIGNED;
    uintptr_t a = (uintptr_t)work.data, b = (uintptr_t)src;
    if (a >= b ? a-b < stt_glyph_bytes(src) : b-a < work.bytes) return STT_INVALID_ARGUMENT;

    /* Keep curve subdivision sums and offset vectors in signed long range
       even on LLP64. Miter limits have no effect on round or bevel joins. */
    const int limit = 1 << 26;
    if (src->min.x < -limit || src->min.y < -limit ||
        src->max.x > limit || src->max.y > limit || style.radius > limit ||
        (style.join >= STT_JOIN_MITER_VARIABLE &&
         (int64_t)style.radius * style.miter_limit > (int64_t)limit * 65536))
        return STT_OVERFLOW;

    size_t prefix = sizeof(FT_Vector)*src->points;
    size_t overhead = prefix + stt_outline_bytes(0,0) + 2*ALIGNMENT;
    if (work.bytes < overhead + SLOT_BYTES) return STT_SCRATCH_FULL;
    size_t slots = (work.bytes - overhead) / SLOT_BYTES;
    if (slots > MAX_BORDER) slots = MAX_BORDER;
    FT_Vector *vectors = work.data;
    const stt_point *p = (const stt_point *)(src + 1);
    const uint16_t *ends = (const uint16_t *)(p + src->points);
    FT_Outline input = {src->contours, src->points, vectors,
        (unsigned char *)(ends + src->contours), (unsigned short *)ends, (int)src->flags};
    for (unsigned i = 0; i < src->points; ++i)
        vectors[i] = (FT_Vector){p[i].x, p[i].y};

    FT_StrokerRec core = {0};
    FT_Vector *base = vectors + src->points;
    uint8_t *tags = (uint8_t *)(base + 2*slots);
    for (unsigned k = 0; k < 2; ++k) {
        core.borders[k].points = base + k*slots;
        core.borders[k].tags = tags + k*slots;
        core.borders[k].max_points = (FT_UInt)slots;
    }
    FT_Stroker_Set(&core, style.radius, (FT_Stroker_LineCap)style.cap,
                   (FT_Stroker_LineJoin)style.join, style.miter_limit);
    FT_Error err = FT_Stroker_ParseOutline(&core, &input, !!style.open);
    if (err == FT_Err_Array_Too_Large)
        return slots == MAX_BORDER ? STT_OVERFLOW : STT_SCRATCH_FULL;
    if (err) return STT_BAD_GLYPH;

    int side = -1;
    if (style.border) {
        side = stt_winding(src, p, ends) < 0 ? FT_STROKER_BORDER_LEFT : FT_STROKER_BORDER_RIGHT;
        if (style.border == STT_STROKE_INSIDE) side ^= 1;
    }
    size_t offset = prefix + 2*slots*(sizeof(FT_Vector)+1);
    offset = (offset + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    return publish(src, &core, side,
                   (stt_memory){(uint8_t *)work.data + offset, work.bytes - offset}, out);
}
