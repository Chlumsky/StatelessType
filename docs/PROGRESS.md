# StatelessType 0.1.0 integration checkpoint

The [design-unit API and CMake migration](../README.md#unscaled-geometry-and-freetype-migration)
address the msdfgen report. Rebuild consumers because `stt_axis` grew and
the opaque storage layouts changed. No changes were made to msdfgen.
The next downstream check is a regenerated atlas and JSON using the new API.

Windows x64 and Linux x86-64 builds and comparisons are verified.
**macOS verification remains open.** See [measurements and reproduction](VALIDATION.md).
Recompile users of the experimental API. No stable binary ABI has been declared.

## Start here

1. Read [AGENTS.md](../AGENTS.md), [the header](../include/statelesstype.h)
   and [internals](INTERNALS.md). Use [the working atlas example](../examples/atlas.c).
2. Inspect Git status including untracked files. The integration
   work started from `320beb350`. The reference is upstream FreeType 2.15.0,
   `e907734096c3c0d4c6eff8774e71d28338d059b7`. Keep the pin in `tests/baseline/build.py` independent
   of future fork commits. In the Windows sandbox, if Git reports a repository
   ownership mismatch, use `git --git-dir=.git --work-tree=. status --short`
   from this root. Avoid global trust configuration changes.
3. Reproduce the checks below. Check the latest
   user instructions before choosing a work item.

## Phase map

| Phase | Current evidence and boundaries |
|---|---|
| 0 Reference | Pinned comparison probes, generated fixtures, regression suite and small timing harness. |
| 1 API and memory | Immutable handles, optional in-place initialization, private workspace, self-contained retained outlines. |
| 2 Rasterization | Caller tiles, subpixel phases, direct outline input, grayscale, packed mono and default Harmony LCD. |
| 3 Decoding | Uncompressed SFNT/TTC, selected Unicode cmaps, tables, metrics, simple and composite TrueType, paths. |
| 4 Native hinting | TrueType v40, precomputed initialization, private glyph execution. No automatic fallback to an auto-hinter. |
| 5 Variations | Axis settings, avar including v2, gvar, cvar, HVAR/VVAR advances, selected MVAR deltas. VARC 1.0 composites implemented in phase 7. Public layout metrics are horizontal. |
| 6 Additional rendering | OpenType paths implemented and compared. See limitations below. |
| 7 Remaining formats and cleanup | Complete for the modern format scope. Transforms, tight bounds, emboldening, coverage spans, horizontal kern pairs, names, default metrics, outline stroking, VARC and WOFF 1/2 implemented. CMake migration and removal of obsolete build systems already done. |
| 8 Stabilization | Expanded CID and WOFF 2 comparison, native thread and allocation tests, color scratch validation, installed library checks. macOS run pending. |

### Phase 6 implementation and limits

- **CFF/CFF2.** Adobe Type 2 native hinting, optional stem darkening and
  normalized affine FontMatrix support. A generated italic fixture exercises
  translation and shear. A separate two-dictionary CID fixture combines
  a top-level shear with an FD half scale and different units per em.
  The standalone Type 1 driver remains upstream-only.
- **Auto.** STT_HINT_AUTO explicitly selects the Unicode-based auto-fitter.
  Setup precomputes script coverage, reverse mappings and scaled metrics.
  Default hinting is still native. Internal HB-assisted GSUB classification
  and auto-hinter stem darkening are not enabled. Auto setup memory can
  be substantial and the measured per-glyph overhead remains a priority.
- **Mono and LCD.** Packed mono, default and custom Harmony offsets, FIR
  weights and unfiltered tripled sampling are available. The filter lives
  on the draw call. Use the same settings for bounds and pixels.
- **HarfBuzz.** External shaping verified with kerning, ligatures, combining
  marks, RTL and variable coordinates. Run the shaped comparison separately
  from the FreeType-only issue-1441 test. No shaper dependency in STT.
- **Embedded images.** Raw and compound strikes, bitmap-only bhed, PNG
  CBDT and sbix with dupe/flip. JPEG/TIFF sbix are unsupported. Use explicit
  strike selection. The engine does not silently substitute bitmaps.
- **Color.** Palette access, prepared-layer premultiplied BGRA compositing,
  raw COLR v1 paint records and child traversal, and plain/gzip SVG extraction.
  Applications handle SVG rendering and evaluation of v1 paint graphs,
  including variations. The engine has no general paint graph renderer.

### Phase 7 implementation and scope

Phase 7 started with post-hint affine transforms, curve-extrema bounds and
synthetic bold. See the [API](../include/statelesstype.h) and the
[geometry comparison](../tests/stt/effects.c). The next batch added gray
and light coverage spans, horizontal format 0 kern pairs, raw localized names,
face properties and default horizontal and vertical glyph metrics. See the
[metadata comparison](../tests/stt/metadata.c). GPOS stays with HarfBuzz.
Vertical layout and fully varied decoration metrics remain outside these queries.

The previous batch added full and single-border outline stroking, including
open paths, all four join policies and all three cap styles. The earlier handoff linked Q1 to
stroking without defining a separate mode. No stroking options were dropped.
WOFF 1 now works with the existing face functions through bundled inflate.

VARC now uses the existing preparation and path APIs with caller scratch.
The seven previously excluded fonts and three generated fixtures run in
the geometry and hinting probes. Five have public variation axes. Run
`ctest --test-dir build/checkpoint-static -R statelesstype-varc --output-on-failure`
for the focused regression. See [measurements](VALIDATION.md) for per-pass
coverage and the slower CFF2 override case. Older entries describing
skipped VARC comparisons are historical.

WOFF 2 is optional. Brotli discovery accepts `STT_BROTLI_TARGET`, recognizes
vcpkg targets and falls back to configuration-specific imports. Keep static
parent exports free of machine paths. See the [relocation test](../tests/README.md#embedded-brotli-export).
The independent `STT_DISABLE_BROTLI` and
`STT_REQUIRE_BROTLI` options mirror the reference options. The default
build and install contain STT. `STT_BUILD_REFERENCE=ON` includes the
reference as well. Keep the pinned oracle and license files.

**Legacy driver decision.** No additional standalone drivers were ported.
The Type 1, CID Type 1 and Type 42 paths depend on separate PostScript
containers and loaders. PFR has a separate outline and bitmap model.
BDF, PCF and Windows FNT need independent parsers, character maps and
strike-only handling. Even where still used in specialist systems, these
are substantial additions outside the game, GUI and modern font scope.
Preserve their upstream sources and revisit only for a concrete application.
This decision leaves embedded strikes, TTC, CFF/CFF2 and CID-keyed
OpenType intact. Platform-specific HVF is not implemented in STT.

### Remaining release checks

Run `sh tests/scripts/check-macos.sh` on macOS with the [runner prerequisites](../tests/README.md).
Record the machine, skips, CTest and pinned comparison counts. A macOS
runner was unavailable for this checkpoint. The installed shared API now
exports only the declared functions. Consumers of private symbols must
migrate. Recheck packaging from a clean checkout when publishing a release.
Defer optimization of forced auto, CFF2 component overrides and small raster
cases. Keep the comparison harness.

Out of public scope by agreement: global library state, active slots, mutable
setters, runtime module/plugin registry, file/stream providers, reference
counting, SDF, generic image utilities, synthetic italic helpers, separate
metric attachments, dedicated validator APIs, SVG renderer callbacks, cache,
atlas packing, threading and shaping. Preserve input checks. Keep internal
math, decompression or compositing needed for retained functionality.

## Reproduce the checkpoint

Use a compiler-enabled shell such as an x64 Visual Studio developer prompt.
Run from the root with CMake, Ninja, Git and Python 3.9+. Use fresh build
directories when switching compiler or generator.

```sh
cmake -S . -B build/checkpoint-static -G Ninja -DCMAKE_BUILD_TYPE=Release -DFT_BUILD_TESTS=ON -DBUILD_SHARED_LIBS=OFF
cmake --build build/checkpoint-static --parallel 4
ctest --test-dir build/checkpoint-static --output-on-failure
cmake -S . -B build/checkpoint-shared -G Ninja -DCMAKE_BUILD_TYPE=Release -DFT_BUILD_TESTS=ON -DBUILD_SHARED_LIBS=ON
cmake --build build/checkpoint-shared --parallel 4
ctest --test-dir build/checkpoint-shared --output-on-failure
```

For fast iteration add `-R statelesstype` to CTest. The main test links STT
alone and includes the example. The strike comparison also links the local
FreeType build. For all sixteen tests see [fixture prerequisites](../tests/README.md).
The external issue-1063 font is ignored by Git. Download it before configuring
if desired. On Windows put the HarfBuzz runtime directory on PATH for 1441.
Check the skip list. The stress and heap tests use native threads even without OpenMP.

The independent oracle requires a Git repository containing the pinned
object. A source-only ZIP suffices for CTest. For differential tests restore
the source into a separate checkout with the pin available. The script exports
the reference via Git and builds the STT and two reference probes under `build/baseline`. Rerun
the build after engine changes to avoid stale binaries.

```sh
python -B tests/baseline/build.py
python -B tests/baseline/run.py
python -B tests/baseline/run.py --variations-only
python -B tests/baseline/run.py --auto-only
python -B tests/baseline/run.py --dark-only
```

Add local font paths after the options. Use `--geometry-only`, `--hinting-only`,
`--metadata-only` or `--bench` separately. Reports overwrite the corresponding
JSON files in that build directory. See [methodology](../tests/baseline/README.md).
The deliberate negative control should catch a one-sample change. The full
raster-only matrix uses FreeType-prepared geometry on both sides. Count native
geometry and hinting separately. Require exact supported comparisons and
investigate every discrepancy before changing expected outputs.

## Verification record

See [VALIDATION.md](VALIDATION.md) for the integration checks, phase 8 checks, phase 7 comparison matrix,
timings, known regressions and skipped coverage. The earlier raw-strike
survey matched 329,400 images on 12 Windows files with a local harness.
The portable test now also covers compound, PNG, sbix and color cases.

When handing off, record the changed contract, smallest reproducer, checks
actually run and remaining limitations here. Keep machine-specific artifacts
out of the source tree.
