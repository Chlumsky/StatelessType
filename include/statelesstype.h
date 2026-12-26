#ifndef STATELESSTYPE_H
#define STATELESSTYPE_H

/* StatelessType experimental C API. See LICENSE.TXT. */
#include <stddef.h>
#include <stdint.h>

#define STT_VERSION_MAJOR 0
#define STT_VERSION_MINOR 1
#define STT_VERSION_PATCH 0
#define STT_VERSION ((STT_VERSION_MAJOR << 16) | (STT_VERSION_MINOR << 8) | STT_VERSION_PATCH)

#if defined(STT_BUILD_SHARED) && defined(_WIN32)
#define STT_API __declspec(dllexport)
#elif defined(STT_USE_SHARED) && defined(_WIN32)
#define STT_API __declspec(dllimport)
#elif defined(STT_BUILD_SHARED) && (defined(__GNUC__) || defined(__clang__))
#define STT_API __attribute__((visibility("default")))
#else
#define STT_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct stt_face stt_face;
typedef struct stt_font stt_font;
typedef struct stt_glyph stt_glyph;
typedef int32_t stt_px;       /* signed 26.6 pixels */
typedef int32_t stt_fixed;    /* signed 16.16 design coordinate */
typedef uint32_t stt_glyph_id;
typedef uint32_t stt_tag;
#define STT_TAG(a,b,c,d) (((uint32_t)(uint8_t)(a)<<24) | ((uint32_t)(uint8_t)(b)<<16) | \
                         ((uint32_t)(uint8_t)(c)<<8) | (uint32_t)(uint8_t)(d))

typedef enum {
    STT_OK, STT_INVALID_ARGUMENT, STT_INVALID_FONT, STT_UNSUPPORTED,
    STT_BAD_GLYPH, STT_BAD_AXIS, STT_OUT_OF_MEMORY, STT_SCRATCH_FULL,
    STT_TARGET_TOO_SMALL, STT_OVERFLOW, STT_CANCELLED, STT_NOT_FOUND,
    STT_BAD_FACE_INDEX, STT_MISALIGNED
} stt_status;

typedef struct { const void *data; size_t bytes; } stt_bytes;
typedef struct { void *data; size_t bytes; } stt_memory;
typedef struct { size_t bytes, alignment; } stt_layout;
typedef struct { stt_px x, y; } stt_offset;
typedef struct { stt_tag tag; stt_fixed value; } stt_axis_value;
enum { STT_AXIS_HIDDEN = 1 };
typedef struct {
    stt_tag tag;
    stt_fixed minimum, default_value, maximum;
    uint16_t flags, name_id;
} stt_axis;
typedef struct { uint16_t name_id, postscript_name_id; } stt_named_instance;

/* DEFAULT selects TrueType v40 or the Adobe CFF hinter. AUTO forces the
   built-in auto-fitter with cmap-based script classification.
   NONE skips bytecode, size-specific grid fitting and advance rounding. */
typedef enum { STT_HINT_DEFAULT, STT_HINT_NATIVE, STT_HINT_AUTO, STT_HINT_NONE } stt_hint;
typedef enum { STT_GRAY, STT_LIGHT, STT_MONO, STT_LCD_H, STT_LCD_V } stt_target;
typedef struct {
    stt_px ppem_y, ppem_x; /* positive Y, zero X means same as Y */
    stt_hint hint;
    stt_target target;     /* selects hinting behavior and compatible raster */
    const stt_axis_value *axes;
    size_t axis_count;    /* missing axes use defaults, input copied at init */
    int cff_stem_darkening; /* opt in to Adobe native stem darkening */
} stt_font_config;

/* All handles are immutable and may be read concurrently. The file must
   outlive the face, and the face must outlive its fonts. No reference counts.
   Inputs and outputs must not overlap. Supply valid handles to query functions.
   Face indices are zero-based. Supports SFNT, TTC, WOFF 1 and, with the
   optional Brotli decoder, WOFF 2. A WOFF face
   expands its tables once into the face block. Layout validates the
   container. Init also validates compressed data and the resulting SFNT.
   Like FreeType, ignore malformed optional tables, broken cmap subtables
   and directory records outside the file. Damaged required tables fail.

   Convenient setup. Only create calls allocate. On failure *out is NULL. Destroy in reverse order.
   Borrow file bytes until the last face using them is destroyed. */
