# Engine internals

All paths below are relative to the repository root. Read
[the header](../include/statelesstype.h) for the public contracts and
[the atlas example](../examples/atlas.c) for a complete application.
[PROGRESS](PROGRESS.md) describes the current implementation boundary.

## Public boundary

The public header marks each exported function with `STT_API`. Only a
shared producer defines `STT_BUILD_SHARED`. Its target propagates
`STT_USE_SHARED` for Windows import declarations. Keep internal helpers hidden,
including bundled raster and auto-hinter code. The install test compares
the header to the actual shared library. The test-only static engine
redirects C heap calls via a forced include. See [tests](../tests/README.md).
Neither the hooks nor thread APIs are linked into STT by these tests.

## Ownership and the two independent workspaces

| Object | Storage and lifetime | Concurrent use |
|---|---|---|
| Input SFNT, TTC, WOFF 1 or WOFF 2 | Caller keeps immutable bytes alive through the last face or borrowed view | Shared |
| Face | Borrows file. Table and strike views borrow face | Shared |
| Font | Borrows face. Owns copied axis settings and derived state | Shared |
| Temporary prepared glyph | Inside preparation scratch. Expires on any reuse or release of that block | Readable until reuse |
| Retained prepared glyph | One self-contained caller block. Survives destruction of font, face and file | Shared until storage is reclaimed |
| Raster scratch | Exclusive, writable, may start dirty. Must be disjoint from the glyph | One in-flight call |
| Bitmap | Caller-owned, top-left pointer, byte capacity from that pointer and positive byte stride | Disjoint tiles only |

There are two setup paths. Pair each successful `*_create` with its
`*_destroy`. For `*_layout` and `*_init`, honor the reported alignment and
reclaim the containing allocation yourself. Release fonts before their face.
Never move an initialized face or font by copying its bytes. Both contain
pointers. No glyph destructor exists.

1. For a glyph ID from the cmap or a shaper, prepare with
   `stt_glyph_prepare` and a malloc-aligned block. Start with
   `stt_font_scratch_bytes`. A successful call publishes a temporary pointer.
2. To keep it, reserve `stt_glyph_bytes(temp)` bytes at a properly aligned
   address. Call `stt_glyph_copy(destination, temp)` before reusing scratch.
   Check for NULL. Do not grow a live arena by moving its base.
3. Inspect metrics once. Query `stt_glyph_bitmap_bounds` for each offset,
   pack the rectangles, then render with the same offsets. Preserve advances
   for empty glyphs. Use `stt_glyph_raster_scratch_bytes` independently.
   After copying, the preparation buffer can serve as raster scratch if large
   enough. Never use it this way while the temporary is the input.
4. Handle `STT_SCRATCH_FULL` by growing the appropriate private block between
   calls and retrying. Do not consume partial output after an error.
   `STT_TARGET_TOO_SMALL` refers to destination capacity. No hidden fallback
   allocation is permitted. The example uses a fixed per-lane result budget.

## Source map and call flow

All engine filenames in this section are under `src/stt/`.

- **Face.** `internal.h` defines private layouts and big-endian reads.
  `face.c` validates the directory, uses offsets relative to the full input
  even for TTC, and records borrowed table ranges. Use `span` before pointer
  arithmetic. A valid directory does not establish that every nested record
  is valid. `cmap.c` selects a Unicode mapping. Glyph 0 is .notdef.
  Reject a face only for damage to a required table. `stt_table` skips
  records outside the file. Follow the reference driver when an optional
  table is malformed, and extend `tests/stt/make-damaged.py` for each rule.
  The SFNT version selects between CFF and glyf if a font contains both.
- **Font.** `font.c` validates PPEM and axes, computes scale and line metrics
  and sizes the trailing arrays and interpreter workspace. Keep layout and
  initialization arithmetic together. Matching bitmap strikes can affect
  metric rounding. Settings retain requested fractional PPEM. The hint target
  belongs to the font. A post-hint translation belongs to the render call.
- **Variation.** `variation.c`, `tuples.c` and `variation.h` handle normalized
  axes, avar mapping, shared weights, per-glyph deltas and metric adjustment.
  Check phantom point effects on advances before applying HVAR/VVAR. Test
  defaults and changed coordinates on the same face in alternating orders.
  `stt_check_variations` validates HVAR, VVAR and MVAR once per face and
  clears unusable ones, so test their data pointer instead of rechecking.
  An unreadable tuple is skipped, but a broken tuple header is an error.
  `font->varied` depends on the coordinates after avar, not the request.
  Font setup stores MVAR deltas for hasc, hdsc, hlgp, undo, unds, stro,
  strs, xhgt and cpht. Metadata queries apply these to the original fields.
  Use `wrap16` for each sum because the reference stores 16-bit fields.
  The fvar instance stride determines whether a PostScript name ID exists.
