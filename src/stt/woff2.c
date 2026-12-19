/* WOFF 2 setup. Use the existing table reconstruction algorithms with
   a bounded memory reader and a private allocator in caller storage. */
#define FT2_BUILD_LIBRARY
#include <freetype/internal/ftobjs.h>
#include <freetype/internal/ftstream.h>
#include <freetype/internal/ftcalc.h>
#include <freetype/internal/wofftypes.h>
#include <freetype/tttags.h>
#include "internal.h"
#include <string.h>

typedef union block block;
union block {
    struct { block *prev; int released; } link;
    long double align;
    void *ptr;
};
typedef struct {
    uint8_t *next;
    size_t left;
    block *last;
    int full;
    void *output;
} arena;

/* Brotli and the reconstruction core use disjoint lifetimes. During
   reconstruction most releases (notably the per-glyph arrays) are LIFO.
   Deferred releases collapse as soon as the newer allocations are gone. */
static void *take(void *opaque, size_t bytes)
{
    arena *a = opaque;
    if (bytes > a->left || a->left < sizeof(block) ||
        (bytes + sizeof(block)-1)/sizeof(block) >= a->left/sizeof(block)) {
        a->full = 1;
        return NULL;
    }
    block *b = (block *)a->next;
    b->link.prev = a->last;
    b->link.released = 0;
    a->last = b;
    size_t used = (1 + (bytes + sizeof(block)-1)/sizeof(block))*sizeof(block);
    a->next += used;
    a->left -= used;
    return b+1;
}

static void drop(void *opaque, void *ptr)
{
    arena *a = opaque;
    if (!ptr) return;
    block *b = (block *)ptr - 1;
    b->link.released = 1;
    while (a->last && a->last->link.released) {
        b = a->last;
        a->left += (size_t)(a->next - (uint8_t *)b);
        a->next = (uint8_t *)b;
        a->last = b->link.prev;
    }
}

static void *grow(arena *a, void *old, size_t before, size_t bytes)
{
    /* The SFNT prefix cannot move while the reconstruction core owns it. */
    if (old == a->output) { a->full = 1; return NULL; }
    void *p = take(a,bytes);
    if (p) {
        memcpy(p,old,before);
        drop(a,old);
    }
    return p;
}

static int read_bytes(FT_Stream s, void *dst, size_t count)
{
    if (count > s->size - s->pos) return FT_Err_Invalid_Table;
    if (dst) memcpy(dst,s->base+s->pos,count);
    s->pos += (FT_ULong)count;
    return 0;
}

static int seek(FT_Stream s, FT_ULong pos)
{
    if (pos > s->size) return FT_Err_Invalid_Table;
    s->pos = pos;
    return 0;
}

static FT_ULong number(FT_Stream s, unsigned width, FT_Error *error)
{
    *error = read_bytes(s,NULL,width);
    if (*error) return 0;
    stt_ptr p = s->base + s->pos - width;
    return width == 1 ? *p : width == 2 ? u16(p) : u32(p);
}

static void open_memory(FT_Stream s, FT_Byte *data, FT_ULong bytes)
{
    s->base = data;
    s->size = bytes;
    s->pos = 0;
}

#define STT_WOFF2_CORE
#ifndef FT_CONFIG_OPTION_USE_BROTLI
#define FT_CONFIG_OPTION_USE_BROTLI
#endif
#undef FT_LOCAL
#undef FT_LOCAL_DEF
#define FT_LOCAL(t) static inline t
#define FT_LOCAL_DEF(t) static inline t
#undef FT_STREAM_POS
#undef FT_STREAM_SEEK
#undef FT_STREAM_SKIP
#undef FT_STREAM_READ
#undef FT_READ_BYTE
#undef FT_READ_USHORT
#undef FT_READ_SHORT
#undef FT_READ_ULONG
#define FT_STREAM_POS() stream->pos
#define FT_STREAM_SEEK(n) FT_SET_ERROR(seek(stream,(n)))
#define FT_STREAM_SKIP(n) FT_SET_ERROR(read_bytes(stream,NULL,(n)))
#define FT_STREAM_READ(d,n) FT_SET_ERROR(read_bytes(stream,(d),(n)))
#define FT_READ_BYTE(v) ((v) = (FT_Byte)number(stream,1,&error), error)
#define FT_READ_USHORT(v) ((v) = (FT_UShort)number(stream,2,&error), error)
#define FT_READ_SHORT(v) ((v) = (FT_Short)number(stream,2,&error), error)
#define FT_READ_ULONG(v) ((v) = number(stream,4,&error), error)
#define FT_Stream_OpenMemory open_memory
#define FT_Stream_Close(s) ((void)0)
#undef FT_NEW
#undef FT_QNEW_ARRAY
#undef FT_QALLOC
#undef FT_QREALLOC
#undef FT_FREE
#define FT_QALLOC(p,n) (error = ((p) = take(memory->user,(n))) ? 0 : FT_Err_Out_Of_Memory)
#define FT_NEW(p) FT_QALLOC(p,sizeof(*(p)))
#define FT_QNEW_ARRAY(p,n) FT_QALLOC(p,sizeof(*(p))*(size_t)(n))
#define FT_QREALLOC(p,b,n) (error = ((p) = grow(memory->user,(p),(b),(n))) ? 0 : FT_Err_Out_Of_Memory)
#define FT_FREE(p) do { drop(memory->user,(p)); (p) = NULL; } while (0)
#include "../sfnt/woff2tags.c"
#include "../sfnt/sfwoff2.c"

