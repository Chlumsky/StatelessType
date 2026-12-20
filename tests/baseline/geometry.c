/* Independent font-to-path and font-to-pixel comparison. Both sides
   produce identical records, including all path commands. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define OK(call) do { int rc_ = (call); if (rc_) { \
    fprintf(stderr, "%s returned %d\n", #call, rc_); exit(1); } } while (0)

static void bitmap(int left, int top, unsigned width, unsigned height,
                   const unsigned char *data, size_t stride)
{
    printf("tile %d %d %u %u\n", left, top, width, height);
    for (unsigned y = 0; y < height && width; ++y) {
        printf("row %u ", y);
        for (unsigned x = 0; x < width; ++x) printf("%02x", data[y * stride + x]);
        putchar('\n');
    }
}

static const unsigned chars[] = {32, 65, 103, 0xc5, 0xe9, 0xfc, 0x1e69, 0x301, 0x410, 0x3a9};
static const int sizes[] = {0, 9 * 64, 16 * 64 + 32, 32 * 64};
static int32_t setting(int32_t lo, int32_t hi, int variant)
{
    if (variant == 1) return lo;
    if (variant == 2) return hi;
    return (int32_t)(lo + ((int64_t)hi - lo) * 7 / 11);
}

#ifdef STT_COMPARE_API
#include <statelesstype.h>

static int emit(void *user, stt_verb op, const stt_point *p)
{
    (void)user;
    unsigned n = op == STT_CLOSE ? 0 : op == STT_CUBIC ? 3 : op == STT_QUAD ? 2 : 1;
    putchar("MLQCZ"[op]);
    for (unsigned i = 0; i < n; ++i) printf(" %d %d", p[i].x, p[i].y);
    putchar('\n');
    return 1;
}

int geometry(const unsigned char *data, long bytes, int hint, int variant, int autofit)
{
    const stt_face *face;
    stt_bytes table, file = {data, (size_t)bytes};
    OK(stt_face_create(file, 0, &face));
    if (stt_table(face, STT_TAG('g','l','y','f'), &table) &&
         stt_table(face, STT_TAG('C','F','F',' '), &table) &&
         stt_table(face, STT_TAG('C','F','F','2'), &table)) {
        stt_face_destroy(face);
        return 0;
    }
    size_t axes = variant ? stt_axis_count(face) : 0;
    if (variant && !axes) {
        stt_face_destroy(face);
        return 0;
    }
    stt_axis_value *values = axes ? calloc(axes, sizeof(*values)) : NULL;
    if (axes && !values) exit(1);
    for (size_t i = 0; i < axes; ++i) {
        stt_axis a;
        OK(stt_axis_at(face, i, &a));
        values[i] = (stt_axis_value){a.tag, setting(a.minimum, a.maximum, variant)};
    }
    stt_memory work = {0};
    unsigned count = stt_glyph_count(face);
    for (unsigned s = hint ? 1 : 0; s < sizeof(sizes)/sizeof(*sizes); ++s) {
        const stt_font *font = NULL;
        const stt_target targets[] = { STT_GRAY, STT_GRAY, STT_MONO, STT_LCD_H, STT_LCD_V, STT_LIGHT };
        stt_font_config cfg = { .ppem_y = sizes[s], .hint = autofit == 1 ? STT_HINT_AUTO : hint ? STT_HINT_NATIVE : STT_HINT_NONE,
                                .target = targets[hint], .cff_stem_darkening = autofit == 2, .axes = values, .axis_count = axes };
        if (!s) cfg = stt_design_config(values, axes);
        OK(stt_font_create(face, cfg, &font));
        if (s && variant) {
            stt_line_metrics lines;
            OK(stt_font_metrics(font, &lines));
            printf("lines %d %d %d\n", lines.ascender, lines.descender, lines.line_height);
        }
        work.bytes = stt_font_scratch_bytes(font);
        work.data = realloc(work.data, work.bytes);
        if (!work.data) exit(1);
        for (unsigned i = 0; i < 128 + sizeof(chars)/sizeof(*chars); ++i) {
            unsigned id = i < 128 ? i * (count < 128 ? 1 : count / 128)
                                  : stt_glyph_index(face, chars[i - 128]);
            if (id >= count) continue;
            printf("case gid=%u ppem26_6=%d\n", id, sizes[s]);
            const stt_glyph *g;
            if (!s) {
                OK(stt_glyph_prepare_design(font, id, work, &g));
                printf("advance %d\n", stt_glyph_metrics(g).advance_x);
                OK(stt_glyph_outline(g, emit, NULL));
                continue;
            }
            OK(stt_glyph_prepare(font, id, work, &g));
            stt_metrics m = stt_glyph_metrics(g);
            printf("metrics %d %d %d %d\n", m.advance_x, m.advance_y, m.bearing_x, m.bearing_y);
            OK(stt_glyph_outline(g, emit, NULL));
            stt_bounds b;
            stt_offset d = {-17, 31};
            OK(stt_glyph_bitmap_bounds(g, d, &b));
            size_t n = stt_glyph_raster_scratch_bytes(g);
            stt_memory scratch = {malloc(n), n};
            stt_bitmap dst = {malloc(b.rows * b.row_bytes), b.rows * b.row_bytes, b.row_bytes};
            OK(stt_glyph_rasterize(g, d, scratch, dst));
            bitmap(b.left, b.top, (unsigned)b.row_bytes, (unsigned)b.rows, dst.data, dst.stride);
            free(scratch.data);
            free(dst.data);
        }
        stt_font_destroy(font);
    }
    free(values);
    free(work.data);
    stt_face_destroy(face);
    return 0;
}
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include FT_SIZES_H
#include FT_MODULE_H
#include FT_MULTIPLE_MASTERS_H

/* FT_Outline_Decompose emits a final straight line to the contour's
   start. Hold the last line to normalize just that edge into CLOSE. */
