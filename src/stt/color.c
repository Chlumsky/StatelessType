/* Immutable views of CPAL, COLR v0 and SVG tables. */
#include "raster.h"

static stt_status palette_table(const stt_face *f, stt_bytes *t)
{
    stt_status rc = stt_table(f, STT_TAG('C','P','A','L'), t);
    if (rc) return rc;
    stt_ptr p = span(*t,0,12);
    if (!p || !span(*t,12,2u*u16(p+4)) || !span(*t,u32(p+8),4u*u16(p+6)))
        return STT_INVALID_FONT;
    return u16(p) > 1 ? STT_UNSUPPORTED : STT_OK;
}

stt_status stt_palette_info(const stt_face *f, unsigned *palettes, unsigned *entries)
{
    if (!palettes || !entries) return STT_INVALID_ARGUMENT;
    stt_bytes t;
    stt_status rc = palette_table(f,&t);
    if (rc) return rc;
    stt_ptr p = t.data;
    *palettes = u16(p+4);
    *entries = u16(p+2);
    return STT_OK;
}

stt_status stt_palette_color(const stt_face *f, unsigned palette, unsigned entry, stt_color *out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    stt_bytes t;
    stt_status rc = palette_table(f,&t);
    if (rc) return rc;
    stt_ptr p = t.data;
    if (palette >= u16(p+4) || entry >= u16(p+2)) return STT_NOT_FOUND;
    unsigned first = u16(p+12+2*palette);
    if (first + u16(p+2) > u16(p+6)) return STT_INVALID_FONT;
    stt_ptr c = p + u32(p+8) + 4*(first+entry);
    *out = (stt_color){c[0],c[1],c[2],c[3]};
    return STT_OK;
}

stt_status stt_color_layers(const stt_face *f, stt_glyph_id id, stt_layer *layers,
                            size_t capacity, size_t *count)
{
    if (!f || !count || (!layers && capacity)) return STT_INVALID_ARGUMENT;
    *count = 0;
    if (id >= f->glyphs) return STT_BAD_GLYPH;
    stt_bytes t;
    stt_status rc = stt_table(f,STT_TAG('C','O','L','R'),&t);
    if (rc) return rc;
    stt_ptr p = span(t,0,14);
    if (!p) return STT_INVALID_FONT;
    if (u16(p) > 1) return STT_UNSUPPORTED;
    unsigned lo = 0, hi = u16(p+2);
    stt_ptr base = span(t,u32(p+4),6*hi);
    stt_ptr records = span(t,u32(p+8),4u*u16(p+12));
    if (!base || !records) return STT_INVALID_FONT;
    while (lo < hi) {
        unsigned mid = (lo+hi)/2;
        stt_ptr r = base+6*mid;
        if (id < u16(r)) hi = mid;
        else if (id > u16(r)) lo = mid+1;
        else {
            unsigned start = u16(r+2), n = u16(r+4);
            if (!n || start+n > u16(p+12)) return STT_INVALID_FONT;
            *count = n;
            if (!layers) return STT_OK;
            if (capacity < n) return STT_TARGET_TOO_SMALL;
            for (unsigned i=0; i<n; ++i) {
                stt_ptr q = records+4*(start+i);
                if (u16(q) >= f->glyphs) return STT_INVALID_FONT;
                layers[i] = (stt_layer){u16(q),u16(q+2)};
            }
            return STT_OK;
        }
    }
    return STT_NOT_FOUND;
}

stt_status stt_svg_document(const stt_face *f, stt_glyph_id id, stt_svg *out)
{
    if (!f || !out) return STT_INVALID_ARGUMENT;
    *out = (stt_svg){0};
    if (id >= f->glyphs) return STT_BAD_GLYPH;
    stt_bytes t;
    stt_status rc = stt_table(f, STT_TAG('S','V','G',' '), &t);
    if (rc) return rc;
    stt_ptr p = span(t,0,10);
    if (!p) return STT_INVALID_FONT;
    if (u16(p)) return STT_UNSUPPORTED;
    size_t off = u32(p+2);
    stt_ptr list = span(t,off,2);
    if (!list || off < 10) return STT_INVALID_FONT;
    stt_bytes data = {list,t.bytes-off};
    unsigned lo=0, hi=u16(list);
    if (!span(data,2,12*hi)) return STT_INVALID_FONT;
    while (lo < hi) {
        unsigned mid = (lo+hi)/2;
        stt_ptr r = list+2+12*mid;
        if (id < u16(r)) hi = mid;
        else if (id > u16(r+2)) lo = mid+1;
        else {
            size_t bytes = u32(r+8);
            stt_ptr doc = span(data,u32(r+4),bytes);
            if (!doc || !bytes || u16(r+2) >= f->glyphs) return STT_INVALID_FONT;
            *out = (stt_svg){{doc,bytes},u16(r),u16(r+2),bytes >= 2 && u16(doc)==0x1f8b};
            return STT_OK;
        }
    }
    return STT_NOT_FOUND;
}

