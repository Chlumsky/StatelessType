#ifndef STT_VARIATION_H
#define STT_VARIATION_H
#include "internal.h"

/* Signed nearest division with a positive denominator. */
static inline int64_t nearest(int64_t x, int64_t d)
{
    return (x + (x < 0 ? -d / 2 : d / 2)) / d;
}

int stt_region_scalar(const stt_font *font, stt_ptr region);
stt_status stt_cache_weights(stt_font *);
size_t stt_weight_count(const stt_face *face);
stt_status stt_cache_tuples(stt_font *font, int32_t *dest);
stt_status stt_normalize(stt_font *font, const stt_axis_value *coords);
stt_status stt_advance_delta(const stt_font *font, stt_bytes table, unsigned id, int32_t *delta);
stt_status stt_cvar(const stt_font *font, long *values, unsigned count);

/* Per-point tuple accumulator and temporary interpolation state. */
typedef struct {
    stt_point sum, current;
    int touched;
} stt_delta;
stt_status stt_gvar(const stt_font *font, unsigned id, stt_delta *work,
                    const stt_point *points, unsigned n, const uint16_t *ends,
                    unsigned contours);
#endif
