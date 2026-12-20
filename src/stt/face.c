#include "internal.h"
#include <stdlib.h>

/* Directory records are validated once and always relative to the file,
   even when this face belongs to a collection. */
stt_status stt_table(const stt_face *face, stt_tag tag, stt_bytes *out)
{
    if (!face || !out) return STT_INVALID_ARGUMENT;
    *out = (stt_bytes){0};
    for (unsigned i = 0; i < face->tables; ++i) {
        stt_ptr r = face->directory + i * 16;
        if (u32(r) == tag) {
            out->bytes = u32(r + 12);
            out->data = (stt_ptr)face->file.data + u32(r + 8);
            return STT_OK;
        }
    }
    return STT_NOT_FOUND;
}

uint32_t stt_units_per_em(const stt_face *face) { return face->upem; }
uint32_t stt_glyph_count(const stt_face *face) { return face->glyphs; }
size_t stt_axis_count(const stt_face *face) { return face->axes; }

stt_status stt_axis_at(const stt_face *face, size_t i, stt_axis *out)
{
    if (!face || !out) return STT_INVALID_ARGUMENT;
    if (i >= face->axes) return STT_BAD_AXIS;
    stt_ptr r = face->axis_records + i * 20;
    *out = (stt_axis){ u32(r), s32(r + 4), s32(r + 8), s32(r + 12), u16(r + 16), u16(r + 18) };
    return STT_OK;
}

size_t stt_named_instance_count(const stt_face *face)
{
    return face ? face->instance_count : 0;
}

stt_status stt_named_instance_at(const stt_face *face, size_t index, stt_named_instance *out,
                                 stt_axis_value *axes, size_t capacity)
{
    if (!face || !out || (!axes && capacity)) return STT_INVALID_ARGUMENT;
    if (index >= face->instance_count) return STT_NOT_FOUND;
    if (axes && capacity < face->axes) return STT_TARGET_TOO_SMALL;
    stt_ptr p = face->instances + index * face->instance_stride;
    unsigned end = 4u + 4u * face->axes;
    *out = (stt_named_instance){u16(p), face->instance_stride == end ? 0xffff : u16(p + end)};
    if (axes) {
        for (unsigned i = 0; i < face->axes; ++i)
            axes[i] = (stt_axis_value){u32(face->axis_records + i*20), s32(p + 4 + i*4)};
    }
    return STT_OK;
}

static stt_status directory(stt_face *f, uint32_t index)
{
    stt_bytes file = f->file;
    stt_ptr p = span(file, 0, 12);
    if (!p) return STT_INVALID_FONT;
    if (u32(p) == STT_TAG('t','t','c','f')) {
        if (u32(p + 4) != 0x10000 && u32(p + 4) != 0x20000) return STT_UNSUPPORTED;
        uint32_t count = u32(p + 8);
        if (!count || count > (file.bytes - 12) / 4) return STT_INVALID_FONT;
        if (index >= count) return STT_BAD_FACE_INDEX;
        p = span(file, u32(p + 12 + (size_t)index * 4), 12);
        if (!p) return STT_INVALID_FONT;
    } else if (index) return STT_BAD_FACE_INDEX;

    if (u32(p) != 0x10000 && u32(p) != STT_TAG('O','T','T','O') &&
        u32(p) != STT_TAG('t','r','u','e')) return STT_UNSUPPORTED;
    f->tables = u16(p + 4);
    f->directory = p + 12;
    size_t base = (size_t)(f->directory - (stt_ptr)file.data);
    if (!span(file, base, 16u * f->tables)) return STT_INVALID_FONT;
    for (unsigned i = 0; i < f->tables; ++i) {
        stt_ptr r = f->directory + i * 16;
        if (!span(file, u32(r + 8), u32(r + 12))) return STT_INVALID_FONT;
    }
    return STT_OK;
}

