/* Fonts with one defect or rarity each. A damaged table must not cost more
   than in FreeType: same faces, mappings, outlines, metrics and errors. */
#include <statelesstype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_SIZES_H
#include FT_TRUETYPE_TABLES_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct { long *values; size_t used, capacity; int open, line; FT_Vector end; } path;

static void put(path *p, long value)
{
    if (p->used == p->capacity) {
        p->capacity = p->capacity ? 2 * p->capacity : 1024;
        p->values = realloc(p->values, p->capacity * sizeof(long));
        if (!p->values) exit(1);
    }
    p->values[p->used++] = value;
}

static int record(void *ctx, stt_verb op, const stt_point *points)
{
    unsigned n = op == STT_CLOSE ? 0 : op == STT_CUBIC ? 3 : op == STT_QUAD ? 2 : 1;
    put(ctx, op);
    for (unsigned i = 0; i < n; ++i) {
        put(ctx, points[i].x);
        put(ctx, points[i].y);
    }
    return 1;
}

/* FreeType ends a contour with a line to its start, which CLOSE implies. */
static void flush(path *p)
{
    if (p->line) {
        put(p, STT_LINE);
        put(p, p->end.x);
        put(p, p->end.y);
    }
    p->line = 0;
}

static void finish(path *p)
{
    if (p->open) put(p, STT_CLOSE);
    p->open = p->line = 0;
}

static void segment(path *p, stt_verb op, unsigned n, const FT_Vector **v)
{
    if (op == STT_MOVE) finish(p);
    else flush(p);
    p->open = 1;
    if (op == STT_LINE) {
        p->line = 1;
        p->end = *v[0];
        return;
    }
    put(p, op);
    for (unsigned i = 0; i < n; ++i) {
        put(p, v[i]->x);
        put(p, v[i]->y);
    }
}

static int move_to(const FT_Vector *a, void *p) { segment(p, STT_MOVE, 1, &a); return 0; }
static int line_to(const FT_Vector *a, void *p) { segment(p, STT_LINE, 1, &a); return 0; }

static int quad_to(const FT_Vector *a, const FT_Vector *b, void *p)
{
    const FT_Vector *v[] = {a, b};
    segment(p, STT_QUAD, 2, v);
    return 0;
}

static int cubic_to(const FT_Vector *a, const FT_Vector *b, const FT_Vector *c, void *p)
{
    const FT_Vector *v[] = {a, b, c};
    segment(p, STT_CUBIC, 3, v);
    return 0;
}

static stt_status prepare(const stt_font *font, unsigned id, int design, stt_memory *work,
                          const stt_glyph **g)
{
    if (!work->data) {
        work->bytes = stt_font_scratch_bytes(font);
        work->data = malloc(work->bytes);
    }
    for (;;) {
        if (!work->data) exit(1);
        stt_status rc = design ? stt_glyph_prepare_design(font, id, *work, g)
                               : stt_glyph_prepare(font, id, *work, g);
        if (rc != STT_SCRATCH_FULL || work->bytes > 1u << 24) return rc;
        free(work->data);
        work->bytes *= 2;
        work->data = malloc(work->bytes);
    }
}

/* Compare all glyphs at one configuration, including which ones fail.
   With HarfBuzz the reference auto-fitter classifies glyphs differently,
   so only compare its outlines to a build that excludes it. */
