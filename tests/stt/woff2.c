/* No FreeType or Brotli headers required by a caller. */
#include <statelesstype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

#ifdef TEST_WOFF2
static int check_face(stt_bytes file, unsigned index, unsigned count, int kind)
{
    stt_layout layout;
    CHECK(!stt_face_layout(file,index,&layout));
    stt_memory mem = {malloc(layout.bytes + 16), layout.bytes};
    CHECK(mem.data);
    memset(mem.data,0xbd,layout.bytes + 16);
    const stt_face *face, *owned;
    --mem.bytes;
    CHECK(stt_face_init(file,index,mem,&face) == STT_TARGET_TOO_SMALL && !face);
    ++mem.bytes;
    CHECK(!stt_face_init(file,index,mem,&face));
    size_t keep = stt_face_bytes(face);
    CHECK(keep < layout.bytes);
    memset((uint8_t *)mem.data + keep, 0x7d, layout.bytes-keep);
    CHECK(!stt_face_create(file,index,&owned));
    CHECK(stt_face_bytes(owned) == keep);
    stt_face_info info;
    CHECK(!stt_face_properties(face,&info) && info.face_count == count);
    CHECK(stt_glyph_count(face) == stt_glyph_count(owned));
    if (kind == 4) {
        stt_design_metrics m;
        CHECK(!stt_glyph_design_metrics(face,13,&m) && m.advance_width == 600 && m.left_bearing == 0);
    }
    if (kind == 3) {
        stt_design_metrics m;
        CHECK(!stt_glyph_design_metrics(face,1,&m));
        CHECK(m.advance_width == (index ? 750 : 600));
    }
    const stt_font *a, *b;
    stt_font_config cfg = {.ppem_y = 16*64+32, .hint = STT_HINT_NONE};
    CHECK(!stt_font_create(face,cfg,&a) && !stt_font_create(owned,cfg,&b));
    size_t bytes = stt_font_scratch_bytes(a);
    stt_memory x = {malloc(bytes),bytes}, y = {malloc(bytes),bytes};
    CHECK(x.data && y.data && stt_font_scratch_bytes(b) == bytes);
    for (unsigned i = 0; i < stt_glyph_count(face); ++i) {
        const stt_glyph *p, *q;
        stt_status rc = stt_glyph_prepare(a,i,x,&p);
        if (rc) fprintf(stderr,"glyph %u returned %d\n", i, rc);
        CHECK(!rc && !stt_glyph_prepare(b,i,y,&q));
        CHECK(stt_glyph_bytes(p) == stt_glyph_bytes(q) && !memcmp(p,q,stt_glyph_bytes(p)));
        if (kind == 1) {
            stt_box box;
            CHECK(!stt_glyph_outline_bounds(p,&box));
            CHECK(box.min.x == 0 && box.min.y == 0 && box.max.x == 528 && box.max.y == 739);
        }
    }
    free(x.data);
    free(y.data);
    stt_font_destroy(a);
    stt_font_destroy(b);
    stt_face_destroy(owned);
    for (size_t i = 0; i < 16; ++i) CHECK(((uint8_t *)mem.data)[layout.bytes+i] == 0xbd);
    free(mem.data);
    return 0;
}
#endif

int main(int argc, char **argv)
{
    CHECK(argc >= 4);
    for (int i = 1; i < argc; ++i) {
        printf("%s\n",argv[i]);
        FILE *input = fopen(argv[i],"rb");
        CHECK(input && !fseek(input,0,SEEK_END));
        long len = ftell(input);
        CHECK(len > 48 && !fseek(input,0,SEEK_SET));
        unsigned char *data = malloc(len);
        CHECK(data && fread(data,1,len,input) == (size_t)len);
        fclose(input);
        stt_bytes file = {data,len};
        const stt_face *face;
        stt_layout layout;
#ifdef TEST_WOFF2
        unsigned count = i == 3 ? 2 : 1;
        CHECK(stt_face_create(file,count,&face) == STT_BAD_FACE_INDEX && !face);
        for (unsigned j = 0; j < count; ++j) CHECK(!check_face(file,j,count,i));
        CHECK(stt_face_layout((stt_bytes){data,len-1},0,&layout) == STT_INVALID_FONT);
        if (i == 1) {
            /* The layout must account for the entire output prefix even
               when the glyf origLength estimate is much too large. */
            unsigned char large[] = {0x81,0x80,0x80,0x80,0x00};
            CHECK(data[48] == 63 && !memcmp(data+49,"glyf",4));
            size_t original = file.bytes;
            unsigned char *copy = malloc(original+4);
            CHECK(copy);
            memcpy(copy,data,53);
            memcpy(copy+53,large,5);
            memcpy(copy+58,data+55,original-55);
            copy[original+3] = 0;
            for (int j = 0; j < 4; ++j) copy[11-j] = (uint8_t)((original+4) >> (j*8));
            stt_status rc = stt_face_layout((stt_bytes){copy,original+4},0,&layout);
            CHECK(rc == STT_INVALID_FONT || (rc == STT_OK && layout.bytes >= (30u<<20)));
            free(copy);
        }
        if (i <= 4) {
            /* Corrupt the stored Brotli meta-block without changing the container. */
            size_t packed = ((size_t)data[20]<<24) | ((size_t)data[21]<<16) |
                            ((size_t)data[22]<<8) | data[23];
            size_t end = file.bytes;
            while (end && !data[end-1]) --end;
            CHECK(end >= packed && data[end-1] == 3);
            data[end-packed] = 3;
            CHECK(stt_face_create(file,0,&face) == STT_INVALID_FONT && !face);
        }
        memset(data+20,0xff,4);
        CHECK(stt_face_create(file,0,&face) == STT_INVALID_FONT && !face);
#else
        CHECK(stt_face_layout(file,0,&layout) == STT_UNSUPPORTED);
        CHECK(stt_face_create(file,0,&face) == STT_UNSUPPORTED && !face);
#endif
        free(data);
    }
    return 0;
}
