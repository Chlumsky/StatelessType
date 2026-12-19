/* C99. Test immutable, caller-owned outlines without any FreeType linkage. */
#include <statelesstype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "raster line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

typedef struct { uint8_t pixels[256]; unsigned calls, width, height; int cancel; } capture;

static int receive(void *user, uint32_t y, const stt_span *spans, size_t count)
{
    capture *c = user;
    ++c->calls;
    if (c->cancel || y >= c->height || !count) return 0;
    for (size_t i = 0; i < count; ++i) {
        stt_span s = spans[i];
        if (!s.length || !s.coverage || s.x + s.length > c->width) return 0;
        memset(c->pixels + y*c->width + s.x, s.coverage, s.length);
    }
    return 1;
}

static int phases(stt_target target, unsigned flags)
{
    /* A 2x2 square with a negative bearing. A quarter-pixel shift adds
       one grayscale column, with predictable coverage on both edges. */
    stt_point points[] = {{-64,-64}, {64,-64}, {64,64}, {-64,64}};
    uint8_t tags[] = {1,1,1,1};
    uint16_t end = 3;
    stt_outline outline = {points, tags, &end, 4, 1, flags};
    size_t bytes = stt_outline_bytes(4, 1);
    stt_memory temp = {malloc(bytes), bytes};
    stt_memory saved = {malloc(bytes), bytes};
    CHECK(temp.data && saved.data);
    memset(temp.data, 0x55, bytes);
    const stt_glyph *g;
    CHECK(stt_outline_prepare(&outline, target, temp, &g) == STT_OK);
    CHECK(stt_glyph_bytes(g) == bytes);
    CHECK(!stt_glyph_copy((stt_memory){saved.data, bytes - 1}, g));
    const stt_glyph *copy = stt_glyph_copy(saved, g);
    CHECK(copy == saved.data);
    /* A retained block must not inherit stale bytes from the scratch lane. */
    memset(temp.data, 0xaa, bytes);
    CHECK(!stt_outline_prepare(&outline, target, temp, &g));
    CHECK(!memcmp(copy, g, bytes));
    memset(points, 0, sizeof(points));
    memset(tags, 0, sizeof(tags));
    end = 0;
    free(temp.data);

    enum { JOBS = 32, STRIDE = 16 * JOBS, ROWS = 16 };
    unsigned char *atlas = malloc(STRIDE * ROWS);
    unsigned char *before = malloc(bytes);
    CHECK(atlas && before);
    memcpy(before, saved.data, bytes);
    memset(atlas, 0xa5, STRIDE * ROWS);
    size_t required = stt_glyph_raster_scratch_bytes(copy);
    stt_memory work[JOBS];
    for (int i = 0; i < JOBS; ++i) {
        work[i] = (stt_memory){malloc(required), required};
        CHECK(work[i].data);
        memset(work[i].data, i, required);
    }

    stt_offset zero = {0,0};
    stt_bitmap dst = {atlas, STRIDE * ROWS, STRIDE};
    --work[0].bytes;
    CHECK(stt_glyph_rasterize(copy, zero, work[0], dst) == STT_SCRATCH_FULL);
    ++work[0].bytes;
    dst.bytes = 1;
    CHECK(stt_glyph_rasterize(copy, zero, work[0], dst) == STT_TARGET_TOO_SMALL);
    for (int j = 0; j < STRIDE * ROWS; ++j) CHECK(atlas[j] == 0xa5);

    int i, failures = 0;
#ifdef _OPENMP
#pragma omp parallel for reduction(+:failures) num_threads(4)
#endif
    for (i = 0; i < JOBS; ++i) {
        stt_offset d = {(i % 4) * 16, (i / 4 % 2) * -16};
        stt_bounds b;
        if (stt_glyph_bitmap_bounds(copy, d, &b) || b.row_bytes > 14 || b.rows > 14) {
            ++failures;
            continue;
        }
        uint8_t *base = atlas + STRIDE + 16 * i + 1;
        stt_bitmap tile = {base, (b.rows - 1) * STRIDE + b.row_bytes, STRIDE};
        if (stt_glyph_rasterize(copy, d, work[i], tile)) ++failures;
    }
    CHECK(!failures && !memcmp(before, saved.data, bytes));
    for (i = 0; i < JOBS; ++i) {
        stt_offset d = {(i % 4) * 16, (i / 4 % 2) * -16};
        stt_bounds b;
        CHECK(stt_glyph_bitmap_bounds(copy, d, &b) == STT_OK);
        uint8_t compact[256];
        stt_bitmap packed = {compact, sizeof(compact), b.row_bytes};
        CHECK(stt_glyph_rasterize(copy, d, work[i], packed) == STT_OK);
        capture c = {{0}, 0, b.width, b.height, 0};
        if (target <= STT_LIGHT) {
            CHECK(!stt_glyph_spans(copy, d, work[i], receive, &c));
            CHECK(c.calls && !memcmp(c.pixels, compact, b.width*b.height));
            c.cancel = 1;
            c.calls = 0;
            CHECK(stt_glyph_spans(copy, d, work[i], receive, &c) == STT_CANCELLED && c.calls == 1);
            CHECK(stt_glyph_spans(copy, d, (stt_memory){0}, receive, &c) == STT_SCRATCH_FULL);
        } else CHECK(stt_glyph_spans(copy, d, work[i], receive, &c) == STT_UNSUPPORTED);
        for (size_t y = 0; y < ROWS; ++y)
            for (size_t x = 0; x < 16; ++x) {
                unsigned expected = x && y && x <= b.row_bytes && y <= b.rows ?
                    compact[(y - 1) * b.row_bytes + x - 1] : 0xa5;
                CHECK(atlas[y * STRIDE + 16 * i + x] == expected);
            }
        if (i == 1 && target == STT_GRAY) {
            CHECK(b.left == -1 && b.top == 1 && b.width == 3 && b.height == 2);
            /* This winding uses the complement rule in FT_FILL_RULE. */
            CHECK(compact[0] == (flags ? 192 : 191) && compact[1] == 255 &&
                  compact[2] == (flags ? 64 : 63));
        }
        if (target == STT_LCD_H || target == STT_LCD_V) {
            stt_lcd_config cfg = {.method = i%2 ? STT_LCD_FIR : STT_LCD_HARMONY,
                .samples={{-22,-7},{0,6},{19,-2}}, .weights={8,77,86,77,8}};
            CHECK(!stt_glyph_lcd_bounds(copy,d,&cfg,&b));
            CHECK(b.rows < 16 && b.row_bytes < 16);
            memset(compact,0x55,sizeof(compact));
            stt_bitmap tile = {compact, sizeof(compact), 16};
            CHECK(!stt_glyph_lcd_rasterize(copy,d,&cfg,work[i],tile));
            for (size_t j=0; j<sizeof(compact); ++j)
                if (j/16 >= b.rows || j%16 >= b.row_bytes) CHECK(compact[j]==0x55);
            cfg.method = STT_LCD_HARMONY;
            cfg.samples[0].x = INT32_MIN;
            CHECK(stt_glyph_lcd_bounds(copy,d,&cfg,&b)==STT_INVALID_ARGUMENT);
        }
        free(work[i].data);
    }
    free(atlas);
    free(before);
    free(saved.data);
    return 0;
}