static int compare(const stt_font *font, FT_Face ft, int design, FT_Int32 flags)
{
#ifdef STT_COMPARE_AUTO
    const int outlines = 1;
#else
    const int outlines = !(flags & FT_LOAD_FORCE_AUTOHINT);
#endif
    static path a, b;
    const FT_Outline_Funcs funcs = {move_to, line_to, quad_to, cubic_to, 0, 0};
    stt_memory work = {0};
    for (unsigned id = 0; id < (unsigned)ft->num_glyphs; ++id) {
        const stt_glyph *g;
        stt_status rc = prepare(font, id, design, &work, &g);
        FT_Error error = FT_Load_Glyph(ft, id, flags | FT_LOAD_NO_BITMAP);
        if (!rc != !error) {
            fprintf(stderr, "glyph %u: status %d, FreeType %d\n", id, rc, error);
            return 1;
        }
        if (rc || !outlines) continue;
        if (stt_glyph_metrics(g).advance_x != ft->glyph->advance.x) {
            fprintf(stderr, "glyph %u: advance %d, FreeType %ld\n", id,
                    stt_glyph_metrics(g).advance_x, (long)ft->glyph->advance.x);
            return 1;
        }
        a.used = b.used = 0;
        CHECK(!stt_glyph_outline(g, record, &a));
        CHECK(!ft->glyph->outline.n_points ||
              !FT_Outline_Decompose(&ft->glyph->outline, &funcs, &b));
        finish(&b);
        if (a.used != b.used || (a.used && memcmp(a.values, b.values, a.used * sizeof(long)))) {
            fprintf(stderr, "glyph %u: outline mismatch\n", id);
            return 1;
        }
    }
    free(work.data);
    return 0;
}

/* FreeType centers the underline position. STT returns the top edge. */
static int design_metrics(const stt_font *font, FT_Face ft)
{
    stt_face_info info;
    CHECK(!stt_font_design_properties(font, &info));
    CHECK(info.ascender == ft->ascender && info.descender == ft->descender);
    CHECK(info.line_height == ft->height);
    CHECK(info.underline_thickness == ft->underline_thickness);
    CHECK((FT_Short)(info.underline_position - info.underline_thickness / 2) == ft->underline_position);
    const TT_Postscript *post = FT_Get_Sfnt_Table(ft, FT_SFNT_POST);
    if (post) CHECK(info.underline_position == post->underlinePosition);
    const TT_OS2 *os2 = FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
    if (os2 && os2->version >= 2) {
        CHECK(info.strikeout_position == os2->yStrikeoutPosition);
        CHECK(info.strikeout_thickness == os2->yStrikeoutSize);
        CHECK(info.x_height == os2->sxHeight && info.cap_height == os2->sCapHeight);
    }
    return 0;
}

