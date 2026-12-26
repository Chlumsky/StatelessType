/* Embedded SFNT bitmaps. All ranges refer to the original immutable file. */
#include "internal.h"
#include <string.h>

size_t stt_strike_count(const stt_face *face)
{
    return face ? face->strike_count : 0;
}

stt_status stt_strike_at(const stt_face *face, size_t index, stt_strike *out)
{
    if (!face || !out) return STT_INVALID_ARGUMENT;
    if (index >= face->strike_count) return STT_NOT_FOUND;
    if (face->sbix.data) {
        size_t off = u32((stt_ptr)face->sbix.data+8+4*index);
        stt_ptr p = span(face->sbix,off,4);
        if (!p || !u16(p)) return STT_INVALID_FONT;
        *out = (stt_strike){u16(p),u16(p),32};
        return STT_OK;
    }
    stt_ptr r = face->strikes + index * 48;
    *out = (stt_strike){ r[44], r[45], r[46] };
    return STT_OK;
}

/* Index formats 1 and 3 use dense offset arrays, 4 uses sparse pairs
   with a sentinel. Formats 2 and 5 share one set of big glyph metrics. */
static stt_status locate(stt_bytes sub, unsigned ordinal, unsigned id,
                         stt_bytes images, stt_bytes *record, stt_ptr *metrics)
{
    stt_ptr h = sub.data, p;
    unsigned format = u16(h);
    uint64_t start, end;
    if (format == 1 || format == 3) {
        unsigned n = format == 1 ? 4 : 2;
        p = span(sub, 8 + n * ordinal, 2 * n);
        if (!p) return STT_INVALID_FONT;
        start = n == 4 ? u32(p) : u16(p);
        end = n == 4 ? u32(p + 4) : u16(p + 2);
    } else if (format == 4 || format == 5 || format == 2) {
        if (format != 2) {
            unsigned base = format == 4 ? 12 : 24;
            unsigned step = format == 4 ? 4 : 2;
            if (sub.bytes < base) return STT_INVALID_FONT;
            uint32_t count = u32(h + base - 4);
            if (count > 65536 || !span(sub, base, step * (count + (format == 4))))
                return STT_INVALID_FONT;
            p = h + base;
            for (ordinal = 0; ordinal < count; ++ordinal, p += step)
                if (u16(p) == id) break;
            if (ordinal == count) return STT_NOT_FOUND;
            if (format == 4) {
                start = u16(p + 2);
                end = u16(p + 6);
            }
        }
        if (format != 4) {
            if (sub.bytes < 20) return STT_INVALID_FONT;
            *metrics = h + 12;
            start = (uint64_t)ordinal * u32(h + 8);
            end = start + u32(h + 8);
        }
    } else return STT_UNSUPPORTED;
    if (start == end) return STT_NOT_FOUND;
    start += u32(h + 4);
    end += u32(h + 4);
    if (start < 4 || end < start || end > images.bytes) return STT_INVALID_FONT;
    *record = (stt_bytes){ (stt_ptr)images.data + (size_t)start, (size_t)(end - start) };
    return STT_OK;
}

static stt_status unpack(stt_bytes record, stt_ptr m, unsigned format,
                         unsigned depth, stt_strike_image *out)
{
    stt_ptr p = record.data;
    size_t n = record.bytes;
    unsigned prefix;
    switch (format) {
    case 1: case 2: case 17: prefix = 5; break;
    case 6: case 7: case 18: prefix = 8; break;
    case 8: prefix = 6; break;
    case 9: prefix = 8; break;
    case 5: case 19: prefix = 0; break;
    default: return STT_UNSUPPORTED;
    }
    if (n < prefix) return STT_INVALID_FONT;
    if (prefix) m = p;
    if (!m) return STT_INVALID_FONT;
    p += prefix;
    n -= prefix;
    stt_strike_image image = {0};
    image.width = m[1];
    image.height = m[0];
    image.left = (int)(m[2] ^ 128) - 128;
    image.top = (int)(m[3] ^ 128) - 128;
    image.advance = m[4];
    image.depth = depth;
    if (format == 8 || format == 9) {
        if (n < 2 || u16(p) > (n-2)/4) return STT_INVALID_FONT;
        image.encoding = STT_COMPOUND;
        image.data = (stt_bytes){p+2,4u*u16(p)};
    } else if (format >= 17) {
        if (n < 4 || !u32(p) || u32(p) > n - 4) return STT_INVALID_FONT;
        image.encoding = STT_PNG;
        image.data = (stt_bytes){ p + 4, u32(p) };
    } else {
        if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 32)
            return STT_UNSUPPORTED;
        unsigned bits = image.width * depth, padded = (bits + 7) & ~7u;
        /* FreeType also accepts mislabeled byte-aligned monochrome rows. */
        if (format == 1 || format == 6 ||
            (depth == 1 && (format == 2 || format == 7) &&
             n == padded / 8 * image.height && n > (bits * image.height + 7) / 8))
            bits = padded;
        image.row_bits = bits;
        image.data = (stt_bytes){ p, (bits * image.height + 7) / 8 };
        if (image.data.bytes > n) return STT_INVALID_FONT;
    }
    *out = image;
    return STT_OK;
}