typedef struct { int open, pending; FT_Vector point; } sink;

static void finish(sink *s)
{
    if (s->open) puts("Z");
    s->pending = 0;
}

static void flush_line(sink *s)
{
    if (s->pending) printf("L %ld %ld\n", s->point.x, s->point.y);
    s->pending = 0;
}

static int move_to(const FT_Vector *p, void *ctx)
{
    sink *s = ctx;
    finish(s);
    s->open = 1;
    printf("M %ld %ld\n", p->x, p->y);
    return 0;
}

static int line_to(const FT_Vector *p, void *ctx)
{
    sink *s = ctx;
    flush_line(s);
    s->pending = 1;
    s->point = *p;
    return 0;
}

static int quad_to(const FT_Vector *a, const FT_Vector *b, void *ctx)
{
    flush_line(ctx);
    printf("Q %ld %ld %ld %ld\n", a->x, a->y, b->x, b->y);
    return 0;
}

static int has_table(FT_Face face, FT_ULong tag)
{
    /* Zero starts a length query. Reusing the length of a previous table
       would instead ask FreeType to read data into the null buffer. */
    FT_ULong length = 0;
    return !FT_Load_Sfnt_Table(face, tag, 0, NULL, &length);
}

static int cubic_to(const FT_Vector *a, const FT_Vector *b, const FT_Vector *c, void *ctx)
{
    flush_line(ctx);
    printf("C %ld %ld %ld %ld %ld %ld\n", a->x, a->y, b->x, b->y, c->x, c->y);
    return 0;
}

