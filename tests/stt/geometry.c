/* Compile the public example directly to exercise its worker and packing code. */
#include "../../examples/atlas.c"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "geometry line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

typedef struct {
    unsigned moves, closes, quad, cubic;
    int cancel;
    stt_point first;
} path_log;

static int record(void *user, stt_verb op, const stt_point *points)
{
    path_log *log = user;
    if (op == STT_MOVE && !log->moves++) log->first = *points;
    if (op == STT_QUAD) ++log->quad;
    if (op == STT_CUBIC) ++log->cubic;
    if (op == STT_CLOSE) ++log->closes;
    return !log->cancel;
}

/* Each lane alternates programs that overwrite CVT/storage with programs
   that read the initial values. Exercise both clean and reused scratch. */
static int check_hinting(const stt_face *face, stt_hint hint)
{
    enum { LANES = 4, ROUNDS = 1000 };
    const stt_font *font;
    stt_font_config cfg = { .ppem_y = 16 * 64, .hint = hint };
    stt_layout layout;
    CHECK(!stt_font_layout(face, cfg, &layout));
    stt_memory block = {malloc(layout.bytes), layout.bytes};
    unsigned char *snapshot = malloc(layout.bytes);
    CHECK(block.data && snapshot);
    memset(block.data, 0x93, block.bytes);
    CHECK(!stt_font_init(face, cfg, block, &font));
    memcpy(snapshot, block.data, block.bytes);
    size_t bytes = stt_font_scratch_bytes(font);
    stt_memory workers[LANES];
    for (unsigned i = 0; i < LANES; ++i) {
        workers[i] = (stt_memory){malloc(bytes), bytes};
        CHECK(workers[i].data);
        memset(workers[i].data, 0x40 + i, bytes);
    }
    const stt_glyph *invalid;
    CHECK(stt_glyph_prepare(font, 11, (stt_memory){workers[0].data, 128}, &invalid)
          == STT_SCRATCH_FULL && !invalid);
    int failures = 0, lane;
#ifdef _OPENMP
#pragma omp parallel for reduction(+:failures) num_threads(4)
#endif
    for (lane = 0; lane < LANES; ++lane) {
        for (int j = 0; j < ROUNDS; ++j) {
            const stt_glyph *g;
            path_log log = {0};
            unsigned id = 10 + ((lane + j) % 4);
            int expected = id == 10 || id == 13 ? 128 : id == 11 ? 63 : 0;
            if (stt_glyph_prepare(font, id, workers[lane], &g) ||
                stt_glyph_outline(g, record, &log) || (hint == STT_HINT_NATIVE && log.first.y != expected) ||
                log.moves != 2 || log.closes != 2) ++failures;
        }
    }
    CHECK(!failures && !memcmp(snapshot, block.data, block.bytes));
    for (unsigned i = 0; i < LANES; ++i) free(workers[i].data);
    free(snapshot);
    free(block.data);
    return 0;
}

/* Two different immutable settings share the same face and worker buffers.
   The CVT, line metrics and contour move independently with the axis. */
static int check_variations(const stt_face *face)
{
    const stt_font *fonts[2];
    stt_axis_value weight = { STT_TAG('w','g','h','t'), 650 * 65536 };
    stt_font_config cfg = { .ppem_y = 16 * 64, .axes = &weight, .axis_count = 1 };
    stt_layout layout;
    CHECK(!stt_path_scratch_layout(face, &layout));
    stt_memory path = {malloc(layout.bytes), layout.bytes};
    CHECK(path.data);
    size_t bytes = 0;
    for (unsigned i = 0; i < 2; ++i) {
        path_log log = {0};
        CHECK(!stt_design_path(face, &weight, 1, 1, path, record, &log));
        CHECK(log.first.x == (i ? 32 : 24));
        CHECK(!stt_font_create(face, cfg, &fonts[i]));
        size_t n = stt_font_scratch_bytes(fonts[i]);
        if (n > bytes) bytes = n;
        stt_line_metrics lines;
        CHECK(!stt_font_metrics(fonts[i], &lines));
        CHECK(lines.ascender == (i ? 15 : 14) * 64);
        weight.value += 250 * 65536;
    }
    free(path.data);
    int failures = 0, lane;
#ifdef _OPENMP
#pragma omp parallel for reduction(+:failures) num_threads(4)
#endif
    for (lane = 0; lane < 4; ++lane) {
        stt_memory scratch = {malloc(bytes), bytes};
        for (int j = 0; j < 1000; ++j) {
            unsigned k = (unsigned)(lane + j) & 1;
            const stt_glyph *g;
            path_log log = {0};
            int cvt = j & 2;
            if (stt_glyph_prepare(fonts[k], cvt ? 11 : 1, scratch, &g) ||
                stt_glyph_outline(g, record, &log) ||
                (cvt ? log.first.y != (k ? 128 : 112) : log.first.x != (k ? 33 : 25)))
                ++failures;
        }
        free(scratch.data);
    }
    CHECK(!failures);
    stt_font_destroy(fonts[0]);
    stt_font_destroy(fonts[1]);
    return 0;
}

