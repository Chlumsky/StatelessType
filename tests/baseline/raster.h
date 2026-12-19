/* Bridge only the outline. The competing engines compute their own bounds,
   bitmap layout and coverage independently. Leave gutters dirty on purpose. */
#include <statelesstype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const stt_glyph *glyph;
    stt_memory storage, scratch;
    stt_offset delta;
    stt_bitmap dst;
    stt_bounds bounds;
} raster_case;

static void require(stt_status status)
{
    if (status != STT_OK) {
        fprintf(stderr, "StatelessType raster error %d\n", status);
        exit(1);
    }
}

static stt_target target_for(FT_Render_Mode mode)
{
    switch (mode) {
    case FT_RENDER_MODE_LIGHT: return STT_LIGHT;
    case FT_RENDER_MODE_MONO: return STT_MONO;
    case FT_RENDER_MODE_LCD: return STT_LCD_H;
    case FT_RENDER_MODE_LCD_V: return STT_LCD_V;
    default: return STT_GRAY;
    }
}

static raster_case setup(const FT_Outline *o, FT_Render_Mode mode, FT_Vector delta, int guard)
{
    raster_case t = { 0 };
    stt_point *points = calloc(o->n_points, sizeof(*points));
    if (o->n_points && !points) exit(1);
    /* The FT snapshot includes post-hint translation. Undo it so the
       candidate applies the offset through its own rendering API. */
    for (unsigned i = 0; i < o->n_points; ++i) {
        points[i].x = (int32_t)(o->points[i].x - delta.x);
        points[i].y = (int32_t)(o->points[i].y - delta.y);
    }
    stt_outline source = { points, o->tags, o->contours, o->n_points,
                           o->n_contours, (unsigned)o->flags };
    t.storage.bytes = stt_outline_bytes(o->n_points, o->n_contours);
    t.storage.data = malloc(t.storage.bytes);
    require(stt_outline_prepare(&source, target_for(mode), t.storage, &t.glyph));
    free(points);
    t.delta = (stt_offset){ (stt_px)delta.x, (stt_px)delta.y };
    require(stt_glyph_bitmap_bounds(t.glyph, t.delta, &t.bounds));
    t.scratch.bytes = stt_glyph_raster_scratch_bytes(t.glyph);
    t.scratch.data = malloc(t.scratch.bytes);
    t.dst.stride = t.bounds.row_bytes + guard;
    t.dst.bytes = t.dst.stride * t.bounds.rows;
    t.dst.data = malloc(t.dst.bytes + 1);
    if (!t.dst.data) exit(1);
    memset(t.dst.data, 0xA5, t.dst.bytes + 1);
    return t;
}

static void release_case(raster_case *t)
{
    free(t->dst.data);
    free(t->scratch.data);
    free(t->storage.data);
}

static void candidate_bitmap(FT_GlyphSlot slot, FT_Vector delta, FT_Render_Mode mode)
{
    raster_case t = setup(&slot->outline, mode, delta, 13);
    require(stt_glyph_rasterize(t.glyph, t.delta, t.scratch, t.dst));
    stt_bounds b = t.bounds;
    unsigned width = mode == FT_RENDER_MODE_LCD ? b.width * 3 : b.width;
    unsigned pixel = mode == FT_RENDER_MODE_MONO ? FT_PIXEL_MODE_MONO :
                     mode == FT_RENDER_MODE_LCD ? FT_PIXEL_MODE_LCD :
                     mode == FT_RENDER_MODE_LCD_V ? FT_PIXEL_MODE_LCD_V : FT_PIXEL_MODE_GRAY;
    printf("bitmap %d %d %u %u %u %u\n", b.left, b.top, width,
           (unsigned)b.rows, pixel, 256u);
    for (unsigned y = 0; y < b.rows && width; ++y) {
        const unsigned char *row = t.dst.data + y * t.dst.stride;
        printf("row %u ", y);
        for (unsigned x = 0; x < width; ++x) {
            unsigned sample = pixel == FT_PIXEL_MODE_MONO ?
                (row[x / 8] >> (7 - x % 8)) & 1u : row[x];
            printf("%02x", sample);
        }
        putchar('\n');
        for (size_t j = b.row_bytes; j < t.dst.stride; ++j)
            if (row[j] != 0xA5) { fprintf(stderr, "Atlas gutter overwritten\n"); exit(1); }
    }
    if (t.dst.data[t.dst.bytes] != 0xA5) exit(1);
    release_case(&t);
}
