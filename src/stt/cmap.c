#include "internal.h"

/* Validate each array used by the searches with the default rules from
   ttcmap.c. Overlapping format 4 segments occur in released fonts. The
   binary search still finds the first match if both ends ascend. */
static int valid(stt_bytes map, int *unsorted)
{
    stt_ptr p = map.data;
    *unsorted = 0;
    switch (u16(p)) {
    case 0: return map.bytes >= 262;
    case 6: return map.bytes >= 10 && u16(p + 8) <= (map.bytes - 10) / 2;
    case 4: {
        if (map.bytes < 16) return 0;
        unsigned n = u16(p + 6) / 2, last_start = 0, last_end = 0;
        if (n > (map.bytes - 16) / 8) return 0;
        for (unsigned i = 0; i < n; ++i) {
            unsigned end = u16(p + 14 + 2 * i), start = u16(p + 16 + 2 * (n + i));
            size_t field = 16 + 2 * ((size_t)3 * n + i);
            unsigned offset = u16(p + field);
            if (start > end) return 0;
            if (i && (start < last_start || end < last_end)) *unsorted = 1;
            last_start = start;
            last_end = end;
            /* Many fonts only set the range of the final 0xffff segment.
               Lookup checks its offset instead. */
            if (!offset || (i == n - 1 && start == 0xffff)) continue;
            if (offset == 0xffff || field + offset < 16 + (size_t)8 * n ||
                !span(map, field + offset, 2 * (size_t)(end - start + 1))) return 0;
        }
        return 1;
    }
    default: {
        if (map.bytes < 16 || u32(p + 12) > (map.bytes - 16) / 12) return 0;
        uint32_t previous = 0;
        for (uint32_t i = 0; i < u32(p + 12); ++i) {
            stt_ptr g = p + 16 + i * 12;
            if (u32(g) > u32(g + 4) || (i && u32(g) <= previous)) return 0;
            previous = u32(g + 4);
        }
        return 1;
    }
    }
}

/* Select the best intact subtable. Ignore the version like FreeType, and
   skip broken subtables. A face without a usable mapping remains valid. */
void stt_select_cmap(stt_face *f, stt_bytes table)
{
    stt_ptr p = span(table, 0, 4);
    int best = 0;
    for (unsigned i = 0; p && i < u16(p + 2); ++i) {
        stt_ptr entry = span(table, 4 + (size_t)8 * i, 8);
        if (!entry) break;
        unsigned platform = u16(entry), encoding = u16(entry + 2);
        if (platform != 0 && !(platform == 3 && (encoding == 1 || encoding == 10)))
            continue;
        size_t pos = u32(entry + 4);
        stt_ptr sub = pos ? span(table, pos, 4) : NULL;
        if (!sub) continue;
        unsigned format = u16(sub);
        int wide = format == 12 || format == 13;
        if (!wide && format != 0 && format != 4 && format != 6) continue;
        if (wide && !span(table, pos, 8)) continue;
        /* The 16-bit length of format 4 is often wrong. Use the table end. */
        size_t length = wide ? u32(sub + 4) : format == 4 ? table.bytes - pos : u16(sub + 2);
        stt_bytes map = {sub, length};
        int unsorted;
        if (!span(table, pos, length) || length < (wide ? 16u : 4u) || !valid(map, &unsorted))
            continue;
        int score = (platform == 3 && encoding == 10) || (!platform && encoding == 4) ? 2 : 1;
        if (score >= best) {
            f->cmap = map;
            f->cmap_unsorted = unsorted;
            best = score;
        }
    }
}

static uint32_t lookup(stt_bytes map, int unsorted, uint32_t cp)
{
    stt_ptr p = map.data;
    unsigned format = u16(p);
    if (format == 0) return cp < 256 ? p[6 + cp] : 0;
    if (format == 6) {
        uint32_t index = cp - u16(p + 6);
        return index < u16(p + 8) ? u16(p + 10 + 2 * index) : 0;
    }
    if (format == 4) {
        unsigned n = u16(p + 6) / 2, lo = 0, hi = n;
        if (unsorted)
            while (lo < n && cp >= u16(p + 16 + 2 * (n + lo)) && cp > u16(p + 14 + 2 * lo)) ++lo;
        else while (lo < hi) {
            unsigned mid = lo + (hi - lo) / 2;
            if (cp > u16(p + 14 + 2 * mid)) lo = mid + 1;
            else hi = mid;
        }
        if (lo == n) return 0;
        size_t base = 16 + 2 * (n + lo);
        unsigned start = u16(p + base);
        if (cp < start) return 0;
        unsigned delta = u16(p + base + 2 * n);
        size_t field = base + 4 * n;
        unsigned offset = u16(p + field);
        if (!offset) return (cp + delta) & 0xffff;
        if (offset == 0xffff) return 0;
        stt_ptr id = span(map, field + offset + 2 * (cp - start), 2);
        return id && u16(id) ? (u16(id) + delta) & 0xffff : 0;
    }
    uint32_t lo = 0, hi = u32(p + 12);
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        stt_ptr g = p + 16 + 12 * mid;
        if (cp < u32(g)) hi = mid;
        else if (cp > u32(g + 4)) lo = mid + 1;
        else {
            uint32_t id = u32(g + 8);
            if (id > 65535) return 0;
            return format == 13 ? id : id + (cp - u32(g));
        }
    }
    return 0;
}

stt_glyph_id stt_glyph_index(const stt_face *face, uint32_t cp)
{
    if (!face->cmap.data || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return 0;
    uint32_t id = lookup(face->cmap, face->cmap_unsorted, cp);
    return id < face->glyphs ? id : 0;
}