static stt_status read_axes(stt_face *f, stt_bytes table)
{
    stt_ptr p = span(table, 0, 16);
    if (!p || u32(p) != 0x10000 || u16(p + 4) < 16 || u16(p + 10) != 20)
        return STT_INVALID_FONT;
    f->axes = u16(p + 8);
    f->axis_records = span(table, u16(p + 4), 20u * f->axes);
    if (!f->axis_records) return STT_INVALID_FONT;
    f->instance_count = u16(p + 12);
    f->instance_stride = u16(p + 14);
    if (f->instance_count) {
        unsigned bytes = 4u + 4u * f->axes;
        if (f->instance_stride != bytes && f->instance_stride != bytes + 2)
            return STT_INVALID_FONT;
        f->instances = span(table, u16(p + 4) + 20u * f->axes,
                            (size_t)f->instance_stride * f->instance_count);
        if (!f->instances) return STT_INVALID_FONT;
    }
    for (unsigned i = 0; i < f->axes; ++i) {
        stt_axis axis;
        stt_axis_at(f, i, &axis);
        if (axis.minimum > axis.default_value || axis.default_value > axis.maximum)
            return STT_INVALID_FONT;
    }
    return STT_OK;
}

static stt_status parse(stt_bytes file, uint32_t index, stt_face *f)
{
    if (!file.data) return STT_INVALID_ARGUMENT;
    *f = (stt_face){0};
    f->file = file;
    f->retained = sizeof(*f);
    stt_status status = directory(f, index);
    if (status != STT_OK) return status;

    stt_bytes table;
    int bitmap_header = stt_table(f, STT_TAG('h','e','a','d'), &table) == STT_NOT_FOUND;
    if (bitmap_header && stt_table(f, STT_TAG('b','h','e','d'), &table))
        return STT_INVALID_FONT;
    if (table.bytes < 54) return STT_INVALID_FONT;
    f->italic = !!(u16((stt_ptr)table.data + 44) & 2);
    f->head_flags = u16((stt_ptr)table.data + 16);
    f->loca_format = u16((stt_ptr)table.data + 50);
    f->upem = u16((stt_ptr)table.data + 18);
    if (f->upem < 16 || f->upem > 16384) return STT_INVALID_FONT;
    if (stt_table(f, STT_TAG('m','a','x','p'), &table) || table.bytes < 6)
        return STT_INVALID_FONT;
    f->maxp = table;
    f->glyphs = u16((stt_ptr)table.data + 4);
    if (!f->glyphs) return STT_INVALID_FONT;
    if (table.bytes >= 14) {
        stt_ptr maxp = table.data;
        f->max_points = u16(maxp + 6);
        if (u16(maxp + 10) > f->max_points) f->max_points = u16(maxp + 10);
    }
    stt_table(f, STT_TAG('g','l','y','f'), &f->glyf);
    stt_table(f, STT_TAG('l','o','c','a'), &f->loca);
    stt_table(f, STT_TAG('h','m','t','x'), &f->hmtx);
    if (!stt_table(f, STT_TAG('V','A','R','C'), &f->varc)) {
        stt_ptr h = span(f->varc, 0, 24);
        if (!h || u32(h) != 65536) return STT_INVALID_FONT;
        for (unsigned i = 4; i <= 20; i += 4) {
            unsigned off = u32(h+i);
            if (!off && i != 4 && i != 20) continue;
            if (off < 24 || off >= f->varc.bytes) return STT_INVALID_FONT;
        }
    }

    stt_ptr p;
    if (!bitmap_header) {
        /* Follow FreeType's SFNT preference for USE_TYPO_METRICS, then
           horizontal metrics, with OS/2 fallback for empty horizontal values. */
        if (stt_table(f, STT_TAG('h','h','e','a'), &table) || table.bytes < 36)
            return STT_INVALID_FONT;
        p = table.data;
        f->hmetrics = u16(p + 34);
        f->ascender = s16(p + 4);
        f->descender = s16(p + 6);
        int gap = s16(p + 8);
        if (!stt_table(f, STT_TAG('O','S','/','2'), &table) && table.bytes >= 78) {
            p = table.data;
            /* The Latin auto-fitter avoids horizontal alignment for
               italics. Prefer OS/2 fsSelection over head.macStyle. */
            if (u16(p) != 0xffff) f->italic = !!(u16(p + 62) & 513);
            int typo = u16(p + 62) & 128;
            if (typo || (!f->ascender && !f->descender)) {
                f->ascender = s16(p + 68);
                f->descender = s16(p + 70);
                gap = s16(p + 72);
                if (!typo && !f->ascender && !f->descender) {
                    f->ascender = u16(p + 74);
                    f->descender = -s16(p + 76);
                    gap = 0;
                }
            }
        }
        f->height = f->ascender - f->descender + gap;
    }
    /* Pair the index with its own image table, even when both color
       and monochrome strikes are present. */
    static const stt_tag pairs[][2] = {
        { STT_TAG('C','B','L','C'), STT_TAG('C','B','D','T') },
        { STT_TAG('E','B','L','C'), STT_TAG('E','B','D','T') },
        { STT_TAG('b','l','o','c'), STT_TAG('b','d','a','t') }
    };
    for (unsigned i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
        if (stt_table(f, pairs[i][0], &table)) continue;
        p = span(table, 0, 8);
        if (p && (u16(p) == 2 || u16(p) == 3) && u32(p + 4) <= 65535 &&
            u32(p + 4) <= (table.bytes - 8) / 48) {
            f->locations = table;
            stt_table(f, pairs[i][1], &f->bitmaps);
            f->strikes = p + 8;
            f->strike_count = u32(p + 4);
        }
        break;
    }
    if (!f->strike_count && !stt_table(f, STT_TAG('s','b','i','x'), &table)) {
        p = span(table,0,8);
        if (p && u16(p) == 1 && u32(p+4) <= 65535 && u32(p+4) <= (table.bytes-8)/4) {
            f->sbix = table;
            f->strike_count = u32(p+4);
        }
    }
    if (bitmap_header && (!f->strikes || f->glyf.data)) return STT_INVALID_FONT;
    f->vertical_top = f->ascender;
    f->vertical_bottom = f->descender;
    if (!stt_table(f, STT_TAG('O','S','/','2'), &table) && table.bytes >= 78) {
        f->vertical_top = s16((stt_ptr)table.data + 68);
        f->vertical_bottom = s16((stt_ptr)table.data + 70);
    }
    if (!stt_table(f, STT_TAG('v','h','e','a'), &table) && table.bytes >= 36) {
        f->vmetrics = u16((stt_ptr)table.data + 34);
        stt_table(f, STT_TAG('v','m','t','x'), &f->vmtx);
    }
    stt_table(f, STT_TAG('f','p','g','m'), &f->fpgm);
    stt_table(f, STT_TAG('p','r','e','p'), &f->prep);
    stt_table(f, STT_TAG('c','v','t',' '), &f->cvt);
    stt_table(f, STT_TAG('g','a','s','p'), &f->gasp);
    stt_table(f, STT_TAG('h','d','m','x'), &f->hdmx);
    if (!stt_table(f, STT_TAG('p','o','s','t'), &table) && table.bytes >= 16)
        f->fixed_pitch = u32((stt_ptr)table.data + 12) != 0;
    if (f->glyf.data) f->tricky = stt_is_tricky(f);
    stt_table(f, STT_TAG('a','v','a','r'), &f->avar);
    stt_table(f, STT_TAG('g','v','a','r'), &f->gvar);
    stt_table(f, STT_TAG('c','v','a','r'), &f->cvar);
    stt_table(f, STT_TAG('H','V','A','R'), &f->hvar);
    stt_table(f, STT_TAG('V','V','A','R'), &f->vvar);
    stt_table(f, STT_TAG('M','V','A','R'), &f->mvar);
    if (!stt_table(f, STT_TAG('f','v','a','r'), &table)) {
        status = read_axes(f, table);
        if (status != STT_OK) return status;
    }
    if (f->varc.data && !f->axes && f->gvar.bytes >= 20)
        f->private_axes = u16((stt_ptr)f->gvar.data + 4);
    if (!f->glyf.data) {
        status = stt_cff_open(f);
        if (status) return status;
    }
    stt_index_metadata(f);
    if (!stt_table(f, STT_TAG('c','m','a','p'), &table))
        return stt_select_cmap(table, &f->cmap);
    return STT_OK;
}

