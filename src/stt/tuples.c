/* TupleVariationStore decoding shared by glyph outlines and the CVT. */
#include "variation.h"
#include <string.h>

static stt_ptr read_bytes(stt_bytes *s, size_t n)
{
    if (s->bytes < n) return NULL;
    stt_ptr p = s->data;
    s->data = p + n;
    s->bytes -= n;
    return p;
}

static int weight(const stt_font *font, stt_ptr peak, stt_ptr bounds)
{
    int64_t w = 65536;
    unsigned n = font->face->axes;
    for (unsigned i = 0; i < n; ++i) {
        int p = s16(peak + 2 * i) * 4, x = (int)font->normalized[i];
        if (!p || x == p) continue;
        if (!x) return 0;
        if (bounds) {
            int a = s16(bounds + 2 * i) * 4, b = s16(bounds + 2 * (n + i)) * 4;
            if (x <= a || x >= b) return 0;
            w = x < p ? nearest(w * (x - a), p - a) : nearest(w * (b - x), b - p);
        } else {
            if (p < 0 ? (x > 0 || x < p) : (x < 0 || x > p)) return 0;
            w = p < 0 ? nearest(-w * x, -p) : nearest(w * x, p);
        }
    }
    return (int)w;
}

/* Non-intermediate shared tuples have a single weight for the entire
   font. Intermediate tuples can reuse a peak with different boundaries. */
stt_status stt_cache_tuples(stt_font *font, int32_t *dest)
{
    stt_bytes table = font->face->gvar;
    if (!table.data) return STT_OK;
    stt_ptr h = span(table, 0, 20);
    if (!h || u32(h) != 65536 || u16(h + 4) != font->face->axes) return STT_INVALID_FONT;
    unsigned stride = 2u * font->face->axes;
    unsigned count = u16(h + 6);
    if (count > 4096 || !span(table, u32(h + 8), count * stride)) return STT_INVALID_FONT;
    font->shared_weights = dest;
    for (unsigned i = 0; i < count; ++i)
        dest[i] = weight(font, h + u32(h + 8) + i * stride, NULL);
    return STT_OK;
}

/* Keep the encoded point list as a view. Replay it for each dimension
   without allocating a separate array for every shared or private list. */
typedef struct {
    stt_ptr runs;
    unsigned count;
    int valid;
} point_list;

/* Like FreeType, clip a run that exceeds the declared count. */
static void indices(stt_bytes *s, point_list *list)
{
    *list = (point_list){0};
    stt_ptr p = read_bytes(s, 1);
    if (!p) return;
    unsigned count = *p;
    if (count & 128) {
        p = read_bytes(s, 1);
        if (!p) return;
        count = (count & 127) * 256 + *p;
    }
    list->count = count;
    list->runs = s->data;
    while (count) {
        p = read_bytes(s, 1);
        if (!p) return;
        unsigned n = (*p & 127) + 1;
        if (n > count) n = count;
        if (!read_bytes(s, n * (*p & 128 ? 2 : 1))) return;
        count -= n;
    }
    list->valid = 1;
}

static int32_t clamp(int64_t x)
{
    return x < INT32_MIN ? INT32_MIN : x > INT32_MAX ? INT32_MAX : (int32_t)x;
}

/* Return 0 if the data ends early. Skip indices beyond the last point.
   Without a destination only check and consume the stream. */
