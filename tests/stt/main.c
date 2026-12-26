#include <statelesstype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static uint32_t read32(const unsigned char *p)
{
    return STT_TAG(p[0], p[1], p[2], p[3]);
}

static void write32(unsigned char *p, uint32_t v)
{
    for (int i = 3; i >= 0; --i) {
        p[i] = (unsigned char)v;
        v >>= 8;
    }
}

/* Build a collection with two faces sharing the original tables. */
static int collection(const unsigned char *data, size_t bytes)
{
    unsigned char *file = calloc(1, bytes + 20);
    CHECK(file);
    memcpy(file, "ttcf", 4);
    write32(file + 4, 0x10000);
    write32(file + 8, 2);
    write32(file + 12, 20);
    write32(file + 16, 20);
    memcpy(file + 20, data, bytes);
    unsigned n = (data[4] << 8) | data[5];
    CHECK(12 + n * 16 <= bytes);
    for (unsigned i = 0; i < n; ++i) {
        unsigned char *offset = file + 20 + 12 + i * 16 + 8;
        write32(offset, read32(offset) + 20);
    }
    stt_bytes ttc = { file, bytes + 20 };
    const stt_face *face;
    CHECK(stt_face_create(ttc, 1, &face) == STT_OK);
    CHECK(stt_glyph_index(face, 'H') == 1);
    stt_face_destroy(face);
    CHECK(stt_face_create(ttc, 2, &face) == STT_BAD_FACE_INDEX && !face);
    write32(file + 16, UINT32_MAX);
    CHECK(stt_face_create(ttc, 1, &face) == STT_INVALID_FONT && !face);
    write32(file + 8, UINT32_MAX);
    CHECK(stt_face_create(ttc, 0, &face) == STT_INVALID_FONT && !face);
    free(file);
    return 0;
}

static int woff(const char *original, const char *packed)
{
    unsigned char sfnt[8192], data[8192];
    FILE *f = fopen(original, "rb");
    CHECK(f);
    stt_bytes raw = {sfnt, fread(sfnt, 1, sizeof(sfnt), f)};
    fclose(f);
    f = fopen(packed, "rb");
    CHECK(f);
    stt_bytes file = {data, fread(data, 1, sizeof(data), f)};
    fclose(f);
    const stt_face *ref, *face;
    CHECK(!stt_face_create(raw, 0, &ref));
    CHECK(stt_face_create(file, 1, &face) == STT_BAD_FACE_INDEX && !face);
    stt_layout layout;
    CHECK(!stt_face_layout(file, 0, &layout));
    stt_memory block = {malloc(layout.bytes), layout.bytes};
    CHECK(block.data);
    --block.bytes;
    CHECK(stt_face_init(file, 0, block, &face) == STT_TARGET_TOO_SMALL && !face);
    ++block.bytes;
    CHECK(!stt_face_init(file, 0, block, &face));
    CHECK(stt_glyph_count(ref) == stt_glyph_count(face));
    unsigned count = data[12]*256u + data[13], compressed = 0, stored = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *r = data + 44 + 20*i;
        stt_bytes a, b;
        CHECK(!stt_table(ref, read32(r), &a) && !stt_table(face, read32(r), &b));
        CHECK(a.bytes == b.bytes && !memcmp(a.data,b.data,a.bytes));
        CHECK((const unsigned char *)b.data >= (const unsigned char *)block.data &&
              (const unsigned char *)b.data + b.bytes <= (const unsigned char *)block.data + block.bytes);
        if (read32(r+8) < read32(r+12)) compressed = read32(r+4);
        else ++stored;
    }
    free(block.data);
    stt_face_destroy(ref);
    CHECK(compressed && stored);
    data[compressed] ^= 1;
    CHECK(stt_face_create(file,0,&face) == STT_INVALID_FONT && !face);
    data[compressed] ^= 1;
    CHECK(!stt_face_create(file,0,&face));
    stt_face_destroy(face);
    write32(data + 48, UINT32_MAX);
    CHECK(stt_face_layout(file,0,&layout) == STT_INVALID_FONT);
    return 0;
}

