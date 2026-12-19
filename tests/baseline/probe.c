/* Reference adapter. Each process owns one FreeType build and one font.
 * Snapshot records use decimal integers and top-down hex rows, never raw
 * structs, pointers, pitch padding, or unused monochrome bits. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#else
#include <windows.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_MULTIPLE_MASTERS_H
#ifdef STT_COMPARE_API
#include "raster.h"
#endif

#define CHECK(call) do { FT_Error err_ = (call); if (err_) { \
    fprintf(stderr, "%s failed (%d)\n", #call, err_); exit(1); } } while (0)

static const struct {
    const char *name;
    FT_Int32 flags;
    FT_Render_Mode mode;
} modes[] = {
    {"native", FT_LOAD_NO_AUTOHINT, FT_RENDER_MODE_NORMAL},
    {"default", FT_LOAD_DEFAULT, FT_RENDER_MODE_NORMAL},
    {"none", FT_LOAD_NO_HINTING, FT_RENDER_MODE_NORMAL},
    {"auto", FT_LOAD_FORCE_AUTOHINT | FT_LOAD_TARGET_LIGHT, FT_RENDER_MODE_LIGHT},
    {"mono", FT_LOAD_TARGET_MONO, FT_RENDER_MODE_MONO},
    {"lcd", FT_LOAD_TARGET_LCD, FT_RENDER_MODE_LCD},
    {"lcd_v", FT_LOAD_TARGET_LCD_V, FT_RENDER_MODE_LCD_V}
};

static void snapshot(FT_Face face, FT_UInt id, FT_Vector delta, unsigned mode)
{
    FT_GlyphSlot slot = face->glyph;

    FT_Set_Transform(face, NULL, &delta);
    CHECK(FT_Load_Glyph(face, id, FT_LOAD_NO_BITMAP | modes[mode].flags));
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE && slot->format != FT_GLYPH_FORMAT_NONE) {
        fprintf(stderr, "Expected an outline for glyph %u\n", id);
        exit(1);
    }
    const FT_Glyph_Metrics *m = &slot->metrics;
    printf("metrics %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld\n",
           m->width, m->height, m->horiBearingX, m->horiBearingY, m->horiAdvance,
           m->vertBearingX, m->vertBearingY, m->vertAdvance, slot->advance.x,
           slot->advance.y, slot->linearHoriAdvance, slot->linearVertAdvance);
    const FT_Outline *o = &slot->outline;
    printf("outline %d %d %d\n", o->n_points, o->n_contours, o->flags);
    for (int i = 0; i < o->n_points; ++i)
        printf("point %d %ld %ld %u\n", i, o->points[i].x, o->points[i].y,
               (unsigned char)o->tags[i]);
    for (int i = 0; i < o->n_contours; ++i)
        printf("end %d %d\n", i, o->contours[i]);

    /* A VARC glyph can have no active components at this axis value. */
    if (slot->format == FT_GLYPH_FORMAT_NONE) {
        puts("empty");
        return;
    }
#ifdef STT_COMPARE_API
    candidate_bitmap(slot, delta, modes[mode].mode);
#else
    CHECK(FT_Render_Glyph(slot, modes[mode].mode));
    const FT_Bitmap *b = &slot->bitmap;
    printf("bitmap %d %d %u %u %u %u\n", slot->bitmap_left, slot->bitmap_top,
           b->width, b->rows, b->pixel_mode, b->num_grays);
    for (unsigned y = 0; y < b->rows && b->width; ++y) {
        const unsigned char *row = b->buffer + (size_t)(b->pitch < 0 ?
            b->rows - 1 - y : y) * (size_t)abs(b->pitch);
        printf("row %u ", y);
        for (unsigned x = 0; x < b->width; ++x) {
            unsigned sample = b->pixel_mode == FT_PIXEL_MODE_MONO ?
                (row[x / 8] >> (7 - x % 8)) & 1u : row[x];
            printf("%02x", sample);
        }
        putchar('\n');
    }
#endif
}