stt_status stt_color_bounds(const stt_paint *layers, size_t count, stt_offset d,
                            stt_bounds *out, size_t *scratch_bytes)
{
    if (!layers || !count || !out || !scratch_bytes) return STT_INVALID_ARGUMENT;
    int64_t left=0, right=0, top=0, bottom=0;
    size_t max_bytes=0;
    for (size_t i=0; i<count; ++i) {
        const stt_glyph *g = layers[i].glyph;
        if (!g || g->target > STT_LIGHT) return STT_INVALID_ARGUMENT;
        stt_bounds b;
        stt_status rc = stt_glyph_bitmap_bounds(g,d,&b);
        if (rc) return rc;
        int64_t r = (int64_t)b.left+b.width, y = (int64_t)b.top-b.height;
        if (!i || b.left < left) left = b.left;
        if (!i || b.top > top) top = b.top;
        if (!i || r > right) right = r;
        if (!i || y < bottom) bottom = y;
        size_t pixels = b.row_bytes*b.rows;
        if (pixels > SIZE_MAX-g->scratch_bytes) return STT_OVERFLOW;
        if (pixels+g->scratch_bytes > max_bytes) max_bytes = pixels+g->scratch_bytes;
    }
    if (right-left > 65535 || top-bottom > 65535) return STT_OVERFLOW;
    uint32_t w = (uint32_t)(right-left), h = (uint32_t)(top-bottom);
    *out = (stt_bounds){(int32_t)left,(int32_t)top,w,h,4*w,h};
    *scratch_bytes = max_bytes;
    return STT_OK;
}

stt_status stt_color_rasterize(const stt_paint *layers, size_t count, stt_offset d,
                               stt_memory scratch, stt_bitmap dst)
{
    stt_bounds all;
    size_t bytes;
    stt_status rc = stt_color_bounds(layers,count,d,&all,&bytes);
    if (rc || !all.rows || !all.row_bytes) return rc;
    if (!dst.data || dst.stride < all.row_bytes || dst.bytes < all.row_bytes ||
        all.rows-1 > (dst.bytes-all.row_bytes)/dst.stride) return STT_TARGET_TOO_SMALL;
    if (!scratch.data || scratch.bytes < bytes) return STT_SCRATCH_FULL;
    if ((uintptr_t)scratch.data % offsetof(aligned_pool, value)) return STT_MISALIGNED;
    for (size_t y=0; y<all.rows; ++y) memset(dst.data+y*dst.stride,0,all.row_bytes);
    for (size_t i=0; i<count; ++i) {
        const stt_glyph *g = layers[i].glyph;
        stt_bounds b;
        rc = stt_glyph_bitmap_bounds(g,d,&b);
        if (rc) return rc;
        if (!b.width || !b.height) continue;
        size_t n = b.row_bytes*b.rows;
        stt_memory work = {scratch.data,scratch.bytes-n};
        stt_bitmap mask = {(uint8_t *)scratch.data+work.bytes,n,b.row_bytes};
        rc = stt_glyph_rasterize(g,d,work,mask);
        if (rc) return rc;
        stt_color c = layers[i].color;
        for (size_t y=0; y<b.rows; ++y) {
            uint8_t *p = dst.data+(y+all.top-b.top)*dst.stride+4*(b.left-all.left);
            for (size_t x=0; x<b.width; ++x,p+=4) {
                /* Match tt_face_colr_blend_layer's two truncations. */
                unsigned a = c.a * mask.data[y*b.row_bytes+x] / 255;
                p[0] = p[0]*(255-a)/255 + c.b*a/255;
                p[1] = p[1]*(255-a)/255 + c.g*a/255;
                p[2] = p[2]*(255-a)/255 + c.r*a/255;
                p[3] = p[3]*(255-a)/255 + a;
            }
        }
    }
    return STT_OK;
}
/* Each COLR v1 operation follows at most one edge. The caller owns traversal
   order and cycle detection. Offsets in records are relative to that record. */