STT_API stt_status stt_face_create(stt_bytes file, uint32_t index, const stt_face **out);
STT_API stt_status stt_font_create(const stt_face *, stt_font_config, const stt_font **out);
STT_API void stt_font_destroy(const stt_font *); /* NULL accepted */
STT_API void stt_face_destroy(const stt_face *);

/* Alternative setup entirely in caller storage. No destroy for in-place
   objects. Use disjoint storage aligned as reported by layout. Release
   memory after last use. Init sets *out to NULL on failure. */
/* STT_HINT_AUTO font setup analyzes reference letters. If they are unusually
   detailed, stt_font_init returns STT_SCRATCH_FULL. Retry with a larger
   block. stt_font_create grows its own. Keep the entire font block. */
/* WOFF 2 layout includes temporary decoding space. For unusually complex
   fonts retry STT_SCRATCH_FULL with a larger block. After successful init,
   only the first stt_face_bytes(face) bytes must remain at the same address.
   This count excludes any borrowed input. Never move an initialized face. */
STT_API size_t stt_face_bytes(const stt_face *face);
STT_API stt_status stt_face_layout(stt_bytes, uint32_t index, stt_layout *out);
STT_API stt_status stt_face_init(stt_bytes, uint32_t index, stt_memory, const stt_face **out);
STT_API stt_status stt_font_layout(const stt_face *, stt_font_config, stt_layout *out);
STT_API stt_status stt_font_init(const stt_face *, stt_font_config, stt_memory, const stt_font **out);

/* Selected queries. Glyph ID zero is .notdef. All table views borrow the face. */
STT_API stt_glyph_id stt_glyph_index(const stt_face *, uint32_t codepoint);
STT_API uint32_t stt_glyph_count(const stt_face *); /* limited by loca or CharStrings */
STT_API uint32_t stt_units_per_em(const stt_face *);
STT_API size_t stt_axis_count(const stt_face *);
STT_API stt_status stt_axis_at(const stt_face *, size_t index, stt_axis *out);
STT_API stt_status stt_table(const stt_face *, stt_tag, stt_bytes *out);
typedef struct { stt_px ascender, descender, line_height; } stt_line_metrics;
/* Configuration for design extraction. The returned config borrows axes
   until font initialization copies them. Out-of-range values are rejected.
   If the font repeats an axis tag, give one value for all of these axes or
   one for each in file order, such as named instance coordinates. */
STT_API stt_font_config stt_design_config(const stt_axis_value *axes, size_t count);
/* Enumerate fvar records in file order, without synthesizing a default.
   Resolve name IDs with stt_name_at. Missing PostScript name ID is 0xffff.
   Supply stt_axis_count(face) entries, or NULL and zero for names alone. */
STT_API size_t stt_named_instance_count(const stt_face *);
STT_API stt_status stt_named_instance_at(const stt_face *, size_t index, stt_named_instance *out,
                                         stt_axis_value *axes, size_t capacity);
/* Settings include all axes in file order. The returned array borrows the font. */
STT_API stt_font_config stt_font_settings(const stt_font *);
/* Includes applicable MVAR line metric deltas. */
STT_API stt_status stt_font_metrics(const stt_font *, stt_line_metrics *out);

/* SFNT defaults, before variations or scaling. Distances in design units.
   Optional fields are zero when the source table or field is absent.
   Underline position is the top edge from post. Angle is 16.16 degrees. */
typedef struct {
    uint32_t face_count;
    int32_t x_min, y_min, x_max, y_max;
    int32_t ascender, descender, line_height, max_advance;
    int32_t underline_position, underline_thickness;
    int32_t strikeout_position, strikeout_thickness, x_height, cap_height;
    stt_fixed italic_angle;
    uint16_t weight_class, width_class;
    int italic, bold, fixed_pitch, has_kerning, has_vertical_metrics;
} stt_face_info;
STT_API stt_status stt_face_properties(const stt_face *, stt_face_info *out);