typedef struct {
    unsigned tables, selected, faces;
    uint32_t flavor, packed, offset;
    size_t raw, estimate;
} directory;

static uint64_t pad(uint64_t n) { return (n+3) & ~UINT64_C(3); }

/* Layout uses no table arrays. During initialization populate the shared
   directory and select the indices of just the requested collection face. */
static stt_status inspect(stt_bytes file, uint32_t index, directory *d,
                          WOFF2_Table tables, WOFF2_Table *indices)
{
    stt_ptr h = span(file,0,48);
    if (!h || u32(h+8) != file.bytes) return STT_INVALID_FONT;
    FT_StreamRec reader = {0};
    FT_Stream stream = &reader;
    FT_Error error;
    open_memory(stream,(FT_Byte *)h,(FT_ULong)file.bytes);
    stream->pos = 48;
    d->tables = d->selected = u16(h+12);
    d->faces = 1;
    d->flavor = u32(h+4);
    d->packed = u32(h+20);
    if (!d->tables || d->tables > 4095 || !d->packed) return STT_INVALID_FONT;
    uint64_t raw = 0, original = 12 + 16*d->tables;
    for (unsigned i = 0; i < d->tables; ++i) {
        WOFF2_TableRec r = {0};
        if (FT_READ_BYTE(r.FlagByte)) return STT_INVALID_FONT;
        unsigned code = r.FlagByte & 63, version = r.FlagByte >> 6;
        if (code == 63) {
            if (FT_READ_ULONG(r.Tag)) return STT_INVALID_FONT;
        } else r.Tag = woff2_known_tags((FT_Byte)code);
        if (ReadBase128(stream,&r.dst_length)) return STT_INVALID_FONT;
        int outline = r.Tag == TTAG_glyf || r.Tag == TTAG_loca;
        int transformed = outline ? !version : version != 0;
        if ((outline && version && version != 3) ||
            (!outline && version && (r.Tag != TTAG_hmtx || version != 1)))
            return STT_UNSUPPORTED;
        r.flags = version;
        r.TransformLength = r.dst_length;
        if (transformed) {
            r.flags |= WOFF2_FLAGS_TRANSFORM;
            if (ReadBase128(stream,&r.TransformLength) ||
                (r.Tag == TTAG_loca && r.TransformLength)) return STT_INVALID_FONT;
        }
        r.src_offset = (FT_ULong)raw;
        r.src_length = r.TransformLength;
        raw += r.src_length;
        original += pad(r.dst_length);
        if (raw > MAX_SFNT_SIZE) return STT_OVERFLOW;
        if (tables) {
            tables[i] = r;
            indices[i] = tables+i;
        }
    }
    if (!raw) return STT_INVALID_FONT;
    d->raw = (size_t)raw;
    d->estimate = (size_t)(original < WOFF2_DEFAULT_MAX_SIZE ? original : WOFF2_DEFAULT_MAX_SIZE);
    if (d->flavor == TTAG_ttcf) {
        FT_ULong version;
        FT_UShort faces;
        if (FT_READ_ULONG(version) || (version != 65536 && version != 131072) ||
            Read255UShort(stream,&faces) || !faces) return STT_INVALID_FONT;
        d->faces = faces;
        for (unsigned i = 0; i < faces; ++i) {
            FT_UShort count;
            FT_ULong flavor;
            if (Read255UShort(stream,&count) || !count || count > d->tables ||
                FT_READ_ULONG(flavor)) return STT_INVALID_FONT;
            if (i == index) { d->selected = count; d->flavor = (uint32_t)flavor; }
            for (unsigned j = 0; j < count; ++j) {
                FT_UShort k;
                if (Read255UShort(stream,&k) || k >= d->tables) return STT_INVALID_FONT;
                if (indices && i == index) indices[j] = tables+k;
            }
        }
    }
    if (index >= d->faces) return STT_BAD_FACE_INDEX;
    if (d->flavor != 65536 && d->flavor != TTAG_OTTO && d->flavor != TTAG_true)
        return STT_UNSUPPORTED;
    d->offset = (uint32_t)stream->pos;
    uint64_t end = (uint64_t)d->offset + d->packed;
    if (end > file.bytes) return STT_INVALID_FONT;
    if (u32(h+28)) {
        if (pad(end) != u32(h+28) || !u32(h+32) || !u32(h+36)) return STT_INVALID_FONT;
        end = pad(end) + u32(h+32);
    } else if (u32(h+32) || u32(h+36)) return STT_INVALID_FONT;
    if (u32(h+40)) {
        if (pad(end) != u32(h+40)) return STT_INVALID_FONT;
        end = pad(end) + u32(h+44);
    } else if (u32(h+44)) return STT_INVALID_FONT;
    return end <= file.bytes && pad(end) == pad(file.bytes) ? STT_OK : STT_INVALID_FONT;
}

