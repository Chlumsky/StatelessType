/* A shaped run is supplied on stdin. The two processes consume identical
   positions, then independently place and render each tile. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#ifdef STT_COMPARE_API
#include <statelesstype.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_LCD_FILTER_H
#endif

#define TRY(expr) do { int rc = (expr); if (rc) { \
    fprintf(stderr, "%s returned %d\n", #expr, rc); exit(1); } } while (0)

typedef struct { unsigned id; int x, y; } item;
double probe_now(void);

int shaped(const unsigned char *data, long bytes, int timing)
{
    int scale, count, weight, lcd;
    if (scanf("%d%d%d%d", &scale, &weight, &count, &lcd) != 4 || count < 1 || count > 4096) return 1;
    int autofit = lcd < 0;
    if (autofit) lcd = 0;
    item *run = calloc(count, sizeof(*run));
    if (!run) return 1;
    for (int i = 0; i < count; ++i)
        if (scanf("%u%d%d", &run[i].id, &run[i].x, &run[i].y) != 3) return 1;
#ifdef STT_COMPARE_API
    const stt_face *face;
    TRY(stt_face_create((stt_bytes){data, (size_t)bytes}, 0, &face));
    stt_axis_value axis = {STT_TAG('w','g','h','t'), weight * 65536};
#else
    FT_Library lib;
    FT_Face face;
    TRY(FT_Init_FreeType(&lib));
    TRY(FT_New_Memory_Face(lib, data, bytes, 0, &face));
    if (weight) {
        FT_MM_Var *mm;
        TRY(FT_Get_MM_Var(face, &mm));
        FT_Fixed *axes = calloc(mm->num_axis, sizeof(*axes));
        if (!axes) return 1;
        for (unsigned i = 0; i < mm->num_axis; ++i)
            axes[i] = mm->axis[i].tag == FT_MAKE_TAG('w','g','h','t') ? weight * 65536 : mm->axis[i].def;
        TRY(FT_Set_Var_Design_Coordinates(face, mm->num_axis, axes));
        free(axes);
        FT_Done_MM_Var(lib, mm);
    }
    TRY(FT_Set_Char_Size(face, 0, scale, 72, 72));
#endif
    unsigned char weights[5] = {8, 77, 86, 77, 8};
    if (lcd == 3) { weights[0] = weights[4] = 0; weights[1] = weights[3] = 85; }
    if (lcd == 4) memset(weights, 0, sizeof(weights));
#ifdef STT_COMPARE_API
    stt_lcd_config options = { .method = lcd == 1 ? STT_LCD_HARMONY : STT_LCD_FIR,
                                .samples = {{-13,5},{2,-8},{19,3}} };
    memcpy(options.weights, weights, sizeof(weights));
#else
    FT_Vector samples[3] = {{-13,5},{2,-8},{19,3}};
    if (lcd == 1) TRY(FT_Library_SetLcdGeometry(lib, samples));
    if (lcd >= 2) TRY(FT_Library_SetLcdFilterWeights(lib, weights));
#endif
    for (int mode = lcd ? 3 : 0; mode < 5; ++mode) {
#ifdef STT_COMPARE_API
        const stt_font *font;
        stt_font_config cfg = {.ppem_y = scale, .hint = autofit ? STT_HINT_AUTO : STT_HINT_NATIVE,
            .target = (stt_target)mode, .axes = &axis, .axis_count = weight ? 1 : 0};
        TRY(stt_font_create(face, cfg, &font));
        stt_memory work = {NULL, stt_font_scratch_bytes(font)}, raster = {0};
        work.data = malloc(work.bytes);
        stt_bitmap dst = {0};
        if (!work.data) return 1;
#endif
        int iterations = 1;
        for (int trial = -1; trial < (timing ? 7 : 0); ++trial) {
            double begin = probe_now();
            for (int j = 0; j < iterations; ++j) for (int i = 0; i < count; ++i) {
                item g = run[i];
                int dx = g.x % 64, dy = g.y % 64;
#ifdef STT_COMPARE_API
                const stt_glyph *glyph;
                TRY(stt_glyph_prepare(font, g.id, work, &glyph));
                stt_bounds b;
                stt_offset d = {dx, dy};
                TRY(lcd ? stt_glyph_lcd_bounds(glyph, d, &options, &b) : stt_glyph_bitmap_bounds(glyph, d, &b));
                size_t n = stt_glyph_raster_scratch_bytes(glyph);
                if (raster.bytes < n) {
                    raster.data = realloc(raster.data, n);
                    raster.bytes = n;
                    if (!raster.data) return 1;
                }
                dst.stride = b.row_bytes;
                if (dst.bytes < b.rows * dst.stride) {
                    dst.bytes = b.rows * dst.stride;
                    dst.data = realloc(dst.data, dst.bytes);
                    if (!dst.data) return 1;
                }
                TRY(lcd ? stt_glyph_lcd_rasterize(glyph, d, &options, raster, dst) : stt_glyph_rasterize(glyph, d, raster, dst));
                int left = b.left, top = b.top;
                size_t rows = b.rows, width = b.row_bytes, pitch = dst.stride;
                unsigned char *pixels = dst.data;
#else
                FT_Vector delta = {dx, dy};
                FT_Set_Transform(face, NULL, &delta);
                TRY(FT_Load_Glyph(face, g.id, FT_LOAD_NO_BITMAP | (autofit ? FT_LOAD_FORCE_AUTOHINT : FT_LOAD_NO_AUTOHINT) | FT_LOAD_TARGET_(mode)));
                TRY(FT_Render_Glyph(face->glyph, (FT_Render_Mode)mode));
                FT_Bitmap b = face->glyph->bitmap;
                int left = face->glyph->bitmap_left, top = face->glyph->bitmap_top;
                size_t rows = b.rows, width = mode == FT_RENDER_MODE_MONO ? (b.width+7)/8 : b.width;
                size_t pitch = b.pitch;
                unsigned char *pixels = b.buffer;
#endif
                if (!timing) {
                    printf("case mode=%d index=%d gid=%u at=%d,%d bytes=%zu rows=%zu\n",
                        mode, i, g.id, g.x / 64 + left, g.y / 64 + top, width, rows);
                    for (size_t y = 0; y < rows && width; ++y) {
                        printf("row %u ", (unsigned)y);
                        for (size_t x = 0; x < width; ++x) printf("%02x", pixels[y*pitch+x]);
                        puts("");
                    }
                }
            }
            double elapsed = probe_now() - begin;
            if (trial < 0) {
                double reps = 0.008 / (elapsed > 0 ? elapsed : 0.001);
                iterations = reps < 2 ? 2 : reps > 10000 ? 10000 : (int)reps;
            } else printf("%d %.3f\n", mode, elapsed * 1e9 / (count * iterations));
        }
#ifdef STT_COMPARE_API
        free(work.data);
        free(raster.data);
        free(dst.data);
        stt_font_destroy(font);
#endif
    }
#ifdef STT_COMPARE_API
    stt_face_destroy(face);
#else
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
#endif
    free(run);
    return 0;
}