/* Design units at the font's axis coordinates. MVAR adjusts line metrics,
   underline, strikeout, x-height and cap height. Same post top-edge convention. */
STT_API stt_status stt_font_design_properties(const stt_font *, stt_face_info *out);

/* Localized SFNT name records in file order. Text borrows the face and
   retains its original encoding (usually UTF-16BE), without a terminator. */
typedef struct {
    uint16_t platform_id, encoding_id, language_id, name_id;
    stt_bytes text;
} stt_name;
STT_API size_t stt_name_count(const stt_face *);
STT_API stt_status stt_name_at(const stt_face *, size_t index, stt_name *out);

/* Default hmtx/vmtx entries in design units. Vertical fields are zero
   without vertical metrics. For hinted or varied spacing use a prepared glyph. */
typedef struct {
    int32_t advance_width, left_bearing, advance_height, top_bearing;
} stt_design_metrics;
STT_API stt_status stt_glyph_design_metrics(const stt_face *, stt_glyph_id, stt_design_metrics *out);

/* Horizontal format 0 kern pairs. Missing pairs give zero. GPOS positioning
   belongs to the shaper. Do not apply these adjustments to shaped runs.
   Design kerning returns font units. Scaled kerning returns 26.6 pixels. */
typedef enum { STT_KERN_DEFAULT, STT_KERN_UNFITTED } stt_kern_mode;
STT_API stt_status stt_design_kerning(const stt_face *, stt_glyph_id left, stt_glyph_id right, int32_t *out);
STT_API stt_status stt_kerning(const stt_font *, stt_glyph_id left, stt_glyph_id right,
                       stt_kern_mode, stt_px *out);

/* Direct outline rasterization. Coordinates are signed 26.6 pixels, Y up.
   One tag per point. Contour ends are inclusive zero-based point indices.
   Consecutive quadratic controls imply a midpoint. Cubics use two controls.
   The low two tag bits encode the point type. Upper bits preserve scan mode. */
typedef struct { stt_px x, y; } stt_point;
enum { STT_QUAD_CONTROL = 0, STT_ON_CURVE = 1, STT_CUBIC_CONTROL = 2 };
enum {
    STT_EVEN_ODD = 2, STT_IGNORE_DROPOUTS = 8, STT_SMART_DROPOUTS = 16,
    STT_INCLUDE_STUBS = 32, STT_OVERLAP = 64, STT_HIGH_PRECISION = 256,
    STT_SINGLE_PASS = 512
};
typedef struct {
    const stt_point *points;
    const uint8_t *tags;
    const uint16_t *ends;
    uint16_t point_count, contour_count;
    unsigned flags;
} stt_outline;

/* Exact bytes for a prepared outline. Prepare copies all arrays into malloc-aligned
   caller storage. No font or original arrays are required after success.
   Glyphs can be shared until storage is reused. No glyph destructor. */
STT_API size_t stt_outline_bytes(uint16_t point_count, uint16_t contour_count);
STT_API stt_status stt_outline_prepare(const stt_outline *, stt_target, stt_memory storage,
                               const stt_glyph **out);
/* Exact storage for one retained copy, including trailing padding so that
   copies can be packed consecutively starting at a malloc-aligned address. */
STT_API size_t stt_glyph_bytes(const stt_glyph *glyph);

/* Copy into non-overlapping, suitably aligned caller storage. Returns a
   pointer to the glyph at destination.data, or NULL for invalid storage.
   No dependency on source after success. No glyph destructor. Reclaim
   the containing storage only after all readers finish. */
STT_API const stt_glyph *stt_glyph_copy(stt_memory destination, const stt_glyph *source);

/* Tight outline bounds in glyph units, Y up, with FreeType's curve rounding.
   Empty outlines give zeroes. Use bitmap bounds for allocating raster tiles. */
typedef struct { stt_point min, max; } stt_box;
STT_API stt_status stt_glyph_outline_bounds(const stt_glyph *, stt_box *out);

/* Derive a new prepared glyph after hinting. Both operations take disjoint
   malloc-aligned storage of stt_glyph_bytes(source) bytes. The result is
   independent of source, with the same target. On failure *out is NULL.
   Bearings on changed outlines are the control box left and top.
   Matrix rows are 16.16. Apply the matrix to points and advance, then
   translate only the points by delta (glyph units). */
