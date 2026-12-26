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

/* Check a complete store, as tt_var_load_item_variation_store does before
   using any of it. Offsets can share a subtable, which could repeat the same
   index checks billions of times. Bound the setup time by leaving excessive
   repetitions to the lookup in item(). Never reject a store for sharing. */
static int valid_store(stt_bytes store, unsigned axes)
{
    stt_ptr h = span(store, 0, 8);
    unsigned count = h ? u16(h + 6) : 0;
    if (!count || u16(h) != 1 || !span(store, 8, 4u * count)) return 0;
    stt_bytes list = tail(store, u32(h + 2));
    stt_ptr r = span(list, 0, 4);
    if (!r || u16(r) != axes || u16(r + 2) >= 32768 ||
        (axes && u16(r + 2) > (list.bytes - 4) / (6u * axes))) return 0;
    size_t checks = store.bytes + (1u << 20);
    for (unsigned i = 0; i < count; ++i) {
        stt_bytes data = tail(store, u32(h + 8 + 4 * i));
        stt_ptr p = span(data, 0, 6);
        if (!p) return 0;
        unsigned words = u16(p + 2) & 32767, regions = u16(p + 4);
        size_t stride = (size_t)(words + regions) * (p[2] & 128 ? 2 : 1);
        if (words > regions || regions > u16(r + 2) ||
            !span(data, 6, 2 * regions) ||
            (stride && u16(p) > (data.bytes - 6 - 2 * regions) / stride)) return 0;
        for (unsigned j = 0; j < regions && checks; ++j, --checks)
            if (u16(p + 6 + 2 * j) >= u16(r + 2)) return 0;
    }
    return 1;
}

/* True for an existing delta set or the explicit no-variation index. */
static int has_item(stt_bytes store, unsigned outer, unsigned inner)
{
    if (outer == 65535 && inner == 65535) return 1;
    stt_ptr h = store.data;
    return outer < u16(h + 6) && inner < u16(h + u32(h + 8 + 4 * outer));
}

typedef struct { stt_ptr entries; unsigned count, width, bits; } index_map;

static int read_map(stt_bytes t, size_t offset, index_map *map)
{
    stt_bytes m = tail(t, offset);
    stt_ptr p = span(m, 0, 4);
    if (!p || *p > 1 || p[1] >= 64 || (*p && m.bytes < 6)) return 0;
    size_t header = *p ? 6 : 4;
    map->count = *p ? u32(p + 2) : u16(p + 2);
    map->width = 1 + (p[1] >> 4);
    map->bits = 1 + (p[1] & 15);
    map->entries = p + header;
    return map->count <= (m.bytes - header) / map->width;
}

static void map_entry(const index_map *map, unsigned i, unsigned *outer, unsigned *inner)
{
    stt_ptr p = map->entries + (size_t)i * map->width;
    uint32_t v = 0;
    for (unsigned k = 0; k < map->width; ++k) v = (v << 8) | p[k];
    *outer = v >> map->bits;
    *inner = v & ((1u << map->bits) - 1);
    if (v == UINT32_MAX) *outer = *inner = 65535;
}

static int valid_map(stt_bytes t, size_t offset, stt_bytes store)
{
    index_map map;
    if (!offset) return 1;
    if (!read_map(t, offset, &map)) return 0;
    for (unsigned i = 0; i < map.count; ++i) {
        unsigned outer, inner;
        map_entry(&map, i, &outer, &inner);
        if (!has_item(store, outer, inner)) return 0;
    }
    return 1;
}

/* These tables are optional. FreeType ignores each one that fails its
   checks and falls back to gvar phantom points or default metrics. Do the
   same once per face, so later lookups never fail on a damaged table. */
