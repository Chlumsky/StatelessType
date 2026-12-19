/* Application code, outside the library. C99, optionally OpenMP.
   Grayscale scalable outlines. One entry per unique shaped glyph ID. */
#include <statelesstype.h>

enum { PHASES = 4 };
typedef struct {
    stt_memory scratch;
    struct { unsigned char *data; size_t capacity, used; } results;
} worker;

typedef struct {
    stt_bounds bounds;
    size_t x, y;
    stt_status status;
} placement;

typedef struct {
    stt_glyph_id id;
    const stt_glyph *glyph;
    stt_metrics metrics;
    placement phase[PHASES];
    stt_status status;
} entry;

typedef struct {
    uint8_t *pixels;
    size_t width, height, stride, bytes;
} atlas;

static stt_offset phase_offset(int phase)
{
    stt_offset result = { phase * (64 / PHASES), 0 };
    return result;
}

/* Each lane owns its own memory. No lane depends on an OS thread ID. */
static void prepare_lane(const stt_font *font, worker *w, entry *items,
                         int count, int lane, int lanes)
{
    for (int64_t i = lane; i < count; i += lanes) {
        entry *e = &items[i];
        /* The next preparation on this lane invalidates temp. */
        const stt_glyph *temp;
        e->glyph = NULL;
        e->status = stt_glyph_prepare(font, e->id, w->scratch, &temp);
        if (e->status != STT_OK) continue;

        /* Keep only the finished geometry. The application owns the arena.
           Its base is malloc-aligned and each copy includes alignment padding. */
        size_t bytes = stt_glyph_bytes(temp);
        if (bytes > w->results.capacity - w->results.used) {
            e->status = STT_OUT_OF_MEMORY;
            continue;
        }
        stt_memory dst = { w->results.data + w->results.used, bytes };
        e->glyph = stt_glyph_copy(dst, temp);
        if (!e->glyph) {
            e->status = STT_INVALID_ARGUMENT;
            continue;
        }
        w->results.used += bytes;
        e->metrics = stt_glyph_metrics(e->glyph);
        for (int p = 0; p < PHASES; ++p) {
            e->status = stt_glyph_bitmap_bounds(e->glyph, phase_offset(p), &e->phase[p].bounds);
            if (e->status != STT_OK) break;
        }
    }
}

/* Simple shelf packing for illustration. Leave a one-pixel transparent
   gutter around each nonempty rectangle in the caller's zeroed atlas. */
static stt_status pack(entry *items, int count, atlas a)
{
    size_t x = 0, y = 0, shelf = 0;
    for (int i = 0; i < count; ++i) {
        if (items[i].status != STT_OK) return items[i].status;
        for (int p = 0; p < PHASES; ++p) {
            placement *r = &items[i].phase[p];
            size_t w = r->bounds.row_bytes, h = r->bounds.rows;
            r->x = r->y = 0;
            if (!w || !h) continue; /* e.g. space still has an advance */
            if (w != r->bounds.width || h != r->bounds.height)
                return STT_UNSUPPORTED;
            if (a.width < 2 || a.height < 2 || w > a.width - 2 || h > a.height - 2)
                return STT_TARGET_TOO_SMALL;
            if (w + 2 > a.width - x) {
                y += shelf;
                x = shelf = 0;
            }
            if (h + 2 > a.height - y) return STT_TARGET_TOO_SMALL;
            r->x = x + 1;
            r->y = y + 1;
            x += w + 2;
            if (shelf < h + 2) shelf = h + 2;
        }
    }
    return STT_OK;
}

static void render_lane(worker *w, entry *items, int count, atlas a,
                        int lane, int lanes)
{
    /* Different lanes can read the same glyph simultaneously. */
    for (int64_t job = lane; job < (int64_t)count * PHASES; job += lanes) {
        entry *e = &items[job / PHASES];
        int p = (int)(job % PHASES);
        placement *r = &e->phase[p];
        r->status = STT_OK;
        if (!r->bounds.row_bytes || !r->bounds.rows) continue;
        size_t start = r->y * a.stride + r->x;
        size_t span = (r->bounds.rows - 1) * a.stride + r->bounds.row_bytes;
        stt_bitmap dst = { a.pixels + start, span, a.stride };
        /* All sources now live outside scratch, so reuse it for rendering. */
        r->status = stt_glyph_rasterize(e->glyph, phase_offset(p), w->scratch, dst);
    }
}

