#ifndef STT_RASTER_H
#define STT_RASTER_H
#include "internal.h"
#include <string.h>

typedef union { void *p; long l; } pool_word;
typedef struct { char pad; pool_word value; } aligned_pool;

/* The standalone FreeType cores share only the image types. No library,
   face, allocator, or renderer module is linked into this path. */
#ifndef FTIMAGE_H_
#define FT_BEGIN_HEADER
#define FT_END_HEADER
#define FT_STATIC_BYTE_CAST(type, x) (type)(unsigned char)(x)
#include <freetype/ftimage.h>
#undef FT_STATIC_BYTE_CAST
#endif

struct stt_glyph {
    stt_point min, max;
    uint16_t points, contours;
    stt_target target;
    unsigned flags;
    stt_units units;
    size_t scratch_bytes;
    stt_metrics metrics;
};

/* Coordinate differences are bounded by the raster extent. Subtract the
   left edge before accumulating to keep even 65535 products in int64_t. */
static inline int stt_winding(const stt_glyph *g, const stt_point *p, const uint16_t *ends)
{
    int64_t area = 0;
    unsigned i = 0;
    for (unsigned c = 0; c < g->contours; ++c) {
        stt_point prev = p[ends[c]];
        for (; i <= ends[c]; ++i) {
            area += (int64_t)(p[i].y - prev.y) *
                    ((p[i].x - g->min.x) + (prev.x - g->min.x));
            prev = p[i];
        }
    }
    return (area > 0) - (area < 0);
}

typedef struct {
    FT_Outline outline;
    void *pool;
    size_t pool_bytes;
    uint8_t *origin; /* bottom-left sample */
    size_t stride;
    unsigned width, height;
    const uint8_t *filter;
    stt_span_sink sink;
    void *user;
    uint32_t row;
    int cancelled;
} stt_job;

stt_status stt_raster_workspace(stt_glyph *g);
size_t stt_gray_pool(unsigned extent);
size_t stt_mono_pool(unsigned extent);
stt_status stt_gray_render(stt_job *job, stt_target target);
stt_status stt_mono_render(stt_job *job);
#endif