- **Preparation.** `glyf.c` owns the public preparation and design-path entry
  points. The TrueType path reads loca/glyf, handles simple and nested
  contours, validates component ancestry, applies variation, scales and
  hints. Phantom points participate in metrics. They are excluded from the
  published outline. `stt_glyph_prepare_design` borrows the initialized
  variation and CFF state through a stack copy, disconnects the VM and
  uses identity scales. Use ordinary font scratch. The units tag travels
  with retained copies and bitmap bounds reject design units. The private
  auto-fitter loader keeps the raster target for its final scaled result.
  The one-shot `stt_design_path` may initialize a temporary font and uses
  separate workspace queried via `stt_path_scratch_layout`. Round variation
  scratch up to glyph alignment before advertising its capacity.
- **VARC.** `varc.c` uses private record, variation-store, condition and
  transform helpers from `ttvarc.c`. A traversal holds its own ancestry
  and scratch cursor. Restore the cursor after each component. Compose
  transforms from parent to child and apply once to unhinted leaf points.
  A repeated glyph or nesting beyond 16 levels uses its base outline.
  The traversal rejects more than 65,536 visits or 65,535 output points.
  Reset axes start at the font's normalized coordinates. Overrides bypass
  avar and rebuild weights and CFF2 dictionaries privately when needed.
  Static fonts infer private coordinates from gvar or the CFF2 store
  without advertising fvar axes. A CFF2 VARC root may have no CharString.
  Like the pinned driver, inactive roots keep an unrounded advance.
  For TrueType VARC the pinned SFNT metric lookup and ttgload.c each
  apply HVAR. Keep both adjustments for parity. CFF2 applies it once.
  The parser rejects malformed components instead of publishing partial
  results. The differential tests target well-formed data.
- **TrueType hinting.** `hint.c` and `hint.h` initialize font and size programs
  once. Glyph executions use private stacks, points, CVT and storage.
  `tt_core.h` compiles the shared upstream interpreter with private symbols.
  Check `src/truetype/ttinterp.c`, `tttricks.h` and `fixed_math.h` before
  changing instruction semantics. Keep the upstream target buildable too.
- **CFF.** `cff.c` opens dictionaries, indexes and subroutines, resolves CFF2
  weights and initializes alignment zones. `cff_core.h` adapts the Adobe
  interpreter from `src/psaux/` to private scratch and path callbacks. The
  random seed resets per glyph. CID dictionaries compose their basis and
  translation with the top matrix. Keep the dictionary UPEM ratio consistent
  in zone setup, design paths, scaled glyphs and advances. No decoder cursor
  or mutable subfont is shared.
- **Auto-hinting.** `auto.c` builds an STT-private adapter around the upstream
  auto-fitter. The CMake-generated `stt_ranges.h` keeps range symbols private
  to this engine. The STT_AUTOFIT branches in afadjust.c and afloader.c use
  a precomputed reverse cmap and bypass lazy scaling. During font setup a
  writable style map is classified and metric fallback is resolved. The
  final records point into the font, never the temporary setup worker.
  Setup analysis uses all of the block after the metrics. Exhaustion is
  reported for a retry. Other reference glyph errors only skip the glyph.
  A preparation binds local slots, vectors, FT-compatible memory callbacks
  and a bounded bump pool to the supplied scratch. `stt_unscaled` reads design
  points without recursively invoking AUTO. Preserve italic and oblique flags
  and the TrueType NO_SCALE precision rule. The fitter writes points in place,
  so it reuses compact tags and ends and updates bounds and raster workspace.
  Do not enable internal HarfBuzz or darkening callbacks on this facade
  without implementing their distinct dependencies.
- **Publication.** `raster.h` defines the private glyph. `raster.c` compacts
  header, points, inclusive contour ends and tags into a padded block.
  Native decoders may compact their own arrays in place. Preserve copy order
  and initialize padding without clearing live geometry. This layout is
  process-local, with no serialization or cross-version ABI guarantee.
  `path.c` emits move, line, quad, cubic and close. Callback points are
  transient. Returning zero cancels traversal. Y increases upwards.
- **Pixels.** `raster.c` calculates mode-dependent bounds and translates only
  scratch vectors. `gray.c` and `mono.c` embed `src/smooth/ftgrays.c` and
  `src/raster/ftraster.c` privately. Work records are per call. Grayscale
  overlap uses oversampling. Harmony LCD uses three passes. Mono is MSB
  first. Use physical row_bytes and rows for capacity, logical width and
  height for placement. A nonempty tile needs at least
  `(rows - 1) * stride + row_bytes` accessible bytes. Check without overflow
  and never clear stride gaps. Custom Harmony extrema must use the same
  rotations as the draw loop. FIR triples one coordinate and distributes
  spans directly with the upstream rounding bias. The 43/64 pixel padding
  protects the two neighboring filter samples at either end. Destination Y increases downwards.
- **Embedded images.** `strike.c` reads an explicitly selected strike without
  preparing an outline. Source rows can begin mid-byte. Copy repacks to
  byte-aligned rows at the original depth. PNG views contain encoded bytes.
  Compound strikes use bounded recursive OR composition. sbix follows at
  most four references. The requested glyph's simple outline offsets the
  graphic by its left side bearing and box bottom, as in ttgload.c. `png.c` embeds the private bundled inflate sources,
  splits the scratch into a fixed zlib pool and image-specific filtered
  scanlines, and reconstructs Adam7 passes. CRC errors reject the input.
  These borrowed views have a different lifetime from retained outlines.
