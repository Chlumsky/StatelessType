#include "raster.h"
#include <limits.h>

typedef struct { char pad; stt_glyph value; } aligned_glyph;

static size_t padded(size_t bytes, size_t alignment)
{
    return (bytes + alignment - 1) / alignment * alignment;
}

/* Self-contained representation: header, points, contour ends, tags.
   No pointer needs fixing up after a copy. */
size_t stt_outline_bytes(uint16_t points, uint16_t contours)
{
    return padded(sizeof(stt_glyph) + points * (sizeof(stt_point) + 1) +
                  contours * sizeof(uint16_t), offsetof(aligned_glyph, value));
}

size_t stt_glyph_bytes(const stt_glyph *g)
{
    return stt_outline_bytes(g->points, g->contours);
}

const stt_glyph *stt_glyph_copy(stt_memory dst, const stt_glyph *src)
{
    if (!src || !dst.data || (uintptr_t)dst.data % offsetof(aligned_glyph, value))
        return NULL;
    size_t bytes = stt_glyph_bytes(src);
    if (dst.bytes < bytes) return NULL;
    return memcpy(dst.data, src, bytes);
}

static size_t vector_bytes(unsigned n)
{
    return padded(n * sizeof(FT_Vector), offsetof(aligned_pool, value));
}

static int oversample(const stt_glyph *g)
{
    return (g->target == STT_GRAY || g->target == STT_LIGHT) && (g->flags & STT_OVERLAP);
}

stt_status stt_raster_workspace(stt_glyph *g)
{
    /* Account for outward rounding, subpixel phases and LCD padding.
       The pool must at least fit the scanline pointer array. */
    unsigned w = (unsigned)(((int64_t)g->max.x - g->min.x) / 64) + 3;
    unsigned h = (unsigned)(((int64_t)g->max.y - g->min.y) / 64) + 3;
    unsigned extent = (w + h) * (oversample(g) ? 4 : 1);
    if (w > 65538 || h > 65538) return STT_OVERFLOW;
    g->scratch_bytes = vector_bytes(g->points) +
        (g->target == STT_MONO ? stt_mono_pool(extent) : stt_gray_pool(extent));
    return STT_OK;
}

stt_status stt_outline_prepare(const stt_outline *o, stt_target target,
                               stt_memory mem, const stt_glyph **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    if (!o || (unsigned)target > STT_LCD_V) return STT_INVALID_ARGUMENT;
    unsigned n = o->point_count, count = o->contour_count;
    if ((n && (!o->points || !o->tags)) || (count && !o->ends)) return STT_INVALID_ARGUMENT;
    if ((n == 0) != (count == 0) || count > n) return STT_BAD_GLYPH;
    stt_layout layout = { stt_outline_bytes(o->point_count, o->contour_count),
                          offsetof(aligned_glyph, value) };
    stt_status rc = check_storage(mem, layout);
    if (rc) return rc;

    stt_glyph *g = mem.data;
    /* The complete padded block is copied by stt_glyph_copy. Initialize
       header padding too, without clearing the decoder's in-place arrays. */
    memset(g, 0, sizeof(*g));
    g->points = o->point_count;
    g->contours = o->contour_count;
    g->target = target;
    g->flags = o->flags;
    if (n) {
        unsigned first = 0;
        for (unsigned c = 0; c < count; ++c) {
            unsigned last = o->ends[c];
            if (last < first || last >= n) return STT_BAD_GLYPH;
            /* Validate the control runs before the first destination write. */
            unsigned prev = o->tags[last] & 3, cubic = 0;
            for (unsigned i = first; i <= last; ++i) {
                unsigned tag = o->tags[i] & 3;
                if (tag == 3 || (tag != STT_ON_CURVE && prev != STT_ON_CURVE && tag != prev))
                    return STT_BAD_GLYPH;
                if (tag == STT_CUBIC_CONTROL) ++cubic;
                else {
                    if (cubic & 1) return STT_BAD_GLYPH;
                    cubic = 0;
                }
                prev = tag;
            }
            if (cubic & 1) return STT_BAD_GLYPH;
            first = last + 1;
        }
        if (first != n) return STT_BAD_GLYPH;
        stt_point *points = (stt_point *)(g + 1);
        uint16_t *ends = (uint16_t *)(points + n);
        uint8_t *tags = (uint8_t *)(ends + count);
        g->min = g->max = o->points[0];
        for (unsigned i = 0; i < n; ++i) {
            stt_point p = o->points[i];

            if (p.x < g->min.x) g->min.x = p.x;
            if (p.y < g->min.y) g->min.y = p.y;
            if (p.x > g->max.x) g->max.x = p.x;
            if (p.y > g->max.y) g->max.y = p.y;
            points[i] = p;
        }
        /* The native decoder uses spare space after points for its arrays.
           Compact them in order so the final block has no unused capacity. */
        memmove(ends, o->ends, count * sizeof(*ends));
        memmove(tags, o->tags, n);
        size_t used = (size_t)(tags + n - (uint8_t *)g);
        memset(tags + n, 0, layout.bytes - used);
        stt_status result = stt_raster_workspace(g);
        if (result) return result;
    }
    g->metrics.bearing_x = g->min.x;
    g->metrics.bearing_y = g->max.y;
    *out = g;
    return STT_OK;
}

