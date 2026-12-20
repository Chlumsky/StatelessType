# Rendering baseline

The reference uses the pinned Git object in build.py. The candidate uses the
current checkout, including uncommitted changes. The metadata pass compares
the new StatelessType API with pinned FreeType
on face zero. It checks all Unicode scalar mappings, glyph counts, units per
em, public variation axes and default line metrics at three sizes. Run
`python -B tests/baseline/run.py --metadata-only` with optional font paths
for that pass alone. Reports go to `build/baseline/metadata.json`.

The independent geometry pass starts from the same font bytes on both sides.
Run `python -B tests/baseline/run.py --geometry-only` with optional font
paths to save `build/baseline/geometry.json`. It samples up to 128 glyph IDs
and ten code points per file on face zero. The design pass compares
`stt_glyph_prepare_design` advances with `FT_LOAD_NO_SCALE` and normalizes
the final contour edge to CLOSE. It checks path commands in design
units and at 9, 16.5 and 32 PPEM, horizontal advances, bearings, bitmap bounds
and grayscale coverage with a signed XY offset. Both engines use unhinted
outlines at default axis coordinates. This pass covers glyf, CFF and CFF2
outlines including VARC 1.0 composites. The generated TrueType fixture includes nested
components, point attachment, transforms, repeated flags and empty glyphs.
The CFF fixture exercises local and global subroutines in a cubic contour,
counter masks and 96 stems. CFF2 fixtures use 1000 and 4000 units per em.

The native hinting pass compares the same sampled glyph IDs at the three
scaled sizes with the TrueType v40 or Adobe CFF hinter. Embedded bitmaps
and auto-hinting are off.
Targets are normal grayscale, mono, horizontal LCD, vertical LCD and light.
The reference activates a fresh FT_Size for every glyph to isolate interpreter
history. StatelessType reuses one font per size and target. The test checks
path commands, advances, bearings, bounds and raw coverage bytes. For mono
the sample count measures packed bytes. Run
`python -B tests/baseline/run.py --hinting-only path/to/font.ttf` to write
`build/baseline/hinting.json`. The generated fixture exercises function
definitions, the prep program, composite instructions and private CVT and
storage writes. The C tests also exercise concurrent preparation in different
orders and verify that the initialized font memory is unchanged.

Run `python -B tests/baseline/run.py --variations-only path/to/font.ttf`
to compare variable TrueType and CFF2 paths, line and glyph metrics, and coverage
in all six modes above. Each run sets every axis to its minimum, maximum
and a fractional position 7/11 through its range. The generated
TrueType fixtures cover sparse outline interpolation, component and phantom point
deltas, variable control values, GETVARIATION, mapped HVAR/VVAR advances,
avar v1 and v2, and MVAR. The report in `build/baseline/variations.json`
records zero variation cases for fonts without public axes, including
static VARC fixtures. Default geometry and hinting still cover those files.

The separate raster-only matrix uses FreeType for decoding and hinting on both sides.
The candidate copies the outline into StatelessType after removing the
post-hint translation. StatelessType computes bounds, applies the offset
and rasterizes directly into dirty memory with a 13-byte gutter per row.
The comparison fails on any changed gutter byte. FreeType supplies the
reference pixels. The standalone tests cover concurrency and glyph copying.

## WOFF 2 comparison

Use `python -B tests/baseline/build.py --brotli` with an external Brotli
installation visible to CMake. The default probe build disables both
decoders. Pass WOFF 2 files to the usual comparison runner or use
`--bench-open` to measure opening and closing face zero. Each of nine
trials alternates engine order and runs batches for at least 20 ms,
excluding file I/O and FreeType library startup. See the [validation
notes](../../docs/VALIDATION.md) for the metrics-only fixture exception.

## Exact comparison

The runner generates the issue 1488 variable CFF2 fixture and uses the
seven checked-in VARC fonts plus generated HVAR, VVAR and nested-transform
fixtures. Pass additional scalable font paths as positional
arguments. Each process opens face zero from a memory buffer. Small fonts
use all glyphs up to 16. Larger fonts use a fixed Unicode sample with a
fallback to the first 16 glyphs. The same face is reused in a fixed order.

The matrix requests 9, 16.5 and 32 pixels per em, four horizontal phases
(0, 1/4, 1/2, 3/4) plus two signed XY offsets, native-only, default,
unhinted, light auto-hinting,
monochrome, horizontal LCD and vertical LCD rendering. Variable fonts use
defaults and one non-default endpoint per axis with the others at default.

