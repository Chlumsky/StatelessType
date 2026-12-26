#include "hint.h"
#include "variation.h"
#include <stdlib.h>

/* Match FT_DivFix and FT_MulFix before rounding to pixel boundaries.
   Use signed 64-bit intermediates and floor division for negative metrics. */
static int64_t metric(int32_t units, int64_t scale, int bias)
{
    int64_t v = units * scale;
    v = (v + (v < 0 ? -32768 : 32768)) / 65536 + bias;
    return (v - (v < 0 ? 63 : 0)) / 64 * 64;
}

static stt_tag axis_tag(const stt_face *face, unsigned i)
{
    return u32(face->axis_records + 20 * i);
}

static stt_status configure(const stt_face *face, stt_font_config cfg, stt_font *font)
{
    if (!face || cfg.ppem_y <= 0 || cfg.ppem_x < 0 ||
        (unsigned)cfg.hint > STT_HINT_NONE || (unsigned)cfg.target > STT_LCD_V ||
        (cfg.axis_count && !cfg.axes)) return STT_INVALID_ARGUMENT;
    if (!face->glyf.data && !face->cff.version && face->strike_count && !face->hmetrics)
        return STT_UNSUPPORTED; /* strike-only bhed files have no scalable metrics */
    if (!cfg.ppem_x) cfg.ppem_x = cfg.ppem_y;
    if (cfg.ppem_x > 65535 * 64 || cfg.ppem_y > 65535 * 64) return STT_OVERFLOW;
    if (cfg.axis_count > face->axes) return STT_BAD_AXIS;

    stt_axis_value *coords = font ? (stt_axis_value *)(font + 1) : NULL;
    int changed = 0;
    for (size_t j = 0; j < cfg.axis_count; ++j) {
        unsigned i = 0;
        while (i < face->axes && axis_tag(face, i) != cfg.axes[j].tag) ++i;
        if (i == face->axes) return STT_BAD_AXIS;
    }
    for (unsigned i = 0; i < face->axes; ++i) {
        stt_axis axis;
        stt_axis_at(face, i, &axis);
        stt_fixed value = axis.default_value;
        size_t count = 0;
        for (size_t j = 0; j < cfg.axis_count; ++j) {
            if (cfg.axes[j].tag != axis.tag) continue;
            if (!count++) value = cfg.axes[j].value;
        }
        if (count > 1) {
            /* Some fonts repeat a tag for higher-order interpolation. Accept
               one setting for all of them, or one per axis in file order. */
            unsigned nth = 0, total = 0;
            for (unsigned k = 0; k < face->axes; ++k) {
                if (axis_tag(face, k) != axis.tag) continue;
                nth += k < i;
                ++total;
            }
            if (count != total) return STT_BAD_AXIS;
            for (size_t j = 0; j < cfg.axis_count; ++j)
                if (cfg.axes[j].tag == axis.tag && !nth--) {
                    value = cfg.axes[j].value;
                    break;
                }
        }
        if (value < axis.minimum || value > axis.maximum) return STT_BAD_AXIS;
        changed |= value != axis.default_value;
        if (font) coords[i] = (stt_axis_value){ axis.tag, value };
    }
    /* FT_Match_Size rounds nominal PPEM before matching an embedded
       strike. Keep the requested fractional size in the public settings. */
    stt_px x = cfg.ppem_x, y = cfg.ppem_y;
    for (unsigned i = 0; face->strikes && i < face->strike_count; ++i) {
        stt_ptr strike = face->strikes + 48 * i;
        if (strike[44] && strike[45] && strike[44] == (cfg.ppem_x + 32) / 64 &&
            strike[45] == (cfg.ppem_y + 32) / 64) {
            x = strike[44] * 64;
            y = strike[45] * 64;
            break;
        }
    }
    int64_t scale = ((int64_t)y * 65536 + face->upem / 2) / face->upem;
    int32_t a = face->ascender, b = face->descender, h = face->height;
    if (font) {
        *font = (stt_font){ .face = face };
        font->varied = changed;
        font->normalized = (long *)(coords + face->axes);
        if (changed) {
            stt_status rc = stt_normalize(font, coords);
            if (rc) return rc;
            a = wrap16(a + font->asc_delta);
            b = wrap16(b + font->desc_delta);
            h = wrap16(h + font->asc_delta - font->desc_delta + font->gap_delta);
        }
    }
    int64_t asc = metric(a, scale, 63);
    int64_t desc = metric(b, scale, 0);
    int64_t height = metric(h, scale, 32);
    if (asc > INT32_MAX || asc < INT32_MIN || desc > INT32_MAX ||
        desc < INT32_MIN || height > INT32_MAX || height < INT32_MIN)
        return STT_OVERFLOW;
    if (font) {
        cfg.axes = face->axes ? coords : NULL;
        cfg.axis_count = face->axes;
        font->settings = cfg;
        font->program = NULL;
        font->scan_flags = 0;
        font->x_scale = ((int64_t)x * 65536 + face->upem / 2) / face->upem;
        font->y_scale = scale;
        font->metrics = (stt_line_metrics){ (stt_px)asc, (stt_px)desc, (stt_px)height };
    }
    return STT_OK;
}