typedef struct { stt_fixed xx, xy, yx, yy; } stt_matrix;
STT_API stt_status stt_glyph_transform(stt_memory destination, const stt_glyph *source,
                               stt_matrix matrix, stt_offset delta, const stt_glyph **out);
/* FreeType outline emboldening. Signed strengths in glyph units are halved
   toward zero internally. Preserve the advance for caller-controlled spacing.
   A nonempty outline with no winding returns STT_BAD_GLYPH for nonzero growth. */
STT_API stt_status stt_glyph_embolden(stt_memory destination, const stt_glyph *source,
                              stt_px x_strength, stt_px y_strength, const stt_glyph **out);

/* Stroke after hinting. Radius is half the stroke width in glyph units.
   The 16.16 miter limit is a multiple of radius, clamped to at least 1.
   Variable miters clip at the limit. Fixed miters switch to bevel.
   Radius must be nonnegative. Input coordinates, radius and effective
   miter reach must fit within +/- 2^26 units (2^20 pixels).
   For open contours select STT_STROKE_BOTH. Caps apply only to open paths. */
typedef enum { STT_JOIN_ROUND, STT_JOIN_BEVEL, STT_JOIN_MITER_VARIABLE,
               STT_JOIN_MITER_FIXED } stt_join;
typedef enum { STT_CAP_BUTT, STT_CAP_ROUND, STT_CAP_SQUARE } stt_cap;
typedef enum { STT_STROKE_BOTH, STT_STROKE_OUTSIDE, STT_STROKE_INSIDE } stt_border;
typedef struct {
    stt_px radius;
    stt_join join;
    stt_cap cap;
    stt_fixed miter_limit;
    stt_border border;
    int open;
} stt_stroke;
/* Recommended malloc-aligned scratch, disjoint from source. Retry with
   more on STT_SCRATCH_FULL. The temporary result lives in scratch, keeps
   the source target and advance, and can be retained with stt_glyph_copy.
   Query its own raster bounds and scratch before drawing. */
STT_API size_t stt_glyph_stroke_scratch_bytes(const stt_glyph *source);
STT_API stt_status stt_glyph_stroke(stt_memory scratch, const stt_glyph *source,
                            stt_stroke settings, const stt_glyph **out);

/* Offset is applied after hinting, X right and Y up. Left and top are signed
   pixel coordinates relative to the baseline origin. Width and height are
   logical pixels, row_bytes and rows describe physical storage (including
   LCD samples or packed mono). No atlas padding is included. */
typedef struct {
    int32_t left, top;
    uint32_t width, height;
    size_t row_bytes, rows;
} stt_bounds;
STT_API stt_status stt_glyph_bitmap_bounds(const stt_glyph *, stt_offset, stt_bounds *out);

typedef struct {
    uint8_t *data;       /* top-left byte of this rectangle */
    size_t bytes;        /* accessible span from data, including row gaps */
    size_t stride;       /* positive bytes between row starts */
} stt_bitmap;
/* Optional per-draw LCD settings for STT_LCD_H and STT_LCD_V. Harmony
   samples three 26.6 offsets, each component within one pixel of center.
   FIR triples resolution along the panel axis. A zero center tap disables
   filtering. NULL selects default Harmony. Use the same config for both calls. */
typedef enum { STT_LCD_HARMONY, STT_LCD_FIR } stt_lcd_method;
typedef struct {
    stt_lcd_method method;
    stt_offset samples[3];
    uint8_t weights[5];
} stt_lcd_config;
STT_API stt_status stt_glyph_lcd_bounds(const stt_glyph *, stt_offset, const stt_lcd_config *, stt_bounds *);
STT_API stt_status stt_glyph_lcd_rasterize(const stt_glyph *, stt_offset, const stt_lcd_config *,
                                   stt_memory scratch, stt_bitmap);

/* CPAL entries and foreground colors are straight BGRA. Palette and layer
   indices are zero-based. A layer color index of 0xffff selects foreground.
   COLR v0 records are also available in v1 tables with fallback layers. */