static int deltas(stt_bytes *s, point_list list, unsigned n, int w,
                  stt_delta *work, long *cvt, int y)
{
    stt_ptr p = list.runs;
    unsigned left = 0, width = 0, index = 0;
    unsigned count = list.count ? list.count : n;
    for (unsigned i = 0; i < count;) {
        stt_ptr h = read_bytes(s, 1);
        if (!h) return 0;
        unsigned len = (*h & 63) + 1, bytes = *h & 128 ? 0 : *h & 64 ? 2 : 1;
        if (len > count - i) len = count - i;
        stt_ptr d = read_bytes(s, len * bytes);
        if (!d) return 0;
        if (!work && !cvt) {
            i += len;
            continue;
        }
        for (; len; --len, ++i, d += bytes) {
            if (list.count) {
                if (!left) {
                    width = *p & 128 ? 2 : 1;
                    left = (*p++ & 127) + 1;
                }
                index = (index + (width == 2 ? u16(p) : *p)) & 65535;
                p += width;
                --left;
            } else index = i;
            if (index >= n) continue;
            int value = bytes == 2 ? s16(d) : bytes ? (*d ^ 128) - 128 : 0;
            int32_t delta = value * w;
            if (cvt) cvt[index] = clamp((int64_t)cvt[index] + delta);
            else {
                /* A listed point can occur more than once. */
                stt_px *sum = y ? &work[index].current.y : &work[index].current.x;
                work[index].touched = 1;
                *sum = list.count ? clamp((int64_t)*sum + delta) : delta;
            }
        }
    }
    return 1;
}

/* Interpolate the displaced coordinates on each circular contour. The
   references are original integer font units, deltas are signed 16.16. */
static int32_t interpolate(int x, int a, int b, int32_t da, int32_t db)
{
    if (a == b) return da == db ? da : 0;
    if (a > b) return interpolate(x, b, a, db, da);
    if (x <= a) return da;
    if (x >= b) return db;
    int64_t scale = nearest((int64_t)db - da + ((int64_t)b - a) * 65536, (int64_t)b - a);
    return (int32_t)(da + ((int64_t)x - a) * (scale - 65536));
}

static void infer(stt_delta *w, const stt_point *p, unsigned start, unsigned end)
{
    unsigned first = start;
    while (first <= end && !w[first].touched) ++first;
    if (first > end) return;
    unsigned a = first;
    do {
        unsigned b = a;
        do { b = b == end ? start : b + 1; } while (!w[b].touched);
        for (unsigned i = a == end ? start : a + 1; i != b; i = i == end ? start : i + 1) {
            stt_point da = w[a].current, db = w[b].current;
            w[i].current.x = interpolate(p[i].x, p[a].x, p[b].x, da.x, db.x);
            w[i].current.y = interpolate(p[i].y, p[a].y, p[b].y, da.y, db.y);
        }
        a = b;
    } while (a != first);
}

/* As in FreeType, broken headers are an error, but a tuple with unreadable
   points or deltas is only skipped. Each stream may extend to the end of
   the block, since the declared tuple size just locates the next one. */
