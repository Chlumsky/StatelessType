# Damaged fonts and corpus audit

An independent comparator ran STT against the pinned FreeType on 3,933
distinct local fonts from Windows, Ubuntu and the HarfBuzz and Skia test
suites. It covered 3,813 faces in design units, unhinted, five native
targets and two auto-hinted ones, with three coordinate sets for variable
fonts, and compared statuses, metrics, paths and coverage. It found the
defects listed below. After the fixes, the remaining differences are the
known ones in [PROGRESS](PROGRESS.md#remaining-release-checks) and two
glyph types that only STT renders (very large and very detailed ones).

- A damaged optional table or cmap subtable could reject the whole face.
  Inconsistent locations, metrics and variation data could lose glyphs.
- Auto-hinter setup failed for reference letters of 1,500 points or more,
  for any block size, and for a damaged reference glyph.
- A font with CFF and glyf outlines always used glyf.
- sbix positions lacked the origin shift of simple outlines.
- Axis settings failed for repeated tags. Settings that avar maps to the
  default design used the rounding of varied outlines.
- Valid HVAR deltas beyond 16 bits failed the glyph.

The [regression](../tests/README.md#damaged-fonts) started with 51 fonts.
Each one failed on revision `9b4530bd4`. The fixture script documents the
rules. A later review of revision `23020c25b` found two more defects, now
covered by four fonts that failed on it:

- HVAR, MVAR and avar stores with heavily shared subtables were ignored, a
  regression from `9b4530bd4`. No local font was affected.
- Varied metrics beyond 16 bits did not wrap around like in FreeType.

After these fixes, the CTest builds listed below passed again with the same
skip (GCC static without HarfBuzz, so 16 cases), as did the pinned Windows
comparison with unchanged case counts. On
547 local files with variable fonts or collections the only differences
were unreduced HVAR advances. A font with 65,535 offsets to a subtable of
32,767 regions in HVAR, VVAR and MVAR opened in 3.3 milliseconds.

All 17 CTest cases passed on Windows x64 with MSVC, static and shared, and
under WSL with GCC, static and shared, Clang ASan and UBSan, and TSan.
Windows skipped issue 1441 for lack of HarfBuzz. UBSan reports a zero
offset to a null pointer in the reference `ttobjs.c` for maxp 0.5. Stress
and heap tests passed with 2,500 rounds on GCC. The pinned Windows
comparison matched 3,880 geometry, 14,550 native, 14,550 auto, 14,550
darkening and 25,023 variation cases on 22 files (11 variable).

Coverage-guided fuzzing of the public API with ASan and UBSan found no
errors in 430 seconds on eight workers, starting from 2,758 fonts. With
file, face, font and glyph pages mapped read-only, 3.2 million glyphs were
prepared, rendered and stroked without a write or a heap change.
Neither fuzzer nor comparator is part of the repository.

Glyph preparation time did not change measurably. Opening a face validates
more up front. On five Windows fonts it took 0.5 to 13 microseconds instead
of 0.3 to 8. macOS and 32-bit targets remain untested.

# Brotli configuration and relocation

Windows x64 Ninja Multi-Config used the x64-windows-static vcpkg installation
from the msdfgen integration. Debug linked the decoder and common libraries
from debug/lib with /MTd. Release and RelWithDebInfo linked lib with /MT.
The WOFF 2 fixture test passed in all three configurations using the
vcpkg toolchain, config package discovery and manual fallback. The latter
two ran with the debug prefix first. No LNK4098 warnings were observed.
With only release archives available to the MSVC fallback, a multi-config
build disabled optional support and rejected required support as intended.

The [embedded export regression](../tests/README.md#embedded-brotli-export)
passed in Debug and Release with vcpkg, fallback and an explicit provider.
Ubuntu WSL passed the system-library and explicit-provider variants.
Both hosts passed static and shared CTest and installed consumer checks.
Windows also passed mixed linkage and STT Brotli disabled. The pinned
Windows comparison matched 9,408 geometry and 35,280 native hinting cases
across the 17 baseline files, three generated WOFF 2 inputs (square, cff2,
collection) and 20 KaTeX WOFF 2 fonts. No engine source changed.

# StatelessType 0.1.0 integration checks

The updated suite passed 16/16 without skips in each configuration.
Windows x64 used MSVC static and shared with Brotli, a shared STT with a
static reference, static STT without Brotli, MSVC AddressSanitizer and
Clang. Ubuntu x86-64 under WSL used GCC static and shared with Brotli.
Native stress and heap runs used 2,500 rounds per lane on the Release
MSVC and GCC builds. ASan and Clang used the default count.

## Design-unit comparisons

The new [design regression](../tests/README.md) compared 299,901 local
glyph/coordinate cases with the in-tree FreeType reference across ten
files. All path commands, advances and bearings matched after normalizing
the final contour edge to CLOSE. Design results from the unhinted config
and a 16.671875 PPEM native LCD-V font were byte-identical. This includes
37,761 cases on Windows and 262,140 on face zero of four Noto collections
under Linux. Generated CTest fixtures are additional. Reproduce in Release
with the commands below, using the corresponding local build directory.

```sh
build/ms-static/tests/test-design.exe C:/Windows/Fonts/SitkaVF.ttf C:/Windows/Fonts/bahnschrift.ttf C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/cambria.ttc C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/AdobeGothicStd-Bold.otf
build/p8-linux-OFF/tests/test-design /usr/share/fonts/opentype/noto/*CJK*.ttc
```

For SitkaVF at weight 600, optical size 30 clamps to 27.5 in the local
font. STT requires explicit clamping. The varied post top edge is âˆ’106,
thickness 71 and FreeType center âˆ’141. Defaults remain âˆ’154, 102 and âˆ’205.
The test also covers glyph 560 at the axis maxima, which exposed rounding
down of the recommended scratch capacity for odd point counts. The
generated fixture reproduces the boundary independently of Sitka.

## Pinned comparisons and package checks

Rebuilt both pinned probes and the STT candidate with Brotli. All compared
records matched. The design pass now checks unscaled advances in addition
to paths. Use the phase 8 commands below with the six Windows fonts above
plus the 20 KaTeX WOFF 2 files, or with the four Linux TTCs. The variation
pass includes only fonts exposing public axes. Counts overlap across modes.

| Pass | Windows, 43 files | Linux, 21 files |
|---|---:|---:|
| Unhinted geometry, design and scaled | 12,480 | 3,328 |
| Native hinting | 46,800 | 12,480 |
| Forced auto | 46,800 | 12,480 |
| Darkening with TrueType controls | 46,800 | 12,480 |
| Variable coordinates | 25,023 on 11 files | 9,291 on 9 files |

The shared install checks verified 66 public symbols and C and C++
consumers on both systems. C++-only CMake consumers ran against the
embedded static library with a preexisting freetype target, and against
static and shared installed packages. Static package tests included
Brotli rediscovery using just the C++ compiler. Windows additionally
verified an installed archive with Brotli disabled and standalone
builds and installs with and without the reference target.

These are engine and consumer checks. Downstream msdfgen atlas generation
and macOS execution remain unverified. Earlier sections below describe
historical versions of the suite.

# Phase 8 stabilization

All 15 CTest cases passed without skips in each of seven Windows x64
builds and both Linux x86-64 builds. Windows repeated the phase 7 matrix
below. Ubuntu 22.04 under WSL used GCC 11.4, static and shared Release
with both Brotli decoders required. Windows and Linux shared installations
exposed exactly the 60 functions declared in the public header. C and C++
consumers linked and ran against each installation.

A source-only ZIP extracted into an empty directory passed 14/14 on
Windows with Brotli required. It excludes the external As.I.Lay.Dying.ttf
fixture, so CMake omitted issue-1063. For that case run
`python tests/scripts/download-test-fonts.py` before configuring, then
`ctest --test-dir build/checkpoint-static -R issue-1063` after building.
The full workspace passed that case. No local fonts are redistributed.

**macOS remains unverified.** The opt-in GitLab job and
[local script](../tests/scripts/check-macos.sh) have had YAML and shell
syntax checks only. See [prerequisites](../tests/README.md).

## Pinned comparisons

All compared records matched, with no files skipped in native, auto or
darkening runs. Counts overlap across hosts and modes. The variation
pass uses only the nine fixtures exposing public axes.

| Pass | Windows, 41 files | Linux, 21 files |
|---|---:|---:|
| Unhinted outlines | 11,376 | 3,328 |
| Native hinting | 42,660 | 12,480 |
| Forced auto | 42,660 | 12,480 |
| Darkening with TrueType controls | 42,660 | 12,480 |
| Variable coordinates | 9,291 | 9,291 |

Each run included the 17 generated and repository fixtures. Windows
added 20 KaTeX WOFF 2 files plus AdobeGothicStd-Bold, AdobeMingStd-Light,
KozGoPr6N-Regular and KozMinPro-Bold OTFs. The ASan WOFF 2 test also
passed all glyphs in those 20 web fonts. Linux added the first face of
Noto Sans CJK and Noto Serif CJK Regular and Bold collections.

From the root on Ubuntu with the Noto collections installed, run

```sh
export STT_BASELINE_DIR=baseline-linux
python3 -B tests/baseline/build.py --brotli
python3 -B tests/baseline/run.py /usr/share/fonts/opentype/noto/*CJK*.ttc
for mode in variations auto dark; do
    python3 -B tests/baseline/run.py "--$mode-only" /usr/share/fonts/opentype/noto/*CJK*.ttc
done
```

On Windows use the same commands with the Windows paths as individual
arguments. STT_BASELINE_DIR selects a directory name under build for both
scripts. Keep separate caches for Windows and WSL.

## Memory and concurrency

Both [native-thread tests](../tests/README.md) passed with
`STT_STRESS_ROUNDS=2500` on Windows and Linux. Each completed one million
prepare/draw iterations across eight workers, five input files, native and
forced auto hinting, and five targets. Prepared bytes and full strided
tiles including padding matched serial results at four signed phases.
The tests alternate glyph IDs and exercise both temporary and shared
retained outlines. Face and font snapshots remained unchanged. The
instrumented engine observed no heap calls in the guarded region. These
checks cover the exercised paths and exclude third-party binaries.
The strike regression checks rejection of misaligned and short color
scratch before any destination bytes change. Reproduce with
`ctest --test-dir build/checkpoint-static -R 'statelesstype-(stress|heap|strikes)' --output-on-failure`.

# Phase 7 completion and WOFF 2

Windows x64 builds passed all 13 tests in each configuration below.

- MSVC static and shared with Brotli present and required
- MSVC static and shared with no Brotli available
- Clang with OpenMP and MSVC AddressSanitizer with Brotli
- MSVC explicitly disabling STT Brotli while enabling FreeType Brotli

Automatic detection also passed the focused test with FreeType Brotli
disabled. A missing required decoder failed configuration as intended.
The default install contained only the STT header and library artifacts.
Local enabled builds used preinstalled static Brotli 1.2.1. The shared
STT binary imported only the Windows and C runtime DLLs in this setup.
A shared Brotli installation may instead need runtime libraries.

The STT-only regression tests directory reconstruction, caller storage
and collection face selection. ASan also ran both setup paths and all
glyphs on twelve local Ubuntu Latin and Latin Extended web fonts
(regular and italic, weights 400, 500 and 700). No local fonts are shipped.

| Pinned comparison | Total | WOFF 2 subset |
|---|---:|---:|
| Unhinted geometry | 7,984 | 6,864 |
| Native hinting | 29,940 | 25,740 |
| Forced auto | 29,940 | 25,740 |
| Darkening with TrueType controls | 29,940 | 25,740 |
| Variable coordinates | 12,711 | 3,420 |

All compared records matched. The first four passes covered 32 files,
including 15 WOFF 2 files. The variation pass covered 12 fonts with
public axes. The raster-only comparison also matched 13,608 WOFF 2
cases with shared FreeType-prepared geometry. Counts overlap.

**Reference exception.** The pinned driver fails to open `metrics.woff2`
(transformed hmtx and untransformed glyf). Reproduce with
`build/baseline/reference/bin/probe.exe metadata build/p7-brotli/tests/metrics.woff2`.
Its xMin lookup reads maxp at byte 8 instead of 4 and leaves the stream
at a glyph. STT reads numGlyphs, handles empty glyphs and seeks back.
This fourth synthetic case is excluded from the table. Candidate output
matched the reference reading the original generated SFNT for metadata,
geometry, all five native modes and forced auto grayscale.
The transformed-glyf fixture also caught an incorrect final loca offset
before the STT adapter was corrected.

## Face opening benchmark

Median microseconds per open and close, nine trials with in-memory bytes.
These are setup timings on this host. Glyph rendering does not decompress.

| File | FreeType | STT |
|---|---:|---:|
| Ubuntu 400 Latin | 540.4 | 445.5 |
| Ubuntu 400 Latin Extended | 684.7 | 584.5 |
| Generated transformed rectangle | 5.7 | 2.3 |

Run from the root with a compiler-enabled shell. Supply a Brotli prefix via
the CMAKE_PREFIX_PATH environment variable if necessary. Append local
WOFF 2 paths to the comparison commands for installed-font coverage.
Repeat the default command with `--variations-only`, `--auto-only` and
`--dark-only` separately. The timing command accepts local files as well.

```sh
cmake -S . -B build/p7-brotli -G Ninja -DCMAKE_BUILD_TYPE=Release -DFT_BUILD_TESTS=ON -DSTT_REQUIRE_BROTLI=ON -DFT_REQUIRE_BROTLI=ON
cmake --build build/p7-brotli --parallel 4
ctest --test-dir build/p7-brotli --output-on-failure
python -B tests/baseline/build.py --brotli
python -B tests/baseline/run.py build/p7-brotli/tests/square.woff2 build/p7-brotli/tests/cff2.woff2 build/p7-brotli/tests/collection.woff2
python -B tests/baseline/run.py --bench-open build/p7-brotli/tests/square.woff2
```

# Phase 7 VARC validation

Windows x64 static, shared, Clang and AddressSanitizer suites passed 12/12
each. The PNG-enabled FreeType configuration passed 11/11 with HarfBuzz
disabled. The new STT-only regression shares a font across four OpenMP
lanes, alternates glyph order, checks retained bytes and compares the
entire initialized font block to its snapshot. The ASan build runs serially.
The VARC object referenced no heap allocator or external FreeType symbols.

All seven previously skipped VARC files and three generated fixtures
now participate in native comparisons. The generated inputs add private
HVAR/VVAR stores and nested transforms with sibling overrides, a self
reference to the underlying glyph, and a public HVAR delta. These counts
include ordinary glyphs in the same fonts and overlap across passes.

| Pinned comparison | Entire run | VARC files only |
|---|---:|---:|
| Unhinted outlines | 4,636 on 26 files | 652 |
| Native hinting | 17,385 on 26 files | 2,445 |
| Variation settings | 27,075 on 13 files | 5,187 |
| Forced auto | 20,760 on 25 files | 2,445 |
| Darkening with TrueType controls | 8,340 on 19 files | 2,445 |

All matched. No files were skipped for native geometry or hinting.
Five VARC files have public axes. The other five have no public axis
settings to sweep. The variation run compared 5,472,584 sample bytes.
The raster-only pass also matched 20,160 cases on VARC files with common
FreeType-prepared geometry. The deliberate single-sample mismatch was
detected. Inactive composites leave a FreeType slot with format NONE.
The geometry probe preserves its metrics and compares the standard empty
outline raster because FreeType cannot render a format NONE slot directly.

The initial darkening discrepancy on varc-static-cff2.otf glyph 2 at
16.5 PPEM came from fractional standard stem widths. Round blended
stems before darkening. On varc-nested.ttf glyph 4 at 9 PPEM, maximum
weight, the reference advances 384 units in 26.6 after applying HVAR twice.
Preserve that version-specific TrueType behavior when changing the driver.

## VARC timings

Nine-trial medians in ns/glyph, FreeType / STT, with reusable caller buffers.
The combined column includes native preparation and grayscale rendering.
Setup is outside the timer. The CFF2 case rebuilds private dictionary state
for an axis override. These individual glyphs do not predict text throughput.

| Fixture and glyph | PPEM | Raster only | Prepare | Combined |
|---|---:|---:|---:|---:|
| Null condition 1 | 16 | 783.9 / 813.5 | 6136.3 / 4682.6 | 7012.1 / 5721.9 |
| Null condition 1 | 48 | 1730.7 / 1611.0 | 5833.1 / 4702.0 | 8060.0 / 6802.8 |
| Static CFF2 2 | 16 | 698.5 / 739.8 (noisy) | 7084.2 / 7714.3 | 7829.7 / 8709.7 |
| Static CFF2 2 | 48 | 1588.9 / 1550.0 | 6721.9 / 7762.8 | 8987.4 / 9669.5 |
| Nested 5 | 16 | 422.6 / 425.6 | 1508.2 / 689.4 | 2015.1 / 1201.2 |
| Nested 5 | 48 | 1192.1 / 1044.9 | 1429.8 / 690.8 | 2912.3 / 1862.1 |

Rebuild the pinned probes and static suite. Repeat the WOFF 1 commands
below for the default and variations runs and the phase 6 installed-font
commands for auto and darkening. The expanded corpus is generated each time.

```sh
ctest --test-dir build/checkpoint-static -R statelesstype-varc --output-on-failure
python -B tests/baseline/run.py --bench --bench-glyph 1 tests/data/varc-null-condition.ttf
python -B tests/baseline/run.py --bench --bench-glyph 2 tests/data/varc-static-cff2.otf
python -B tests/baseline/run.py --bench --bench-glyph 5 build/checkpoint-static/tests/varc-nested.ttf
```

The following historical results predate VARC support.

# Phase 7 stroking and WOFF 1

Windows x64 static, shared, Clang and AddressSanitizer suites passed
11/11 each. The PNG-enabled FreeType configuration passed 10/10 with
HarfBuzz disabled. The STT DLL imports only Windows and CRT libraries.

The local FreeType effects sweep repeated the 89,610 previous cases and
matched 134,415 stroke cases across four fonts. Nine configurations per
glyph cover four closed joins, inside and outside borders, and three open
caps. The test starts from common unhinted outlines at 27 PPEM. It checks
the packed result against FreeType export, compares tight bounds and
renders the retained copy after releasing stroke scratch. Nonempty tiles
also compare grayscale pixels and reconstructed spans at (-17, 29).
The standalone tests cover advance preservation, packed mono bounds,
misalignment, scratch exhaustion and retry.

The pinned comparison included six additional WOFF 1 inputs. Totals were
3,984 native outline cases, 14,940 native hinting cases, 144 custom LCD
tiles and 21,888 variation cases (5,100,789 sample bytes). All matched.
Seven VARC inputs remain outside native coverage. No new performance
timings were taken. Run after building the static suite and pinned probes.

```sh
build/checkpoint-static/tests/test-effects.exe C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/SegUIVar.ttf C:/Windows/Fonts/calibri.ttf
python -B tests/stt/make-woff.py C:/Windows/Fonts/arial.ttf build/arial.woff
python -B tests/stt/make-woff.py C:/Windows/Fonts/ACaslonPro-Regular.otf build/caslon.woff
python -B tests/stt/make-woff.py C:/Windows/Fonts/SegUIVar.ttf build/seg.woff
python -B tests/baseline/run.py C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/SegUIVar.ttf build/checkpoint-static/tests/outlines.ttf.woff build/checkpoint-static/tests/cubic.otf.woff build/checkpoint-static/tests/issue-1488-1000.otf.woff build/arial.woff build/caslon.woff build/seg.woff
python -B tests/baseline/run.py --variations-only C:/Windows/Fonts/SegUIVar.ttf build/seg.woff build/checkpoint-static/tests/outlines.ttf.woff build/checkpoint-static/tests/issue-1488-1000.otf.woff
```

# Phase 7 coverage spans and font queries

Windows x64 static, shared, Clang and AddressSanitizer suites passed 11/11
each. The PNG-enabled FreeType configuration passed 10/10 with HarfBuzz
disabled. The pinned probes matched 2,124 native geometry, 7,965 native
hinting, 144 custom LCD and 11,970 variation cases. The seven VARC files
remain excluded from native comparisons. Use the default and variations
commands under Reproduction below.

The local FreeType geometry sweep below was repeated with span reconstruction
for nonempty successful grayscale tiles. All 89,610 effect cases passed.
Arial glyph 4, operation 3 exposed an empty right-edge run during development.
The public callback now omits zero-length runs. Portable tests include gray
and light phase offsets, cancellation and a 120-strip overlap outline with
257 rows to exercise band splitting.

The metadata sweep compared 43,880 default glyph metric records and 361
localized names across seven faces, including the first face of MS Gothic.
It checked 315,875 pair/size combinations in three kerning modes, including
missing pairs, at five horizontal sizes with vertical PPEM fixed at 19.
These checks use the local default FreeType target without optional GPOS
kerning. Generated fixtures also exercise unsorted, ignored, additive and
overriding subtables and repeated vertical advances. No new timings taken.

```sh
ctest --test-dir build/checkpoint-static -R statelesstype --output-on-failure
build/checkpoint-static/tests/test-metadata.exe C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/SegUIVar.ttf C:/Windows/Fonts/calibri.ttf C:/Windows/Fonts/timesbi.ttf C:/Windows/Fonts/consola.ttf C:/Windows/Fonts/msgothic.ttc
```

# Phase 7 geometry validation

Windows x64 static, shared, Clang and AddressSanitizer builds each passed
10/10 tests. PNG-enabled FreeType passed 9/9 with HarfBuzz disabled.
The pinned default comparison matched 2,124 native outline and 7,965
native hinting cases, plus 144 custom LCD tiles. The seven VARC fixtures
remain outside native coverage. Use the first command under Reproduction
below for the default comparison.

`statelesstype-effects` compares the new operations with the local FreeType
target on generated TTF, CFF and CFF2 inputs. An additional 89,610 cases
passed across four installed fonts. Each starts from the same unhinted
27 PPEM outline in both engines. Three transforms and three signed
emboldening settings check rejection agreement, prepared geometry and
curve bounds. Successful cases check grayscale output at (-17, 29) in
26.6 units with three guard bytes per row. The main STT test separately
checks advance rotation and independent storage on a hinted glyph.
No new performance measurements in this pass.

```sh
ctest --test-dir build/checkpoint-static -R statelesstype-effects --output-on-failure
build/checkpoint-static/tests/test-effects.exe C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/SegUIVar.ttf C:/Windows/Fonts/calibri.ttf
```

# Phase 6 validation, 2026-12-18

Local Windows x64 Release builds with MSVC 19.44, Ninja, CMake 3.24 and
Python 3.10. Timings are observations on this machine. The experimental
API changed, so recompile clients and zero-initialize font configurations.
See [how to run the probes](../tests/baseline/README.md) and
[the image fixtures](../tests/README.md).

## Correctness

| Check | Result | What was tested |
|---|---:|---|
| MSVC static and shared | 9/9 each | Includes four-lane OpenMP preparation, font snapshots and atlas gaps |
| Clang with OpenMP | 9/9 | Clang on Windows, explicit LLVM libomp linkage |
| MSVC AddressSanitizer | 9/9 | Serial, OpenMP disabled |
| PNG-enabled FreeType | 8/8 | FreeType linked with libpng and zlib, HarfBuzz disabled so 1441 omitted |
| Unhinted outlines | 2,124 | Generated corpus plus Arial, Adobe Caslon Pro Regular and Segoe UI Variable |
| Native hinting | 7,965 | Same corpus at three sizes in five modes |
| Forced auto | 18,315 | Fixtures plus Arial, Calibri, Caslon, Segoe UI Variable, Consolas, Times, MS Gothic and SimSun |
| Darkening pass | 5,895 | Fixtures plus Caslon and Adobe Arabic, including unaffected TrueType controls |
| Variable coordinates | 11,970 | Five variable inputs, 2,675,568 sample bytes |
| Custom LCD | 144 | Asymmetric Harmony and three FIR settings |
| Installed OTF survey | 438,150 | 127 files, eight paths per file with sampled glyph IDs |
| HarfBuzz native / auto | 1,677 / 645 | Placement and coverage from the same shaped runs |
| Segoe UI Emoji | 3,365 base glyphs | All v0 layer sets at four phases, including bearings and BGRA rows |

All comparisons above matched. Counts overlap. Seven VARC inputs had no
native outline coverage. The **pinned** FreeType source is the oracle for
the Python comparison probes. CTest color and strike comparisons use the
separate **local FreeType target**. The first auto sweep found 38 discrepant
italic or oblique OTFs. The adapter now honors OS/2 fsSelection with a
head.macStyle fallback. An earlier mono difference came from retaining
the high-precision flag on an unscaled TrueType outline.

The CID fixture exposed missing FD scaling at glyph 2, 9 PPEM. The
first move and advance now match after composing the two dictionaries.
The installed OTF sweep preceded the final CID-specific change. The
generated and sampled differential checks were repeated afterward.

Generated image tests cover raw and nested compound masks, Apple bhed,
sbix aliases and mirroring, indexed transparency, Adam7, all five PNG
row filters, split IDAT, CRC rejection, plain and gzipped SVG, CPAL and
COLR layers, and a v1 PaintGlyph to PaintSolid edge. The PNG reference
build compares pixels to libpng-backed FreeType. The STT DLL imports no
FreeType functions. MSVC object-symbol inspection found direct malloc/free
references only in face and font setup modules. This is a static check,
not instrumentation of every possible runtime allocation.

## Performance

Median ratio of StatelessType to pinned FreeType elapsed time for combined
preparation and rendering. Lower is faster. Seven calibrated samples per
run, 15 text and size pairs. Text shaping and setup are excluded.

| Target | Native ratio | Auto ratio |
|---|---:|---:|
| Gray | 0.963 | 1.107 |
| Light | 0.975 | 1.163 |
| Mono | 0.977 | 1.089 |
| LCD horizontal | 0.965 | 1.089 |
| LCD vertical | 1.007 | 1.058 |

Individual runs varied. For instance native mono ratios ranged from 0.833
to 1.469. Forced auto remains slower in every median. Profile the unscaled
decode, FT vector conversion and per-call adapter setup before optimizing.
Never share writable execution state to improve throughput.

Single-glyph grayscale benchmark, median ns/glyph, FreeType then STT.
The raster-only comparison starts with prepared geometry. The combined
comparison includes loading. Synthetic CFF2 results are specific to its
small outline.

| Input | PPEM | Raster FT / STT | Combined FT / STT |
|---|---:|---:|---:|
| Arial | 16 | 366.5 / 408.0 | 34654.2 / 34628.6 |
| Arial | 48 | 945.9 / 950.2 | 2613.0 / 2520.4 |
| Caslon | 16 | 990.4 / 1013.0 | 4226.5 / 3915.8 |
| Caslon | 48 | 2083.2 / 2039.5 | 5462.6 / 4998.9 |
| CFF2 fixture | 16 | 150.4 / 160.0 | 751.6 / 485.8 |
| CFF2 fixture | 48 | 302.9 / 310.5 | 964.3 / 678.4 |

Local FreeType vs STT image microbenchmarks, median ns/glyph. COLR was
5000 / 4000, packed 200 / 40, compound 290 / 120, CBDT 1570 / 240 and
sbix 1570 / 220. These measure generated tiny images with reusable caller
buffers. They do not predict large emoji throughput. No separate SVG
timing, cold initialization, scaling across core counts or Linux/macOS
performance was measured.

## Reproduction

Run the commands in [PROGRESS](PROGRESS.md) first. Windows examples below
assume the named fonts and the HarfBuzz DLL are available. Substitute
matching local fixtures on other systems. The nonportable fonts and
built binaries are excluded from source control.

```sh
python -B tests/baseline/run.py C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/SegUIVar.ttf
python -B tests/baseline/run.py --variations-only C:/Windows/Fonts/SegUIVar.ttf
python -B tests/baseline/run.py --auto-only C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/calibri.ttf C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/SegUIVar.ttf C:/Windows/Fonts/consola.ttf C:/Windows/Fonts/times.ttf C:/Windows/Fonts/msgothic.ttc C:/Windows/Fonts/simsun.ttc
python -B tests/baseline/run.py --dark-only C:/Windows/Fonts/ACaslonPro-Regular.otf C:/Windows/Fonts/AdobeArabic-Regular.otf
python -B tests/baseline/survey.py C:/Windows/Fonts
python -B tests/baseline/run.py --bench C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/ACaslonPro-Regular.otf build/baseline/issue-1488.otf
python -B tests/baseline/shaped.py C:/Windows/Fonts/calibri.ttf C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/SegUIVar.ttf --bench
python -B tests/baseline/shaped.py C:/Windows/Fonts/calibri.ttf C:/Windows/Fonts/arial.ttf C:/Windows/Fonts/SegUIVar.ttf --auto --bench
build/checkpoint-static/tests/test-strikes.exe C:/Windows/Fonts/seguiemj.ttf
```
