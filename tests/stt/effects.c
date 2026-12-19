#include <statelesstype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_BBOX_H
#include FT_STROKER_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

static int prepare(const FT_Outline *o, stt_memory mem, const stt_glyph **g)
{
    stt_point *points = malloc((1u + o->n_points) * sizeof(*points));
    CHECK(points);
    for (unsigned i = 0; i < o->n_points; ++i)
        points[i] = (stt_point){(stt_px)o->points[i].x, (stt_px)o->points[i].y};
    stt_outline shape = {points, (const uint8_t *)o->tags, o->contours,
                         o->n_points, o->n_contours, (unsigned)o->flags};
    CHECK(!stt_outline_prepare(&shape, STT_GRAY, mem, g));
    free(points);
    return 0;
}

static int bounds(const stt_glyph *g, FT_Outline *o)
{
    FT_BBox ref;
    stt_box box;
    CHECK(!FT_Outline_Get_BBox(o, &ref));
    CHECK(!stt_glyph_outline_bounds(g, &box));
    CHECK(box.min.x == ref.xMin && box.min.y == ref.yMin &&
          box.max.x == ref.xMax && box.max.y == ref.yMax);
    return 0;
}

static int collect(void *user, uint32_t y, const stt_span *spans, size_t count)
{
    stt_bitmap *dst = user;
    if (!count || y >= dst->bytes / dst->stride) return 0;
    for (size_t i = 0; i < count; ++i) {
        stt_span s = spans[i];
        if (!s.length || !s.coverage || s.x + s.length > dst->stride - 3) return 0;
        uint8_t *p = dst->data + y * dst->stride + s.x;
        for (unsigned j = 0; j < s.length; ++j) {
            if (p[j]) return 0;
            p[j] = s.coverage;
        }
    }
    return 1;
}

static int pixels(const stt_glyph *g, FT_GlyphSlot slot)
{
    stt_bounds b;
    stt_offset phase = {-17, 29};
    CHECK(!stt_glyph_bitmap_bounds(g, phase, &b));
    FT_Outline_Translate(&slot->outline, phase.x, phase.y);
    CHECK(!FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL));
    CHECK(slot->bitmap_left == b.left && slot->bitmap_top == b.top &&
          slot->bitmap.width == b.width && slot->bitmap.rows == b.height);
    if (!b.width || !b.height) return 0;
    size_t n = stt_glyph_raster_scratch_bytes(g);
    stt_memory scratch = {malloc(n), n};
    size_t bytes = (b.row_bytes + 3) * b.rows;
    stt_bitmap dst = {malloc(bytes), bytes, b.row_bytes + 3};
    CHECK(scratch.data && dst.data);
    memset(dst.data, 0xAD, bytes);
    CHECK(!stt_glyph_rasterize(g, phase, scratch, dst));
    for (unsigned y = 0; y < b.rows; ++y) {
        uint8_t *row = dst.data + y * dst.stride;
        CHECK(!memcmp(row, slot->bitmap.buffer + y * slot->bitmap.pitch, b.row_bytes));
        CHECK(row[b.row_bytes] == 0xAD && row[b.row_bytes+1] == 0xAD && row[b.row_bytes+2] == 0xAD);
    }
    memset(dst.data, 0, bytes);
    CHECK(!stt_glyph_spans(g, phase, scratch, collect, &dst));
    for (unsigned y = 0; y < b.rows; ++y)
        CHECK(!memcmp(dst.data + y * dst.stride, slot->bitmap.buffer + y * slot->bitmap.pitch, b.row_bytes));
    free(scratch.data);
    free(dst.data);
    return 0;
}