static int exercise(unsigned char *data, size_t bytes)
{
    const stt_face *face;
    stt_bytes file = { data, bytes };
    stt_layout fl, sl;
    CHECK(stt_face_create(file, 1, &face) == STT_BAD_FACE_INDEX && !face);
    CHECK(stt_face_layout(file, 0, &fl) == STT_OK && fl.alignment > 1);
    unsigned char *fm = malloc(fl.bytes + 1);
    CHECK(fm);
    stt_memory mem = { fm, fl.bytes - 1 };
    CHECK(stt_face_init(file, 0, mem, &face) == STT_TARGET_TOO_SMALL && !face);
    mem = (stt_memory){fm + 1, fl.bytes};
    CHECK(stt_face_init(file, 0, mem, &face) == STT_MISALIGNED && !face);
    mem.data = fm;
    CHECK(stt_face_init(file, 0, mem, &face) == STT_OK);
    CHECK((const void *)face == fm && stt_units_per_em(face) == 1000);
    CHECK(stt_glyph_count(face) == 2 && stt_glyph_index(face, 'H') == 1);
    CHECK(!stt_glyph_index(face, 0xd800) && !stt_glyph_index(face, UINT32_MAX));
    stt_bytes view;
    CHECK(stt_table(face, STT_TAG('h','e','a','d'), &view) == STT_OK);
    CHECK((const unsigned char *)view.data >= data &&
          (const unsigned char *)view.data + view.bytes <= data + bytes);
    CHECK(stt_table(face, 0, &view) == STT_NOT_FOUND && !view.data && !view.bytes);
    stt_axis axis;
    CHECK(stt_axis_count(face) == 1 && stt_axis_at(face, 0, &axis) == STT_OK);
    CHECK(axis.tag == STT_TAG('w','g','h','t') && axis.minimum == 100 * 65536);
    CHECK(stt_axis_at(face, 1, &axis) == STT_BAD_AXIS);

    stt_font_config cfg = { .ppem_y = 16 * 64 + 32 };
    const stt_font *a, *b, *bad;
    CHECK(stt_font_create(face, cfg, &a) == STT_OK);
    CHECK(stt_font_settings(a).axes[0].value == 100 * 65536);
    stt_axis_value weight = { axis.tag, 500 * 65536 };
    cfg.axes = &weight;
    cfg.axis_count = 1;
    cfg.ppem_y = 24 * 64;
    CHECK(stt_font_layout(face, cfg, &sl) == STT_OK);
    unsigned char *sm = malloc(sl.bytes + 1);
    CHECK(sm);
    mem = (stt_memory){sm, sl.bytes - 1};
    CHECK(stt_font_init(face, cfg, mem, &b) == STT_TARGET_TOO_SMALL && !b);
    mem = (stt_memory){sm + 1, sl.bytes};
    CHECK(stt_font_init(face, cfg, mem, &b) == STT_MISALIGNED && !b);
    mem.data = sm;
    CHECK(stt_font_init(face, cfg, mem, &b) == STT_OK);
    weight.value = 901 * 65536;
    CHECK(stt_font_create(face, cfg, &bad) == STT_BAD_AXIS && !bad);
    weight.tag = 0;
    CHECK(stt_font_create(face, cfg, &bad) == STT_BAD_AXIS && !bad);
    cfg = (stt_font_config){0};
    CHECK(stt_font_create(face, cfg, &bad) == STT_INVALID_ARGUMENT && !bad);

    unsigned char *snapshot = malloc(fl.bytes + sl.bytes);
    CHECK(snapshot);
    memcpy(snapshot, fm, fl.bytes);
    memcpy(snapshot + fl.bytes, sm, sl.bytes);
    int failures = 0, i;
#ifdef _OPENMP
#pragma omp parallel for reduction(+:failures) num_threads(4)
#endif
    for (i = 0; i < 100000; ++i) {
        const stt_font *font = (i & 1) ? a : b;
        stt_font_config settings = stt_font_settings(font);
        stt_line_metrics lines;
        if (stt_glyph_index(face, 'H') != 1 || settings.ppem_x != settings.ppem_y ||
            settings.axes[0].value != ((i & 1) ? 100 : 500) * 65536 ||
            stt_font_metrics(font, &lines) != STT_OK ||
            lines.ascender != ((i & 1) ? 14 : 20) * 64 ||
            lines.descender != ((i & 1) ? -4 : -5) * 64) ++failures;
    }
    CHECK(!failures && !memcmp(snapshot, fm, fl.bytes));
    CHECK(!memcmp(snapshot + fl.bytes, sm, sl.bytes));
    free(snapshot);
    stt_font_destroy(a);
    free(sm);
    free(fm);
    CHECK(!collection(data, bytes));

    /* Truncation is fatal exactly if it damages a required table. */
    CHECK(stt_face_create(file, 0, &face) == STT_OK);
    const stt_tag required[] = { STT_TAG('h','e','a','d'), STT_TAG('h','h','e','a'),
                                 STT_TAG('m','a','x','p'), STT_TAG('C','F','F','2') };
    size_t needed = 0;
    for (unsigned j = 0; j < sizeof(required) / sizeof(*required); ++j) {
        stt_bytes table;
        CHECK(stt_table(face, required[j], &table) == STT_OK);
        size_t end = (size_t)((const unsigned char *)table.data - data) + table.bytes;
        if (end > needed) needed = end;
    }
    stt_face_destroy(face);
    CHECK(needed && needed < bytes);
    for (size_t len = 0; len < bytes; ++len) {
        file.bytes = len;
        CHECK(stt_face_layout(file, 0, &fl) == (len < needed ? STT_INVALID_FONT : STT_OK));
    }
    file.bytes = bytes;
    /* Synthetic 17px strike. A 16.5px request with a 600-unit ascender
       rounds up to 11px with the strike, 10px without. */
    unsigned records = (data[4] << 8) | data[5];
    for (unsigned j = 0; j < records; ++j) {
        unsigned char *r = data + 12 + 16 * j;
        if (read32(r) == STT_TAG('h','h','e','a')) {
            unsigned char *asc = data + read32(r + 8) + 4;
            asc[0] = 2;
            asc[1] = 88;
        }
        if (read32(r) != STT_TAG('n','a','m','e')) continue;
        CHECK(read32(r + 12) >= 56);
        memcpy(r, "EBLC", 4);
        unsigned char *strike = data + read32(r + 8);
        memset(strike, 0, 56);
        write32(strike, 0x20000);
        write32(strike + 4, 1);
        strike[52] = strike[53] = 17;
    }
    CHECK(stt_face_create(file, 0, &face) == STT_OK);
    cfg.ppem_y = 16 * 64 + 32;
    CHECK(stt_font_create(face, cfg, &a) == STT_OK);
    stt_line_metrics lines;
    CHECK(stt_font_metrics(a, &lines) == STT_OK);
    CHECK(lines.ascender == 11 * 64);
    stt_font_destroy(a);
    stt_face_destroy(face);
    write32(data + 20, UINT32_MAX);
    CHECK(stt_face_create(file, 0, &face) == STT_INVALID_FONT && !face);
    return 0;
}

int test_raster(void);
int test_geometry(const char *path);
int test_cff(const char *path, int variable);

int main(int argc, char **argv)
{
    CHECK(!test_raster());
    CHECK(argc == 7);
    for (int i = 1; i <= 3; ++i) CHECK(!woff(argv[i],argv[i+3]));
    CHECK(!test_cff(argv[1], 1));
    CHECK(!test_cff(argv[3], 0));
    CHECK(!test_geometry(argv[2]));
    FILE *f = fopen(argv[1], "rb");
    CHECK(f && !fseek(f, 0, SEEK_END));
    long length = ftell(f);
    CHECK(length > 54 && !fseek(f, 0, SEEK_SET));
    unsigned char *data = malloc((size_t)length);
    CHECK(data && fread(data, 1, (size_t)length, f) == (size_t)length);
    fclose(f);
    int result = exercise(data, (size_t)length);
    free(data);
    return result;
}