static stt_status tuples(const stt_font *font, stt_bytes block, unsigned n,
                         stt_delta *work, const stt_point *points,
                         const uint16_t *ends, unsigned contours, long *cvt)
{
    unsigned prefix = cvt ? 4 : 0, stride = 2u * font->face->axes;
    stt_ptr h = span(block, prefix, 4);
    if (!h || u16(h + 2) > block.bytes) return STT_INVALID_FONT;
    stt_bytes headers = {h + 4, block.bytes - prefix - 4};
    stt_bytes data = {(stt_ptr)block.data + u16(h + 2), block.bytes - u16(h + 2)};
    point_list shared = {0};
    if (u16(h) & 0x8000) indices(&data, &shared);
    for (unsigned t = 0; t < (u16(h) & 0xfffu); ++t) {
        stt_ptr record = read_bytes(&headers, 4);
        if (!record) return STT_INVALID_FONT;
        unsigned flags = u16(record + 2);
        stt_ptr peak, bounds = NULL;
        if (flags & 0x8000) peak = read_bytes(&headers, stride);
        else {
            stt_bytes g = font->face->gvar;
            stt_ptr head = span(g, 0, 20);
            unsigned index = flags & 0xfff;
            if (!head || index >= u16(head + 6) ||
                !span(g, u32(head + 8), (index + 1) * stride)) return STT_INVALID_FONT;
            peak = head + u32(head + 8) + index * stride;
        }
        if (!peak || ((flags & 0x4000) && !(bounds = read_bytes(&headers, 2 * stride))))
            return STT_INVALID_FONT;
        stt_bytes payload = data;
        read_bytes(&data, u16(record) < data.bytes ? u16(record) : data.bytes);
        int w = !(flags & 0xc000) ? font->shared_weights[flags & 0xfff]
                                  : weight(font, peak, bounds);
        if (!w) continue;
        point_list list = shared;
        if (flags & 0x2000) indices(&payload, &list);
        if (!list.valid) continue;
        if (!cvt && list.count) {
            for (unsigned i = 0; i < n; ++i) {
                work[i].current = (stt_point){0, 0};
                work[i].touched = 0;
            }
        }
        if (cvt) {
            stt_bytes probe = payload;
            if (deltas(&probe, list, n, w, NULL, NULL, 0))
                deltas(&payload, list, n, w, NULL, cvt, 0);
            continue;
        }
        if (!deltas(&payload, list, n, w, work, NULL, 0) ||
            !deltas(&payload, list, n, w, work, NULL, 1)) continue;
        if (list.count) {
            unsigned start = 0;
            for (unsigned i = 0; i < contours; ++i) {
                infer(work, points, start, ends[i]);
                start = ends[i] + 1;
            }
        }
        for (unsigned i = 0; i < n; ++i) {
            int64_t x = (int64_t)work[i].sum.x + work[i].current.x;
            int64_t y = (int64_t)work[i].sum.y + work[i].current.y;
            if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX)
                return STT_OVERFLOW;
            work[i].sum = (stt_point){(int32_t)x, (int32_t)y};
        }
    }
    return STT_OK;
}

stt_status stt_cvar(const stt_font *font, long *values, unsigned count)
{
    stt_bytes t = font->face->cvar;
    memset(values, 0, count * sizeof(*values));
    if (!span(t, 0, 8) || u32(t.data) != 65536) return STT_OK;
    return tuples(font, t, count, NULL, NULL, NULL, 0, values);
}

stt_status stt_gvar(const stt_font *font, unsigned id, stt_delta *work,
                    const stt_point *points, unsigned n, const uint16_t *ends,
                    unsigned contours)
{
    stt_bytes g = font->face->gvar;
    memset(work, 0, (n + 4) * sizeof(*work));
    if (!g.data) return STT_OK;
    stt_ptr h = span(g, 0, 20);
    if (!h || u16(h) != 1 || u16(h + 4) != font->face->axes) return STT_INVALID_FONT;
    if (id >= u16(h + 12)) return STT_OK;
    unsigned width = u16(h + 14) & 1 ? 4 : 2;
    stt_ptr p = span(g, 20 + width * id, 2 * width);
    if (!p) return STT_INVALID_FONT;
    /* Clip offsets to the table and to ascending order. FreeType keeps a
       running maximum, which a stateless lookup limits to the neighbors. */
    size_t limit = u32(h + 16) < g.bytes ? g.bytes - u32(h + 16) : 0, at[3];
    for (unsigned i = 0; i < 3; ++i) {
        stt_ptr q = id || i ? p + width * i - width : p;
        at[i] = width == 4 ? u32(q) : 2u * u16(q);
        if (i && at[i] < at[i - 1]) at[i] = at[i - 1];
    }
    if (at[2] > limit) at[2] = limit;
    if (at[1] >= at[2]) return STT_OK;
    stt_bytes block = {h + u32(h + 16) + at[1], at[2] - at[1]};
    stt_status rc = tuples(font, block, n + 4, work, points, ends, contours, NULL);
    if (rc) return rc;
    if (font->face->hvar.data) work[n].sum = work[n + 1].sum = (stt_point){0, 0};
    if (font->face->vvar.data) work[n + 2].sum = work[n + 3].sum = (stt_point){0, 0};
    return STT_OK;
}