static int check_atlas(stt_bytes file)
{
    entry items[14] = {0};
    for (unsigned i = 0; i < 14; ++i) items[i].id = i;
    atlas a = {calloc(128, 269), 256, 128, 269, 128 * 269};
    CHECK(a.pixels);
    CHECK(build_atlas(file, a, items, 14) == STT_OK);
    CHECK(!items[0].phase[0].bounds.rows && items[0].metrics.advance_x > 0);
    for (unsigned i = 1; i < 14; ++i) {
        CHECK(!items[i].glyph && items[i].metrics.advance_x > 0);
        for (int p = 0; p < PHASES; ++p) {
            placement *r = &items[i].phase[p];
            unsigned ink = 0;
            CHECK(r->x && r->y && r->status == STT_OK);
            for (size_t y = 0; y < r->bounds.rows; ++y) {
                uint8_t *row = a.pixels + (r->y + y) * a.stride + r->x;
                CHECK(!row[-1] && !row[r->bounds.row_bytes]);
                for (size_t x = 0; x < r->bounds.row_bytes; ++x) ink += row[x];
            }
            CHECK(ink > 0);
        }
    }
    free(a.pixels);
    return 0;
}

int test_geometry(const char *path)
{
    unsigned char data[8192];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    stt_bytes file = { data, fread(data, 1, sizeof(data), f) };
    fclose(f);
    CHECK(!check_atlas(file));

    const stt_face *face;
    const stt_font *font;
    const stt_glyph *g;
    CHECK(!stt_face_create(file, 0, &face));
    stt_bytes names;
    CHECK(!stt_table(face, STT_TAG('n','a','m','e'), &names) && names.bytes >= 18);
    size_t name_offset = (const unsigned char *)names.data - data + 16;
    CHECK(!check_hinting(face, STT_HINT_NATIVE));
    CHECK(!check_hinting(face, STT_HINT_AUTO));
    CHECK(!check_variations(face));
    stt_font_config cfg = { .ppem_y = 16 * 64, .hint = STT_HINT_AUTO };
    CHECK(!stt_font_create(face, cfg, &font));
    stt_layout layout;
    CHECK(!stt_path_scratch_layout(face, &layout));
    stt_memory work = {malloc(layout.bytes), layout.bytes};
    CHECK(work.data);
    CHECK(stt_glyph_prepare(font, 1, (stt_memory){work.data,1}, &g) == STT_SCRATCH_FULL && !g);
    size_t auto_bytes = stt_font_scratch_bytes(font);
    stt_memory auto_work = {malloc(auto_bytes), auto_bytes};
    CHECK(auto_work.data && !stt_glyph_prepare(font, 1, auto_work, &g));
    /* Rotation changes the direction of the advance. Translation and outline
       weight do not change spacing. Chained results own all their points. */
    stt_metrics original = stt_glyph_metrics(g);
    CHECK(original.advance_x > 0 && !original.advance_y);
    size_t effect_bytes = stt_glyph_bytes(g);
    stt_memory rotated = {malloc(effect_bytes), effect_bytes}, bold = {malloc(effect_bytes), effect_bytes};
    const stt_glyph *r, *b;
    CHECK(rotated.data && bold.data);
    CHECK(!stt_glyph_transform(rotated, g, (stt_matrix){0,-65536,65536,0},
                               (stt_offset){17,-9}, &r));
    free(auto_work.data);
    CHECK(!stt_glyph_metrics(r).advance_x && stt_glyph_metrics(r).advance_y == original.advance_x);
    CHECK(!stt_glyph_embolden(bold, r, 32, 16, &b));
    free(rotated.data);
    CHECK(!stt_glyph_metrics(b).advance_x && stt_glyph_metrics(b).advance_y == original.advance_x);
    stt_box tight;
    CHECK(!stt_glyph_outline_bounds(b, &tight) && tight.max.y > tight.min.y);
    size_t stroke_bytes = stt_glyph_stroke_scratch_bytes(b);
    stt_memory stroke_mem = {malloc(stroke_bytes), stroke_bytes};
    const stt_glyph *stroked;
    CHECK(stroke_mem.data && !stt_glyph_stroke(stroke_mem, b, (stt_stroke){.radius=48}, &stroked));
    free(bold.data);
    CHECK(!stt_glyph_metrics(stroked).advance_x && stt_glyph_metrics(stroked).advance_y == original.advance_x);
    CHECK(!stt_glyph_outline_bounds(stroked, &tight) && tight.max.y > tight.min.y);
    free(stroke_mem.data);
    stt_font_destroy(font);
    cfg.hint = STT_HINT_NONE;
    CHECK(!stt_font_create(face, cfg, &font));
    CHECK(stt_glyph_prepare(font, 14, work, &g) == STT_BAD_GLYPH && !g);
    CHECK(stt_glyph_prepare(font, 1, (stt_memory){work.data,1}, &g) == STT_SCRATCH_FULL && !g);
    path_log log = {0};
    CHECK(!stt_design_path(face, NULL, 0, 2, work, record, &log));
    CHECK(log.moves == 1 && log.quad == 4 && log.closes == 1);
    CHECK(log.first.x == -50 && log.first.y == -25);
    log.cancel = 1;
    CHECK(stt_design_path(face, NULL, 0, 1, work, record, &log) == STT_CANCELLED);
    CHECK(!stt_glyph_prepare(font, 4, work, &g));
    stt_memory saved = {malloc(stt_glyph_bytes(g)), stt_glyph_bytes(g)};
    const stt_glyph *copy = stt_glyph_copy(saved, g);
    CHECK(copy);
    CHECK(!stt_glyph_prepare(font, 0, work, &g));
    stt_bytes glyf, loca, gvar;
    CHECK(!stt_table(face, STT_TAG('g','v','a','r'), &gvar));
    size_t variations = (const unsigned char *)gvar.data - data;
    CHECK(!stt_table(face, STT_TAG('g','l','y','f'), &glyf));
    CHECK(!stt_table(face, STT_TAG('l','o','c','a'), &loca));
    size_t start = (const unsigned char *)glyf.data - data;
    const unsigned char *offsets = loca.data;
    size_t child = start + 2u * (256u * offsets[6] + offsets[7]) + 12;
    stt_font_destroy(font);
    stt_face_destroy(face);

    /* Invalid string offsets do not affect unrelated records. */
    unsigned char offset_bytes[2];
    memcpy(offset_bytes, data + name_offset, 2);
    memset(data + name_offset, 0xff, 2);
    CHECK(!stt_face_create(file, 0, &face));
    stt_name name;
    CHECK(stt_name_at(face, 0, &name) == STT_INVALID_FONT);
    CHECK(!stt_name_at(face, 1, &name) && name.text.bytes);
    stt_face_destroy(face);
    memcpy(data + name_offset, offset_bytes, 2);

    /* An outline table outside the file is an error, not an empty font. */
    unsigned removed = 0;
    for (unsigned char *r = data + 12; r < data + 12 + 16u * data[5]; r += 16) {
        if (memcmp(r, "glyf", 4) && memcmp(r, "loca", 4)) continue;
        unsigned char high = r[8];
        r[8] = 0x7f;
        CHECK(stt_face_create(file, 0, &face) == STT_INVALID_FONT && !face);
        r[8] = high;
        ++removed;
    }
    CHECK(removed == 2);

    /* Make the first tuple claim more bytes than its glyph block. The size
       only locates the next tuple, so like FreeType still apply this one. */
    CHECK(gvar.bytes > 87 && variations + 87 < file.bytes);
    unsigned char saved_length = data[variations + 86];
    data[variations + 86] = 255;
    CHECK(!stt_face_create(file, 0, &face));
    stt_axis_value weight = { STT_TAG('w','g','h','t'), 900 * 65536 };
    stt_font_config varied = cfg;
    varied.axes = &weight;
    varied.axis_count = 1;
    CHECK(!stt_font_create(face, varied, &font));
    CHECK(!stt_glyph_prepare(font, 0, work, &g));
    stt_px damaged = stt_glyph_metrics(g).advance_x;
    CHECK(!stt_glyph_prepare(font, 1, work, &g));
    stt_font_destroy(font);
    stt_face_destroy(face);
    data[variations + 86] = saved_length;
    CHECK(!stt_face_create(file, 0, &face));
    CHECK(!stt_font_create(face, varied, &font));
    CHECK(!stt_glyph_prepare(font, 0, work, &g) && stt_glyph_metrics(g).advance_x == damaged);
    stt_font_destroy(font);
    stt_face_destroy(face);

    /* Make glyph 3 reference itself, then open a fresh immutable face. */
    CHECK(child + 1 < file.bytes);
    data[child] = 0;
    data[child + 1] = 3;
    CHECK(!stt_face_create(file, 0, &face));
    CHECK(!stt_font_create(face, cfg, &font));
    CHECK(stt_glyph_prepare(font, 3, work, &g) == STT_INVALID_FONT && !g);
    stt_font_destroy(font);
    stt_face_destroy(face);
    free(work.data);
    memset(data, 0, sizeof(data));
    log = (path_log){0};
    CHECK(!stt_glyph_outline(copy, record, &log));
    CHECK(log.moves == 2 && log.closes == 2 && log.quad == 6);
    free(saved.data);

    stt_point points[] = {{0,0}, {0,64}, {64,64}, {64,0}};
    uint8_t tags[] = {1,2,2,1};
    uint16_t end = 3;
    stt_outline curve = {points, tags, &end, 4, 1, 0};
    size_t bytes = stt_outline_bytes(4, 1);
    stt_memory block = {malloc(bytes), bytes};
    CHECK(!stt_outline_prepare(&curve, STT_GRAY, block, &g));
    CHECK(!stt_glyph_outline(g, record, &log) && log.cubic == 1);
    free(block.data);
    return 0;
}