static int stroke(FT_Face face, unsigned id, unsigned op)
{
    CHECK(!FT_Load_Glyph(face, id, FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING));
    FT_GlyphSlot slot = face->glyph;
    FT_Outline *o = &slot->outline;
    size_t bytes = stt_outline_bytes(o->n_points, o->n_contours);
    stt_memory source = {malloc(bytes), bytes};
    const stt_glyph *g, *got, *expected;
    CHECK(source.data && !prepare(o, source, &g));
    stt_stroke style = {.radius = op % 2 ? 103 : 39, .join = (stt_join)(op % 4),
        .miter_limit = 98304, .open = op >= 6};
    if (style.open) style.cap = (stt_cap)(op - 6);
    else if (op >= 4) style.border = op == 4 ? STT_STROKE_INSIDE : STT_STROKE_OUTSIDE;
    size_t n = stt_glyph_stroke_scratch_bytes(g);
    stt_memory work = {malloc(n), n};
    CHECK(work.data);
    stt_status rc = stt_glyph_stroke(work, g, style, &got);
    while (rc == STT_SCRATCH_FULL) {
        CHECK(!got && work.bytes < 8*1024*1024);
        work.bytes *= 2;
        work.data = realloc(work.data, work.bytes);
        CHECK(work.data);
        rc = stt_glyph_stroke(work, g, style, &got);
    }
    CHECK(!rc && got);
    free(source.data);

    FT_Stroker s;
    CHECK(!FT_Stroker_New(slot->library, &s));
    FT_Stroker_Set(s, style.radius, (FT_Stroker_LineCap)style.cap,
                   (FT_Stroker_LineJoin)style.join, style.miter_limit);
    CHECK(!FT_Stroker_ParseOutline(s, o, style.open));
    FT_StrokerBorder side = FT_Outline_GetOutsideBorder(o);
    if (style.border == STT_STROKE_INSIDE) side = (FT_StrokerBorder)(side ^ 1);
    FT_UInt np, nc;
    if (style.border) CHECK(!FT_Stroker_GetBorderCounts(s, side, &np, &nc));
    else CHECK(!FT_Stroker_GetCounts(s, &np, &nc));
    FT_Outline ref;
    CHECK(!FT_Outline_New(slot->library, np, nc, &ref));
    ref.n_points = ref.n_contours = 0;
    if (style.border) FT_Stroker_ExportBorder(s, side, &ref);
    else FT_Stroker_Export(s, &ref);
    FT_Stroker_Done(s);
    ref.flags = 0;
    n = stt_outline_bytes(ref.n_points, ref.n_contours);
    stt_memory storage = {malloc(n), n};
    CHECK(storage.data && !prepare(&ref, storage, &expected));
    CHECK(stt_glyph_bytes(got) == n && !memcmp(got, expected, n));
    CHECK(!bounds(got, &ref));
    const stt_glyph *copy = stt_glyph_copy(storage, got);
    free(work.data);
    FT_Outline original = *o;
    *o = ref;
    CHECK(copy && !pixels(copy, slot));
    *o = original;
    ref.flags = FT_OUTLINE_OWNER;
    CHECK(!FT_Outline_Done(slot->library, &ref));
    free(storage.data);
    return 0;
}

static int compare(FT_Face face, unsigned id, unsigned op)
{
    CHECK(!FT_Load_Glyph(face, id, FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING));
    FT_Outline *o = &face->glyph->outline;
    size_t n = stt_outline_bytes(o->n_points, o->n_contours);
    unsigned char *block = malloc(4*n);
    CHECK(block);
    stt_memory dst = {block + n, n}, ref = {block + 2*n, n};
    const stt_glyph *g, *got, *expected;
    CHECK(!prepare(o, (stt_memory){block, n}, &g));
    memcpy(block + 3*n, g, n);
    CHECK(!bounds(g, o));
    int failed = 0;
    if (op < 3) {
        static const stt_matrix matrices[] = {
            {65536, 16384, -8192, 65536}, {0, -65536, 65536, 0}, {-32768, 0, 0, 98304}
        };
        stt_matrix m = matrices[op];
        FT_Matrix matrix = {m.xx, m.xy, m.yx, m.yy};
        FT_Outline_Transform(o, &matrix);
        FT_Outline_Translate(o, -35, 18);
        CHECK(!stt_glyph_transform(dst, g, m, (stt_offset){-35,18}, &got));
    } else {
        stt_px x = op == 3 ? 65 : op == 4 ? -23 : 0;
        stt_px y = op == 3 ? 32 : op == 4 ? -11 : 57;
        failed = FT_Outline_EmboldenXY(o, x, y) != 0;
        CHECK(stt_glyph_embolden(dst, g, x, y, &got) == (failed ? STT_BAD_GLYPH : STT_OK));
    }
    CHECK(!memcmp(block + 3*n, g, n));
    if (failed) CHECK(!got);
    else {
        CHECK(!prepare(o, ref, &expected));
        CHECK(!memcmp(expected, got, n));
        memset(block, 0, n);
        CHECK(!bounds(got, o));
        CHECK(!pixels(got, face->glyph));
    }
    free(block);
    return 0;
}

/* Narrow vertical strips exhaust the initial cell pool. Force bisection
   at an odd height and more than one callback batch per output row. */
static int banded(void)
{
    enum { N = 120, H = 257 };
    stt_point points[4*N];
    uint16_t ends[N];
    uint8_t tags[4*N];
    memset(tags, STT_ON_CURVE, sizeof(tags));
    for (unsigned i = 0; i < N; ++i) {
        int x = 128*i;
        points[4*i] = (stt_point){x, 0};
        points[4*i+1] = (stt_point){x + 65, 0};
        points[4*i+2] = (stt_point){x + 65, H*64 - 17};
        points[4*i+3] = (stt_point){x, H*64 - 17};
        ends[i] = 4*i + 3;
    }
    stt_outline shape = {points, tags, ends, 4*N, N, STT_OVERLAP};
    const stt_glyph *g;
    size_t n = stt_outline_bytes(4*N,N);
    stt_memory store = {malloc(n),n};
    CHECK(store.data && !stt_outline_prepare(&shape, STT_GRAY, store, &g));
    n = stt_glyph_raster_scratch_bytes(g);
    stt_memory scratch = {malloc(n), n};
    size_t stride = 2*N + 3, bytes = stride*H;
    stt_bitmap ref = {calloc(1,bytes),bytes,stride}, got = {calloc(1,bytes),bytes,stride};
    CHECK(ref.data && got.data && scratch.data);
    CHECK(!stt_glyph_rasterize(g, (stt_offset){0}, scratch, ref));
    CHECK(!stt_glyph_spans(g, (stt_offset){0}, scratch, collect, &got));
    CHECK(!memcmp(ref.data, got.data, bytes));
    free(got.data);
    free(ref.data);
    free(scratch.data);
    free(store.data);
    return 0;
}

