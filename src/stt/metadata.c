/* Immutable SFNT views and horizontal pair kerning. See also ttkern.c. */
#include "variation.h"

/* Consume one subtable, clipping overlong lengths and pair counts to the
   available bytes as FreeType does. Only format 0 has six-byte pairs. */
static stt_ptr next_pairs(stt_bytes *rest, unsigned *count, unsigned *coverage)
{
    stt_ptr p = span(*rest, 0, 14);
    if (!p || u16(p + 2) <= 14) return NULL;
    size_t bytes = u16(p + 2);
    if (bytes > rest->bytes) bytes = rest->bytes;
    *coverage = u16(p + 4);
    *count = u16(p + 6);
    if (*count > (bytes - 14) / 6) *count = (unsigned)((bytes - 14) / 6);
    rest->data = p + bytes;
    rest->bytes -= bytes;
    return p + 14;
}

void stt_index_metadata(stt_face *f)
{
    stt_bytes table;
    if (!stt_table(f, STT_TAG('n','a','m','e'), &table) && table.bytes >= 6) {
        stt_ptr p = table.data;
        if (u16(p) <= 1 && u16(p + 2) <= (table.bytes - 6) / 12 &&
            u16(p + 4) >= 6u + 12u * u16(p + 2) && u16(p + 4) <= table.bytes) {
            f->names = table;
            f->name_count = u16(p + 2);
        }
    }
    if (stt_table(f, STT_TAG('k','e','r','n'), &table) || table.bytes < 4) return;
    stt_ptr header = table.data;
    if (u16(header)) return;
    f->kern = (stt_bytes){header + 4, table.bytes - 4};
    stt_bytes rest = f->kern;
    for (unsigned i = 0; i < u16(header + 2) && i < 32; ++i) {
        unsigned n, flags;
        stt_ptr pairs = next_pairs(&rest, &n, &flags);
        if (!pairs) break;
        if ((flags >> 8) || (flags & 3) != 1 || !n) continue;
        uint32_t bit = UINT32_C(1) << i;
        f->kern_available |= bit;
        unsigned j = 1;
        while (j < n && u32(pairs + 6*j) >= u32(pairs + 6*j - 6)) ++j;
        if (j == n) f->kern_sorted |= bit;
    }
}

stt_status stt_design_kerning(const stt_face *f, stt_glyph_id left, stt_glyph_id right, int32_t *out)
{
    if (!f || !out) return STT_INVALID_ARGUMENT;
    if (left >= f->glyphs || right >= f->glyphs) return STT_BAD_GLYPH;
    uint32_t key = (left << 16) | right, sorted = f->kern_sorted;
    stt_bytes rest = f->kern;
    int32_t sum = 0;
    for (uint32_t mask = f->kern_available; mask; mask >>= 1, sorted >>= 1) {
        unsigned n, flags;
        stt_ptr p = next_pairs(&rest, &n, &flags);
        if (!p) return STT_INVALID_FONT;
        if (!(mask & 1)) continue;
        unsigned lo = 0, hi = n;
        while (lo < hi) {
            unsigned i = (sorted & 1) ? (lo + hi) / 2 : lo;
            uint32_t pair = u32(p + i*6);
            if (pair == key) {
                int32_t value = s16(p + i*6 + 4);
                sum = (flags & 8) ? value : sum + value;
                break;
            }
            if ((sorted & 1) && pair > key) hi = i;
            else lo = i + 1;
        }
    }
    *out = sum;
    return STT_OK;
}

stt_status stt_kerning(const stt_font *font, stt_glyph_id left, stt_glyph_id right,
                       stt_kern_mode mode, stt_px *out)
{
    if (!font || !out || (unsigned)mode > STT_KERN_UNFITTED) return STT_INVALID_ARGUMENT;
    int32_t units;
    stt_status rc = stt_design_kerning(font->face, left, right, &units);
    if (rc) return rc;
    int64_t value = nearest(units * font->x_scale, 65536);
    if (mode == STT_KERN_DEFAULT) {
        int ppem = (font->settings.ppem_x + 32) / 64;
        if (ppem < 25) value = nearest(value * ppem, 25);
        value = (value + 32) & ~INT64_C(63);
    }
    if (value > INT32_MAX || value < INT32_MIN) return STT_OVERFLOW;
    *out = (stt_px)value;
    return STT_OK;
}

size_t stt_name_count(const stt_face *f) { return f ? f->name_count : 0; }

stt_status stt_name_at(const stt_face *f, size_t i, stt_name *out)
{
    if (!f || !out) return STT_INVALID_ARGUMENT;
    if (i >= f->name_count) return STT_NOT_FOUND;
    stt_ptr p = f->names.data, r = p + 6 + 12*i;
    size_t bytes = u16(r + 8);
    stt_ptr text = span(f->names, u16(p + 4) + u16(r + 10), bytes);
    if (!text) return STT_INVALID_FONT;
    *out = (stt_name){u16(r), u16(r+2), u16(r+4), u16(r+6), {text,bytes}};
    return STT_OK;
}