static unsigned offset24(stt_ptr p) { return ((unsigned)u16(p)<<8) | p[2]; }

static stt_status node(stt_bytes t, size_t offset, stt_paint_node *out)
{
    static const uint8_t lengths[] = {
        0,6,5,9,16,20,16,20,12,16,6,3,7,7,8,12,8,12,12,16,6,10,10,14,
        6,10,10,14,8,12,12,16,8,7
    };
    stt_ptr p = span(t,offset,1);
    if (!p || !*p) return STT_INVALID_FONT;
    unsigned fmt = *p;
    if (fmt >= sizeof(lengths)) return STT_UNSUPPORTED;
    if (!span(t,offset,lengths[fmt])) return STT_INVALID_FONT;
    unsigned children = fmt==1 ? p[1] : fmt==32 ? 2 : fmt>=10;
    *out = (stt_paint_node){(uint32_t)offset,fmt,children,{p,lengths[fmt]}};
    return STT_OK;
}

static stt_status paint_table(const stt_face *f, stt_bytes *t)
{
    stt_status rc = stt_table(f,STT_TAG('C','O','L','R'),t);
    if (rc) return rc;
    if (t->bytes < 2) return STT_INVALID_FONT;
    if (!u16(t->data)) return STT_NOT_FOUND;
    if (u16(t->data)!=1) return STT_UNSUPPORTED;
    return t->bytes >= 34 ? STT_OK : STT_INVALID_FONT;
}

stt_status stt_paint_root(const stt_face *f, stt_glyph_id id, stt_paint_node *out)
{
    if (!f || !out) return STT_INVALID_ARGUMENT;
    if (id >= f->glyphs) return STT_BAD_GLYPH;
    stt_bytes t;
    stt_status rc = paint_table(f,&t);
    if (rc) return rc;
    size_t base = u32((stt_ptr)t.data+14);
    if (!base) return STT_NOT_FOUND;
    stt_ptr list = span(t,base,4);
    if (!list || u32(list) > (t.bytes-base-4)/6) return STT_INVALID_FONT;
    size_t lo=0, hi=u32(list);
    while (lo < hi) {
        size_t mid = lo+(hi-lo)/2;
        stt_ptr r = list+4+mid*6;
        if (id < u16(r)) hi=mid;
        else if (id > u16(r)) lo=mid+1;
        else {
            size_t delta=u32(r+2);
            if (delta < 4+6*(size_t)u32(list) || delta >= t.bytes-base)
                return STT_INVALID_FONT;
            return node(t,base+delta,out);
        }
    }
    return STT_NOT_FOUND;
}

stt_status stt_paint_child(const stt_face *f, const stt_paint_node *parent,
                           unsigned index, stt_paint_node *out)
{
    if (!f || !parent || !out) return STT_INVALID_ARGUMENT;
    stt_bytes t;
    stt_status rc = paint_table(f,&t);
    if (rc) return rc;
    stt_paint_node current;
    rc = node(t,parent->offset,&current);
    if (rc) return rc;
    if (index >= current.children) return STT_NOT_FOUND;
    stt_ptr p = current.record.data;
    size_t base=current.offset, delta;
    if (current.format == 11) return stt_paint_root(f,u16(p+1),out);
    if (current.format == 1) {
        base = u32((stt_ptr)t.data+18);
        stt_ptr list = span(t,base,4);
        if (!base || !list || u32(list) > (t.bytes-base-4)/4 ||
            index >= u32(list) || u32(p+2) >= u32(list)-index) return STT_INVALID_FONT;
        delta = u32(list+4+4*((size_t)u32(p+2)+index));
    } else delta = offset24(p+(index ? 5 : 1));
    if (!delta || delta >= t.bytes-base) return STT_INVALID_FONT;
    return node(t,base+delta,out);
}