static void matrix(FT_Face face)
{
    static const FT_Vector offsets[] = {
        {0, 0}, {16, 0}, {32, 0}, {48, 0}, {-17, -33}, {63, 31}
    };
    static const int sizes[] = { 9 * 64, 16 * 64 + 32, 32 * 64 };
    static const FT_ULong chars[] = { 32, 65, 87, 97, 103, 105, 0xE9, 0x301, 0x410, 0x4E00 };
    FT_UInt ids[32];
    unsigned count = 0;
    printf("face %ld %u %d %d %d\n", face->num_glyphs, face->units_per_EM,
           face->ascender, face->descender, face->height);
    for (unsigned i = 0; i < sizeof(chars)/sizeof(*chars); ++i) {
        FT_UInt id = FT_Get_Char_Index(face, chars[i]);
        printf("map %lu %u\n", chars[i], id);
        if (face->num_glyphs > 16 && id) ids[count++] = id;
    }
    if (!count) {
        for (FT_UInt i = 0; i < 16 && i < (FT_UInt)face->num_glyphs; ++i)
            ids[count++] = i;
    }
    FT_MM_Var *mm = NULL;
    if (FT_HAS_MULTIPLE_MASTERS(face)) CHECK(FT_Get_MM_Var(face, &mm));
    for (unsigned variant = 0; variant <= (mm ? mm->num_axis : 0); ++variant) {
        if (variant) {
            FT_Fixed *coords = calloc(mm->num_axis, sizeof(*coords));
            if (!coords) exit(1);
            for (unsigned i = 0; i < mm->num_axis; ++i) {
                FT_Var_Axis axis = mm->axis[i];
                coords[i] = i != variant - 1 ? axis.def :
                    (axis.maximum == axis.def ? axis.minimum : axis.maximum);
                printf("axis %lu %ld\n", axis.tag, coords[i]);
            }
            CHECK(FT_Set_Var_Design_Coordinates(face, mm->num_axis, coords));
            free(coords);
        }
        for (unsigned s = 0; s < sizeof(sizes)/sizeof(*sizes); ++s) {
            CHECK(FT_Set_Char_Size(face, 0, sizes[s], 72, 72));
            for (unsigned m = 0; m < sizeof(modes)/sizeof(*modes); ++m)
                for (unsigned i = 0; i < count; ++i)
                    for (unsigned j = 0; j < sizeof(offsets)/sizeof(*offsets); ++j) {
                        printf("case variant=%u ppem26_6=%d mode=%s gid=%u dx=%ld dy=%ld\n",
                               variant, sizes[s], modes[m].name, ids[i], offsets[j].x, offsets[j].y);
                        snapshot(face, ids[i], offsets[j], m);
                    }
        }
    }
    if (mm) CHECK(FT_Done_MM_Var(face->glyph->library, mm));
}

double probe_now(void)
{
#ifdef _WIN32
    LARGE_INTEGER ticks, rate;
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&ticks);
    return (double)ticks.QuadPart / rate.QuadPart;
#else
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
    return t.tv_sec + t.tv_nsec * 1e-9;
#endif
}

/* Time decoding plus destruction, excluding file I/O and library startup. */
static void bench_open(FT_Library lib, FT_Byte *data, long length)
{
    unsigned n = 1;
    double elapsed;
    do {
        double start = probe_now();
        for (unsigned i = 0; i < n; ++i) {
#ifdef STT_COMPARE_API
            const stt_face *face;
            (void)lib;
            require(stt_face_create((stt_bytes){data,(size_t)length}, 0, &face));
            stt_face_destroy(face);
#else
            FT_Face face;
            CHECK(FT_New_Memory_Face(lib,data,length,0,&face));
            CHECK(FT_Done_Face(face));
#endif
        }
        elapsed = probe_now() - start;
        if (elapsed < 0.02 && n < 1048576) n *= 2;
        else break;
    } while (1);
    printf("%.3f\n", elapsed * 1e6 / n);
}

/* Run an untimed warm-up, then report raw timings for the runner. */
static void bench(FT_Library lib, FT_Face face, FT_UInt id, unsigned ppem,
                  const unsigned char *file, size_t file_bytes)
{
    const FT_Int32 flags = FT_LOAD_NO_BITMAP | FT_LOAD_NO_AUTOHINT;
    CHECK(FT_Set_Pixel_Sizes(face, 0, ppem));
    CHECK(FT_Load_Glyph(face, id, flags));
    FT_GlyphSlot slot = face->glyph;
    FT_Bitmap bitmap = slot->bitmap; /* precomputed bounds, no allocation */
    if (!bitmap.width || !bitmap.rows || bitmap.pitch <= 0 ||
        slot->format != FT_GLYPH_FORMAT_OUTLINE || bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) {
        fprintf(stderr, "Benchmark requires a nonempty grayscale outline (gid %u)\n", id);
        exit(1);
    }
#ifdef STT_COMPARE_API
    (void)lib;
    const stt_face *st_face;
    const stt_font *font = NULL;
    stt_bytes source = {file, file_bytes};
    stt_bytes table;
    stt_memory work = {0};
    require(stt_face_create(source, 0, &st_face));
    if (!stt_table(st_face, STT_TAG('g','l','y','f'), &table) ||
         !stt_table(st_face, STT_TAG('C','F','F',' '), &table) ||
         !stt_table(st_face, STT_TAG('C','F','F','2'), &table)) {
        stt_font_config cfg = { .ppem_y = (stt_px)ppem * 64, .hint = STT_HINT_NATIVE };
        require(stt_font_create(st_face, cfg, &font));
        work.bytes = stt_font_scratch_bytes(font);
        work.data = malloc(work.bytes);
        if (!work.data) exit(1);
    }
    raster_case t = setup(&slot->outline, FT_RENDER_MODE_NORMAL, (FT_Vector){0,0}, 0);
#else
    (void)file; (void)file_bytes;
    size_t bytes = (size_t)bitmap.pitch * bitmap.rows;
    bitmap.buffer = calloc(1, bytes);
    if (!bitmap.buffer) exit(1);
    FT_Outline_Translate(&slot->outline, -64L * slot->bitmap_left,
                         64L * ((long)bitmap.rows - slot->bitmap_top));
#endif
    /* Finish the raster-only measurements before the slot is reused. */
    const char *names[] = { "raster", "prepare", "combined" };
    for (int stage = 0; stage < 3; ++stage) {
        int iterations = 256;
        for (int sample = -1; sample < 1; ++sample) {
            /* Calibrate the batch during warm-up for roughly 10 ms per sample. */
            double start = probe_now();
            for (int j = 0; j < iterations; ++j) {
                if (stage == 0) {
#ifdef STT_COMPARE_API
                    require(stt_glyph_rasterize(t.glyph, t.delta, t.scratch, t.dst));
#else
                    memset(bitmap.buffer, 0, bytes);
                    CHECK(FT_Outline_Get_Bitmap(lib, &slot->outline, &bitmap));
#endif
#ifdef STT_COMPARE_API
                } else if (font) {
                    const stt_glyph *prepared;
                    require(stt_glyph_prepare(font, id, work, &prepared));
                    if (stage == 2)
                        require(stt_glyph_rasterize(prepared, t.delta, t.scratch, t.dst));
#endif
                } else {
                    CHECK(FT_Load_Glyph(face, id, flags));
                    if (stage == 2) CHECK(FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL));
                }
            }
            double elapsed = probe_now() - start;
            if (sample < 0) {
                double target = 0.010 * iterations / (elapsed > 0 ? elapsed : 0.001);
                iterations = target < 32 ? 32 : target > 200000 ? 200000 : (int)target;
            } else
                printf("%u %u %s %.3f\n", id, ppem, names[stage], elapsed * 1e9 / iterations);
        }
    }
