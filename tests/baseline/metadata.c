/* Compile one implementation per process. Compare all mapped Unicode
   scalar values and line metrics at both integer and fractional PPEM. */
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

static const int ppem[] = { 9 * 64, 16 * 64 + 32, 32 * 64 };

#ifdef STT_COMPARE_API
#include <statelesstype.h>
#define REQUIRE(call) do { stt_status rc = (call); if (rc) { \
    fprintf(stderr, "%s returned %d\n", #call, rc); return 1; } } while (0)

int metadata(const unsigned char *data, long bytes)
{
    const stt_face *face;
    stt_bytes file = { data, (size_t)bytes };
    REQUIRE(stt_face_create(file, 0, &face));
    printf("face %u %u\n", stt_glyph_count(face), stt_units_per_em(face));
    for (size_t i = 0; i < stt_axis_count(face); ++i) {
        stt_axis axis;
        REQUIRE(stt_axis_at(face, i, &axis));
        printf("axis %u %d %d %d\n", axis.tag, axis.minimum, axis.default_value, axis.maximum);
    }
    for (size_t i = 0; i < sizeof(ppem) / sizeof(*ppem); ++i) {
        const stt_font *font;
        stt_font_config cfg = { .ppem_y = ppem[i] };
        stt_line_metrics m;
        REQUIRE(stt_font_create(face, cfg, &font));
        REQUIRE(stt_font_metrics(font, &m));
        printf("lines %d %d %d %d\n", ppem[i], m.ascender, m.descender, m.line_height);
        stt_font_destroy(font);
    }
    for (uint32_t cp = 0; cp <= 0x10ffff; ++cp) {
        uint32_t gid = stt_glyph_index(face, cp);
        if (gid) printf("map %u %u\n", cp, gid);
    }
    stt_face_destroy(face);
    return 0;
}
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#define REQUIRE(call) do { if ((call)) return 1; } while (0)

int metadata(const unsigned char *data, long bytes)
{
    FT_Library lib;
    FT_Face face;
    REQUIRE(FT_Init_FreeType(&lib));
    REQUIRE(FT_New_Memory_Face(lib, data, bytes, 0, &face));
    printf("face %ld %u\n", face->num_glyphs, face->units_per_EM);
    if (FT_HAS_MULTIPLE_MASTERS(face)) {
        FT_MM_Var *mm;
        REQUIRE(FT_Get_MM_Var(face, &mm));
        for (FT_UInt i = 0; i < mm->num_axis; ++i) {
            FT_Var_Axis a = mm->axis[i];
            printf("axis %lu %ld %ld %ld\n", a.tag, a.minimum, a.def, a.maximum);
        }
        FT_Done_MM_Var(lib, mm);
    }
    for (size_t i = 0; i < sizeof(ppem) / sizeof(*ppem); ++i) {
        REQUIRE(FT_Set_Char_Size(face, 0, ppem[i], 72, 72));
        FT_Size_Metrics m = face->size->metrics;
        printf("lines %d %ld %ld %ld\n", ppem[i], m.ascender, m.descender, m.height);
    }
    if (!FT_Select_Charmap(face, FT_ENCODING_UNICODE)) {
        for (uint32_t cp = 0; cp <= 0x10ffff; ++cp) {
            if (cp >= 0xd800 && cp <= 0xdfff) continue;
            FT_UInt gid = FT_Get_Char_Index(face, cp);
            if (gid) printf("map %u %u\n", cp, gid);
        }
    }
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return 0;
}
#endif
