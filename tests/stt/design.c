/* Compare an immutable font to an independent FT_LOAD_NO_SCALE face. */
#include <statelesstype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include FT_MULTIPLE_MASTERS_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct { stt_verb op; stt_point points[3]; } command;
typedef struct { command *list; size_t capacity, used, cursor; stt_point start; } path_check;

static int record(void *ctx, stt_verb op, const stt_point *points)
{
    path_check *p = ctx;
    if (p->used == p->capacity) return 0;
    command *c = &p->list[p->used++];
    c->op = op;
    if (op != STT_CLOSE)
        memcpy(c->points,points,(op == STT_CUBIC ? 3 : op == STT_QUAD ? 2 : 1)*sizeof(*points));
    return 1;
}

static int differs(const FT_Vector *a, stt_point b)
{
    return a->x != b.x || a->y != b.y;
}

static int next(path_check *p, stt_verb op, const FT_Vector *a, const FT_Vector *b, const FT_Vector *c)
{
    if (p->cursor == p->used) return 1;
    command *cmd = &p->list[p->cursor++];
    if (cmd->op == STT_CLOSE) {
        /* FT emits a line to the contour origin or ends with a curve
           returning there. STT always ends the contour with CLOSE. */
        if (op == STT_LINE) return differs(a,p->start);
        if (op != STT_MOVE || p->cursor == p->used) return 1;
        cmd = &p->list[p->cursor++];
    }
    if (op == STT_MOVE) p->start = cmd->points[0];
    return op != cmd->op || differs(a,cmd->points[0]) ||
           (b && differs(b,cmd->points[1])) || (c && differs(c,cmd->points[2]));
}

static int move_to(const FT_Vector *a, void *p) { return next(p,STT_MOVE,a,NULL,NULL); }
static int line_to(const FT_Vector *a, void *p) { return next(p,STT_LINE,a,NULL,NULL); }
static int quad_to(const FT_Vector *a, const FT_Vector *b, void *p) { return next(p,STT_QUAD,a,b,NULL); }
static int cubic_to(const FT_Vector *a, const FT_Vector *b, const FT_Vector *c, void *p)
{
    return next(p,STT_CUBIC,a,b,c);
}

static int compare_path(const stt_glyph *glyph, FT_Outline *outline)
{
    FT_Outline_Funcs funcs = {move_to,line_to,quad_to,cubic_to,0,0};
    path_check p = {0};
    p.capacity = 1u + outline->n_points + 2u*outline->n_contours;
    p.list = calloc(p.capacity,sizeof(command));
    CHECK(p.list && !stt_glyph_outline(glyph,record,&p));
    CHECK(!FT_Outline_Decompose(outline,&funcs,&p));
    if (p.cursor < p.used && p.list[p.cursor].op == STT_CLOSE) ++p.cursor;
    CHECK(p.cursor == p.used);
    free(p.list);
    return 0;
}