stt_status stt_face_properties(const stt_face *f, stt_face_info *out)
{
    if (!f || !out) return STT_INVALID_ARGUMENT;
    stt_bytes t;
    if (stt_table(f, STT_TAG('h','e','a','d'), &t) &&
        stt_table(f, STT_TAG('b','h','e','d'), &t)) return STT_INVALID_FONT;
    stt_ptr p = t.data, file = f->file.data;
    stt_face_info info = {0};
    info.face_count = u32(file) == STT_TAG('t','t','c','f') ? u32(file + 8) : 1;
    if (f->collection_count) info.face_count = f->collection_count;
    info.x_min = s16(p + 36);
    info.y_min = s16(p + 38);
    info.x_max = s16(p + 40);
    info.y_max = s16(p + 42);
    info.bold = u16(p + 44) & 1;
    info.italic = f->italic;
    info.fixed_pitch = f->fixed_pitch;
    info.has_kerning = !!f->kern_available;
    info.has_vertical_metrics = f->vmetrics && f->vmtx.data;
    info.ascender = f->ascender;
    info.descender = f->descender;
    info.line_height = f->height;
    if (!stt_table(f, STT_TAG('h','h','e','a'), &t) && t.bytes >= 12)
        info.max_advance = u16((stt_ptr)t.data + 10);
    if (!stt_table(f, STT_TAG('p','o','s','t'), &t) && t.bytes >= 12) {
        p = t.data;
        info.italic_angle = s32(p + 4);
        info.underline_position = s16(p + 8);
        info.underline_thickness = s16(p + 10);
    }
    if (!stt_table(f, STT_TAG('O','S','/','2'), &t) && t.bytes >= 78) {
        p = t.data;
        info.weight_class = u16(p + 4);
        info.width_class = u16(p + 6);
        info.bold = !!(u16(p + 62) & 32);
        info.strikeout_thickness = s16(p + 26);
        info.strikeout_position = s16(p + 28);
        if (u16(p) >= 2 && t.bytes >= 90) {
            info.x_height = s16(p + 86);
            info.cap_height = s16(p + 88);
        }
    }
    *out = info;
    return STT_OK;
}

stt_status stt_font_design_properties(const stt_font *font, stt_face_info *out)
{
    if (!font) return STT_INVALID_ARGUMENT;
    stt_status rc = stt_face_properties(font->face, out);
    if (rc || !font->varied) return rc;
    out->ascender = wrap16(out->ascender + font->asc_delta);
    out->descender = wrap16(out->descender + font->desc_delta);
    out->line_height = wrap16(out->line_height + font->asc_delta - font->desc_delta + font->gap_delta);
    stt_bytes t;
    if (!stt_table(font->face, STT_TAG('p','o','s','t'), &t) && t.bytes >= 12) {
        out->underline_position = wrap16(out->underline_position + font->undo);
        out->underline_thickness = wrap16(out->underline_thickness + font->unds);
    }
    if (!stt_table(font->face, STT_TAG('O','S','/','2'), &t) && t.bytes >= 78) {
        out->strikeout_position = wrap16(out->strikeout_position + font->stro);
        out->strikeout_thickness = wrap16(out->strikeout_thickness + font->strs);
        if (u16(t.data) >= 2 && t.bytes >= 90) {
            out->x_height = wrap16(out->x_height + font->xhgt);
            out->cap_height = wrap16(out->cap_height + font->cpht);
        }
    }
    return STT_OK;
}

/* Entries missing from a short table read as zero, as in ttmtx.c. The
   header can also declare more long metrics than there are glyphs. */
void stt_read_metrics(stt_bytes table, unsigned count, unsigned id,
                      int32_t *advance, int32_t *bearing)
{
    *advance = *bearing = 0;
    if (!count) return;
    unsigned i = id < count ? id : count - 1;
    stt_ptr p = span(table, 4*(size_t)i, id < count ? 4 : 2);
    if (!p) return;
    *advance = u16(p);
    p = span(table, 4*(size_t)i + 2 + 2*(size_t)(id-i), 2);
    if (p) *bearing = s16(p);
}

stt_status stt_glyph_design_metrics(const stt_face *f, stt_glyph_id id, stt_design_metrics *out)
{
    if (!f || !out) return STT_INVALID_ARGUMENT;
    if (id >= f->glyphs) return STT_BAD_GLYPH;
    if (!f->hmetrics) return STT_UNSUPPORTED;
    stt_design_metrics m = {0};
    stt_read_metrics(f->hmtx, f->hmetrics, id, &m.advance_width, &m.left_bearing);
    stt_read_metrics(f->vmtx, f->vmetrics, id, &m.advance_height, &m.top_bearing);
    *out = m;
    return STT_OK;
}