/* Scale a design distance to whole pixels like FT_MulFix(v, scale) >> 6. */
static int pixels(const stt_face *f, int v, unsigned ppem)
{
    int64_t scale = ((int64_t)ppem * 4194304 + f->upem / 2) / f->upem, x = v * scale;
    x = (x + (x < 0 ? -32768 : 32768)) / 65536;
    return (int)((x - (x < 0 ? 63 : 0)) / 64);
}

/* An sbix graphic is placed relative to the lower left corner of the box
   of a simple outline, which is usually otherwise unused. Follow ttgload.c
   in taking the left side from hmtx and leaving composites alone. */
static void anchor(const stt_face *f, unsigned id, unsigned ppem, stt_strike_image *image)
{
    stt_bytes glyph;
    if (stt_glyph_data(f, id, &glyph)) return;
    stt_ptr h = span(glyph, 0, 10);
    if (!h || s16(h) <= 0) return;
    int32_t advance, bearing;
    stt_read_metrics(f->hmtx, f->hmetrics, id, &advance, &bearing);
    image->left += pixels(f, bearing, ppem);
    image->top += pixels(f, s16(h + 4), ppem);
}

static stt_status apple(const stt_face *f, size_t index, unsigned id, stt_strike_image *out)
{
    const unsigned requested = id;
    stt_bytes t = f->sbix;
    stt_ptr offsets = (stt_ptr)t.data + 8;
    size_t start = u32(offsets+4*index);
    size_t end = index+1 == f->strike_count ? t.bytes : u32(offsets+4*index+4);
    size_t header = 8u+4u*f->glyphs;
    if (start < 8+4*f->strike_count || end > t.bytes || start > end || header > end-start)
        return STT_INVALID_FONT;
    stt_ptr strike = (stt_ptr)t.data + start;
    int flip = 0;
    for (unsigned depth=0; depth<=4; ++depth) {
        if (id >= f->glyphs) return STT_INVALID_FONT;
        size_t a = u32(strike+4+4*id), b = u32(strike+8+4*id);
        if (a == b) return STT_NOT_FOUND;
        if (a < header || b > end-start || b < a || b-a < 8) return STT_INVALID_FONT;
        stt_ptr p = strike+a;
        uint32_t type = u32(p+4);
        if (type == STT_TAG('d','u','p','e') || type == STT_TAG('f','l','i','p')) {
            if (b-a < 10) return STT_INVALID_FONT;
            flip ^= type == STT_TAG('f','l','i','p');
            id = u16(p+8);
            continue;
        }
        if (type != STT_TAG('p','n','g',' ')) return STT_UNSUPPORTED;
        if (b-a < 41 || memcmp(p+8,"\211PNG\r\n\032\n",8))
            return STT_INVALID_FONT;
        unsigned w = u32(p+24), h = u32(p+28);
        if (!w || !h || w>65535 || h>65535) return STT_INVALID_FONT;
        int32_t width, bearing;
        stt_read_metrics(f->hmtx,f->hmetrics,id,&width,&bearing);
        unsigned advance = ((uint32_t)width*u16(strike)+f->upem/2)/f->upem;
        *out = (stt_strike_image){.encoding=STT_PNG, .data={p+8,b-a-8},
            .width=w,.height=h,.depth=32,.left=s16(p),.top=s16(p+2)+(int)h,
            .advance=(int)advance,.flipped=flip};
        anchor(f,requested,u16(strike),out);
        return STT_OK;
    }
    return STT_INVALID_FONT;
}

