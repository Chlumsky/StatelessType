# StatelessType

StatelessType is a C fork of FreeType focused on immutable fonts,
parallel glyph preparation, and rasterization into caller-owned memory.
The experimental [C99 API](include/statelesstype.h) currently supports
immutable faces and fonts, Unicode mapping, variation settings, raw tables,
line metrics, TrueType, CFF and CFF2 outlines, native hinting, vector paths
and rasterization.
The upstream FreeType target remains available during development. The pinned revision is `e907734096c3c0d4c6eff8774e71d28338d059b7`.

[Development checkpoint](docs/PROGRESS.md) | [Validation](docs/VALIDATION.md) | [Engine internals](docs/INTERNALS.md) | [Contributor handoff](AGENTS.md)

## Using the new API

Link the CMake target `StatelessType::StatelessType` after adding this project
with `add_subdirectory`. The library has no FreeType runtime dependency.

```c
#include <statelesstype.h>

stt_status inspect(stt_bytes file, stt_glyph_id *id, stt_line_metrics *lines)
{
    const stt_face *face;
    stt_status result = stt_face_create(file, 0, &face);
    if (result != STT_OK) return result;

    const stt_font *font;
    stt_font_config cfg = { .ppem_y = 16 * 64 + 32 };  /* 16.5 PPEM */
    result = stt_font_create(face, cfg, &font);
    if (result == STT_OK) {
        *id = stt_glyph_index(face, 'H');
        result = stt_font_metrics(font, lines);
        stt_font_destroy(font);
    }
    stt_face_destroy(face);
    return result;
}
```

The caller retains immutable file bytes. A face borrows those bytes and each
font borrows its face. Axis values are copied at font initialization. Share
these objects freely between readers and release them after all readers finish.
For caller storage, use the matching `_layout` and `_init` functions instead
of `_create`, then reclaim the storage directly without calling `_destroy`.

StatelessType reads SFNT, TTC, WOFF 1 and optionally WOFF 2. It supports
Unicode cmap formats 0, 4, 6, 12 and 13, and fvar axes. It checks tables
used by these queries without validating the entire font.

