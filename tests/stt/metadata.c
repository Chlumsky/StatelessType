#include <statelesstype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_TABLES_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

static unsigned word(const unsigned char *p) { return p[0]*256u + p[1]; }

static int compare_names(const stt_face *face, FT_Face ft)
{
    size_t n = stt_name_count(face);
    stt_name name;
    CHECK(stt_name_at(face, n, &name) == STT_NOT_FOUND);
    CHECK(n == FT_Get_Sfnt_Name_Count(ft));
    for (unsigned i = 0; i < n; ++i) {
        FT_SfntName ref;
        CHECK(!stt_name_at(face, i, &name) && !FT_Get_Sfnt_Name(ft, i, &ref));
        CHECK(name.platform_id == ref.platform_id && name.encoding_id == ref.encoding_id);
        CHECK(name.language_id == ref.language_id && name.name_id == ref.name_id);
        CHECK(name.text.bytes == ref.string_len && !memcmp(name.text.data, ref.string, ref.string_len));
    }
    return 0;
}

static int compare_metrics(const stt_face *face, FT_Face ft, int vertical, unsigned count)
{
    FT_ULong length = 0;
    FT_ULong tag = vertical ? STT_TAG('v','m','t','x') : STT_TAG('h','m','t','x');
    CHECK(count && !FT_Load_Sfnt_Table(ft, tag, 0, NULL, &length));
    unsigned char *data = malloc(length);
    CHECK(data && !FT_Load_Sfnt_Table(ft, tag, 0, data, &length));
    unsigned pos = 0, advance = 0;
    stt_design_metrics m;
    for (unsigned id = 0; id < stt_glyph_count(face); ++id) {
        if (id < count) {
            CHECK(pos + 2 <= length);
            advance = word(data + pos);
            pos += 2;
        }
        CHECK(pos + 2 <= length);
        int bearing = (int16_t)word(data + pos);
        pos += 2;
        CHECK(!stt_glyph_design_metrics(face, id, &m));
        CHECK((vertical ? m.advance_height : m.advance_width) == (int)advance);
        CHECK((vertical ? m.top_bearing : m.left_bearing) == bearing);
    }
    CHECK(stt_glyph_design_metrics(face, stt_glyph_count(face), &m) == STT_BAD_GLYPH);
    free(data);
    return 0;
}

static int compare_pair(const stt_face *face, const stt_font *font, FT_Face ft, unsigned a, unsigned b)
{
    FT_Vector ref;
    int32_t units;
    CHECK(!stt_design_kerning(face, a, b, &units));
    CHECK(!FT_Get_Kerning(ft, a, b, FT_KERNING_UNSCALED, &ref) && ref.x == units);
    for (int i = 0; i < 2; ++i) {
        stt_px px;
        CHECK(!stt_kerning(font, a, b, i ? STT_KERN_UNFITTED : STT_KERN_DEFAULT, &px));
        CHECK(!FT_Get_Kerning(ft, a, b, i ? FT_KERNING_UNFITTED : FT_KERNING_DEFAULT, &ref));
        CHECK(ref.x == px);
    }
    return 0;
}