typedef struct { uint8_t b, g, r, a; } stt_color;
typedef struct { stt_glyph_id glyph; uint16_t color_index; } stt_layer;
STT_API stt_status stt_palette_info(const stt_face *, unsigned *palettes, unsigned *entries);
STT_API stt_status stt_palette_color(const stt_face *, unsigned palette, unsigned entry, stt_color *out);
STT_API stt_status stt_color_layers(const stt_face *, stt_glyph_id, stt_layer *layers,
                            size_t capacity, size_t *count); /* NULL,0 queries count */

/* COLR v1 raw paint graph. Each borrowed record includes its format byte,
   excluding referenced sub-tables. Offset is relative to COLR. Children of
   composite paints are source then backdrop. Traversal must bound recursion
   through PaintColrGlyph. Variation values are stored as encoded. */
typedef struct {
    uint32_t offset;
    unsigned format, children;
    stt_bytes record;
} stt_paint_node;
STT_API stt_status stt_paint_root(const stt_face *, stt_glyph_id, stt_paint_node *out);
STT_API stt_status stt_paint_child(const stt_face *, const stt_paint_node *, unsigned index,
                           stt_paint_node *out);

/* Supply retained gray or light outlines in paint order. Geometry and
   palette choices stay independent. Output is premultiplied BGRA.
   Use malloc-aligned scratch of at least the reported byte count.
   A short or misaligned workspace leaves the destination untouched. */
typedef struct { const stt_glyph *glyph; stt_color color; } stt_paint;
STT_API stt_status stt_color_bounds(const stt_paint *, size_t count, stt_offset,
                            stt_bounds *out, size_t *scratch_bytes);
STT_API stt_status stt_color_rasterize(const stt_paint *, size_t count, stt_offset,
                               stt_memory scratch, stt_bitmap destination);

/* SVG table documents borrow the face. The range identifies shared assets.
   Gzip bytes are returned as stored. No XML parser or renderer is invoked. */
typedef struct { stt_bytes data; uint16_t first, last; int gzip; } stt_svg;
STT_API stt_status stt_svg_document(const stt_face *, stt_glyph_id, stt_svg *out);

/* Embedded bitmap strikes. Select by zero-based table index, independently
   of outline loading. The image borrows the face. Metrics are in pixels.
   Packed samples are MSB first. PNG data is returned encoded, with zero
   row_bits. Image bytes exclude metrics and the PNG length field. An sbix
   position includes the origin shift given by a simple glyph outline. */
typedef struct { uint16_t ppem_x, ppem_y; uint8_t depth; } stt_strike;
typedef enum { STT_PACKED, STT_PNG, STT_COMPOUND } stt_encoding;
typedef struct {
    stt_bytes data;
    stt_encoding encoding;
    unsigned width, height, depth, row_bits;
    int left, top, advance;
    const stt_face *face; /* borrowed for recursive component lookup */
    size_t index;
    int flipped; /* sbix horizontal mirror */
} stt_strike_image;
STT_API size_t stt_strike_count(const stt_face *);
STT_API stt_status stt_strike_at(const stt_face *, size_t index, stt_strike *out);
STT_API stt_status stt_strike_lookup(const stt_face *, size_t index, stt_glyph_id,
                             stt_strike_image *out);
/* Repack a raw or compound image into byte-aligned rows at its original bit depth.
   Overwrites ceil(width * depth / 8) bytes per row. PNG requires a decoder. */
STT_API stt_status stt_strike_copy(stt_bitmap destination, const stt_strike_image *image);

/* Decode PNG to premultiplied BGRA, or unpack a plain/gzipped SVG into
   caller bytes without a terminating NUL. Scratch is malloc-aligned.
   The PNG workspace query returns zero for invalid or oversized headers. */
STT_API size_t stt_png_scratch_bytes(const stt_strike_image *);
STT_API stt_status stt_png_decode(stt_bitmap destination, const stt_strike_image *, stt_memory scratch);
STT_API size_t stt_svg_scratch_bytes(void);
STT_API stt_status stt_svg_unpack(stt_memory destination, const stt_svg *, stt_memory scratch, size_t *written);

