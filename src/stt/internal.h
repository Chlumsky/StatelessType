/* StatelessType internals. No cursor, global registry or active size. */
#ifndef STT_INTERNAL_H
#define STT_INTERNAL_H
#include <statelesstype.h>

typedef const uint8_t *stt_ptr;

static inline uint16_t u16(stt_ptr p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static inline int32_t s16(stt_ptr p)
{
    return (int32_t)(u16(p) ^ 0x8000u) - 32768;
}

static inline uint32_t u32(stt_ptr p)
{
    return ((uint32_t)u16(p) << 16) | u16(p + 2);
}

static inline int32_t s32(stt_ptr p)
{
    return (int32_t)((int64_t)(u32(p) ^ 0x80000000u) - 2147483648LL);
}

/* Sums of 16-bit metrics and MVAR deltas wrap around like FT_Short fields. */
static inline int32_t wrap16(int32_t value)
{
    return (int32_t)(((uint32_t)value + 32768) & 65535) - 32768;
}

/* Check before pointer addition. Offsets and lengths may be untrusted. */
static inline stt_ptr span(stt_bytes data, size_t offset, size_t bytes)
{
    if (offset > data.bytes || bytes > data.bytes - offset) return NULL;
    return (stt_ptr)data.data + offset;
}

typedef struct {
    stt_ptr offsets;
    stt_bytes data;
    unsigned count, width;
} stt_index;

typedef struct {
    stt_bytes table, store;
    stt_index chars, globals, dicts;
    uint32_t select, charset, private_pos, private_bytes;
    unsigned version, regions;
    int32_t matrix[6];
    unsigned matrix_upem;
} stt_cff;

struct stt_face {
    stt_bytes file, kern, names;
    size_t retained;
    uint32_t kern_available, kern_sorted, collection_count;
    uint16_t name_count;
    stt_ptr directory;
    uint16_t tables, upem, glyphs, axes;
    stt_ptr axis_records, instances;
    uint16_t instance_count, instance_stride;
    stt_bytes cmap;
    stt_bytes locations, bitmaps, sbix;
    stt_ptr strikes;
    unsigned strike_count;
    int32_t ascender, descender, height;
    stt_bytes varc;
    unsigned private_axes;
    stt_bytes avar, gvar, cvar, hvar, vvar, mvar;
    stt_bytes maxp, fpgm, prep, cvt, gasp, hdmx, vmtx;
    uint16_t vmetrics, head_flags;
    int32_t vertical_top, vertical_bottom;
    int fixed_pitch, tricky, italic, cmap_unsorted;
    stt_bytes glyf, loca, hmtx;
    stt_cff cff;
    uint16_t loca_format, hmetrics, max_points;
};

struct stt_font {
    const stt_face *face;
    stt_font_config settings;
    stt_line_metrics metrics;
    int varied;
    long *normalized;
    const int32_t *shared_weights, *horizontal_weights, *vertical_weights;
    int32_t asc_delta, desc_delta, gap_delta;
    int32_t undo, unds, stro, strs, xhgt, cpht;
    unsigned scan_flags;
    const size_t *reverse;
    const uint16_t *styles;
    const void *auto_metrics;
    const struct stt_program *program;
    const struct stt_subfont *subfonts;
    const int32_t *cff_weights;
    int64_t x_scale, y_scale;
    /* Copied axis values follow the header in the same allocation. */
};

/* C99 alignment probes. offsetof is an integer constant expression. */
typedef struct { char pad; stt_face value; } stt_face_alignment;
typedef struct { char pad; stt_font value; } stt_font_alignment;

static inline stt_status check_storage(stt_memory mem, stt_layout layout)
{
    if (!mem.data) return STT_INVALID_ARGUMENT;
    if (mem.bytes < layout.bytes) return STT_TARGET_TOO_SMALL;
    if ((uintptr_t)mem.data % layout.alignment) return STT_MISALIGNED;
    return STT_OK;
}

#ifdef STT_BROTLI
stt_status stt_woff2(stt_bytes, uint32_t index, stt_memory work, size_t *bytes, uint32_t *faces);
#endif
stt_status stt_woff(stt_bytes, uint8_t *dst, size_t *bytes);
int stt_inflate_table(uint8_t *dst, unsigned bytes, stt_ptr data, unsigned packed);
void stt_index_metadata(stt_face *);
size_t stt_varc_scratch(const stt_face *);
stt_status stt_varc_load(const stt_font *, int design, unsigned, stt_memory, const stt_glyph **);
stt_status stt_base_load(const stt_face *, const stt_font *, int design, unsigned,
                         stt_memory, const stt_glyph **);
stt_status stt_unscaled(const stt_font *, unsigned, stt_memory, const stt_glyph **);
size_t stt_auto_bytes(const stt_face *);
size_t stt_auto_scratch(const stt_font *);
stt_status stt_auto_init(stt_font *, stt_memory);
stt_status stt_auto_prepare(const stt_font *, unsigned, stt_memory, const stt_glyph **);
stt_status stt_cff_open(stt_face *face);
size_t stt_cff_bytes(const stt_face *face);
stt_status stt_cff_init(stt_font *font, void *memory);
size_t stt_cff_scratch(void);
stt_status stt_cff_load(const stt_font *font, int design, unsigned id,
                        stt_memory mem, const stt_glyph **out);
int stt_is_tricky(const stt_face *face);
void stt_select_cmap(stt_face *, stt_bytes table);
void stt_check_variations(stt_face *);
stt_status stt_glyph_data(const stt_face *, uint32_t id, stt_bytes *data);
void stt_read_metrics(stt_bytes table, unsigned count, unsigned id,
                      int32_t *advance, int32_t *bearing);
#endif
