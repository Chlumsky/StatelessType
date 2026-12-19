/* WOFF 1 container to SFNT, following FreeType sfwoff.c. The directory
   is sorted by tag, but physical table order determines SFNT offsets. */
#include "internal.h"
#include <string.h>

static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v >> 16);
    put16(p + 2, v);
}

static uint64_t padded4(uint64_t n) { return (n + 3) & ~UINT64_C(3); }

/* Validation and expansion use the same traversal. The layout pass
   validates every offset and length before permitting an allocation. */
stt_status stt_woff(stt_bytes file, uint8_t *dst, size_t *bytes)
{
    stt_ptr h = span(file, 0, 44);
    if (!h || u32(h + 8) != file.bytes) return STT_INVALID_FONT;
    uint32_t flavor = u32(h + 4), total = u32(h + 16);
    if (flavor != 0x10000 && flavor != STT_TAG('O','T','T','O') &&
        flavor != STT_TAG('t','r','u','e')) return STT_UNSUPPORTED;
    unsigned n = u16(h + 12);
    uint64_t input = 44 + 20*n, output = 12 + 16*n;
    if (!n || n > 4095 || input >= file.bytes || output >= total ||
        total > 0x4000000 || (total >> 6) > file.bytes || (total & 3))
        return STT_INVALID_FONT;
    uint16_t order[4095];
    stt_ptr dir = h + 44;
    uint32_t last = 0;
    for (unsigned i = 0; i < n; ++i) {
        stt_ptr r = dir + 20*i;
        if (u32(r) <= last) return STT_INVALID_FONT;
        last = u32(r);
        unsigned j = i;
        while (j) {
            stt_ptr prev = dir + 20*order[j-1];
            if (u32(prev+4) < u32(r+4) ||
                (u32(prev+4) == u32(r+4) && !u32(prev+8))) break;
            order[j] = order[j-1];
            --j;
        }
        order[j] = (uint16_t)i;
    }
    if (dst) {
        unsigned power = 1, selector = 0;
        while (2*power <= n) { power *= 2; ++selector; }
        put32(dst, flavor);
        put16(dst + 4, n);
        put16(dst + 6, 16*power);
        put16(dst + 8, selector);
        put16(dst + 10, 16*(n-power));
    }
    for (unsigned i = 0; i < n; ++i) {
        unsigned index = order[i];
        stt_ptr r = dir + 20*index;
        uint32_t packed = u32(r + 8), raw = u32(r + 12);
        if (u32(r+4) != input || packed > raw || input + packed > file.bytes ||
            output + raw > total || (!packed && raw)) return STT_INVALID_FONT;
        if (dst) {
            uint8_t *entry = dst + 12 + 16*index;
            put32(entry, u32(r));
            put32(entry + 4, u32(r + 16));
            put32(entry + 8, (uint32_t)output);
            put32(entry + 12, raw);
            uint8_t *table = dst + (size_t)output;
            stt_ptr source = h + (size_t)input;
            if (packed == raw) memcpy(table, source, raw);
            else if (!stt_inflate_table(table, raw, source, packed)) return STT_INVALID_FONT;
            memset(table + raw, 0, (size_t)padded4(raw) - raw);
        }
        input += padded4(packed);
        output += padded4(raw);
    }
    /* Optional metadata and private blocks are not SFNT tables. */
    uint32_t meta = u32(h+24), len = u32(h+28), orig = u32(h+32);
    if (meta) {
        if (meta != input || (len && !orig)) return STT_INVALID_FONT;
        input += len;
    } else if (len || orig) return STT_INVALID_FONT;
    if (u32(h+36)) {
        input = padded4(input);
        if (input != u32(h+36)) return STT_INVALID_FONT;
        input += u32(h+40);
    } else if (u32(h+40)) return STT_INVALID_FONT;
    if (input != file.bytes || output != total) return STT_INVALID_FONT;
    *bytes = total;
    return STT_OK;
}
