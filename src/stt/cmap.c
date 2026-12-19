#include "internal.h"

/* Validate each array used by the binary searches. Format 4 glyph-array
   references are individually checked at lookup because their bases vary. */
static int valid(stt_bytes map)
{
    stt_ptr p = map.data;
    switch (u16(p)) {
    case 0: return map.bytes >= 262;
    case 6: return map.bytes >= 10 && u16(p + 8) <= (map.bytes - 10) / 2;
    case 4: {
        if (map.bytes < 16 || (u16(p + 6) & 1)) return 0;
        unsigned n = u16(p + 6) / 2;
        if (!n || n > (map.bytes - 16) / 8) return 0;
        for (unsigned i = 0; i < n; ++i) {
            unsigned start = u16(p + 16 + 2 * (n + i));
            if (start > u16(p + 14 + 2 * i) ||
                (i && start <= u16(p + 12 + 2 * i))) return 0;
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

stt_status stt_select_cmap(stt_bytes table, stt_bytes *out)
{
    stt_ptr p = span(table, 0, 4);
    if (!p || u16(p) || u16(p + 2) > (table.bytes - 4) / 8) return STT_INVALID_FONT;
    int best = 0;
    for (unsigned i = 0; i < u16(p + 2); ++i) {
        stt_ptr entry = p + 4 + 8 * i;
        unsigned platform = u16(entry), encoding = u16(entry + 2);
        if (platform != 0 && !(platform == 3 && (encoding == 1 || encoding == 10)))
            continue;
        size_t pos = u32(entry + 4);
        stt_ptr sub = span(table, pos, 4);
        if (!sub) return STT_INVALID_FONT;
        unsigned format = u16(sub);
        int wide = format == 12 || format == 13;
        if (!wide && format != 0 && format != 4 && format != 6) continue;
        if (wide && !span(table, pos, 8)) return STT_INVALID_FONT;
        size_t length = wide ? u32(sub + 4) : u16(sub + 2);
        if (!span(table, pos, length)) return STT_INVALID_FONT;
        int score = (platform == 3 && encoding == 10) || (!platform && encoding == 4) ? 2 : 1;
        if (score >= best) {
            *out = (stt_bytes){ sub, length };
            best = score;
        }
    }
    if (!best) return STT_OK; /* No supported Unicode mapping. */
    return out->bytes >= 4 && valid(*out) ? STT_OK : STT_INVALID_FONT;
}

static uint32_t lookup(stt_bytes map, uint32_t cp)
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
        while (lo < hi) {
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
    uint32_t id = lookup(face->cmap, cp);
    return id < face->glyphs ? id : 0;
}