int test_cff(const char *path, int variable)
{
    unsigned char data[8192];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    stt_bytes file = { data, fread(data, 1, sizeof(data), f) };
    fclose(f);
    const stt_face *face;
    CHECK(!stt_face_create(file, 0, &face));
    stt_layout layout;
    CHECK(!stt_path_scratch_layout(face, &layout));
    stt_memory path_mem = {malloc(layout.bytes), layout.bytes};
    CHECK(path_mem.data);
    stt_axis_value weight = {STT_TAG('w','g','h','t'), 900 * 65536};
    const stt_font *fonts[2];
    unsigned id = variable ? 1 : 4;
    for (unsigned i = 0; i < 2; ++i) {
        stt_font_config cfg = { .ppem_y = 1056, .hint = STT_HINT_NONE };
        if (variable && i) {
            cfg.axes = &weight;
            cfg.axis_count = 1;
        }
        if (!variable && i) cfg.hint = STT_HINT_NATIVE;
        path_log log = {0};
        CHECK(!stt_design_path(face, cfg.axes, cfg.axis_count, id, path_mem, record, &log));
        CHECK(log.moves == 1 && log.closes == 1);
        CHECK(log.cubic == (variable ? 0u : 2u));
        CHECK(log.first.x == (variable ? (i ? 139 : 110) : 50));
        CHECK(log.first.y == (variable ? (i ? 93 : 100) : 350));
        CHECK(!stt_font_create(face, cfg, &fonts[i]));
    }
    free(path_mem.data);
    size_t bytes = stt_font_scratch_bytes(fonts[0]);
    CHECK(bytes == stt_font_scratch_bytes(fonts[1]));
    int failures = 0, lane;
#ifdef _OPENMP
#pragma omp parallel for reduction(+:failures) num_threads(4)
#endif
    for (lane = 0; lane < 4; ++lane) {
        stt_memory work = {malloc(bytes), bytes};
        if (!work.data) { ++failures; continue; }
        memset(work.data, lane + 1, bytes);
        const stt_glyph *g;
        /* Exercise partial CF2 allocations and retry on the same memory. */
        for (size_t n = 64; n < bytes; n += 251) {
            stt_status rc = stt_glyph_prepare(fonts[1], variable ? 1 : 2,
                                               (stt_memory){work.data, n}, &g);
            if (rc != STT_OK && (rc != STT_SCRATCH_FULL || g)) ++failures;
        }
        for (int j = 0; j < 500; ++j) {
            int k = (lane + j) & 1;
            path_log log = {0};
            if (stt_glyph_prepare(fonts[k], id, work, &g) ||
                stt_glyph_outline(g, record, &log) ||
                log.moves != 1 || log.closes != 1 ||
                log.cubic != (variable ? 0u : 2u) ||
                (variable && log.first.x != (k ? 147 : 116))) ++failures;
            if (!variable && stt_glyph_prepare(fonts[k], 2, work, &g)) ++failures;
        }
        free(work.data);
    }
    CHECK(!failures);
    stt_font_destroy(fonts[0]);
    stt_font_destroy(fonts[1]);
    stt_bytes table;
    stt_tag tag = variable ? STT_TAG('C','F','F','2') : STT_TAG('C','F','F',' ');
    CHECK(!stt_table(face, tag, &table));
    size_t offset = (const unsigned char *)table.data - data;
    stt_face_destroy(face);

    /* Truncate the CFF2 Top DICT or give the CFF Name INDEX an
       impossible offset width. The SFNT directory remains intact. */
    CHECK(table.bytes > 6);
    if (variable) data[offset + 3] = data[offset + 4] = 255;
    else data[offset + 6] = 5;
    CHECK(stt_face_create(file, 0, &face) == STT_INVALID_FONT && !face);
    return 0;
}
