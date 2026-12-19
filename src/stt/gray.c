#include "raster.h"
#define FALL_THROUGH ((void)0)
#define STANDALONE_
#define STT_RASTER_CORE
#define FT_INT64 int64_t
typedef int64_t FT_Int64;
typedef uint64_t FT_UInt64;
typedef unsigned int FT_UInt;
#include "../smooth/ftgrays.c"

size_t stt_gray_pool(unsigned extent)
{
    size_t cells = (size_t)extent * 10;
    return sizeof(TCell) * (cells > FT_MAX_GRAY_POOL ? cells : FT_MAX_GRAY_POOL);
}

/* Harmony LCD scatters three passes into RGB triplets. Overlap rendering
   accumulates 4x4 coverage directly into the final bitmap. */
static void lcd_spans(int y, int count, const FT_Span *spans, void *data)
{
    stt_job *job = data;
    uint8_t *line = job->origin - (size_t)y * job->stride;
    for (; count--; ++spans) {
        unsigned x = (uint16_t)spans->x;
        for (unsigned i = 0; i < spans->len; ++i)
            line[3 * (x + i)] = spans->coverage;
    }
}

/* The two samples of padding at either end are included in bounds.
   Accumulate exactly as in FreeType's five-tap direct span callbacks. */
static void filtered(int y, int count, const FT_Span *spans, stt_job *job, int vertical)
{
    size_t step = vertical ? job->stride : 1;
    uint8_t *line = job->origin - (size_t)y * job->stride;
    for (; count--; ++spans) {
        for (unsigned i = 0; i < spans->len; ++i) {
            unsigned x = (uint16_t)spans->x + i;
            uint8_t *dst = line + x - 2 * step;
            for (unsigned k = 0; k < 5; ++k)
                dst[k * step] += (spans->coverage * job->filter[k] + 85) >> 8;
        }
    }
}

static void filter_h(int y, int n, const FT_Span *s, void *job) { filtered(y,n,s,job,0); }
static void filter_v(int y, int n, const FT_Span *s, void *job) { filtered(y,n,s,job,1); }

static void overlap_spans(int y, int count, const FT_Span *spans, void *data)
{
    stt_job *job = data;
    uint8_t *line = job->origin - (size_t)(y / 4) * job->stride;
    for (; count--; ++spans) {
        unsigned coverage = (spans->coverage + 8) / 16;
        for (unsigned i = 0; i < spans->len; ++i) {
            unsigned x = ((uint16_t)spans->x + i) / 4;
            unsigned sum = line[x] + coverage;
            line[x] = (uint8_t)(sum - (sum >> 8));
        }
    }
}

static void send_batch(stt_job *job, unsigned row, stt_span *batch, unsigned count)
{
    if (count && !job->sink(job->user, row, batch, count)) job->cancelled = 1;
}

static void direct_spans(int y, int count, const FT_Span *s, void *data)
{
    stt_job *job = data;
    if (job->cancelled) return;
    stt_span batch[FT_MAX_GRAY_SPANS];
    unsigned n = 0;
    for (int i = 0; i < count; ++i)
        if (s[i].coverage && s[i].len)
            batch[n++] = (stt_span){(uint16_t)s[i].x, s[i].len, s[i].coverage};
    send_batch(job, job->height - 1 - y, batch, n);
}

static void flush_row(stt_job *job)
{
    if (job->cancelled || job->row == UINT32_MAX) return;
    stt_span batch[FT_MAX_GRAY_SPANS];
    unsigned n = 0, width = job->width / 4;
    for (unsigned x = 0; x < width; ) {
        unsigned first = x;
        uint8_t value = job->origin[x++];
        while (x < width && job->origin[x] == value) ++x;
        if (!value) continue;
        batch[n++] = (stt_span){(uint16_t)first, (uint16_t)(x - first), value};
        if (n == FT_MAX_GRAY_SPANS) {
            send_batch(job, job->row, batch, n);
            if (job->cancelled) return;
            n = 0;
        }
    }
    send_batch(job, job->row, batch, n);
}

static void grouped_spans(int y, int count, const FT_Span *s, void *data)
{
    stt_job *job = data;
    if (job->cancelled) return;
    unsigned row = job->height / 4 - 1 - y / 4;
    if (job->row != row) {
        flush_row(job);
        if (job->cancelled) return;
        memset(job->origin, 0, job->width / 4);
        job->row = row;
    }
    overlap_spans(y, count, s, job);
}

stt_status stt_gray_render(stt_job *job, stt_target target)
{
    gray_TWorker worker[1];
    ras.outline = job->outline;
    ras.buffer = job->pool;
    ras.cell_null = ras.buffer + job->pool_bytes / sizeof(TCell) - 1;
    ras.min_ex = ras.min_ey = 0;
    ras.max_ex = (int)job->width;
    ras.max_ey = (int)job->height;
    ras.target.origin = job->origin;
    ras.target.pitch = (ptrdiff_t)job->stride;
    ras.group_rows = 0;
    ras.render_span = NULL;
    ras.render_span_data = job;
    if (job->sink) {
        job->cancelled = 0;
        job->row = UINT32_MAX;
        ras.render_span = direct_spans;
        if (ras.outline.flags & STT_OVERLAP) {
            /* Reserve the last row of bytes from the extent-sized cell pool. */
            size_t width = job->width / 4;
            ras.cell_null -= (width + sizeof(TCell) - 1) / sizeof(TCell);
            job->origin = (uint8_t *)(ras.cell_null + 1);
            job->stride = 0;
            ras.group_rows = 1;
            ras.render_span = grouped_spans;
        }
    } else if (job->filter) {
        if (job->filter[2]) ras.render_span = target == STT_LCD_H ? filter_h : filter_v;
    } else if (target == STT_LCD_H) ras.render_span = lcd_spans;
    else if (target != STT_LCD_V && (ras.outline.flags & STT_OVERLAP))
        ras.render_span = overlap_spans;
    int err = gray_convert_glyph(worker);
    if (ras.group_rows && !err) flush_row(job);
    if (job->sink && job->cancelled) return STT_CANCELLED;
    if (err == Smooth_Err_Raster_Overflow) return STT_SCRATCH_FULL;
    return err ? STT_BAD_GLYPH : STT_OK;
}