/* Recommended workspace covers any phase for this glyph. malloc alignment
   suffices. Very complex contours may need more (STT_SCRATCH_FULL).
   Contents may be discarded immediately after rasterization. */
STT_API size_t stt_glyph_raster_scratch_bytes(const stt_glyph *glyph);

/* Validate the span and pitch before writing. Overwrite exactly row_bytes
   on each row, including blank pixels. Empty glyphs accept a null target.
   Glyph, scratch and destination must be disjoint. Only the destination
   and scratch are modified. Use a separate scratch block for each call
   in flight. Mono uses MSB-first bytes. LCD uses default Harmony geometry. */
STT_API stt_status stt_glyph_rasterize(const stt_glyph *, stt_offset, stt_memory scratch, stt_bitmap);

/* Stream nonzero GRAY or LIGHT coverage with ordinary raster scratch.
   Pixel coordinates are relative to the bitmap's top left, Y down. Batches
   may arrive out of row order. Spans are valid only during the callback.
   Return zero to cancel. Discard partial output on any error or cancellation. */
typedef struct { uint16_t x, length; uint8_t coverage; } stt_span;
typedef int (*stt_span_sink)(void *user, uint32_t row, const stt_span *spans, size_t count);
STT_API stt_status stt_glyph_spans(const stt_glyph *, stt_offset, stt_memory scratch,
                           stt_span_sink, void *user);

/* No heap allocations. Preparation uses one exclusive malloc-aligned block.
   For complex glyphs, retry STT_SCRATCH_FULL with more
   bytes. Query rasterization workspace separately on the prepared glyph. */
STT_API size_t stt_font_scratch_bytes(const stt_font *font);

/* The temporary glyph lives inside scratch. Reusing or releasing scratch
   invalidates it. Copy before reuse to retain it. Output is self-contained.
   On failure *out is NULL. Supports glyf, CFF and CFF2 outlines, including
   VARC 1.0 composites. Like FreeType, VARC loads components unhinted and
   bypasses AUTO for the assembled glyph. A condition can produce an empty
   outline with a nonzero advance. Only fvar axes are public. Native
   instruction errors follow the non-pedantic FreeType glyph loader. */
STT_API stt_status stt_glyph_prepare(const stt_font *font, stt_glyph_id id,
                             stt_memory scratch, const stt_glyph **out);

/* Unscaled, unhinted outline and advance at the font's variation settings.
   Ignores pixel size, hinting and target. Same scratch and copy lifetime as
   stt_glyph_prepare. Use for geometry, not direct pixel rasterization.
   Both outline coordinates and metrics are integers in font units. */
STT_API stt_status stt_glyph_prepare_design(const stt_font *font, stt_glyph_id id,
                                            stt_memory scratch, const stt_glyph **out);
typedef enum { STT_PIXELS_26_6, STT_FONT_UNITS } stt_units;
STT_API stt_units stt_glyph_units(const stt_glyph *);

/* Horizontal layout in the glyph's units. Only a transform can produce advance_y. */
typedef struct { stt_px advance_x, advance_y, bearing_x, bearing_y; } stt_metrics;
STT_API stt_metrics stt_glyph_metrics(const stt_glyph *);

/* One callback per segment. Points end with the endpoint, preceded by
   zero, one or two controls. CLOSE has no points and implies the final
   straight edge to the start when needed. Return zero to cancel.
   The point array is borrowed only for the duration of the callback. */
typedef enum { STT_MOVE, STT_LINE, STT_QUAD, STT_CUBIC, STT_CLOSE } stt_verb;

typedef int (*stt_path_sink)(void *user, stt_verb, const stt_point *points);
STT_API stt_status stt_glyph_outline(const stt_glyph *, stt_path_sink, void *user); /* glyph units */
/* Unscaled and unhinted, independent of PPEM. Coordinates in font units.
   This operation needs no scaled font. */
STT_API stt_status stt_path_scratch_layout(const stt_face *, stt_layout *recommended);
STT_API stt_status stt_design_path(const stt_face *, const stt_axis_value *, size_t axis_count,
                         stt_glyph_id, stt_memory scratch, stt_path_sink, void *user);

#ifdef __cplusplus
}
#endif
#endif