#ifdef STT_COMPARE_API
    release_case(&t);
    free(work.data);
    stt_font_destroy(font);
    stt_face_destroy(st_face);
#else
    free(bitmap.buffer);
#endif
}

int geometry(const unsigned char *data, long bytes, int hint, int variant, int autofit);
int shaped(const unsigned char *data, long bytes, int timing);
int metadata(const unsigned char *data, long bytes);

int main(int argc, char **argv)
{
#ifdef _WIN32
    /* Fail unattended tests through the exit status, without a modal dialog. */
    SetErrorMode(GetErrorMode() | SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
#endif
    if (argc != 3) return 2;
    FT_Library lib;
    FT_Face face;

    FILE *input = fopen(argv[2], "rb");
    if (!input || fseek(input, 0, SEEK_END)) return 1;
    long length = ftell(input);
    if (length <= 0 || fseek(input, 0, SEEK_SET)) return 1;
    FT_Byte *data = malloc((size_t)length);
    if (!data || fread(data, 1, (size_t)length, input) != (size_t)length) return 1;
    fclose(input);
    if (!strcmp(argv[1], "shaped") || !strcmp(argv[1], "shaped-bench")) {
        int result = shaped(data, length, strcmp(argv[1], "shaped") != 0);
        free(data);
        return result || fflush(stdout) || ferror(stdout);
    }
    const char *names[] = { "geometry", "native", "mono", "lcd", "lcd_v", "light" };
    int hint = 0;
    int variant = argv[1][0] >= '1' && argv[1][0] <= '3' ? argv[1][0] - '0' : 0;
    int autofit = !strncmp(argv[1] + !!variant, "auto-", 5);
    if (!strncmp(argv[1] + !!variant, "dark-", 5)) autofit = 2;
    while (hint < 6 && strcmp(argv[1] + !!variant + 5 * !!autofit, names[hint])) ++hint;
    if (!strcmp(argv[1], "metadata") || hint < 6) {
        int result = !strcmp(argv[1], "metadata") ? metadata(data, length) : geometry(data, length, hint, variant, autofit);
        free(data);
        return result || fflush(stdout) || ferror(stdout);
    }
    CHECK(FT_Init_FreeType(&lib));
    if (!strcmp(argv[1], "bench-open")) {
        bench_open(lib,data,length);
        CHECK(FT_Done_FreeType(lib));
        free(data);
        return 0;
    }
    CHECK(FT_New_Memory_Face(lib, data, length, 0, &face));
    if (!strcmp(argv[1], "snapshot")) matrix(face);
    else if (!strcmp(argv[1], "bench") || !strncmp(argv[1], "bench:", 6)) {
        FT_UInt id = FT_Get_Char_Index(face, 'A');
        if (!id) id = 1;
        if (argv[1][5] == ':') id = (FT_UInt)strtoul(argv[1]+6, NULL, 10);
        bench(lib, face, id, 16, data, (size_t)length);
        bench(lib, face, id, 48, data, (size_t)length);
    } else return 2;
    CHECK(FT_Done_Face(face));
    CHECK(FT_Done_FreeType(lib));
    free(data);
    return fflush(stdout) || ferror(stdout);
}
