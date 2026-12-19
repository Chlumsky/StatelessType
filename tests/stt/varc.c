/* VARC regressions through the public API alone. */
#include <statelesstype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct { int32_t first, min, max; unsigned moves; } trace;

static int record(void *user, stt_verb op, const stt_point *points)
{
    trace *path = user;
    if (op == STT_CLOSE) return 1;
    if (op == STT_MOVE && !path->moves++)
        path->first = path->min = path->max = points->x;
    if (points->x < path->min) path->min = points->x;
    if (points->x > path->max) path->max = points->x;
    return 1;
}

static int design(const stt_face *face, unsigned fixture, unsigned id)
{
    stt_layout l;
    CHECK(!stt_path_scratch_layout(face,&l));
    stt_memory work = {malloc(l.bytes), l.bytes};
    CHECK(work.data);
    trace path = {0};
    CHECK(!stt_design_path(face,NULL,0,id,work,record,&path));
    const int first[] = {50,36,600,86,100,100,0,0,50,50};
    if (first[fixture]) CHECK(path.moves && path.first == first[fixture]);
    if (fixture == 7) CHECK(path.moves == 2);
    if (fixture >= 4 && fixture <= 6) {
        stt_axis axis;
        CHECK(stt_axis_count(face) == 1 && !stt_axis_at(face,0,&axis));
        const int defaults[] = {0,1,-1,0,1}, deltas[] = {1,-1,2,-1,-2};
        const int coords[] = {0,4,0x4000,0x7c00,0x8000,0x8400,0xc000,0x10000};
        for (unsigned i = 0; i < sizeof(coords)/sizeof(*coords); ++i) {
            stt_axis_value value = {axis.tag, coords[i]};
            for (unsigned j = 0; j < (fixture == 6 ? 10u : 1u); ++j) {
                path = (trace){0};
                CHECK(!stt_design_path(face,&value,1,id+j,work,record,&path));
                if (fixture == 6) {
                    int active = defaults[j/2]*65536 + deltas[j/2]*coords[i] > 0;
                    CHECK(path.moves == (unsigned)(active ^ (j&1)));
                } else if (i == 0 || i == 2 || i == 4 || i == 7) {
                    int shift = coords[i]*100/65536;
                    CHECK(path.min == (fixture == 4 ? 100 : 100+shift));
                    CHECK(path.max == 200+shift);
                }
            }
        }
    }
    free(work.data);
    return 0;
}

/* Alternate covered and regular glyphs in different orders, sharing a
   single initialized face and font across lanes. */
static int shared(const stt_face *face, unsigned id)
{
    stt_font_config cfg = {.ppem_y = 1056, .target = STT_GRAY, .hint = STT_HINT_NATIVE};
    stt_axis axis;
    stt_axis_value value;
    if (stt_axis_count(face)) {
        CHECK(!stt_axis_at(face,0,&axis));
        value = (stt_axis_value){axis.tag,axis.maximum};
        cfg.axes = &value;
        cfg.axis_count = 1;
    }
    stt_layout layout;
    CHECK(!stt_font_layout(face,cfg,&layout));
    stt_memory block = {malloc(layout.bytes),layout.bytes};
    unsigned char *snapshot = malloc(layout.bytes);
    const stt_font *font;
    CHECK(snapshot && block.data && !stt_font_init(face,cfg,block,&font));
    memcpy(snapshot,block.data,layout.bytes);
    enum { LANES = 4 };
    size_t bytes = stt_font_scratch_bytes(font);
    stt_memory work[LANES];
    for (unsigned i = 0; i < LANES; ++i) {
        work[i] = (stt_memory){malloc(bytes),bytes};
        CHECK(work[i].data);
        memset(work[i].data, 0x31+i, bytes);
    }
    const stt_glyph *g;
    CHECK(stt_glyph_prepare(font,id,(stt_memory){work[0].data,64},&g) == STT_SCRATCH_FULL && !g);
    unsigned ids[] = {id,0,id-1};
    stt_memory copies[3];
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(!stt_glyph_prepare(font,ids[i],work[0],&g));
        size_t n = stt_glyph_bytes(g);
        copies[i] = (stt_memory){malloc(n),n};
        CHECK(stt_glyph_copy(copies[i],g));
    }
    int failures = 0, lane;
#ifdef _OPENMP
#pragma omp parallel for reduction(+:failures) num_threads(4)
#endif
    for (lane = 0; lane < LANES; ++lane) {
        for (unsigned j = 0; j < 120; ++j) {
            const stt_glyph *got;
            unsigned i = (j+lane)%3;
            if (stt_glyph_prepare(font,ids[i],work[lane],&got) ||
                stt_glyph_bytes(got) != copies[i].bytes ||
                memcmp(got,copies[i].data,copies[i].bytes)) ++failures;
        }
    }
    CHECK(!failures && !memcmp(snapshot,block.data,layout.bytes));
    for (unsigned i = 0; i < LANES; ++i) free(work[i].data);
    for (unsigned i = 0; i < 3; ++i) free(copies[i].data);
    free(snapshot);
    free(block.data);
    return 0;
}

int main(int argc, char **argv)
{
    const unsigned ids[] = {1,2,3,1,3,2,2,5,1,1};
    CHECK(argc == 11);
    for (unsigned i = 0; i < 10; ++i) {
        printf("%s\n",argv[i+1]);
        FILE *input = fopen(argv[i+1],"rb");
        CHECK(input && !fseek(input,0,SEEK_END));
        long len = ftell(input);
        CHECK(len > 0 && !fseek(input,0,SEEK_SET));
        unsigned char *data = malloc(len);
        CHECK(data && fread(data,1,len,input) == (size_t)len);
        fclose(input);
        const stt_face *face;
        CHECK(!stt_face_create((stt_bytes){data,len},0,&face));
        CHECK(!!stt_axis_count(face) == (i >= 3 && i <= 7));
        CHECK(!design(face,i,ids[i]));
        CHECK(!shared(face,ids[i]));
        stt_face_destroy(face);
        free(data);
    }
    return 0;
}