Most damaged fonts load like in FreeType. Directory records
outside the file, broken cmap subtables and malformed optional variation
tables are ignored, short metrics read as zero and inconsistent glyph
locations give empty or clipped glyphs. The glyph count follows loca or
the CharStrings if maxp promises more. Damage to a required table still
fails the face, and a damaged glyph only fails its own preparation.
All reads remain bounded by the supplied bytes. STT is stricter than
FreeType with some damaged CFF data and with tables that understate their
own length. See the [known differences](docs/PROGRESS.md#remaining-release-checks).

Open web fonts through the same face functions. WOFF 1 uses bundled
inflate. WOFF 2 uses an optional external Brotli decoder and supports
collections by zero-based face index. `stt_face_properties` reports the
collection count. Without Brotli, WOFF 2 returns `STT_UNSUPPORTED`.

For caller storage, query `stt_face_layout` on the actual input and index.
The WOFF 2 layout includes temporary reconstruction space. Initialization
decodes once. Retry `STT_SCRATCH_FULL` with more space for unusually complex
fonts. After success, keep the first `stt_face_bytes(face)` bytes at the
same address. The remaining suffix can be reused. Continue to honor the
input lifetime in the header. Convenient `stt_face_create` handles setup
storage itself. Neither preparation nor rendering invokes Brotli.

Standalone Type 1, CID Type 1, Type 42, PFR, BDF, PCF and Windows FNT
drivers remain in the comparison sources. They are outside the STT API.
OpenType CFF/CFF2 (including CID-keyed fonts) and embedded bitmap strikes
remain supported.

## Inspecting a face and spacing glyphs

Use `stt_face_properties` for the collection count, style flags, design
bounds, line and decoration metrics. Use `stt_glyph_design_metrics` for
a glyph's default horizontal and optional vertical table entries without
decoding its outline. Use prepared metrics for the selected size, axes
and hinting. Enumerate `stt_name_count(face)` records with `stt_name_at`.
For example, name IDs 1 and 2 identify family and subfamily. Select the
language and decode the borrowed bytes according to platform and encoding.

For simple horizontal runs, add the pair adjustment to the pen before
placing the right glyph. The adjustment is zero for a missing pair.

```c
stt_px adjustment;
stt_status rc = stt_kerning(font, left_id, right_id, STT_KERN_UNFITTED, &adjustment);
if (rc == STT_OK) pen_x += adjustment;
```

`STT_KERN_DEFAULT` attenuates kerning below 25 PPEM and rounds to pixels.
`stt_design_kerning` returns the unscaled value. These calls read horizontal
format 0 `kern` tables. Use HarfBuzz for GPOS and contextual positioning.
Applying additional pair kerning to shaped positions can count it twice.

## Variable TrueType and CFF2 fonts

Supply any subset of the face's axes in design coordinates (signed 16.16).
This example selects weight 650 on a font that supports it.

```c
stt_axis_value weight = { STT_TAG('w','g','h','t'), 650 * 65536 };
stt_font_config cfg = {
    .ppem_y = 16 * 64 + 32,
    .axes = &weight,
    .axis_count = 1
};
const stt_font *font;
stt_status result = stt_font_create(face, cfg, &font);
```

Omitted axes use their defaults. Unknown and out-of-range settings return
`STT_BAD_AXIS`. If a font repeats an axis tag, pass one setting to drive all
of these axes or one per axis in file order. Any other number of settings
for a tag also returns `STT_BAD_AXIS`. Create a second font on the same face for another weight.
Each font precomputes normalized coordinates, shared tuple weights, advance
region weights and native hinting state. Scratch requirements can differ
between fonts. Unscaled paths accept the same axis array directly.

The decoder handles avar segment maps and version 2 adjustments, gvar
outlines and components, cvar control values, HVAR and VVAR advances,
and MVAR deltas for line metrics, underline, strikeout, x-height and cap
height. Vertical advances feed
the interpreter. The public glyph metrics describe horizontal layout.

Each `stt_axis` exposes its `name_id` and raw `flags` including
`STT_AXIS_HIDDEN`. Enumerate the file's actual named styles with
`stt_named_instance_count` and zero-based `stt_named_instance_at`. Supply
an array of `stt_axis_count(face)` tagged values to receive coordinates
suitable for a font configuration. For names alone pass NULL and zero.
Resolve the returned IDs through `stt_name_at`. A missing PostScript
name uses 0xffff. A default style is never synthesized.

## Unscaled geometry and FreeType migration

For an atlas generator, create one immutable font per set of coordinates
with `stt_font_create(face, stt_design_config(axes, count), &font)` or use
the same config with the layout/init pair. Pass NULL and zero for defaults.
A regular sized font also works. Allocate `stt_font_scratch_bytes(font)`
bytes per worker, then reuse the block for each call.

```c
stt_status read_design(const stt_font *font, stt_glyph_id id, stt_memory work,
                       stt_path_sink sink, void *user, int32_t *advance)
{
    const stt_glyph *g;
    stt_status rc = stt_glyph_prepare_design(font, id, work, &g);
    if (rc) return rc;
    *advance = stt_glyph_metrics(g).advance_x;
    return stt_glyph_outline(g, sink, user);
}
```

- Like `FT_LOAD_NO_SCALE`, paths and advances use integer font units,
  including integer implied midpoints. Do not divide by 64. Use
  `stt_glyph_units(g)` to distinguish `STT_FONT_UNITS` from
  `STT_PIXELS_26_6`. Design glyphs follow the same scratch, retry and
  copy rules. Prepare a pixel glyph for bitmap output.
- `stt_font_design_properties(font, &info)` applies MVAR in font units.
  The underline value is the top edge. For FreeType's center convention
  use `info.underline_position - info.underline_thickness / 2` with integer
  division. `stt_face_properties` always returns defaults.
- Clamp each requested axis to its declared range before setup if you
  want FreeType's behavior. StatelessType reports `STT_BAD_AXIS` otherwise.
- `STT_CLOSE` implies a straight edge back to the contour start when needed.
  For an explicit segment list, add that edge if the last endpoint differs
  from the start. A final curve may already have returned there.
- Use `stt_design_kerning` for unscaled legacy pair adjustments. See
  the format list above for the modern OpenType scope and optional WOFF 2.

## Preparing a glyph

The default and `STT_HINT_NATIVE` select the TrueType v40 interpreter
or the Adobe CFF hinter according to the outline format.
Set `STT_HINT_NONE` to skip instructions and grid fitting. The rendering target
is part of the immutable font configuration. TrueType font and size programs execute
at initialization. Each glyph load uses its own interpreter stack, temporary
points and private working copies of control values and storage. No heap
allocation or lock is required during glyph preparation.

TrueType supports simple and nested composite outlines. OpenType CFF and
CFF2 use Type 2 charstrings, local and global subroutines, and per-glyph
dictionary selection. Font initialization resolves CFF2 variation weights
and private dictionaries, and precomputes horizontal alignment zones for
hinting. Cubic paths use the same path sink and prepared glyph API.

CFF has no declared maximum point count. For unusually complex glyphs,
retry `STT_SCRATCH_FULL` with a larger workspace. The CFF random operator
uses a fixed seed per glyph load so results are independent of load order.
The CFF path supports normalized affine FontMatrix transforms. Set
`cff_stem_darkening = 1` on a native CFF font to enable the Adobe default
darkening curve. Standalone PostScript files remain unsupported.

VARC 1.0 variable composites use the same glyph preparation and design
path calls. Pass only axes returned by `stt_axis_at`. Some fonts use private
axes inside components even when `stt_axis_count` is zero. Axis overrides,
conditions and transforms are resolved during preparation. A glyph with
no active components can still advance the pen. As in FreeType, components
are loaded unhinted and the composite bypasses the auto-fitter. Ordinary
glyphs in the same font still follow your hint settings.

VARC can need more preparation scratch than the underlying outlines.
Always query the current font or path layout and retry with a larger
block on `STT_SCRATCH_FULL`. Rendering and retained copies use the same
memory contracts as other prepared glyphs.

Set `hint = STT_HINT_AUTO` to explicitly request script-based auto-hinting.
That font uses more setup memory to keep its analysis immutable. The
reference configuration uses the Unicode cmap for classification. For
unusually detailed letters, retry `stt_font_init` with a larger block on
`STT_SCRATCH_FULL`. `stt_font_create` does this itself. Shaping
with HarfBuzz stays in the application. Give HarfBuzz the same face index
and axes, use 26.6 pixel scale, and pass its glyph IDs directly. Add each
shaping offset to the pen before splitting the integer and fractional origin.
Keep HarfBuzz advances when advancing the pen.

```c
#include <statelesstype.h>
#include <stdlib.h>

/* The caller supplies a face and a callback that consumes path commands. */
stt_status scaled_path(const stt_face *face, uint32_t codepoint,
                       stt_path_sink sink, void *user)
{
    stt_font_config cfg = { .ppem_y = 16 * 64 + 32, .hint = STT_HINT_NATIVE };
    const stt_font *font;
    stt_status rc = stt_font_create(face, cfg, &font);
    if (rc) return rc;

    /* Reuse this workspace for subsequent glyphs on the same worker. */
    size_t bytes = stt_font_scratch_bytes(font);
    stt_memory work = { malloc(bytes), bytes };
    if (work.data) {
        const stt_glyph *glyph;
        rc = stt_glyph_prepare(font, stt_glyph_index(face, codepoint), work, &glyph);
        if (!rc) rc = stt_glyph_outline(glyph, sink, user);
        free(work.data);
    } else rc = STT_OUT_OF_MEMORY;
    stt_font_destroy(font);
    return rc;
}
```

The path sink receives move, line, quadratic, cubic and close commands in
26.6 pixels, with Y pointing up. Return nonzero to continue. For SVG paths
in unscaled font units use `stt_path_scratch_layout` and `stt_design_path`
on the face directly. Flip Y when converting to SVG coordinates.

A prepared glyph lives in the supplied block. Reusing the block invalidates
the pointer. To retain geometry, reserve `stt_glyph_bytes(glyph)` aligned
bytes and call `stt_glyph_copy(destination, glyph)`. The copy can outlive
the file, face and font. The [atlas example](examples/atlas.c) prepares
a batch in parallel and packs four subpixel positions per glyph. Both
preparation and rasterization may return `STT_SCRATCH_FULL`. Grow that
worker's workspace and retry the failed call.

## Transforming prepared glyphs

Use a separate malloc-aligned block of `stt_glyph_bytes(source)` bytes for
each live result. No extra scratch or font is needed. The example rotates
a glyph 90 degrees counterclockwise about the origin after hinting.

```c
stt_status rotate_glyph(stt_memory destination, const stt_glyph *source,
                        const stt_glyph **rotated)
{
    stt_matrix rotation = {0, -65536, 65536, 0};
    return stt_glyph_transform(destination, source, rotation,
                               (stt_offset){0, 0}, rotated);
}
```

The matrix also rotates the advance. Translation affects only points.
For synthetic bold, `stt_glyph_embolden(destination, source, 64, 32, &bold)`
requests one pixel of horizontal and half a pixel of vertical growth.
The original advance is preserved. The caller can adjust spacing as needed.

Use `stt_glyph_outline_bounds` for tight 26.6 curve bounds. For atlas
packing, query bitmap bounds and raster scratch on the new glyph.
For subpixel positioning alone, keep using draw offsets on the original.

## Stroking a prepared glyph

A stroke can have more points than the original. Reserve a separate,
malloc-aligned block using `stt_glyph_stroke_scratch_bytes(source)`.
For example, to make a one-pixel ring centered on the outline, use a
half-pixel radius and the default round joins.

```c
stt_status outline_ring(stt_memory work, const stt_glyph *source,
                        const stt_glyph **ring)
{
    stt_stroke style = { .radius = 32, .border = STT_STROKE_BOTH };
    return stt_glyph_stroke(work, source, style, ring);
}
```

Retry with a larger block on `STT_SCRATCH_FULL`. The result lives in
`work` until reuse. To retain it, copy it with `stt_glyph_copy` into
`stt_glyph_bytes(*ring)` bytes of separate storage. Use a distinct raster
workspace while the glyph lives in stroke scratch.

For an expanded or inset silhouette, select `STT_STROKE_OUTSIDE` or
`STT_STROKE_INSIDE`. Orientation follows the source winding. For open paths,
set `.open = 1` and choose a butt, round or square cap with both borders.
Closed contours ignore caps. For miter joins, a limit of `4 * 65536` allows
four radii. Variable miters clip and fixed miters bevel at the limit.
The stroke keeps the original advance and hint target. Query its bounds
before packing it into an atlas.

## Rasterizing an outline

Prepare a glyph once from points in 26.6 pixel units, one tag per point
and an inclusive end index per contour. The result owns a copy of the input
inside the supplied block. It can outlive the arrays and be shared across
threads. Use malloc-aligned, non-overlapping storage throughout.

```c
#include <statelesstype.h>

/* Example for a renderer that has already reserved an atlas tile.
   Query bounds with the same offset before packing. */
stt_status draw_tile(const stt_glyph *glyph, stt_memory worker_scratch,
                     uint8_t *tile, size_t available, size_t atlas_stride)
{
    stt_offset quarter_pixel = { 16, 0 };
    stt_bitmap dst = { tile, available, atlas_stride };
    return stt_glyph_rasterize(glyph, quarter_pixel, worker_scratch, dst);
}
```

1. Reserve `stt_outline_bytes(point_count, contour_count)` bytes and call
   `stt_outline_prepare(&outline, STT_GRAY, storage, &glyph)`.
2. Call `stt_glyph_bitmap_bounds(glyph, offset, &bounds)` for each offset.
   Reserve `bounds.row_bytes` by `bounds.rows` for the physical tile.
3. Give each concurrent call separate scratch of at least
   `stt_glyph_raster_scratch_bytes(glyph)` bytes. Reuse it after the call.
   Only the tile is overwritten. Stride and capacity are measured in bytes.
4. To retain geometry in another allocation, use
   `stt_glyph_copy(destination, glyph)`. Reclaim each block after its last
   reader finishes. Neither preparation nor rasterization allocates.

Mono uses packed bits, most significant first. LCD uses FreeType's default
Harmony geometry, tripling horizontal samples or vertical rows. The
[parallel atlas test](tests/stt/raster.c) shows all modes and lifetime checks.

For a non-default panel, use `stt_glyph_lcd_bounds` and
`stt_glyph_lcd_rasterize` with the same per-call configuration. A Harmony
configuration supplies three physical sample offsets in 26.6 pixels. For
five-tap FIR filtering use, for example,

```c
stt_lcd_config lcd = {
    .method = STT_LCD_FIR, .weights = {8, 77, 86, 77, 8}
};
```

## Streaming coverage

For gray or light glyphs, call `stt_glyph_spans(glyph, phase, scratch, sink, user)`
with the same scratch as bitmap rendering. Each callback receives nonzero
horizontal runs in a single row. The origin is the top left of the rectangle
from `stt_glyph_bitmap_bounds` at that phase. A row may arrive in several
batches and rows can arrive out of order. Uncovered pixels receive no callback.

```c
/* Example sink for a pre-cleared, correctly sized tile with a positive stride. */
static int write_spans(void *user, uint32_t y, const stt_span *spans, size_t count)
{
    stt_bitmap *tile = user;
    uint8_t *row = tile->data + y * tile->stride;
    for (size_t i = 0; i < count; ++i)
        memset(row + spans[i].x, spans[i].coverage, spans[i].length);
    return 1;
}
```

Include `<string.h>` for `memset`. Return zero to cancel further callbacks.
Discard partial results on failure. For ordinary atlas tiles use direct
bitmap rendering to avoid callback overhead.

## Color and SVG

Query `stt_color_layers(face, id, NULL, 0, &count)`, then supply an array of
that many `stt_layer` entries. Resolve each color with `stt_palette_color`
or supply the foreground color for index 0xffff. Prepare and retain each
gray or light layer once. Keep the resulting `stt_paint` list in paint order.
`stt_color_bounds` returns the union and required working bytes for an offset.
`stt_color_rasterize` writes premultiplied BGRA directly to the tile. Palette
changes can reuse all the prepared geometry. See [the comparison test](tests/stt/strike.c).
This handles COLR v0 and v0 fallback records in v1 tables. Use `stt_paint_root` and `stt_paint_child` to walk v1 records. These borrow the
face. Bound graph traversal in the application and use `stt_table` for
referenced subtables. Paint evaluation and variation resolution are external.

`stt_svg_document` returns the shared glyph range and a borrowed document.
For gzip data, supply `stt_svg_scratch_bytes()` bytes plus a separate output
buffer to `stt_svg_unpack`. Retry with more output space on STT_TARGET_TOO_SMALL.
Use the returned byte count. XML parsing and drawing belong to the application.

## Embedded bitmap strikes

A strike is a set of pre-rendered glyphs at a fixed pixel size. Query the
face directly to keep selection independent of the font's outline settings.
For example, to copy a monochrome glyph into a byte-aligned atlas tile:

```c
#include <statelesstype.h>

stt_status copy_mask(const stt_face *face, stt_glyph_id id, unsigned ppem,
                     stt_bitmap tile)
{
    for (size_t i = 0; i < stt_strike_count(face); ++i) {
        stt_strike s;
        stt_status rc = stt_strike_at(face, i, &s);
        if (rc) return rc;
        if (s.ppem_x != ppem || s.ppem_y != ppem || s.depth != 1) continue;
        stt_strike_image image;
        rc = stt_strike_lookup(face, i, id, &image);
        if (rc == STT_NOT_FOUND) continue;
        if (rc) return rc;
        return stt_strike_copy(tile, &image);
    }
    return STT_NOT_FOUND;
}
```

The immutable image view borrows the face. Its width, height, bearings and
advance are in pixels. Packed images use MSB-first samples. The copy needs
`(image.width * image.depth + 7) / 8` bytes per row and preserves stride gaps.
Lookup and copy use no allocations or scratch. An application can fall back
to outline preparation on a miss.

The reader selects CBLC/CBDT, EBLC/EBDT, bloc/bdat or sbix in order.
It handles index formats 1–5, raw formats 1, 2, 5, 6, 7, compound formats
8 and 9, and PNG formats 17–19. PNG-based sbix supports dupe and flip.
For STT_PNG, call `stt_png_scratch_bytes(&image)` for that specific image
and `stt_png_decode(dst, &image, scratch)` for premultiplied BGRA. The source
payload remains available for a custom decoder. Apple bhed strike-only
faces use the face-level strike calls without creating a scalable font.

## Build and test

StatelessType 0.1.0 uses CMake 3.13+ and a C99 compiler. The public
header defines `STT_VERSION_MAJOR`, `STT_VERSION_MINOR`, `STT_VERSION_PATCH`
and packed `STT_VERSION` (0x000100). Recompile existing consumers.

For a C++ application embedding the source as a static library:

```cmake
set(STT_BUILD_SHARED OFF)
add_subdirectory(external/StatelessType EXCLUDE_FROM_ALL)
target_link_libraries(myapp PRIVATE StatelessType::StatelessType)
```

`STT_BUILD_SHARED` defaults to the initial value of `BUILD_SHARED_LIBS`.
The target propagates include paths and DLL import definitions. Only
`STT_BUILD_REFERENCE=ON` or `FT_BUILD_TESTS=ON` configures the FreeType
targets and their dependencies. CPack runs only at the top level.

`STT_INSTALL` defaults on for standalone builds and off as a subdirectory.
For an installed package run `cmake --install build/release --prefix <prefix>`
after building, then configure the consumer with `CMAKE_PREFIX_PATH` pointing
at that prefix and any external Brotli installation. A parent exporting a
static library can use a separate installed STT package and call
`find_dependency(StatelessType 0.1 CONFIG)` in its package config.

```cmake
find_package(StatelessType 0.1 CONFIG REQUIRED)
target_link_libraries(myapp PRIVATE StatelessType::StatelessType)
```

| CMake setting | StatelessType WOFF 2 behavior |
|---|---|
| Default | Enable when the external Brotli decoder is found and links |
| `STT_DISABLE_BROTLI=ON` | Always omit WOFF 2 |
| `STT_REQUIRE_BROTLI=ON` | Fail configuration if the decoder is unavailable |

The build never downloads Brotli. It accepts a target specified by
`STT_BROTLI_TARGET`, then looks for existing decoder targets such as
`Brotli::Decoder`, then checks the `unofficial-brotli` (vcpkg) and Brotli
config packages. A parent can select any existing decoder target with
`set(STT_BROTLI_TARGET MyPackage::Decoder)` before `add_subdirectory`.
The target must supply headers and transitive dependencies.

Without a package, point `CMAKE_PREFIX_PATH` at the installation prefix.
The fallback searches for `brotli/decode.h`, `brotlidec` and
`brotlicommon` by configuration. For MSVC generators building both
Debug and Release, supply both sets of libraries (e.g. `debug/lib` and
`lib`) or provide a target with the appropriate configuration mappings.
A missing configuration disables automatic detection.

The installed static STT package resolves Brotli on the consuming machine.
When embedding with `STT_INSTALL=OFF` and exporting `statelesstype` yourself,
your package must provide the same decoder target before loading its export.
For vcpkg use `find_dependency(unofficial-brotli CONFIG)` from
`CMakeFindDependencyMacro`. Manual discovery exports `Brotli::Decoder`.
If linking an installed archive manually, supply these libraries at final
link. Distribute any shared Brotli libraries required by your build.
`FT_DISABLE_BROTLI` and `FT_REQUIRE_BROTLI` control the reference separately.

Use CMake and a C compiler. Regression tests also require Python 3.

```sh
cmake -S . -B build/reference -DFT_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/reference --config Release
ctest --test-dir build/reference -C Release --output-on-failure
```

See [test fixtures](tests/README.md) for optional dependencies.
See [FreeType licenses and attribution](LICENSE.TXT) for licensing.

## Compare with upstream

Run these commands from a Git checkout containing the pinned revision above.
Use Python 3.9+, CMake 3.15+, and a C compiler. Rerun the build command after
changing engine sources. The build script exports the pinned commit under
`build/baseline` and creates three isolated static Release builds (candidate and two reference
LCD configurations). These disable
optional host dependencies by default. Use
`python -B tests/baseline/build.py --brotli` for WOFF 2 comparisons.

```sh
python tests/baseline/build.py
python -B tests/baseline/run.py
python -B tests/baseline/run.py --geometry-only path/to/font.ttf
python -B tests/baseline/run.py --hinting-only path/to/font.ttf
python -B tests/baseline/run.py --auto-only path/to/font.ttf
python -B tests/baseline/run.py --dark-only path/to/font.otf
python -B tests/baseline/run.py --bench path/to/font.ttf
```

[Comparison and benchmark methodology](tests/baseline/README.md)