size_t stt_glyph_raster_scratch_bytes(const stt_glyph *g) { return g->scratch_bytes; }

/* floor(x / 64) for signed 26.6 coordinates, including negative bearings. */
static int32_t floor_px(int64_t x)
{
    return (int32_t)((x - (x < 0 ? 63 : 0)) / 64);
}

static void interval(int64_t low, int64_t high, int mono, int pad,
                     int32_t *start, int32_t *end)
{
    if (mono) {
        /* Include a pixel whose center touches the path. FreeType assigns
           a collapsed interval to the side with the larger remainder. */
        *start = floor_px(low + 31);
        *end = floor_px(high + 32);
        if (*start == *end) {
            if (low + high < (int64_t)*start * 128) --*start;
            else ++*end;
        }
    } else {
        *start = floor_px(low - pad);
        *end = floor_px(high + pad + 63);
    }
}

static const stt_lcd_config harmony = {
    STT_LCD_HARMONY, {{-21,0},{0,0},{21,0}}, {0}
};

static stt_offset shift(const stt_lcd_config *cfg, int vertical, int i)
{
    stt_offset p = cfg->samples[i];
    return vertical ? (stt_offset){-p.y, p.x} : (stt_offset){-p.x, -p.y};
}

static stt_status bounds(const stt_glyph *g, stt_offset d, const stt_lcd_config *cfg, stt_bounds *out)
{
    if (!g || !out || g->units != STT_PIXELS_26_6) return STT_INVALID_ARGUMENT;
    int32_t left, right, bottom, top;
    int mono = g->target == STT_MONO;
    int horizontal = g->target == STT_LCD_H, vertical = g->target == STT_LCD_V;
    if (!g->points) d = (stt_offset){0};
    int xmin = 0, xmax = 0, ymin = 0, ymax = 0;
    if (cfg) {
        if (!horizontal && !vertical) return STT_INVALID_ARGUMENT;
        if (cfg->method == STT_LCD_HARMONY) {
            for (int i = 0; i < 3; ++i) {
                stt_offset p = cfg->samples[i];
                if (p.x < -64 || p.x > 64 || p.y < -64 || p.y > 64)
                    return STT_INVALID_ARGUMENT;
                p = shift(cfg, vertical, i);
                if (!i || p.x < xmin) xmin = p.x;
                if (!i || p.x > xmax) xmax = p.x;
                if (!i || p.y < ymin) ymin = p.y;
                if (!i || p.y > ymax) ymax = p.y;
            }
        } else if (cfg->method == STT_LCD_FIR) {
            if (horizontal) xmin = -(xmax = 43);
            else ymin = -(ymax = 43);
        } else return STT_INVALID_ARGUMENT;
    }
    interval((int64_t)g->min.x + d.x + xmin, (int64_t)g->max.x + d.x + xmax, mono,
             !cfg && horizontal ? 21 : 0, &left, &right);
    interval((int64_t)g->min.y + d.y + ymin, (int64_t)g->max.y + d.y + ymax, mono,
             !cfg && vertical ? 21 : 0, &bottom, &top);
    unsigned w = (unsigned)(right - left), h = (unsigned)(top - bottom);
    if (cfg && cfg->method == STT_LCD_FIR && (horizontal ? w : h) > 10922)
        return STT_OVERFLOW;
    if (w > 65535 || h > 65535 || (oversample(g) && w > 8191) ||
        left < -0x1000000 || bottom < -0x1000000 || right >= 0x1000000 || top >= 0x1000000)
        return STT_OVERFLOW;
    *out = (stt_bounds){ left, top, w, h, mono ? (w + 7) / 8 : w * (horizontal ? 3 : 1),
                        h * (vertical ? 3 : 1) };
    return STT_OK;
}

stt_status stt_glyph_bitmap_bounds(const stt_glyph *g, stt_offset d, stt_bounds *out)
{
    return bounds(g, d, NULL, out);
}

stt_status stt_glyph_lcd_bounds(const stt_glyph *g, stt_offset d, const stt_lcd_config *cfg, stt_bounds *out)
{
    return bounds(g, d, cfg ? cfg : &harmony, out);
}

