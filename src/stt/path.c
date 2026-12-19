#include "raster.h"

static stt_point midpoint(stt_point a, stt_point b)
{
    return (stt_point){ (int32_t)(((int64_t)a.x + b.x) / 2),
                        (int32_t)(((int64_t)a.y + b.y) / 2) };
}

/* Match FreeType's integer midpoint rule, including negative coordinates.
   Implicit straight closing edges are represented by CLOSE alone. */
stt_status stt_glyph_outline(const stt_glyph *g, stt_path_sink sink, void *user)
{
    if (!g || !sink) return STT_INVALID_ARGUMENT;
    const stt_point *points = (const stt_point *)(g + 1);
    const uint16_t *ends = (const uint16_t *)(points + g->points);
    const uint8_t *tags = (const uint8_t *)(ends + g->contours);
    unsigned first = 0;
    for (unsigned c = 0; c < g->contours; ++c) {
        unsigned i = first, limit = ends[c] + 1u;
        first = limit;
        stt_point start;
        if ((tags[i] & 3) == STT_ON_CURVE) start = points[i++];
        else if ((tags[limit - 1] & 3) == STT_ON_CURVE) start = points[--limit];
        else start = midpoint(points[i], points[limit - 1]);
        if (!sink(user, STT_MOVE, &start)) return STT_CANCELLED;
        while (i < limit) {
            unsigned type = tags[i] & 3;
            stt_point segment[3];
            if (type == STT_ON_CURVE) {
                if (!sink(user, STT_LINE, &points[i++])) return STT_CANCELLED;
                continue;
            }
            unsigned controls = type == STT_QUAD_CONTROL ? 1 : 2;
            if (limit - i < controls) return STT_BAD_GLYPH;
            segment[0] = points[i++];
            if (controls == 2) segment[1] = points[i++];
            if (i == limit) segment[controls] = start;
            else if ((tags[i] & 3) == STT_ON_CURVE) segment[controls] = points[i++];
            else segment[controls] = midpoint(segment[controls - 1], points[i]);
            if (!sink(user, controls == 1 ? STT_QUAD : STT_CUBIC, segment))
                return STT_CANCELLED;
        }
        if (!sink(user, STT_CLOSE, NULL)) return STT_CANCELLED;
    }
    return STT_OK;
}