static const stt_layout face_layout = { sizeof(stt_face), offsetof(stt_face_alignment, value) };

static int is_woff(stt_bytes file)
{
    return file.data && file.bytes >= 4 && u32(file.data) == STT_TAG('w','O','F','F');
}

#ifdef STT_BROTLI
static int is_woff2(stt_bytes file)
{
    return file.data && file.bytes >= 4 && u32(file.data) == STT_TAG('w','O','F','2');
}

/* Shrink convenience allocations before any internal pointers are published.
   The caller-storage path never allocates and leaves the suffix reusable. */
static stt_status open_woff2(stt_bytes file, uint32_t index, stt_memory *mem,
                             int owned, const stt_face **out)
{
    stt_memory work = {(uint8_t *)mem->data + sizeof(stt_face), mem->bytes - sizeof(stt_face)};
    size_t bytes;
    uint32_t faces;
    stt_status rc = stt_woff2(file,index,work,&bytes,&faces);
    if (rc) return rc;
    if (owned) {
        void *compact = realloc(mem->data, sizeof(stt_face)+bytes);
        if (compact) mem->data = compact;
    }
    stt_face *face = mem->data;
    rc = parse((stt_bytes){face+1,bytes},0,face);
    if (rc) return rc;
    face->collection_count = faces;
    face->retained += bytes;
    *out = face;
    return STT_OK;
}
#endif

