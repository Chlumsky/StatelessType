/* Run against both the production target and an instrumented engine.
   Test allocations are independent of the engine's allocation hooks. */
#include <statelesstype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#endif

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "stress line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#ifdef CHECK_HEAP
/* Only written during serial setup. Workers may only read the guard. */
static unsigned allocations, releases;
static int locked;
static void check_heap(void)
{
    if (locked) {
        fputs("Unexpected STT heap call inside guarded region\n",stderr);
        abort();
    }
}
void *stt_test_malloc(size_t n) { check_heap(); ++allocations; return malloc(n); }
void *stt_test_calloc(size_t n,size_t u) { check_heap(); ++allocations; return calloc(n,u); }
void *stt_test_realloc(void *p,size_t n) { check_heap(); ++allocations; return realloc(p,n); }
void stt_test_free(void *p) { check_heap(); ++releases; free(p); }
#endif

enum { LANES = 8, PHASES = 4, PITCH = 197, HEIGHT = 192 };
static const stt_offset phases[] = {{0,0},{-17,31},{63,-11},{-65,72}};
typedef struct {
    const stt_glyph *glyph;
    size_t bytes;
    unsigned char pixels[PHASES][HEIGHT*PITCH];
} reference;

typedef struct {
    const stt_font *font;
    const reference *ref;
    unsigned id, lane, rounds;
    stt_memory prepare, raster;
    unsigned char pixels[HEIGHT*PITCH];
    int failed;
} job;

static int draw(const stt_glyph *g, unsigned phase, stt_memory scratch, unsigned char *dst)
{
    stt_bounds b;
    if (stt_glyph_bitmap_bounds(g,phases[phase],&b) || b.row_bytes+4 > PITCH || b.rows+2 > HEIGHT)
        return 1;
    size_t bytes = b.rows ? (b.rows-1)*PITCH+b.row_bytes : 0;
    stt_bitmap tile = {dst+PITCH+2, bytes, PITCH};
    return stt_glyph_rasterize(g,phases[phase],scratch,tile) != STT_OK;
}

static int execute(job *w)
{
    memset(w->prepare.data, 37+w->lane, w->prepare.bytes);
    stt_face_info info;
    const stt_glyph *design;
    if (stt_font_design_properties(w->font,&info) ||
        stt_glyph_prepare_design(w->font,w->id,w->prepare,&design) ||
        stt_glyph_units(design) != STT_FONT_UNITS) return 1;
    memset(w->raster.data, 71+w->lane, w->raster.bytes);
    for (unsigned i = 0; i < w->rounds; ++i) {
        const stt_glyph *g;
        unsigned phase = (i+w->lane)%PHASES;
        /* Alternate IDs to overwrite interpreter state between repetitions. */
        if (stt_glyph_prepare(w->font, i%2 ? 0 : w->id, w->prepare, &g)) return 1;
        const reference *r = w->ref + i%2;
        if (stt_glyph_bytes(g) != r->bytes || memcmp(g,r->glyph,r->bytes)) return 1;
        if ((i+w->lane) & 2) g = r->glyph;
        memset(w->pixels,0xab,sizeof(w->pixels));
        if (draw(g,phase,w->raster,w->pixels) ||
            memcmp(w->pixels,r->pixels[phase],sizeof(w->pixels))) return 1;
    }
    return 0;
}

#ifdef _WIN32
static unsigned __stdcall worker(void *arg)
#else
static void *worker(void *arg)
#endif
{
    job *w = arg;
    w->failed = execute(w);
    return 0;
}

static int path(void *ctx, stt_verb op, const stt_point *p)
{
    (void)p;
    if (op == STT_MOVE) ++*(unsigned *)ctx;
    return 1;
}