stt_status stt_strike_lookup(const stt_face *face, size_t index, stt_glyph_id id,
                             stt_strike_image *out)
{
    if (!face || !out) return STT_INVALID_ARGUMENT;
    *out = (stt_strike_image){0};
    if (id >= face->glyphs) return STT_BAD_GLYPH;
    if (index >= face->strike_count) return STT_NOT_FOUND;
    if (face->sbix.data) return apple(face,index,id,out);
    stt_ptr r = face->strikes + 48 * index;
    if (id < u16(r + 40) || id > u16(r + 42)) return STT_NOT_FOUND;
    size_t bytes = u32(r + 4), count = u32(r + 8);
    stt_ptr a = span(face->locations, u32(r), bytes);
    if (!a || count > bytes / 8 || count > 65536) return STT_INVALID_FONT;
    for (size_t i = 0; i < count; ++i) {
        stt_ptr range = a + 8 * i;
        unsigned first = u16(range);
        if (id < first || id > u16(range + 2)) continue;
        size_t offset = u32(range + 4);
        if (offset < count * 8 || offset > bytes - 8) return STT_INVALID_FONT;
        stt_bytes sub = { a + offset, bytes - offset }, record;
        stt_ptr metrics = NULL;
        stt_status rc = locate(sub, id - first, id, face->bitmaps, &record, &metrics);
        if (rc) return rc;
        rc = unpack(record, metrics, u16(a + offset + 2), r[46], out);
        if (!rc && out->encoding == STT_COMPOUND) {
            out->face = face;
            out->index = index;
        }
        return rc;
    }
    return STT_NOT_FOUND;
}

/* Components combine by bitwise OR. Bound recursion and total work even
   for a cyclic or highly repetitive component graph. */
static stt_status components(stt_bitmap dst, const stt_strike_image *im,
                             unsigned x, unsigned y, unsigned level, unsigned *budget)
{
    if (level > 16 || !*budget) return STT_INVALID_FONT;
    --*budget;
    if (im->encoding == STT_PACKED) {
        stt_ptr src = im->data.data;
        for (unsigned j=0; j<im->height; ++j) {
            uint8_t *row = dst.data+(y+j)*dst.stride;
            for (unsigned i=0; i<im->width*im->depth; ++i) {
                unsigned bit = j*im->row_bits+i, out = x*im->depth+i;
                if (src[bit/8] & (128u >> (bit%8))) row[out/8] |= 128u >> (out%8);
            }
        }
        return STT_OK;
    }
    if (im->encoding != STT_COMPOUND) return STT_UNSUPPORTED;
    if (!im->face || !im->data.data || im->data.bytes%4) return STT_INVALID_ARGUMENT;
    for (size_t i=0; i<im->data.bytes; i+=4) {
        stt_ptr p = (stt_ptr)im->data.data+i;
        stt_strike_image child;
        stt_status rc = stt_strike_lookup(im->face,im->index,u16(p),&child);
        if (rc) return rc;
        if (p[2]>127 || p[3]>127 || p[2]+child.width>im->width ||
            p[3]+child.height>im->height || child.depth!=im->depth) return STT_INVALID_FONT;
        rc = components(dst,&child,x+p[2],y+p[3],level+1,budget);
        if (rc) return rc;
    }
    return STT_OK;
}

stt_status stt_strike_copy(stt_bitmap dst, const stt_strike_image *im)
{
    if (!im) return STT_INVALID_ARGUMENT;
    if (im->encoding != STT_PACKED && im->encoding != STT_COMPOUND) return STT_UNSUPPORTED;
    if (im->width > 255 || im->height > 255 || !im->depth || im->depth > 32)
        return STT_INVALID_ARGUMENT;
    unsigned bits = im->width * im->depth, bytes = (bits + 7) / 8;
    if (!bits || !im->height) return STT_OK;
    if (!dst.data || dst.stride < bytes || dst.bytes < bytes ||
        im->height - 1 > (dst.bytes - bytes) / dst.stride) return STT_TARGET_TOO_SMALL;
    if (im->encoding == STT_COMPOUND) {
        unsigned budget = 65536;
        for (unsigned y=0; y<im->height; ++y) memset(dst.data+y*dst.stride,0,bytes);
        return components(dst,im,0,0,0,&budget);
    }
    if (!im->data.data || im->row_bits < bits || im->row_bits > bytes * 8 ||
        im->data.bytes < (im->row_bits * im->height + 7) / 8) return STT_INVALID_ARGUMENT;
    stt_ptr src = im->data.data;
    for (unsigned y = 0; y < im->height; ++y) {
        unsigned bit = y * im->row_bits, shift = bit % 8;
        stt_ptr row = src + bit / 8;
        uint8_t *d = dst.data + y * dst.stride;
        if (!shift) memcpy(d, row, bytes);
        else for (unsigned x = 0; x < bytes; ++x) {
            unsigned v = (unsigned)row[x] << shift;
            if (8 * (x + 1) < bits + shift) v |= row[x + 1] >> (8 - shift);
            d[x] = (uint8_t)v;
        }
        if (bits % 8) d[bytes - 1] &= (uint8_t)(255u << (8 - bits % 8));
    }
    return STT_OK;
}