static int compare(FT_Library lib, const char *path)
{
    FILE *file = fopen(path, "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long len = ftell(file);
    rewind(file);
    unsigned char *data = malloc(len);
    CHECK(data && fread(data, 1, len, file) == (size_t)len);
    fclose(file);
    const stt_face *face;
    FT_Face ft;
    CHECK(!stt_face_create((stt_bytes){data,len}, 0, &face));
    CHECK(!FT_New_Memory_Face(lib, data, len, 0, &ft));
    size_t n = stt_axis_count(face);
    stt_axis_value *values = calloc(n+1, sizeof(*values));
    FT_Fixed *coords = calloc(n+1, sizeof(*coords));
    FT_MM_Var *mm = NULL;
    CHECK(values && coords);
    if (n) {
        CHECK(!FT_Get_MM_Var(ft,&mm) && mm->num_axis == n);
        for (unsigned i=0; i<n; ++i) {
            stt_axis a;
            FT_UInt flags;
            CHECK(!stt_axis_at(face,i,&a) && !FT_Get_Var_Axis_Flags(mm,i,&flags));
            CHECK(a.flags == flags && a.name_id == mm->axis[i].strid && a.tag == mm->axis[i].tag);
            values[i].tag = a.tag;
        }
    }
    stt_named_instance instance;
    size_t count = stt_named_instance_count(face);
    CHECK(stt_named_instance_at(face,count,&instance,NULL,0) == STT_NOT_FOUND);
    for (unsigned k=0; k<count; ++k) {
        CHECK(mm && k < mm->num_namedstyles);
        CHECK(!stt_named_instance_at(face,k,&instance,NULL,0));
        CHECK(stt_named_instance_at(face,k,&instance,values,n-1) == STT_TARGET_TOO_SMALL);
        CHECK(!stt_named_instance_at(face,k,&instance,values,n));
        CHECK(instance.name_id == mm->namedstyle[k].strid);
        CHECK(instance.postscript_name_id == mm->namedstyle[k].psid);
        for (unsigned i=0; i<n; ++i)
            CHECK(values[i].tag == mm->axis[i].tag && values[i].value == mm->namedstyle[k].coords[i]);
    }
    int generated = !strcmp(path,"design.ttf");
    int sitka = strstr(path,"SitkaVF.ttf") != NULL;
    if (generated) {
        stt_axis axis;
        CHECK(count == 1 && instance.postscript_name_id == 258);
        CHECK(!stt_axis_at(face,0,&axis) && axis.flags == STT_AXIS_HIDDEN && axis.name_id == 256);
        stt_layout l;
        values[0].value = axis.maximum + 1;
        CHECK(stt_font_layout(face,stt_design_config(values,n),&l) == STT_BAD_AXIS);
    }
    for (unsigned pass=0; pass<(n ? 3u : 1u); ++pass) {
        for (unsigned i=0; i<n; ++i) {
            FT_Var_Axis a = mm->axis[i];
            coords[i] = pass == 0 ? a.def : pass == 1 ? a.maximum : a.def + (a.maximum-a.def)/2;
            if (sitka && pass == 2) {
                if (a.tag == STT_TAG('o','p','s','z')) coords[i] = 30 << 16;
                if (a.tag == STT_TAG('w','g','h','t')) coords[i] = 600 << 16;
            }
            /* FreeType clamps opsz=30 in Sitka. Keep the requested value
               for FreeType and clamp the STT input explicitly. */
            values[i].value = (stt_fixed)(coords[i] > a.maximum ? a.maximum : coords[i]);
        }
        /* Independent faces prevent accumulated MVAR changes between passes. */
        if (pass) {
            FT_Done_Face(ft);
            CHECK(!FT_New_Memory_Face(lib,data,len,0,&ft));
            CHECK(!FT_Set_Var_Design_Coordinates(ft,(FT_UInt)n,coords));
        }
        const stt_font *font, *sized;
        stt_font_config cfg = stt_design_config(values,n);
        CHECK(!stt_font_create(face,cfg,&font));
        cfg.ppem_y = 1067;
        cfg.ppem_x = 873;
        cfg.hint = STT_HINT_NATIVE;
        cfg.target = STT_LCD_V;
        CHECK(!stt_font_create(face,cfg,&sized));
        stt_face_info info, base;
        CHECK(!stt_font_design_properties(font,&info));
        CHECK(!stt_face_properties(face,&base));
        if (info.ascender != ft->ascender || info.descender != ft->descender) {
            fprintf(stderr,"pass %u lines %d %d vs %d %d\n",pass,info.ascender,info.descender,
                    ft->ascender,ft->descender);
            return 1;
        }
        CHECK(info.line_height == ft->height);
        CHECK(info.underline_thickness == ft->underline_thickness);
        CHECK((FT_Short)(info.underline_position - info.underline_thickness/2) == ft->underline_position);
        TT_OS2 *os = FT_Get_Sfnt_Table(ft,ft_sfnt_os2);
        if (os && os->version != 0xffff) {
            CHECK(info.strikeout_thickness == os->yStrikeoutSize);
            CHECK(info.strikeout_position == os->yStrikeoutPosition);
            if (os->version >= 2) CHECK(info.x_height == os->sxHeight && info.cap_height == os->sCapHeight);
        }
        if ((generated && pass == 1) || (sitka && pass == 2)) {
            CHECK(info.underline_thickness == 71 && info.underline_position == -106);
            CHECK(base.underline_thickness == 102 && base.underline_position == -154);
        }
        if (generated && pass == 1) {
            CHECK(info.x_height == 471 && info.cap_height == 707);
            CHECK(info.strikeout_position == 222 && info.strikeout_thickness == 31);
        }
        stt_memory a = {NULL,stt_font_scratch_bytes(font)}, b = {NULL,stt_font_scratch_bytes(sized)};
        a.data = malloc(a.bytes);
        b.data = malloc(b.bytes);
        CHECK(a.data && b.data);
        const stt_glyph *g, *h;
        CHECK(stt_glyph_prepare_design(NULL,0,a,&g) == STT_INVALID_ARGUMENT && !g);
        CHECK(stt_glyph_prepare_design(font,stt_glyph_count(face),a,&g) == STT_BAD_GLYPH && !g);
        if (generated) {
            CHECK(stt_glyph_prepare_design(font,1,(stt_memory){a.data,1},&g) == STT_SCRATCH_FULL && !g);
            CHECK(!stt_glyph_prepare_design(font,1,a,&g));
            h = stt_glyph_copy(b,g);
            CHECK(h && stt_glyph_units(h) == STT_FONT_UNITS);
            CHECK(!stt_glyph_prepare(font,1,a,&g));
            CHECK(stt_glyph_units(g) == STT_PIXELS_26_6 && stt_glyph_units(h) == STT_FONT_UNITS);
        }
        for (unsigned id=0; id<stt_glyph_count(face); ++id) {
            CHECK(!FT_Load_Glyph(ft,id,FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP));
            stt_status rc = stt_glyph_prepare_design(font,id,a,&g);
            if (rc) {
                fprintf(stderr,"pass %u gid %u status %d, scratch %zu\n",pass,id,rc,a.bytes);
                return 1;
            }
            CHECK(!stt_glyph_prepare_design(sized,id,b,&h));
            CHECK(stt_glyph_units(g) == STT_FONT_UNITS);
            CHECK(stt_glyph_bytes(g) == stt_glyph_bytes(h) && !memcmp(g,h,stt_glyph_bytes(g)));
            if (compare_path(g,&ft->glyph->outline)) {
                fprintf(stderr,"pass %u gid %u path mismatch\n",pass,id);
                return 1;
            }
            stt_bounds bounds;
            CHECK(stt_glyph_bitmap_bounds(g,(stt_offset){0},&bounds) == STT_INVALID_ARGUMENT);
            stt_metrics m = stt_glyph_metrics(g);
            if (m.advance_x != ft->glyph->advance.x) {
                fprintf(stderr,"pass %u gid %u advance %d vs %ld\n",pass,id,m.advance_x,ft->glyph->advance.x);
                return 1;
            }
            CHECK(m.bearing_x == ft->glyph->metrics.horiBearingX && m.bearing_y == ft->glyph->metrics.horiBearingY);
        }
        free(a.data);
        free(b.data);
        stt_font_destroy(font);
        stt_font_destroy(sized);
    }
    printf("%s: %u glyphs x %u settings, %u named instances\n",path,stt_glyph_count(face),
           n ? 3u : 1u,(unsigned)count);
    free(coords);
    free(values);
    if (mm) FT_Done_MM_Var(lib,mm);
    FT_Done_Face(ft);
    stt_face_destroy(face);
    free(data);
    return 0;
}

int main(int argc, char **argv)
{
    FT_Library lib;
    CHECK(argc >= 2 && !FT_Init_FreeType(&lib));
    for (int i=1; i<argc; ++i)
        if (compare(lib,argv[i])) {
            fprintf(stderr,"failed on %s\n",argv[i]);
            return 1;
        }
    FT_Done_FreeType(lib);
    return 0;
}