int geometry(const unsigned char *data, long bytes, int hint, int variant, int autofit)
{
    FT_Library lib;
    FT_Face face;
    OK(FT_Init_FreeType(&lib));
    if (autofit == 2) {
        FT_Bool off = 0;
        OK(FT_Property_Set(lib,"cff","no-stem-darkening",&off));
    }
    OK(FT_New_Memory_Face(lib, data, bytes, 0, &face));
    if (!has_table(face, FT_MAKE_TAG('g','l','y','f')) &&
         !has_table(face, FT_MAKE_TAG('C','F','F',' ')) &&
         !has_table(face, FT_MAKE_TAG('C','F','F','2')))
        goto done;
    if (variant) {
        if (!FT_HAS_MULTIPLE_MASTERS(face)) goto done;
        FT_MM_Var *mm;
        OK(FT_Get_MM_Var(face, &mm));
        FT_Fixed *values = calloc(mm->num_axis, sizeof(*values));
        if (!values) exit(1);
        for (unsigned i = 0; i < mm->num_axis; ++i)
            values[i] = setting(mm->axis[i].minimum, mm->axis[i].maximum, variant);
        OK(FT_Set_Var_Design_Coordinates(face, mm->num_axis, values));
        free(values);
        FT_Done_MM_Var(lib, mm);
    }
    unsigned count = (unsigned)face->num_glyphs;
    FT_Outline_Funcs funcs = { move_to, line_to, quad_to, cubic_to, 0, 0 };
    for (unsigned s = hint ? 1 : 0; s < sizeof(sizes)/sizeof(*sizes); ++s) {
        if (s) OK(FT_Set_Char_Size(face, 0, sizes[s], 72, 72));
        if (s && variant) printf("lines %ld %ld %ld\n", face->size->metrics.ascender,
                                 face->size->metrics.descender, face->size->metrics.height);
        for (unsigned i = 0; i < 128 + sizeof(chars)/sizeof(*chars); ++i) {
            unsigned id = i < 128 ? i * (count < 128 ? 1 : count / 128)
                                  : FT_Get_Char_Index(face, chars[i - 128]);
            if (id >= count) continue;
            printf("case gid=%u ppem26_6=%d\n", id, sizes[s]);
            /* An immutable font corresponds to a freshly initialized
               size. Isolate VM state between reference glyphs. */
            FT_Size previous = face->size, isolated = NULL;
            if (hint) {
                OK(FT_New_Size(face, &isolated));
                OK(FT_Activate_Size(isolated));
                OK(FT_Set_Char_Size(face, 0, sizes[s], 72, 72));
            }
            /* Tricky fonts require both flags to disable native hinting. */
            const FT_Render_Mode modes[] = { FT_RENDER_MODE_NORMAL, FT_RENDER_MODE_NORMAL,
                FT_RENDER_MODE_MONO, FT_RENDER_MODE_LCD, FT_RENDER_MODE_LCD_V, FT_RENDER_MODE_LIGHT };
            FT_Int32 flags = hint ? FT_LOAD_TARGET_(modes[hint]) : FT_LOAD_NO_HINTING;
            OK(FT_Load_Glyph(face, id, flags | (autofit == 1 ? FT_LOAD_FORCE_AUTOHINT : FT_LOAD_NO_AUTOHINT) | FT_LOAD_NO_BITMAP |
                             (s ? 0 : FT_LOAD_NO_SCALE)));
            FT_GlyphSlot slot = face->glyph;
            if (!s) printf("advance %ld\n", slot->advance.x);
            if (s) printf("metrics %ld %ld %ld %ld\n", slot->advance.x, slot->advance.y,
                          slot->metrics.horiBearingX, slot->metrics.horiBearingY);
            sink state = {0};
            OK(FT_Outline_Decompose(&slot->outline, &funcs, &state));
            finish(&state);
            if (s) {
                /* An inactive VARC record leaves format NONE. Compare its
                   metrics and the target's standard empty-outline raster. */
                if (slot->format == FT_GLYPH_FORMAT_NONE && !slot->outline.n_points)
                    slot->format = FT_GLYPH_FORMAT_OUTLINE;
                FT_Outline_Translate(&slot->outline, -17, 31);
                OK(FT_Render_Glyph(slot, modes[hint]));
                unsigned row_bytes = hint == 2 ? (slot->bitmap.width + 7) / 8 : slot->bitmap.width;
                bitmap(slot->bitmap_left, slot->bitmap_top, row_bytes,
                       slot->bitmap.rows, slot->bitmap.buffer, (size_t)slot->bitmap.pitch);
            }
            if (isolated) {
                OK(FT_Activate_Size(previous));
                OK(FT_Done_Size(isolated));
            }
        }
    }
done:
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return 0;
}
#endif