static size_t base_bytes(const stt_face *face)
{
    size_t n = sizeof(stt_font) + face->axes * (sizeof(stt_axis_value) + sizeof(long) + sizeof(int32_t));
    n += stt_weight_count(face) * sizeof(int32_t);
    return (n + 7) & ~(size_t)7;
}

static stt_layout layout(const stt_face *face, stt_font_config cfg)
{
    return (stt_layout){ base_bytes(face) + stt_cff_bytes(face) + stt_program_bytes(face, cfg) +
                         (cfg.hint == STT_HINT_AUTO ? stt_auto_bytes(face) : 0),
                         offsetof(stt_font_alignment, value) };
}

stt_status stt_font_layout(const stt_face *face, stt_font_config cfg, stt_layout *out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    stt_status status = configure(face, cfg, NULL);
    if (status == STT_OK) *out = layout(face, cfg);
    return status;
}

stt_status stt_font_init(const stt_face *face, stt_font_config cfg,
                         stt_memory mem, const stt_font **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    if (!face) return STT_INVALID_ARGUMENT;
    stt_status status = check_storage(mem, layout(face, cfg));
    if (status != STT_OK) return status;
    status = configure(face, cfg, mem.data);
    if (status == STT_OK && face->cff.version)
        status = stt_cff_init(mem.data, (uint8_t *)mem.data + base_bytes(face));
    if (status == STT_OK && stt_program_bytes(face, cfg))
        status = stt_program_init(mem.data, (uint8_t *)mem.data + base_bytes(face));
    if (status == STT_OK && cfg.hint == STT_HINT_AUTO) {
        size_t used = base_bytes(face) + stt_cff_bytes(face);
        status = stt_auto_init(mem.data, (stt_memory){(uint8_t *)mem.data + used, mem.bytes - used});
    }
    if (status == STT_OK) *out = mem.data;
    return status;
}

stt_status stt_font_create(const stt_face *face, stt_font_config cfg, const stt_font **out)
{
    if (!out) return STT_INVALID_ARGUMENT;
    *out = NULL;
    if (!face) return STT_INVALID_ARGUMENT;
    /* Auto-hinter analysis can need more for unusually complex outlines. */
    for (size_t bytes = layout(face, cfg).bytes;; bytes *= 2) {
        stt_memory mem = { malloc(bytes), bytes };
        if (!mem.data) return STT_OUT_OF_MEMORY;
        stt_status status = stt_font_init(face, cfg, mem, out);
        if (status == STT_OK) return STT_OK;
        free(mem.data);
        if (status != STT_SCRATCH_FULL || bytes >= (128u << 20)) return status;
    }
}

void stt_font_destroy(const stt_font *font) { free((void *)font); }

stt_font_config stt_font_settings(const stt_font *font) { return font->settings; }

stt_status stt_font_metrics(const stt_font *font, stt_line_metrics *out)
{
    if (!font || !out) return STT_INVALID_ARGUMENT;
    *out = font->metrics;
    return STT_OK;
}