/* Reopen the reference per design to isolate MVAR and interpreter state. */
static int check(FT_Library lib, const char *name, stt_bytes file)
{
    const stt_face *face;
    FT_Face ft;
    CHECK(!FT_New_Memory_Face(lib, file.data, (FT_Long)file.bytes, 0, &ft));
    stt_status rc = stt_face_create(file, 0, &face);
    if (rc) {
        fprintf(stderr, "face status %d\n", rc);
        return 1;
    }
    CHECK(stt_glyph_count(face) == (unsigned)ft->num_glyphs);
    int mapped = ft->charmap && ft->charmap->encoding == FT_ENCODING_UNICODE;
    for (unsigned cp = 0; cp < 0x11000; ++cp)
        if (cp < 0xd800 || cp > 0xdfff)
            CHECK(stt_glyph_index(face, cp) == (mapped ? FT_Get_Char_Index(ft, cp) : 0));

    size_t axes = stt_axis_count(face);
    FT_MM_Var *mm = NULL;
    CHECK(!FT_HAS_MULTIPLE_MASTERS(ft) == !axes);
    if (axes) CHECK(!FT_Get_MM_Var(ft, &mm) && mm->num_axis == axes && axes <= 2);
    for (unsigned pass = 0; pass < (axes ? 4u : 1u); ++pass) {
        stt_axis_value values[2];
        FT_Fixed coords[2];
        for (unsigned i = 0; i < axes; ++i) {
            stt_axis axis;
            CHECK(!stt_axis_at(face, i, &axis));
            CHECK(axis.minimum == mm->axis[i].minimum && axis.maximum == mm->axis[i].maximum);
            int64_t low = axis.minimum, high = axis.maximum;
            /* Vary the second of two axes by a different amount. */
            coords[i] = (FT_Fixed)(pass == 0 ? axis.default_value : pass == 1 ? (i ? low : high)
                        : pass == 2 ? (i ? high : low) : low + (high - low) * (7 + (int)i) / 11);
            values[i] = (stt_axis_value){axis.tag, (stt_fixed)coords[i]};
        }
        FT_Face varied;
        CHECK(!FT_New_Memory_Face(lib, file.data, (FT_Long)file.bytes, 0, &varied));
        if (pass) CHECK(!FT_Set_Var_Design_Coordinates(varied, (FT_UInt)axes, coords));
        const stt_font *font;
        CHECK(!stt_font_create(face, stt_design_config(values, axes), &font));
        if (design_metrics(font, varied) ||
            compare(font, varied, 1, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING)) {
            fprintf(stderr, "%s pass %u: design\n", name, pass);
            return 1;
        }
        stt_font_destroy(font);
        static const struct { stt_px size; stt_hint hint; FT_Int32 flags; } modes[] = {
            {500, STT_HINT_NONE, FT_LOAD_NO_HINTING | FT_LOAD_NO_AUTOHINT},
            {500, STT_HINT_NATIVE, FT_LOAD_NO_AUTOHINT}, {1280, STT_HINT_NATIVE, FT_LOAD_NO_AUTOHINT},
            {1280, STT_HINT_AUTO, FT_LOAD_FORCE_AUTOHINT}
        };
        for (unsigned m = 0; m < sizeof(modes) / sizeof(*modes); ++m) {
            stt_font_config cfg = {.ppem_y = modes[m].size, .hint = modes[m].hint,
                                   .axes = values, .axis_count = axes};
            /* Every glyph gets the interpreter state of a new size. */
            FT_Size size;
            CHECK(!FT_New_Size(varied, &size) && !FT_Activate_Size(size));
            CHECK(!FT_Set_Char_Size(varied, 0, modes[m].size, 72, 72));
            rc = stt_font_create(face, cfg, &font);
            if (rc) {
                fprintf(stderr, "%s pass %u mode %u: font status %d\n", name, pass, m, rc);
                return 1;
            }
            stt_line_metrics lines;
            CHECK(!stt_font_metrics(font, &lines));
            CHECK(lines.ascender == varied->size->metrics.ascender &&
                  lines.descender == varied->size->metrics.descender &&
                  lines.line_height == varied->size->metrics.height);
            if (compare(font, varied, 0, modes[m].flags)) {
                fprintf(stderr, "%s pass %u mode %u\n", name, pass, m);
                return 1;
            }
            stt_font_destroy(font);
        }
        FT_Done_Face(varied);
    }
    if (mm) FT_Done_MM_Var(lib, mm);
    FT_Done_Face(ft);
    stt_face_destroy(face);
    return 0;
}

/* One setting drives all axes with a tag. A setting per axis is matched in
   file order, which allows reusing instance coordinates and settings. */
static int repeated_axes(stt_bytes file)
{
    const stt_tag wght = STT_TAG('w','g','h','t');
    const stt_axis_value one[] = {{wght, 900 << 16}}, same[] = {{wght, 900 << 16}, {wght, 900 << 16}};
    const stt_axis_value split[] = {{wght, 900 << 16}, {wght, 400 << 16}, {wght, 400 << 16}};
    const stt_axis_value unknown[] = {{wght, 900 << 16}, {STT_TAG('w','d','t','h'), 0}};
    const stt_face *face;
    const stt_font *fonts[3], *bad;
    stt_box boxes[3];
    CHECK(!stt_face_create(file, 0, &face) && stt_axis_count(face) == 2);
    CHECK(!stt_font_create(face, stt_design_config(one, 1), &fonts[0]));
    CHECK(!stt_font_create(face, stt_design_config(same, 2), &fonts[1]));
    CHECK(!stt_font_create(face, stt_design_config(split, 2), &fonts[2]));
    for (unsigned i = 0; i < 3; ++i) {
        stt_memory work = {0};
        const stt_glyph *g;
        CHECK(!prepare(fonts[i], 1, 1, &work, &g) && !stt_glyph_outline_bounds(g, &boxes[i]));
        free(work.data);
    }
    CHECK(!memcmp(&boxes[0], &boxes[1], sizeof(stt_box)));
    CHECK(memcmp(&boxes[0], &boxes[2], sizeof(stt_box)));
    stt_font_config settings = stt_font_settings(fonts[2]);
    CHECK(settings.axis_count == 2 && settings.axes[0].value == 900 << 16 &&
          settings.axes[1].value == 400 << 16);
    CHECK(!stt_font_create(face, settings, &bad));
    stt_font_destroy(bad);
    CHECK(stt_font_create(face, stt_design_config(split, 3), &bad) == STT_BAD_AXIS && !bad);
    CHECK(stt_font_create(face, stt_design_config(unknown, 2), &bad) == STT_BAD_AXIS && !bad);
    for (unsigned i = 0; i < 3; ++i) stt_font_destroy(fonts[i]);
    stt_face_destroy(face);
    return 0;
}