static int compare(FT_Library lib, const char *path)
{
    FILE *file = fopen(path, "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long length = ftell(file);
    CHECK(length > 0 && !fseek(file, 0, SEEK_SET));
    unsigned char *data = malloc(length);
    CHECK(data && fread(data, 1, length, file) == (size_t)length);
    fclose(file);
    FT_Face ft;
    const stt_face *face;
    CHECK(!FT_New_Memory_Face(lib, data, length, 0, &ft));
    CHECK(!stt_face_create((stt_bytes){data,length}, 0, &face));
    stt_face_info info;
    CHECK(!stt_face_properties(face, &info));
    CHECK(info.face_count == ft->num_faces && info.has_kerning == !!FT_HAS_KERNING(ft));
    CHECK(info.x_min == ft->bbox.xMin && info.y_min == ft->bbox.yMin &&
          info.x_max == ft->bbox.xMax && info.y_max == ft->bbox.yMax);
    CHECK(info.ascender == ft->ascender && info.descender == ft->descender && info.line_height == ft->height);
    CHECK(info.max_advance == ft->max_advance_width);
    CHECK(info.italic == !!(ft->style_flags & FT_STYLE_FLAG_ITALIC));
    CHECK(info.bold == !!(ft->style_flags & FT_STYLE_FLAG_BOLD));
    CHECK(info.fixed_pitch == !!FT_IS_FIXED_WIDTH(ft));
    TT_OS2 *os = FT_Get_Sfnt_Table(ft, ft_sfnt_os2);
    if (os && os->version != 0xffff) {
        CHECK(os->usWeightClass == info.weight_class && os->usWidthClass == info.width_class);
        CHECK(os->yStrikeoutSize == info.strikeout_thickness && os->yStrikeoutPosition == info.strikeout_position);
        if (os->version >= 2) CHECK(os->sxHeight == info.x_height && os->sCapHeight == info.cap_height);
    }
    TT_Postscript *post = FT_Get_Sfnt_Table(ft, ft_sfnt_post);
    if (post) {
        CHECK(post->italicAngle == info.italic_angle && post->underlinePosition == info.underline_position);
        CHECK(post->underlineThickness == info.underline_thickness);
    }
    CHECK(!compare_names(face, ft));
    TT_HoriHeader *h = FT_Get_Sfnt_Table(ft, ft_sfnt_hhea);
    TT_VertHeader *v = FT_Get_Sfnt_Table(ft, ft_sfnt_vhea);
    CHECK(h && !compare_metrics(face, ft, 0, h->number_Of_HMetrics));
    CHECK(info.has_vertical_metrics == !!v);
    if (v) CHECK(!compare_metrics(face, ft, 1, v->number_Of_VMetrics));

    unsigned n = stt_glyph_count(face), pairs = 0;
    int32_t units;
    CHECK(stt_design_kerning(face, 0, n, &units) == STT_BAD_GLYPH);
    if (!strcmp(path, "outlines.ttf")) {
        CHECK(info.has_kerning);
        CHECK(!stt_design_kerning(face, 1, 2, &units) && units == -89);
        CHECK(!stt_design_kerning(face, 2, 1, &units) && units == 25);
    }
    const int sizes[] = {9*64, 16*64+32, 24*64, 25*64, 48*64};
    for (unsigned k = 0; k < sizeof(sizes)/sizeof(*sizes); ++k) {
        const stt_font *font;
        stt_font_config cfg = {.ppem_x=sizes[k], .ppem_y=19*64, .hint=STT_HINT_NONE};
        CHECK(!FT_Set_Char_Size(ft, sizes[k], 19*64, 72, 72));
        CHECK(!stt_font_create(face, cfg, &font));
        for (unsigned i = 0; i < 95 && i < n; ++i)
            for (unsigned j = 0; j < 95 && j < n; ++j) {
                unsigned a = n > 95 ? FT_Get_Char_Index(ft, 32+i) : i;
                unsigned b = n > 95 ? FT_Get_Char_Index(ft, 32+j) : j;
                CHECK(!compare_pair(face, font, ft, a, b));
                ++pairs;
            }
        stt_font_destroy(font);
    }
    printf("%s: %u glyphs, %u names, %u pair/size cases\n",path,n,(unsigned)stt_name_count(face),pairs);
    stt_face_destroy(face);
    FT_Done_Face(ft);
    free(data);
    return 0;
}

int main(int argc, char **argv)
{
    FT_Library lib;
    CHECK(argc >= 2 && !FT_Init_FreeType(&lib));
    for (int i = 1; i < argc; ++i) {
        if (compare(lib, argv[i])) {
            fprintf(stderr, "failed on %s\n", argv[i]);
            return 1;
        }
    }
    FT_Done_FreeType(lib);
    return 0;
}