The first difference in character mapping, selected face or glyph metrics,
outline, bitmap placement, dimensions, format or coverage fails the run.
Monochrome is unpacked. LCD coordinates refer to physical samples.
Row padding is excluded. Empty VARC results are recorded explicitly.
In the geometry probe, a reference slot with format NONE and no points
retains its metrics and is rendered as an empty outline for comparison.
A negative control changes one grayscale sample in memory and checks the
location reported by the comparator. This is a fixed-order outline baseline.
Color, embedded images, concurrency and allocation counts need separate tests.

## Timing

Use `--bench` to measure each additional font, or the generated CFF2 fixture
when no paths are supplied. The benchmark repeatedly uses A (fallback glyph
1) at 16 and 48 PPEM with native hinting and grayscale output. It requires
a nonempty outline. Disk I/O and face creation are outside the timed region.

- Raster compares a cleared, preallocated FT_Outline_Get_Bitmap target
  against stt_glyph_rasterize, including its bounds, translation and clearing.
  Both use preloaded geometry. The sample should have no overlap flag because
  the raw FreeType outline call omits overlap supersampling.
- For supported TrueType, CFF and CFF2 files, prepare compares FT_Load_Glyph with
  stt_glyph_prepare. Combined adds FT_Render_Glyph or stt_glyph_rasterize
  into preallocated caller storage. Both paths use native hinting at default
  coordinates with no auto-hinter or embedded bitmaps. Setup is untimed.
- VARC benchmarks use STT preparation on the candidate. Use
  `--bench --bench-glyph 2 tests/data/varc-static-cff2.otf` to select
  a known covered glyph instead of relying on the default character.

Each of nine trials warms up and calibrates each stage for about 10 ms.
Engine order alternates. The runner reports median wall-clock ns/glyph and
flags median absolute deviation above 5% of either median. Measurements are
informational. Repeat on an idle machine before attributing changes to code.

Successful runs write `build/baseline/comparison.json` or `bench.json`
with font and snapshot hashes, case counts, and raw timings when requested.
The additional fonts stay local. CI runs only the portable correctness suite.

## Phase 6 verification

The build script configures a third probe, `reference-fir`, with
FT_CONFIG_OPTION_SUBPIXEL_RENDERING. It uses the same pinned source as
the default Harmony probe. The default comparison checks 144 additional
custom LCD tiles, covering asymmetric geometry, default and light weights
and filtering disabled. The generated matrix fixture combines a shear,
translation, and italic style bit. The CID fixture has two FDs and a
top-level shear. Glyph 2 selects the half-scale FD. Reproduce independently
with `python -B tests/baseline/run.py --hinting-only`.

- `run.py --auto-only` forces the Unicode-only FreeType auto-fitter for all
  five targets. It is separate from auto-hinted input in the raster matrix.
- `run.py --dark-only` enables the Adobe CFF darkening curve. TrueType
  controls also run and remain unaffected by this CFF property.
- `survey.py DIRECTORY` scans local OTF files with geometry, native in
  five modes, forced auto grayscale and darkened grayscale. It stops on
  missing coverage or the first difference. Supply `--pattern` to narrow it.
- `shaped.py LATIN ARABIC VARIABLE [--library PATH] [--bench] [--auto]`
  loads unmodified HarfBuzz through ctypes. The Latin font must demonstrate
  kerning, ligatures and positioned marks. The variable font must respond
  to wght=650. These checks deliberately fail for an unsuitable corpus.
  Each engine receives the same positioned run on stdin. The comparator
  checks baseline-relative tile placement and pixels, not two independent
  shapers. Default mode includes additional LCD configurations. AUTO
  runs the five standard targets. Results go to shaped.json or shaped-auto.json.

Example from the repository root in an environment with libharfbuzz on PATH:

```sh
python -B tests/baseline/shaped.py C:/Windows/Fonts/calibri.ttf C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/SegUIVar.ttf --bench
```

Shaped timing includes preparation and rendering of a complete run with
warm storage, excluding shaping, font setup and the extra LCD variants.
Each configuration uses seven samples after calibration. Report the median
of per-run median STT/FT ratios across 15 text and size pairs. Values below
one mean less elapsed time. The engines run in separate processes, so
frequency and scheduling noise affect comparisons. The original single-glyph
benchmark remains a separate alternating-order test.