/* Pass a packed, non-overlapping set of entries from pack(). */
static stt_status render(worker *workers, int lanes, entry *items, int count, atlas a)
{
    int k;
#ifdef _OPENMP
#pragma omp parallel for num_threads(lanes)
#endif
    for (k = 0; k < lanes; ++k) {
        render_lane(&workers[k], items, count, a, k, lanes);
    }
    for (int i = 0; i < count; ++i)
        for (int p = 0; p < PHASES; ++p)
            if (items[i].phase[p].status != STT_OK) return items[i].phase[p].status;
    return STT_OK;
}

/* The caller supplies initialized, disjoint worker buffers and entry IDs.
   On failure discard partial output. If only packing failed, retry pack()
   and render() with a larger atlas while retaining the prepared entries. */
static stt_status prepare_and_pack(const stt_font *font, worker *workers, int lanes,
                      entry *items, int count, atlas a)
{
    if (!font || !workers || lanes <= 0 || !items || count < 0 ||
        !a.pixels || !a.width || !a.height || a.stride < a.width ||
        a.bytes < a.width || a.height - 1 > (a.bytes - a.width) / a.stride)
        return STT_INVALID_ARGUMENT;
    int k;
#ifdef _OPENMP
#pragma omp parallel for num_threads(lanes)
#endif
    for (k = 0; k < lanes; ++k) {
        prepare_lane(font, &workers[k], items, count, k, lanes);
    }

    return pack(items, count, a);
}

/* Example call site. The input file and output pixels belong to the caller.
   Here prepared geometry is released immediately after atlas generation.
   The caller keeps placements, advances and pixels. */
#include <stdlib.h>
stt_status build_atlas(stt_bytes file, atlas output, entry *items, int count)
{
    enum { LANES = 4, ARENA_BYTES = 256 * 1024 }; /* example budget per lane */
    worker workers[LANES] = { 0 };
    const stt_face *face = NULL;
    const stt_font *font = NULL;
    stt_font_config config = { .ppem_y = 16 * 64 + 32, .target = STT_GRAY, .hint = STT_HINT_NATIVE };
    size_t scratch_bytes;
    stt_status status = stt_face_create(file, 0, &face);
    if (status != STT_OK) return status;
    status = stt_font_create(face, config, &font);
    if (status != STT_OK) goto done;
    scratch_bytes = stt_font_scratch_bytes(font);
    for (int i = 0; i < LANES; ++i) {
        worker *w = &workers[i];
        w->scratch.bytes = scratch_bytes;
        w->scratch.data = malloc(scratch_bytes);
        w->results.capacity = ARENA_BYTES;
        w->results.data = malloc(ARENA_BYTES);
        if ((!w->scratch.data && scratch_bytes) || !w->results.data) {
            status = STT_OUT_OF_MEMORY;
            goto done;
        }
    }
    status = prepare_and_pack(font, workers, LANES, items, count, output);
    if (status != STT_OK) goto done;

    /* Only the retained copies are live. Grow each reusable scratch block
       once between stages if rasterization needs more space than decoding. */
    for (int i = 0; i < count; ++i) {
        size_t bytes = stt_glyph_raster_scratch_bytes(items[i].glyph);
        if (bytes > scratch_bytes) scratch_bytes = bytes;
    }
    for (int i = 0; i < LANES; ++i) {
        stt_memory *scratch = &workers[i].scratch;
        if (scratch_bytes <= scratch->bytes) continue;
        void *larger = realloc(scratch->data, scratch_bytes);
        if (!larger) {
            status = STT_OUT_OF_MEMORY;
            goto done;
        }
        *scratch = (stt_memory){larger, scratch_bytes};
    }
    status = render(workers, LANES, items, count, output);
done:
    if (items)
        for (int i = 0; i < count; ++i) items[i].glyph = NULL;
    for (int i = 0; i < LANES; ++i) {
        free(workers[i].results.data);
        free(workers[i].scratch.data);
    }
    stt_font_destroy(font);
    stt_face_destroy(face);
    return status;
}