/* In-place setup reports exhaustion for a detailed reference glyph and
   succeeds with a larger block, like the other retry contracts. */
static int auto_setup(stt_bytes file)
{
    const stt_face *face;
    const stt_font *font;
    stt_layout layout;
    const stt_font_config cfg = {.ppem_y = 1280, .hint = STT_HINT_AUTO};
    CHECK(!stt_face_create(file, 0, &face) && !stt_font_layout(face, cfg, &layout));
    stt_memory mem = {malloc(8 * layout.bytes), layout.bytes};
    CHECK(mem.data && stt_font_init(face, cfg, mem, &font) == STT_SCRATCH_FULL && !font);
    mem.bytes *= 8;
    CHECK(!stt_font_init(face, cfg, mem, &font) && font);
    free(mem.data);
    CHECK(!stt_font_create(face, cfg, &font));
    stt_font_destroy(font);
    stt_face_destroy(face);
    return 0;
}

static int graphic_origin(FT_Library lib, stt_bytes file)
{
    /* At 12 PPEM a bearing of 250 units is 3 pixels. The box bottom of
       -170 units rounds down to -3. A duplicate keeps its own origin. */
    static const struct { unsigned id; int left, top; } cases[] = {{1, 1 + 3, -1 + 2 - 3}, {4, 1, 1}};
    const stt_face *face;
    FT_Face ft;
    CHECK(!stt_face_create(file, 0, &face) && stt_strike_count(face) == 1);
    CHECK(!FT_New_Memory_Face(lib, file.data, (FT_Long)file.bytes, 0, &ft));
#ifdef STT_COMPARE_PNG
    CHECK(!FT_Select_Size(ft, 0));
#endif
    for (unsigned i = 0; i < 2; ++i) {
        stt_strike_image image;
        CHECK(!stt_strike_lookup(face, 0, cases[i].id, &image));
#ifdef STT_COMPARE_PNG
        CHECK(!FT_Load_Glyph(ft, cases[i].id, FT_LOAD_COLOR));
        CHECK(image.left == ft->glyph->bitmap_left && image.top == ft->glyph->bitmap_top);
#endif
        CHECK(image.left == cases[i].left && image.top == cases[i].top);
    }
    FT_Done_Face(ft);
    stt_face_destroy(face);
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc == 2 || argc == 3);
    FT_Library lib;
    FILE *input = fopen(argv[1], "rb");
    CHECK(input && !FT_Init_FreeType(&lib));
    char name[33] = {0};
    unsigned char length[4];
    unsigned count = 0, failures = 0;
    while (fread(name, 1, 32, input) == 32) {
        CHECK(fread(length, 1, 4, input) == 4);
        size_t bytes = (size_t)length[0] << 24 | length[1] << 16 | length[2] << 8 | length[3];
        unsigned char *data = malloc(bytes);
        CHECK(data && fread(data, 1, bytes, input) == bytes);
        if (argc == 2 || !strcmp(argv[2], name)) {
            stt_bytes file = {data, bytes};
            /* FreeType treats every sbix font as bitmap-only. */
            int failed = !strcmp(name, "sbix-origin") ? graphic_origin(lib, file)
                                                      : check(lib, name, file);
            if (!strcmp(name, "axis-repeated")) failed |= repeated_axes(file);
            if (!strcmp(name, "auto-detailed")) failed |= auto_setup(file);
            if (failed) fprintf(stderr, "FAILED %s\n", name);
            failures += failed;
            ++count;
        }
        free(data);
    }
    fclose(input);
    FT_Done_FreeType(lib);
    printf("%u damaged fonts, %u failures\n", count, failures);
    return !count || failures;
}