void stt_check_variations(stt_face *f)
{
    unsigned axes = f->axes + f->private_axes;
    stt_bytes *advances[2] = {&f->hvar, &f->vvar};
    for (unsigned i = 0; i < 2; ++i) {
        stt_bytes t = *advances[i];
        stt_ptr p = span(t, 0, 12);
        if (!axes || !p || u16(p) != 1 || !valid_store(tail(t, u32(p + 4)), axes) ||
            !valid_map(t, u32(p + 8), tail(t, u32(p + 4)))) *advances[i] = (stt_bytes){0};
    }
    stt_ptr p = span(f->mvar, 0, 12);
    int ok = axes && p && u16(p) == 1 && u16(p + 6) >= 8 &&
             u16(p + 8) <= (f->mvar.bytes - 12) / u16(p + 6) &&
             valid_store(tail(f->mvar, u16(p + 10)), axes);
    for (unsigned i = 0; ok && i < u16(p + 8); ++i) {
        stt_ptr r = p + 12 + (size_t)i * u16(p + 6);
        ok = has_item(tail(f->mvar, u16(p + 10)), u16(r + 4), u16(r + 6));
    }
    if (!ok) f->mvar = (stt_bytes){0};
}

/* The store passed valid_store, except for region indices beyond its limit.
   Items beyond the end have no variation. */
static stt_status item(const stt_font *font, stt_bytes store, unsigned outer,
                       unsigned inner, const int32_t *weights, int32_t *result)
{
    *result = 0;
    if (outer == 65535 && inner == 65535) return STT_OK;
    stt_ptr h = span(store, 0, 8);
    if (!h || u16(h) != 1 || !span(store, 8, 4u * u16(h + 6))) return STT_INVALID_FONT;
    if (outer >= u16(h + 6)) return STT_OK;
    stt_bytes regions = tail(store, u32(h + 2));
    stt_bytes data = tail(store, u32(h + 8 + 4 * outer));
    stt_ptr r = span(regions, 0, 4), p = span(data, 0, 6);
    if (!r || u16(r) != font->face->axes || !p) return STT_INVALID_FONT;
    if (inner >= u16(p)) return STT_OK;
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
    /* Long deltas can exceed 16 bits. Leave headroom for later sums. */
    if (sum < -(1 << 24) || sum > 1 << 24) return STT_OVERFLOW;
    *result = (int32_t)sum;
    return STT_OK;
}

static stt_status mapped(const stt_font *font, stt_bytes t, unsigned store,
                         unsigned map, unsigned id, const int32_t *weights, int32_t *result)
{
    unsigned outer = 0, inner = id;
    if (map) {
        index_map m;
        if (!read_map(t, map, &m)) return STT_INVALID_FONT;
        if (m.count) map_entry(&m, id < m.count ? id : m.count - 1, &outer, &inner);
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

/* Like FreeType, use the segment maps only if every one is complete, and
   the version 2 adjustment only with an intact store and index map. */
static stt_status remap(stt_font *font, stt_bytes t)
{
    unsigned n = font->face->axes;
    stt_ptr h = span(t, 0, 8);
    if (!h || u16(h + 6) != n || (u16(h) != 1 && u16(h) != 2)) return STT_OK;
    size_t pos = 8;
    for (unsigned i = 0; i < n; ++i) {
        stt_ptr p = span(t, pos, 2);
        if (!p || !span(t, pos + 2, 4u * u16(p))) return STT_OK;
        pos += 2 + 4 * u16(p);
    }
    pos = 8;
    for (unsigned i = 0; i < n; ++i) {
        stt_ptr p = h + pos;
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
        if (!p || !u32(p + 4) || !valid_store(tail(t, u32(p + 4)), n) ||
            !valid_map(t, u32(p), tail(t, u32(p + 4)))) return STT_OK;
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
    /* avar can map a requested setting back to the default design. Such an
       instance uses the rounding rules of the default outlines. */
    font->varied = 0;
    for (unsigned i = 0; i < f->axes; ++i)
        if (font->normalized[i]) font->varied = 1;
    if (!font->varied) return STT_OK;
    stt_status status = stt_cache_weights(font);
    if (status || !f->mvar.data) return status;
    stt_ptr p = f->mvar.data;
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
        /* Also wrap every sum with a metric. */
        *dest = wrap16(*dest);
    }
    return STT_OK;
}
