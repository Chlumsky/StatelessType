/* Design coordinates and OpenType ItemVariationStores. All offsets are
   relative to the containing table, store, or variation data subtable. */
#include "variation.h"

static stt_bytes tail(stt_bytes data, size_t offset)
{
    stt_ptr p = span(data, offset, 1);
    return (stt_bytes){p, p ? data.bytes - offset : 0};
}

int stt_region_scalar(const stt_font *font, stt_ptr region)
{
    int64_t s = 65536;
    for (unsigned i = 0; i < font->face->axes; ++i, region += 6) {
        int a = s16(region) * 4, peak = s16(region + 2) * 4, b = s16(region + 4) * 4;
        int x = (int)font->normalized[i];
        if (!peak || peak == x || a > peak || peak > b || (a < 0 && b > 0)) continue;
        if (x <= a || x >= b) return 0;
        s = x < peak ? nearest(s * (x - a), peak - a) : nearest(s * (b - x), b - peak);
    }
    return (int)s;
}

/* Resolve every region once during font setup. The glyph path then
   only reads cached weights, region indices and the selected delta row. */
static unsigned advance_regions(stt_bytes table, stt_bytes *regions)
{
    stt_ptr h = span(table, 0, 12);
    if (!h) return 0;
    stt_bytes store = tail(table, u32(h + 4));
    stt_ptr p = span(store, 0, 8);
    if (!p) return 0;
    *regions = tail(store, u32(p + 2));
    return regions->bytes < 4 ? 0 : u16((stt_ptr)regions->data + 2);
}

size_t stt_weight_count(const stt_face *face)
{
    if (!face->axes) return 0;
    stt_bytes regions;
    stt_ptr g = span(face->gvar, 0, 20);
    unsigned count = g ? u16(g + 6) : 0;
    count += advance_regions(face->hvar, &regions);
    count += advance_regions(face->vvar, &regions);
    return count;
}

stt_status stt_cache_weights(stt_font *font)
{
    const stt_face *f = font->face;
    int32_t *dest = (int32_t *)(font->normalized + f->axes) + f->axes;
    stt_bytes tables[2] = {f->hvar, f->vvar};
    for (unsigned i = 0; i < 2; ++i) {
        stt_bytes regions;
        unsigned count = advance_regions(tables[i], &regions);
        if (i) font->vertical_weights = dest;
        else font->horizontal_weights = dest;
        if (!count) continue;
        size_t stride = 6u * f->axes;
        if (u16(regions.data) != f->axes || count > (regions.bytes - 4) / stride)
            return STT_INVALID_FONT;
        for (unsigned j = 0; j < count; ++j)
            *dest++ = stt_region_scalar(font, (stt_ptr)regions.data + 4 + j * stride);
    }
    return stt_cache_tuples(font, dest);
}

static stt_status item(const stt_font *font, stt_bytes store, unsigned outer,
                       unsigned inner, const int32_t *weights, int32_t *result)
{
    *result = 0;
    if (outer == 65535 && inner == 65535) return STT_OK;
    stt_ptr h = span(store, 0, 8);
    if (!h || u16(h) != 1 || outer >= u16(h + 6) ||
        !span(store, 8, 4u * u16(h + 6))) return STT_INVALID_FONT;
    stt_bytes regions = tail(store, u32(h + 2));
    stt_bytes data = tail(store, u32(h + 8 + 4 * outer));
    stt_ptr r = span(regions, 0, 4), p = span(data, 0, 6);
    if (!r || u16(r) != font->face->axes || !p || inner >= u16(p)) return STT_INVALID_FONT;
    unsigned words = u16(p + 2) & 32767, count = u16(p + 4);
    unsigned unit = p[2] & 128 ? 2 : 1;
    size_t stride = (words + count) * unit, region_bytes = 6u * u16(r);
    if (words > count || !span(data, 6, 2 * count) ||
        (stride && (data.bytes - 6 - 2 * count) / stride <= inner) ||
        (region_bytes && (regions.bytes - 4) / region_bytes < u16(r + 2)))
        return STT_INVALID_FONT;
    stt_ptr row = p + 6 + 2 * count + inner * stride;
    int64_t sum = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned index = u16(p + 6 + 2 * i);
        if (index >= u16(r + 2)) return STT_INVALID_FONT;
        unsigned width = i < words ? 2 * unit : unit;
        int32_t delta = width == 4 ? s32(row) : width == 2 ? s16(row) : (*row ^ 128) - 128;
        if (delta) {
            int w = weights ? weights[index] : stt_region_scalar(font, r + 4 + index * region_bytes);
            sum += (int64_t)delta * w;
        }
        row += width;
    }
    sum = (sum + 32768) >> 16;
    if (sum < INT16_MIN || sum > INT16_MAX) return STT_OVERFLOW;
    *result = (int32_t)sum;
    return STT_OK;
}