static int edge_cases(void)
{
    stt_point p[] = {{-128,0}, {0,256}, {128,0}};
    uint8_t t[] = {1,0,1};
    uint16_t e = 2;
    stt_outline shape = {p,t,&e,3,1,0};
    size_t n = stt_outline_bytes(3,1);
    unsigned char *block = malloc(2*n + 1);
    CHECK(block);
    const stt_glyph *g, *result;
    stt_memory src = {block,n}, dst = {block+n,n};
    CHECK(!stt_outline_prepare(&shape, STT_MONO, src, &g));
    stt_box box;
    CHECK(!stt_glyph_outline_bounds(g, &box) && box.max.y == 128);
    stt_matrix identity = {65536,0,0,65536};
    CHECK(!stt_glyph_transform(dst,g,identity,(stt_offset){0},&result) && !memcmp(g,result,n));
    CHECK(!stt_glyph_embolden(dst,g,1,-1,&result) && !memcmp(g,result,n));
    CHECK(stt_glyph_embolden(src,g,1,1,&result) == STT_INVALID_ARGUMENT && !result);
    CHECK(stt_glyph_transform(dst,g,identity,(stt_offset){INT32_MAX,0},&result) == STT_OVERFLOW && !result);
    CHECK(stt_glyph_embolden(dst,g,INT32_MIN,1,&result) == STT_OVERFLOW && !result);
    CHECK(stt_glyph_embolden((stt_memory){block+n+1,n},g,2,2,&result) == STT_MISALIGNED && !result);
    CHECK(stt_glyph_embolden((stt_memory){block+n,n-1},g,2,2,&result) == STT_TARGET_TOO_SMALL && !result);
    CHECK(stt_glyph_outline_bounds(NULL,&box) == STT_INVALID_ARGUMENT);
    CHECK(!stt_glyph_outline_bounds(g,&box) && box.max.y == 128);
    stt_stroke style = {.radius = 32};
    size_t required = stt_glyph_stroke_scratch_bytes(g);
    stt_memory work = {malloc(required), required};
    CHECK(work.data && !stt_glyph_stroke(work, g, style, &result));
    stt_bounds tile;
    CHECK(!stt_glyph_bitmap_bounds(result, (stt_offset){0}, &tile));
    CHECK(tile.width && tile.row_bytes == (tile.width + 7)/8);
    CHECK(stt_glyph_stroke(src,g,style,&result) == STT_INVALID_ARGUMENT && !result);
    CHECK(stt_glyph_stroke((stt_memory){(uint8_t *)work.data+1,required-1},g,style,&result)
          == STT_MISALIGNED && !result);
    /* Exhaust a border after parsing has begun, then retry in dirty storage. */
    work.bytes = 256;
    CHECK(stt_glyph_stroke(work,g,style,&result) == STT_SCRATCH_FULL && !result);
    work.bytes = required;
    CHECK(!stt_glyph_stroke(work,g,style,&result));
    style.radius = INT32_MAX;
    CHECK(stt_glyph_stroke(work,g,style,&result) == STT_OVERFLOW && !result);
    style.radius = 32;
    work.bytes = 1;
    CHECK(stt_glyph_stroke(work,g,style,&result) == STT_SCRATCH_FULL && !result);
    style.open = 1;
    style.border = STT_STROKE_INSIDE;
    CHECK(stt_glyph_stroke(work,g,style,&result) == STT_INVALID_ARGUMENT && !result);
    free(work.data);
    free(block);
    return 0;
}

int main(int argc, char **argv)
{
    FT_Library lib;
    CHECK(!edge_cases() && !banded());
    CHECK(argc > 1 && !FT_Init_FreeType(&lib));
    for (int i = 1; i < argc; ++i) {
        FT_Face face;
        CHECK(!FT_New_Face(lib, argv[i], 0, &face));
        CHECK(!FT_Set_Pixel_Sizes(face, 0, 27));
        for (unsigned id = 0; id < (unsigned)face->num_glyphs; ++id)
            for (unsigned op = 0; op < 6; ++op)
                if (compare(face,id,op)) {
                    fprintf(stderr,"%s glyph %u operation %u\n",argv[i],id,op);
                    return 1;
                }
        for (unsigned id = 0; id < (unsigned)face->num_glyphs; ++id)
            for (unsigned op = 0; op < 9; ++op)
                if (stroke(face,id,op)) {
                    fprintf(stderr,"%s glyph %u stroke %u\n",argv[i],id,op);
                    return 1;
                }
        printf("%s: %ld effects, %ld strokes\n", argv[i], 6L * face->num_glyphs, 9L * face->num_glyphs);
        FT_Done_Face(face);
    }
    FT_Done_FreeType(lib);
    return 0;
}
