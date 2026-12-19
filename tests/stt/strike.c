#include <statelesstype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_COLOR_H
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

/* Compare a retained layer stack with FT_LOAD_COLOR, including dirty gutters. */
static int check_color(const stt_face *face, FT_Face ft, unsigned id)
{
    size_t count;
    CHECK(!stt_color_layers(face,id,NULL,0,&count));
    CHECK(count > 0 && count <= 256);
    stt_layer layers[256];
    stt_paint paint[256];
    void *blocks[256];
    CHECK(!stt_color_layers(face,id,layers,256,&count));
    unsigned palettes, entries;
    CHECK(!stt_palette_info(face,&palettes,&entries) && palettes && entries);
    const stt_font *font;
    stt_font_config cfg = {.ppem_y = 32*64, .hint = STT_HINT_NATIVE};
    CHECK(!stt_font_create(face,cfg,&font));
    size_t bytes = stt_font_scratch_bytes(font);
    stt_memory work = {malloc(bytes),bytes};
    CHECK(work.data);
    for (size_t i=0; i<count; ++i) {
        const stt_glyph *g;
        CHECK(!stt_glyph_prepare(font,layers[i].glyph,work,&g));
        size_t n = stt_glyph_bytes(g);
        blocks[i] = malloc(n);
        paint[i].glyph = stt_glyph_copy((stt_memory){blocks[i],n},g);
        CHECK(paint[i].glyph);
        paint[i].color = (stt_color){0,0,0,255};
        if (layers[i].color_index != 0xffff)
            CHECK(!stt_palette_color(face,0,layers[i].color_index,&paint[i].color));
    }
    free(work.data);
    stt_font_destroy(font);
    CHECK(!FT_Set_Pixel_Sizes(ft,0,32));
    for (int phase=0; phase<4; ++phase) {
        stt_offset d = {phase*16, -phase*8};
        FT_Vector delta = {d.x,d.y};
        FT_Set_Transform(ft,NULL,&delta);
        CHECK(!FT_Load_Glyph(ft,id,FT_LOAD_COLOR|FT_LOAD_RENDER|FT_LOAD_NO_AUTOHINT|FT_LOAD_NO_BITMAP));
        FT_Bitmap bitmap = ft->glyph->bitmap;
        CHECK(bitmap.pixel_mode == FT_PIXEL_MODE_BGRA);
        stt_bounds b;
        CHECK(!stt_color_bounds(paint,count,d,&b,&bytes));
        CHECK(b.width == bitmap.width && b.height == bitmap.rows);
        CHECK(b.left == ft->glyph->bitmap_left && b.top == ft->glyph->bitmap_top);
        size_t stride = b.row_bytes+7;
        stt_bitmap dst = {malloc(stride*b.rows),stride*b.rows,stride};
        stt_memory scratch = {malloc(bytes+1),bytes};
        CHECK(dst.data && scratch.data);
        memset(dst.data,0xda,dst.bytes);
        CHECK(bytes > 0);
        stt_memory short_work = {scratch.data,bytes-1};
        stt_memory unaligned = {(uint8_t *)scratch.data+1,bytes};
        CHECK(stt_color_rasterize(paint,count,d,short_work,dst)==STT_SCRATCH_FULL);
        CHECK(stt_color_rasterize(paint,count,d,unaligned,dst)==STT_MISALIGNED);
        for (size_t i=0; i<dst.bytes; ++i) CHECK(dst.data[i]==0xda);
        CHECK(!stt_color_rasterize(paint,count,d,scratch,dst));
        for (size_t y=0; y<b.rows; ++y) {
            CHECK(!memcmp(dst.data+y*stride,bitmap.buffer+y*bitmap.pitch,b.row_bytes));
            for (size_t x=b.row_bytes; x<stride; ++x) CHECK(dst.data[y*stride+x] == 0xda);
        }
        free(dst.data);
        free(scratch.data);
    }
    FT_Set_Transform(ft,NULL,NULL);
    for (size_t i=0; i<count; ++i) free(blocks[i]);
    return 0;
}