static stt_status decompress(arena *a, stt_ptr src, size_t packed, uint8_t *raw, size_t bytes)
{
    arena temp = *a;
    BrotliDecoderState *state = BrotliDecoderCreateInstance(take,drop,&temp);
    if (!state) return STT_SCRATCH_FULL;
    BrotliDecoderResult rc = BrotliDecoderDecompressStream(state,&packed,&src,&bytes,&raw,NULL);
    BrotliDecoderDestroyInstance(state);
    if (temp.full) return STT_SCRATCH_FULL;
    return rc == BROTLI_DECODER_RESULT_SUCCESS && !bytes && !packed ? STT_OK : STT_INVALID_FONT;
}

stt_status stt_woff2(stt_bytes file, uint32_t index, stt_memory work, size_t *bytes, uint32_t *faces)
{
    directory d;
    stt_status rc = inspect(file,index,&d,NULL,NULL);
    if (rc) return rc;
    /* Additional room for transformed glyph padding, decoder history and
       the largest temporary glyph. Reuse decoder storage for reconstruction. */
    size_t extra = d.raw < (1u<<23) ? 2*d.raw : (1u<<24);
    size_t limit = d.estimate + 4096 + d.estimate/4;
    if (limit > WOFF2_DEFAULT_MAX_SIZE) limit = WOFF2_DEFAULT_MAX_SIZE;
    /* Include the entire output reservation even if the declared glyf
       size is much larger than the transformed input. */
    size_t need = limit + d.raw + extra + 131072u + d.tables*128u;
    need = (need+7) & ~(size_t)7;
    if (!work.data) { *bytes = need; return STT_OK; }
    if (work.bytes < need) return STT_TARGET_TOO_SMALL;
    limit += (work.bytes-need)/2;
    if (limit > WOFF2_DEFAULT_MAX_SIZE) limit = WOFF2_DEFAULT_MAX_SIZE;
    limit = (limit+7) & ~(size_t)7;
    uint8_t *sfnt = work.data;
    typedef struct { char pad; block value; } aligned_block;
    size_t alignment = offsetof(aligned_block,value);
    size_t start = limit + (alignment - (uintptr_t)(sfnt+limit)%alignment)%alignment;
    arena a = {sfnt+start, work.bytes-start, NULL, 0, sfnt};
    WOFF2_Table tables = take(&a,d.tables*sizeof(*tables));
    WOFF2_Table *indices = take(&a,d.tables*sizeof(*indices));
    uint8_t *raw = take(&a,d.raw);
    if (a.full) return STT_SCRATCH_FULL;
    rc = inspect(file,index,&d,tables,indices);
    if (rc) return rc;
    for (unsigned i = 1; i < d.selected; ++i) {
        WOFF2_Table r = indices[i];
        unsigned j = i;
        while (j && indices[j-1]->Tag > r->Tag) {
            indices[j] = indices[j-1];
            --j;
        }
        if (j && indices[j-1]->Tag == r->Tag) return STT_INVALID_FONT;
        indices[j] = r;
    }
    rc = decompress(&a,(stt_ptr)file.data+d.offset,d.packed,raw,d.raw);
    if (rc) return rc;

    unsigned power = 1, selector = 0;
    while (power*2 <= d.selected) { power *= 2; ++selector; }
    uint8_t *p = sfnt;
    for (int i = 3; i >= 0; --i) *p++ = (uint8_t)(d.flavor >> (8*i));
    unsigned fields[] = {d.selected,16*power,selector,16*(d.selected-power)};
    for (unsigned i = 0; i < 4; ++i) {
        *p++ = (uint8_t)(fields[i] >> 8);
        *p++ = (uint8_t)fields[i];
    }
    WOFF2_HeaderRec header = {0};
    WOFF2_InfoRec info = {0};
    header.num_tables = (FT_UShort)d.selected;
    info.header_checksum = compute_ULong_sum(sfnt,12);
    struct FT_MemoryRec_ memory = {0};
    memory.user = &a;
    FT_ULong capacity = (FT_ULong)limit;
    FT_Error err = reconstruct_font(raw,(FT_ULong)d.raw,indices,&header,&info,&sfnt,&capacity,&memory);
    if (a.full) return STT_SCRATCH_FULL;
    if (err || header.actual_sfnt_size > limit) return STT_INVALID_FONT;
    *bytes = header.actual_sfnt_size;
    *faces = d.faces;
    return STT_OK;
}