- **Color.** `color.c` indexes CPAL, COLR v0 and SVG documents. Resolve
  palette entries before rendering. Compositing reuses a single gray
  layer mask at the end of scratch, with the raster pool at the front.
  Preserve both integer divisions in the source-over operation. PNG
  premultiplication uses a different rounding rule. Gzip SVG uses the
  same private inflate allocator but writes to separate caller storage.

## WOFF 1 face setup

`woff.c` checks the tag directory and walks tables in physical order.
It verifies the padded lengths and optional trailing blocks before
convenience allocation. Like the reference it caps expanded SFNT data
at 64 MiB and checks the expansion ratio. Metadata and private blocks
are skipped. SFNT checksums are copied without recomputing them.
The expanded SFNT follows the face header in the same allocation.
The usual parser then builds views into those bytes. The one-shot
Z_FINISH path in `png.c` uses a local inflate state and the table output
as history. No decompression happens at glyph preparation time.

## WOFF 2 face setup

`woff2.c` is compiled only when the external Brotli decoder is enabled.
The directory pass reads Base128 lengths and collection indices. It
rejects unknown transforms and sizes the output prefix from table lengths.
Initialization selects one face, sorts its table references and checks
for duplicate tags. Brotli writes the shared decompressed block once.
The private `STT_WOFF2_CORE` branch of `sfwoff2.c` reconstructs transformed
glyf/loca and hmtx using bounded memory reads. It retains actual glyf and
head offsets, accounts for empty glyphs when deriving xMin, and seeks back
to hmtx after reading untransformed glyphs. The upstream decoder is unchanged.

The workspace holds a face, a fixed SFNT prefix, directory, raw stream and
temporary allocator. The decoder uses custom allocation callbacks. Its
storage is reused for table reconstruction. Temporary releases collapse
from the newest allocation backward. The core retains FreeType's 64 MiB
decompressed-stream and 30 MiB reconstructed-output limits. WOFF metadata
and private blocks are checked for position and skipped.

The convenience path can grow setup space on exhaustion and attempts to
shrink before parsing or publishing pointers. In-place setup never moves
storage. Only the prefix reported by `stt_face_bytes` remains live after
success. Never move a published face. Views borrow the reconstructed
tables and the face remembers the collection count separately.

## Derived glyphs

`effects.c` writes to a separate block with the source layout. Only that
block changes. The matrix multiplies each component with independent
16.16 rounding before adding the translation in 26.6. Advances are vectors.
Outline emboldening follows FreeType winding and tangent rules and leaves
spacing to the caller. Identity and zero growth preserve hinted metrics.
Otherwise recompute control-box bearings and raster workspace after editing
points. Query the derived glyph again before packing or allocating scratch.

For tight bounds, seed the box with explicit on-curve points and stream
segments through the private callbacks from `ftbbox.c` when controls extend
outside it. This preserves FreeType rounding without allocating a second
point array. Keep using control bounds in the rasterizer.

### Stroking

`stroke.c` embeds the private `STT_STROKER_CORE` branch of `ftstroke.c`.
The engine keeps the stroker on the stack. Scratch holds converted input
vectors, two fixed-capacity border arrays with tags, and room for the
resulting packed glyph. A full border returns `STT_SCRATCH_FULL` until
the representation limit is reached. More than 65,535 output points or
contours returns `STT_OVERFLOW`. The output adopts the source advance and
target with fresh outline flags, as in FreeType stroke export. Winding
selects a closed contour border using the same area calculation as bold.
The returned pointer can be interior to scratch. Retain via glyph copy.

## Coverage and font queries

`stt_glyph_spans` shares translation and scratch checks with bitmap rendering.
The ordinary gray sweep forwards nonempty runs in tile coordinates, reversing
Y and recovering unsigned X. Overlap rendering reserves one output row at
the end of the cell pool. The splitter keeps four subrows together, even
across band retries. The existing overlap accumulator runs with stride zero.
Flush equal-coverage runs on a row change and after the final sweep.
Cancellation suppresses further callbacks. The current sweep may still run.

`metadata.c` indexes borrowed name and kern tables during face setup. The
first 32 kern subtables have availability and sort masks, matching the
default FreeType driver. Ordered pairs use binary search. Unordered
subtables are scanned in file order. Apply overrides only on a hit, then
scale the sum once. Unscaled face queries read default SFNT values without
loading glyphs. In hmtx/vmtx the final advance repeats while bearings continue.

## Debugging differences

Start at the earliest differing stage. Check face index and glyph ID, normalized
coordinates, metrics in the correct units, path points, bounds and finally
samples. Confirm the same hint target, phase and LCD geometry on both sides.
A passing raster-only comparison can conceal a native preparation error.
Use the isolated probes described in [the baseline guide](../tests/baseline/README.md).
Keep a minimal generated regression in `tests/stt/` when fixing a discrepancy.