static int check_svg(const stt_face *face)
{
    const char xml[] = "<svg xmlns=\"http://www.w3.org/2000/svg\"/>";
    stt_memory scratch = {malloc(stt_svg_scratch_bytes()),stt_svg_scratch_bytes()};
    CHECK(scratch.data);
    for (unsigned id=2; id<=5; id+=3) {
        stt_svg doc;
        CHECK(!stt_svg_document(face,id,&doc));
        CHECK(doc.first==id && doc.last==id+1 && doc.gzip==(id==5));
        char data[sizeof(xml)];
        size_t n;
        CHECK(!stt_svg_unpack((stt_memory){data,sizeof(data)},&doc,scratch,&n));
        CHECK(n == sizeof(xml)-1 && !memcmp(data,xml,n));
    }
    free(scratch.data);
    return 0;
}

static int check_file(const char *path, int color)
{
    unsigned char file[8192], dst[16];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    size_t n = fread(file, 1, sizeof(file), f);
    fclose(f);
    const stt_face *face;
    CHECK(!stt_face_create((stt_bytes){file, n}, 0, &face));
    stt_strike s;
    stt_strike_image im;
    CHECK(stt_strike_count(face) == 1 && !stt_strike_at(face, 0, &s));
    CHECK(s.ppem_x == 12 && s.ppem_y == 12 && s.depth == (color > 0 ? 32 : 1));
    CHECK(stt_strike_at(face, 1, &s) == STT_NOT_FOUND);
    CHECK(stt_strike_lookup(face, 0, 7, &im) == STT_NOT_FOUND);
    CHECK(stt_strike_lookup(face, 0, 14, &im) == STT_BAD_GLYPH);
    stt_bitmap target = {dst + 1, 11, 5};
    if (color > 0) {
        CHECK(!stt_strike_lookup(face, 0, 2, &im));
        CHECK(im.encoding == STT_PNG && im.data.bytes > 33);
        CHECK(!memcmp(im.data.data, "\x89PNG\r\n\x1a\n", 8));
        CHECK(stt_strike_copy(target, &im) == STT_UNSUPPORTED);
        size_t bytes = stt_png_scratch_bytes(&im);
        stt_memory scratch = {malloc(bytes), bytes};
        unsigned char tile[20];
        stt_bitmap pixels = {tile, 18, 10};
        CHECK(bytes && scratch.data);
#ifdef STT_COMPARE_PNG
        FT_Library lib;
        FT_Face ft;
        CHECK(!FT_Init_FreeType(&lib));
        CHECK(!FT_New_Memory_Face(lib,file,(FT_Long)n,0,&ft));
        CHECK(!FT_Select_Size(ft,0));
#endif
        memset(tile, 0xdd, sizeof(tile));
        CHECK(stt_png_decode(pixels, &im, (stt_memory){scratch.data,bytes-1}) == STT_SCRATCH_FULL);
        for (unsigned gid = 2; gid <= (color == 2 ? 4u : 6u); ++gid) {
            CHECK(!stt_strike_lookup(face, 0, gid, &im));
            size_t needed = stt_png_scratch_bytes(&im);
            if (needed > scratch.bytes) {
                scratch.data = realloc(scratch.data, needed);
                CHECK(scratch.data);
                scratch.bytes = needed;
            }
            CHECK(!stt_png_decode(pixels, &im, scratch));
#ifdef STT_COMPARE_PNG
            CHECK(!FT_Load_Glyph(ft,gid,FT_LOAD_COLOR|FT_LOAD_SBITS_ONLY));
            FT_Bitmap ref = ft->glyph->bitmap;
            CHECK(ref.pixel_mode==FT_PIXEL_MODE_BGRA && ref.width==2 && ref.rows==2);
            CHECK(im.left==ft->glyph->bitmap_left && im.top==ft->glyph->bitmap_top);
            for (unsigned y=0; y<2; ++y) CHECK(!memcmp(tile+10*y,ref.buffer+y*ref.pitch,8));
#endif
            for (unsigned y=0; y<2; ++y) {
                unsigned char *p = tile + 10*y;
                CHECK(!memcmp(p + (im.flipped ? 4 : 0), (unsigned char[]){1,0,128,128}, 4));
                CHECK(!memcmp(p + (im.flipped ? 0 : 4), (unsigned char[]){77,255,0,255}, 4));
                CHECK(p[8]==0xdd && p[9]==0xdd);
            }
        }
        CHECK(!stt_strike_lookup(face, 0, 2, &im));
        unsigned char corrupt[256];
        CHECK(im.data.bytes <= sizeof(corrupt));
        memcpy(corrupt, im.data.data, im.data.bytes);
        corrupt[29] ^= 1;
        im.data.data = corrupt;
        CHECK(stt_png_decode(pixels, &im, scratch) == STT_INVALID_FONT);
        free(scratch.data);
#ifdef STT_COMPARE_PNG
        FT_Done_Face(ft);
        FT_Done_FreeType(lib);
#endif
        if (color == 2) { stt_face_destroy(face); return 0; }
        stt_bytes table;
        CHECK(!stt_table(face, STT_TAG('C','B','D','T'), &table));
        size_t length_byte = (const unsigned char *)table.data - file + 12;
        stt_face_destroy(face);
        file[length_byte] = 255;
        CHECK(!stt_face_create((stt_bytes){file, n}, 0, &face));
        CHECK(stt_strike_lookup(face, 0, 2, &im) == STT_INVALID_FONT);
    } else {
        FT_Library library;
        FT_Face ft;
        CHECK(!FT_Init_FreeType(&library));
        CHECK(!FT_New_Memory_Face(library, file, (FT_Long)n, 0, &ft));
        CHECK(!FT_Select_Size(ft, 0));
        for (unsigned id = 2; id <= 12; id += id < 10 ? 2 : 1) {
            CHECK(!stt_strike_lookup(face, 0, id, &im));
            CHECK(!FT_Load_Glyph(ft, id, FT_LOAD_SBITS_ONLY));
            FT_Bitmap bitmap = ft->glyph->bitmap;
            CHECK(im.width == bitmap.width && im.height == bitmap.rows);
            CHECK(im.left == ft->glyph->bitmap_left && im.top == ft->glyph->bitmap_top);
            CHECK(im.advance * 64 == ft->glyph->advance.x);
            memset(dst, 0xcd, sizeof(dst));
            CHECK(stt_strike_copy((stt_bitmap){dst + 1, 10, 5}, &im) == STT_TARGET_TOO_SMALL);
            for (unsigned j = 0; j < sizeof(dst); ++j) CHECK(dst[j] == 0xcd);
            CHECK(!stt_strike_copy(target, &im));
            for (unsigned j = 0; j < sizeof(dst); ++j)
                CHECK(dst[j] == (j % 5 == 1 ? bitmap.buffer[j / 5 * bitmap.pitch] : 0xcd));
        }
        if (!color) {
            CHECK(!check_svg(face));
            stt_paint_node root, child;
            FT_OpaquePaint token = {0};
            FT_COLR_Paint ref;
            CHECK(FT_Get_Color_Glyph_Paint(ft,4,FT_COLOR_NO_ROOT_TRANSFORM,&token));
            CHECK(FT_Get_Paint(ft,token,&ref));
            CHECK(!stt_paint_root(face,4,&root));
            CHECK(root.format==ref.format && root.children==1 && ref.u.glyph.glyphID==3);
            CHECK(!stt_paint_child(face,&root,0,&child));
            CHECK(FT_Get_Paint(ft,ref.u.glyph.paint,&ref));
            CHECK(child.format==ref.format && !child.children && child.record.bytes==5);
            CHECK(stt_paint_child(face,&child,0,&root)==STT_NOT_FOUND);
            CHECK(!check_color(face,ft,1));
        }
        FT_Done_Face(ft);
        FT_Done_FreeType(library);
    }
    stt_face_destroy(face);
    return 0;
}