static stt_status mapped(const stt_font *font, stt_bytes t, unsigned store,
                         unsigned map, unsigned id, const int32_t *weights, int32_t *result)
{
    unsigned outer = 0, inner = id;
    if (map) {
        stt_bytes m = tail(t, map);
        stt_ptr p = span(m, 0, 4);
        if (!p || *p > 1 || p[1] >= 64 || (*p && m.bytes < 6)) return STT_INVALID_FONT;
        size_t header = *p ? 6 : 4;
        unsigned count = *p ? u32(p + 2) : u16(p + 2);
        unsigned width = 1 + (p[1] >> 4), bits = 1 + (p[1] & 15);
        if (!count || count > (m.bytes - header) / width) return STT_INVALID_FONT;
        p += header + (id < count ? id : count - 1) * width;
        uint32_t v = 0;
        while (width--) v = (v << 8) | *p++;
        outer = v >> bits;
        inner = v & ((1u << bits) - 1);
    }
    return item(font, tail(t, store), outer, inner, weights, result);
}

stt_status stt_advance_delta(const stt_font *font, stt_bytes t, unsigned id, int32_t *delta)
{
    stt_ptr p = span(t, 0, 12);
    if (!p || u16(p) != 1) return STT_INVALID_FONT;
    const int32_t *weights = t.data == font->face->hvar.data ? font->horizontal_weights
                                                              : font->vertical_weights;
    return mapped(font, t, u32(p + 4), u32(p + 8), id, weights, delta);
}

static stt_status remap(stt_font *font, stt_bytes t)
{
    unsigned n = font->face->axes;
    stt_ptr h = span(t, 0, 8);
    if (!h || u16(h + 6) != n || (u16(h) != 1 && u16(h) != 2)) return STT_INVALID_FONT;
    size_t pos = 8;
    for (unsigned i = 0; i < n; ++i) {
        stt_ptr p = span(t, pos, 2);
        if (!p || !span(t, pos + 2, 4u * u16(p))) return STT_INVALID_FONT;
        unsigned count = u16(p);
        pos += 2 + 4 * count;
        int x = (int)font->normalized[i];
        for (unsigned j = 1; j < count; ++j) {
            stt_ptr pair = p + 2 + 4 * j;
            int a = s16(pair - 4) * 4, b = s16(pair) * 4;
            if (x < a || x > b || a >= b) continue;
            int from = s16(pair - 2) * 4, to = s16(pair + 2) * 4;
            font->normalized[i] = (long)(from + nearest((int64_t)(x - a) * (to - from), b - a));
            break;
        }
    }
    if (u16(h) == 2) {
        stt_ptr p = span(t, pos, 8);
        if (!p) return STT_INVALID_FONT;
        if (!u32(p + 4)) return STT_OK;
        /* All avar2 deltas use the same intermediate coordinate vector. */
        int32_t *d = (int32_t *)(font->normalized + n);
        for (unsigned i = 0; i < n; ++i) {
            stt_status rc = mapped(font, t, u32(p + 4), u32(p), i, NULL, d + i);
            if (rc) return rc;
        }
        for (unsigned i = 0; i < n; ++i) {
            long x = font->normalized[i] + 4 * d[i];
            font->normalized[i] = x < -65536 ? -65536 : x > 65536 ? 65536 : x;
        }
    }
    return STT_OK;
}

stt_status stt_normalize(stt_font *font, const stt_axis_value *coords)
{
    const stt_face *f = font->face;
    for (unsigned i = 0; i < f->axes; ++i) {
        stt_axis a;
        stt_axis_at(f, i, &a);
        int64_t mid = a.default_value, x = coords[i].value - mid;
        int64_t range = x < 0 ? mid - a.minimum : a.maximum - mid;
        font->normalized[i] = x ? (long)nearest(x * 65536, range) : 0;
    }
    if (f->avar.data) {
        stt_status rc = remap(font, f->avar);
        if (rc) return rc;
    }
    stt_status status = stt_cache_weights(font);
    if (status || !f->mvar.data) return status;
    stt_ptr p = span(f->mvar, 0, 12);
    if (!p || u16(p) != 1 || u16(p + 6) < 8 ||
        u16(p + 8) > (f->mvar.bytes - 12) / u16(p + 6)) return STT_INVALID_FONT;
    stt_bytes store = tail(f->mvar, u16(p + 10));
    for (unsigned i = 0; i < u16(p + 8); ++i) {
        stt_ptr record = p + 12 + i * u16(p + 6);
        int32_t *dest;
        switch (u32(record)) {
        case STT_TAG('h','a','s','c'): dest = &font->asc_delta; break;
        case STT_TAG('h','d','s','c'): dest = &font->desc_delta; break;
        case STT_TAG('h','l','g','p'): dest = &font->gap_delta; break;
        case STT_TAG('u','n','d','o'): dest = &font->undo; break;
        case STT_TAG('u','n','d','s'): dest = &font->unds; break;
        case STT_TAG('s','t','r','o'): dest = &font->stro; break;
        case STT_TAG('s','t','r','s'): dest = &font->strs; break;
        case STT_TAG('x','h','g','t'): dest = &font->xhgt; break;
        case STT_TAG('c','p','h','t'): dest = &font->cpht; break;
        default: continue;
        }
        stt_status rc = item(font, store, u16(record + 4), u16(record + 6), NULL, dest);
        if (rc) return rc;
    }
    return STT_OK;
}