static int run_font(const stt_face *face, stt_font_config cfg, unsigned id, unsigned rounds)
{
    const stt_font *font;
    stt_layout l;
    CHECK(!stt_font_layout(face,cfg,&l));
    stt_memory block = {malloc(l.bytes),l.bytes};
    unsigned char *snapshot = malloc(l.bytes);
    CHECK(block.data && snapshot);
    memset(block.data,0xda,l.bytes);
    CHECK(!stt_font_init(face,cfg,block,&font));
    memcpy(snapshot,block.data,l.bytes);
    size_t prep = stt_font_scratch_bytes(font), raster = 1;
    stt_memory work = {malloc(prep),prep};
    reference *refs = calloc(2,sizeof(*refs));
    CHECK(work.data && refs);
    for (unsigned i=0; i<2; ++i) {
        const stt_glyph *g;
        CHECK(!stt_glyph_prepare(font,i ? 0 : id,work,&g));
        size_t bytes = stt_glyph_bytes(g);
        refs[i].bytes = bytes;
        refs[i].glyph = stt_glyph_copy((stt_memory){malloc(bytes),bytes},g);
        CHECK(refs[i].glyph);
        size_t n = stt_glyph_raster_scratch_bytes(g);
        if (n > raster) raster = n;
        stt_memory scratch = {malloc(raster),raster};
        CHECK(scratch.data);
        memset(refs[i].pixels,0xab,sizeof(refs[i].pixels));
        for (unsigned j=0; j<PHASES; ++j)
            CHECK(!draw(g,j,scratch,refs[i].pixels[j]));
        free(scratch.data);
    }
    free(work.data);

    const stt_glyph *derived;
    size_t n = stt_glyph_stroke_scratch_bytes(refs[0].glyph);
    stt_memory effect = {malloc(n),n};
    CHECK(effect.data && !stt_glyph_stroke(effect,refs[0].glyph,(stt_stroke){.radius=20},&derived));
    CHECK(!stt_glyph_transform(effect,refs[0].glyph,(stt_matrix){65536,8192,0,65536},
                               phases[1],&derived));
    free(effect.data);
    job *jobs = calloc(LANES,sizeof(*jobs));
    CHECK(jobs);
#ifdef _WIN32
    HANDLE threads[LANES];
#else
    pthread_t threads[LANES];
#endif
    for (unsigned k=0; k<LANES; ++k) {
        job *w = jobs+k;
        w->font = font;
        w->ref = refs;
        w->lane = k;
        w->id = id;
        w->rounds = rounds;
        w->prepare = (stt_memory){malloc(prep),prep};
        w->raster = (stt_memory){malloc(raster),raster};
        CHECK(w->prepare.data && w->raster.data);
    }
    for (unsigned k=0; k<LANES; ++k) {
#ifdef _WIN32
        threads[k] = (HANDLE)_beginthreadex(NULL,0,worker,jobs+k,0,NULL);
        CHECK(threads[k]);
#else
        CHECK(!pthread_create(threads+k,NULL,worker,jobs+k));
#endif
    }
    for (unsigned k=0; k<LANES; ++k) {
#ifdef _WIN32
        CHECK(WaitForSingleObject(threads[k],INFINITE) == WAIT_OBJECT_0);
        CloseHandle(threads[k]);
#else
        CHECK(!pthread_join(threads[k],NULL));
#endif
        CHECK(!jobs[k].failed);
        free(jobs[k].prepare.data);
        free(jobs[k].raster.data);
    }
    CHECK(!memcmp(snapshot,block.data,l.bytes));
    for (unsigned i=0; i<2; ++i) free((void *)refs[i].glyph);
    free(jobs);
    free(refs);
    free(snapshot);
    free(block.data);
    return 0;
}

static int exercise(stt_bytes file, unsigned id, unsigned rounds)
{
    const stt_face *face;
#ifdef CHECK_HEAP
    /* Positive control for redirection, then prohibit even free/realloc. */
    unsigned old = allocations, freed = releases;
    CHECK(!stt_face_create(file,0,&face));
    stt_face_destroy(face);
    CHECK(allocations > old && releases > freed);
    locked = 1;
#endif
    stt_layout l;
    CHECK(!stt_face_layout(file,0,&l));
    stt_memory block = {malloc(l.bytes),l.bytes};
    CHECK(block.data && !stt_face_init(file,0,block,&face));
    size_t live = stt_face_bytes(face);
    void *snapshot = malloc(live);
    CHECK(snapshot);
    memcpy(snapshot,block.data,live);
    stt_axis axis;
    stt_axis_value setting;
    stt_font_config cfg = {.ppem_y = 1056};
    if (stt_axis_count(face)) {
        CHECK(!stt_axis_at(face,0,&axis));
        setting = (stt_axis_value){axis.tag,axis.maximum};
        cfg.axes = &setting;
        cfg.axis_count = 1;
    }
    CHECK(!stt_path_scratch_layout(face,&l));
    stt_memory scratch = {malloc(l.bytes),l.bytes};
    unsigned moves = 0;
    CHECK(scratch.data && !stt_design_path(face,cfg.axes,cfg.axis_count,id,scratch,path,&moves) && moves);
    free(scratch.data);
    for (int mode=0; mode<2; ++mode) {
        cfg.hint = mode ? STT_HINT_AUTO : STT_HINT_NATIVE;
        for (int target=STT_GRAY; target<=STT_LCD_V; ++target) {
            cfg.target = (stt_target)target;
            CHECK(!run_font(face,cfg,id,rounds));
        }
    }
    CHECK(!memcmp(block.data,snapshot,live));
    free(snapshot);
    free(block.data);
#ifdef CHECK_HEAP
    locked = 0;
#endif
    return 0;
}

int main(int argc, char **argv)
{
    const char *value = getenv("STT_STRESS_ROUNDS");
    unsigned rounds = value ? (unsigned)strtoul(value,NULL,10) : 64;
    CHECK(rounds && argc >= 3 && argc%2 == 1);
    for (int i=1; i<argc; i+=2) {
        printf("%s glyph %s\n",argv[i],argv[i+1]);
        FILE *input = fopen(argv[i],"rb");
        CHECK(input && !fseek(input,0,SEEK_END));
        long len = ftell(input);
        CHECK(len > 0 && !fseek(input,0,SEEK_SET));
        unsigned char *data = malloc(len);
        CHECK(data && fread(data,1,len,input) == (size_t)len);
        fclose(input);
        CHECK(!exercise((stt_bytes){data,len},(unsigned)strtoul(argv[i+1],NULL,10),rounds));
        free(data);
    }
    printf("%llu preparations and renders on %d lanes\n",
           (unsigned long long)rounds*LANES*10*(argc/2),LANES);
    return 0;
}