/* Reference bit walk, including rows crossing a source byte boundary. */
static int check_rows(void)
{
    unsigned char src[256], dst[384], expected[384];
    for (unsigned i = 0; i < sizeof(src); ++i) src[i] = (unsigned char)(i * 73 + 19);
    for (unsigned depth = 1; depth <= 8; depth *= 2) {
        for (unsigned width = 1; width <= 19; ++width) {
            unsigned bits = width * depth, bytes = (bits + 7) / 8;
            stt_strike_image im = {
                {src, (9 * bits + 7) / 8}, STT_PACKED, width, 9, depth, bits, 0, 0, 0
            };
            memset(dst, 0xcd, sizeof(dst));
            memset(expected, 0xcd, sizeof(expected));
            for (unsigned y = 0; y < 9; ++y) {
                unsigned char *row = expected + 32 * y;
                memset(row, 0, bytes);
                for (unsigned x = 0; x < bits; ++x) {
                    unsigned pos = y * bits + x;
                    if (src[pos / 8] & (128 >> (pos % 8)))
                        row[x / 8] |= (unsigned char)(128 >> (x % 8));
                }
            }
            CHECK(!stt_strike_copy((stt_bitmap){dst, sizeof(dst), 32}, &im));
            CHECK(!memcmp(dst, expected, sizeof(dst)));
        }
    }
    return 0;
}
/* Optional installed color font survey. */
static int survey(const char *path)
{
    FILE *f = fopen(path,"rb");
    CHECK(f && !fseek(f,0,SEEK_END));
    long n = ftell(f);
    CHECK(n>0 && !fseek(f,0,SEEK_SET));
    unsigned char *data = malloc(n);
    CHECK(data && fread(data,1,n,f)==(size_t)n);
    fclose(f);
    FT_Library lib;
    FT_Face ft;
    const stt_face *face;
    CHECK(!FT_Init_FreeType(&lib));
    CHECK(!FT_New_Memory_Face(lib,data,n,0,&ft));
    CHECK(!stt_face_create((stt_bytes){data,(size_t)n},0,&face));
    unsigned tested=0;
    for (unsigned id=0; id<stt_glyph_count(face); ++id) {
        size_t count;
        stt_status rc = stt_color_layers(face,id,NULL,0,&count);
        if (rc==STT_NOT_FOUND) continue;
        CHECK(!rc);
        if (check_color(face,ft,id)) {
            fprintf(stderr,"color glyph %u failed\n",id);
            return 1;
        }
        ++tested;
    }
    printf("%u color glyphs matched at four phases\n",tested);
    stt_face_destroy(face);
    FT_Done_Face(ft);
    FT_Done_FreeType(lib);
    free(data);
    return !tested;
}