stt_status stt_face_layout(stt_bytes file, uint32_t index, stt_layout *out)
{
    if (!out) return STT_INVALID_ARGUMENT;
#ifdef STT_BROTLI
    if (is_woff2(file)) {
        size_t bytes;
        stt_status rc = stt_woff2(file,index,(stt_memory){0},&bytes,NULL);
        if (rc) return rc;
        *out = face_layout;
        out->bytes += bytes;
        return STT_OK;
    }
#endif
    if (is_woff(file)) {
        if (index) return STT_BAD_FACE_INDEX;
        size_t bytes;
        stt_status rc = stt_woff(file, NULL, &bytes);
        if (rc) return rc;
        *out = face_layout;
        out->bytes += bytes;
        return STT_OK;
    }
    stt_face temp;
    stt_status status = parse(file, index, &temp);
    if (status == STT_OK) *out = face_layout;
    return status;
}

stt_status stt_face_init(stt_bytes file, uint32_t index, stt_memory mem, const stt_face **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    stt_status status = check_storage(mem, face_layout);
    if (status != STT_OK) return status;
#ifdef STT_BROTLI
    if (is_woff2(file)) return open_woff2(file,index,&mem,0,out);
#endif
    int expanded = is_woff(file);
    if (expanded) {
        if (index) return STT_BAD_FACE_INDEX;
        if (file.bytes < 44) return STT_INVALID_FONT;
        size_t bytes = u32((stt_ptr)file.data + 16);
        if (bytes > mem.bytes - sizeof(stt_face)) return STT_TARGET_TOO_SMALL;
        uint8_t *sfnt = (uint8_t *)mem.data + sizeof(stt_face);
        status = stt_woff(file, sfnt, &bytes);
        if (status) return status;
        file = (stt_bytes){sfnt, bytes};
    }
    status = parse(file, index, mem.data);
    if (status == STT_OK) {
        stt_face *face = mem.data;
        if (expanded) face->retained += file.bytes;
        *out = face;
    }
    return status;
}

stt_status stt_face_create(stt_bytes file, uint32_t index, const stt_face **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    stt_layout layout = face_layout;
#ifdef STT_BROTLI
    if (is_woff2(file)) {
        stt_status rc = stt_face_layout(file,index,&layout);
        if (rc) return rc;
        for (;;) {
            stt_memory mem = {malloc(layout.bytes),layout.bytes};
            if (!mem.data) return STT_OUT_OF_MEMORY;
            rc = open_woff2(file,index,&mem,1,out);
            if (!rc) return STT_OK;
            free(mem.data);
            if (rc != STT_SCRATCH_FULL || layout.bytes >= (128u<<20)) return rc;
            layout.bytes *= 2;
        }
    }
#endif
    if (is_woff(file)) {
        stt_status rc = stt_face_layout(file, index, &layout);
        if (rc) return rc;
    }
    stt_memory mem = { malloc(layout.bytes), layout.bytes };
    if (!mem.data) return STT_OUT_OF_MEMORY;
    stt_status status = stt_face_init(file, index, mem, out);
    if (status != STT_OK) free(mem.data);
    return status;
}

size_t stt_face_bytes(const stt_face *face) { return face->retained; }

void stt_face_destroy(const stt_face *face) { free((void *)face); }