static stt_status render(const stt_glyph *g, stt_offset d, const stt_lcd_config *cfg, stt_memory scratch,
                         stt_bitmap dst, stt_span_sink sink, void *user)
{
    stt_bounds b;
    stt_status status = bounds(g, d, cfg, &b);
    if (status || !b.row_bytes || !b.rows) return status;
    if (!sink && (!dst.data || dst.stride < b.row_bytes || dst.bytes < b.row_bytes ||
        b.rows - 1 > (dst.bytes - b.row_bytes) / dst.stride)) return STT_TARGET_TOO_SMALL;
    if (scratch.bytes < g->scratch_bytes) return STT_SCRATCH_FULL;
    if (g->points && !scratch.data) return STT_INVALID_ARGUMENT;
    if ((uintptr_t)scratch.data % offsetof(aligned_pool, value)) return STT_MISALIGNED;
    if (b.rows > 1 && dst.stride > (PTRDIFF_MAX - b.row_bytes) / (b.rows - 1))
        return STT_OVERFLOW;
    if (!sink && dst.stride == b.row_bytes)
        memset(dst.data, 0, b.rows * b.row_bytes);
    else if (!sink)
        for (size_t y = 0; y < b.rows; ++y)
            memset(dst.data + y * dst.stride, 0, b.row_bytes);
    if (!g->points) return STT_OK;

    const stt_point *points = (const stt_point *)(g + 1);
    const uint16_t *ends = (const uint16_t *)(points + g->points);
    FT_Vector *vectors = scratch.data;
    size_t prefix = vector_bytes(g->points);
    stt_job job;
    job.sink = sink;
    job.user = user;
    /* FreeType's internal type predates const. Both cores only read tags
       and contour indices. All translated coordinates belong to this call. */
    job.outline = (FT_Outline){ g->contours, g->points, vectors,
        (unsigned char *)(ends + g->contours), (unsigned short *)ends, (int)g->flags };
    job.pool = (uint8_t *)scratch.data + prefix;
    job.pool_bytes = scratch.bytes - prefix;
    int scale = oversample(g) ? 4 : 1;
    job.width = b.width * scale;
    job.height = b.height * scale;
    int horizontal = g->target == STT_LCD_H, vertical = g->target == STT_LCD_V;
    int fir = cfg && cfg->method == STT_LCD_FIR;
    job.filter = fir ? cfg->weights : NULL;
    if (fir) {
        if (horizontal) job.width *= 3;
        else job.height *= 3;
    }
    job.stride = job.height == 1 ? b.row_bytes : dst.stride * (vertical && !fir ? 3 : 1);
    int64_t dx = d.x - (int64_t)b.left * 64;
    int64_t dy = d.y - ((int64_t)b.top - b.height) * 64;
    int passes = (horizontal || vertical) && !fir ? 3 : 1;
    for (int pass = 0; pass < passes; ++pass) {
        stt_offset delta = passes == 1 ? (stt_offset){0} : shift(cfg ? cfg : &harmony, vertical, pass);
        int sx = fir && horizontal ? 3 : scale;
        int sy = fir && vertical ? 3 : scale;
        for (unsigned i = 0; i < g->points; ++i) {
            vectors[i].x = (long)((points[i].x + dx + delta.x) * sx);
            vectors[i].y = (long)((points[i].y + dy + delta.y) * sy);
        }
        job.origin = sink ? NULL : dst.data + ((fir ? job.height : b.height) - 1) * job.stride +
                     (vertical ? pass * dst.stride : (size_t)pass);
        status = g->target == STT_MONO ? stt_mono_render(&job) : stt_gray_render(&job, g->target);
        if (status) return status;
    }
    return STT_OK;
}


stt_status stt_glyph_rasterize(const stt_glyph *g, stt_offset d, stt_memory scratch, stt_bitmap dst)
{
    return render(g, d, NULL, scratch, dst, NULL, NULL);
}

stt_status stt_glyph_lcd_rasterize(const stt_glyph *g, stt_offset d, const stt_lcd_config *cfg,
                                   stt_memory scratch, stt_bitmap dst)
{
    return render(g, d, cfg ? cfg : &harmony, scratch, dst, NULL, NULL);
}

stt_status stt_glyph_spans(const stt_glyph *g, stt_offset d, stt_memory scratch,
                           stt_span_sink sink, void *user)
{
    if (!g || !sink) return STT_INVALID_ARGUMENT;
    if (g->target != STT_GRAY && g->target != STT_LIGHT) return STT_UNSUPPORTED;
    return render(g, d, NULL, scratch, (stt_bitmap){0}, sink, user);
}