int test_raster(void)
{
    for (int mode = STT_GRAY; mode <= STT_LCD_V; ++mode)
        CHECK(!phases((stt_target)mode, 0));
    CHECK(!phases(STT_GRAY, STT_OVERLAP));
    CHECK(!phases(STT_LIGHT, STT_OVERLAP));
    const stt_glyph *g;
    stt_outline empty = {0};
    size_t bytes = stt_outline_bytes(4, 1);
    stt_memory mem = {malloc(bytes), bytes};
    CHECK(mem.data);
    CHECK(!stt_outline_prepare(&empty, STT_GRAY, mem, &g));
    CHECK(!stt_glyph_rasterize(g, (stt_offset){0}, (stt_memory){0}, (stt_bitmap){0}));

    /* The 512px square exceeds FreeType's small stack pool. */
    stt_point points[] = {{0,0}, {32768,0}, {32768,32768}, {0,32768}};
    uint8_t tags[] = {1,1,1,1};
    uint16_t end = 4;
    stt_outline o = {points,tags,&end,4,1,0};
    CHECK(stt_outline_prepare(&o, STT_GRAY, mem, &g) == STT_BAD_GLYPH && !g);
    end = 3;
    tags[1] = STT_CUBIC_CONTROL;
    CHECK(stt_outline_prepare(&o, STT_GRAY, mem, &g) == STT_BAD_GLYPH && !g);
    tags[1] = STT_ON_CURVE;
    CHECK(!stt_outline_prepare(&o, STT_GRAY, mem, &g));
    bytes = stt_glyph_raster_scratch_bytes(g);
    stt_memory scratch = {malloc(bytes), bytes};
    stt_bitmap dst = {malloc(512 * 512), 512 * 512, 512};
    CHECK(scratch.data && dst.data);
    CHECK(!stt_glyph_rasterize(g, (stt_offset){0}, scratch, dst));
    for (size_t i = 0; i < dst.bytes; i++) CHECK(dst.data[i] == 255);
    free(dst.data);
    free(scratch.data);
    free(mem.data);
    return 0;
}