/* Optional warm, single-thread throughput checks on the regression files.
   Both engines include lookup and rendering. Setup and buffer allocation
   are outside the timed interval. */
static int compare_ticks(const void *a, const void *b)
{
    clock_t left = *(const clock_t *)a, right = *(const clock_t *)b;
    return (left>right)-(left<right);
}

static int timing(const char *path, unsigned id, const char *name, int layers)
{
    FILE *f = fopen(path,"rb");
    unsigned char file[8192], pixels[128*128*4];
    CHECK(f);
    size_t n=fread(file,1,sizeof(file),f);
    fclose(f);
    const stt_face *face;
    const stt_font *font=NULL;
    FT_Library lib;
    FT_Face ft;
    CHECK(!stt_face_create((stt_bytes){file,n},0,&face));
    CHECK(!FT_Init_FreeType(&lib));
    CHECK(!FT_New_Memory_Face(lib,file,(FT_Long)n,0,&ft));
    stt_memory work[2]={{0}};
    if (layers) {
        stt_font_config cfg={.ppem_y=32*64,.hint=STT_HINT_NATIVE};
        CHECK(!stt_font_create(face,cfg,&font));
        CHECK(!FT_Set_Pixel_Sizes(ft,0,32));
        for (int i=0; i<2; ++i) {
            work[i].bytes=stt_font_scratch_bytes(font);
            work[i].data=malloc(work[i].bytes);
            CHECK(work[i].data);
        }
    } else CHECK(!FT_Select_Size(ft,0));
    stt_bitmap dst={pixels,sizeof(pixels),512};
    stt_memory mem={malloc(256*1024),256*1024};
    CHECK(mem.data);
    int flags=layers ? FT_LOAD_COLOR|FT_LOAD_RENDER|FT_LOAD_NO_AUTOHINT|FT_LOAD_NO_BITMAP
                     : FT_LOAD_COLOR|FT_LOAD_SBITS_ONLY;
    int reps=layers ? 15000 : 100000;
    clock_t times[2][7];
    for (int trial=-1; trial<7; ++trial) {
        for (int j=0; j<2; ++j) {
            int candidate=(trial+1+j)%2;
            int iterations=trial<0 ? 50 : reps;
            clock_t begin=clock();
            for (int i=0; i<iterations; ++i) {
                if (!candidate) {
                    CHECK(!FT_Load_Glyph(ft,id,flags));
                } else if (layers) {
                    stt_layer parts[2];
                    size_t count;
                    stt_paint paint[2];
                    CHECK(!stt_color_layers(face,id,parts,2,&count) && count==2);
                    for (int k=0; k<2; ++k) {
                        CHECK(!stt_glyph_prepare(font,parts[k].glyph,work[k],&paint[k].glyph));
                        CHECK(!stt_palette_color(face,0,parts[k].color_index,&paint[k].color));
                    }
                    CHECK(!stt_color_rasterize(paint,2,(stt_offset){0},mem,dst));
                } else {
                    stt_strike_image im;
                    CHECK(!stt_strike_lookup(face,0,id,&im));
                    CHECK(!(im.encoding==STT_PNG ? stt_png_decode(dst,&im,mem)
                                                : stt_strike_copy(dst,&im)));
                }
            }
            if (trial>=0) times[candidate][trial]=clock()-begin;
        }
    }
    for (int k=0; k<2; ++k) qsort(times[k],7,sizeof(clock_t),compare_ticks);
    double unit=1e9/CLOCKS_PER_SEC/reps;
    printf("%s FT %.1f STT %.1f ns/glyph\n",name,times[0][3]*unit,times[1][3]*unit);
    free(mem.data);
    free(work[0].data);
    free(work[1].data);
    stt_font_destroy(font);
    stt_face_destroy(face);
    FT_Done_Face(ft);
    FT_Done_FreeType(lib);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc==2) return survey(argv[1]);
    CHECK(argc == 5 || (argc == 6 && !strcmp(argv[5],"--bench")));
    CHECK(!check_rows());
    CHECK(!check_file(argv[1], 0));
    CHECK(!check_file(argv[2], 1));
    CHECK(!check_file(argv[3], 2));
    CHECK(!check_file(argv[4], -1));
    if (argc==6) {
        CHECK(!timing(argv[1],1,"COLR",1));
        CHECK(!timing(argv[1],2,"packed",0));
        CHECK(!timing(argv[1],12,"compound",0));
#ifdef STT_COMPARE_PNG
        CHECK(!timing(argv[2],2,"CBDT",0));
        CHECK(!timing(argv[3],4,"sbix",0));
#endif
    }
    return 0;
}
