# Regression fixtures

Follow the [build instructions](../README.md). CMake generates test fonts
in the build tree and reads the checked-in VARC fixtures from `tests/data`.

For issue 1063, run `python tests/scripts/download-test-fonts.py` from the
repository root before configuring. The script downloads the external font
and checks its digest. Without it, CMake omits that test.

Issue 1441 requires HarfBuzz. With dynamic loading, CTest reports the test
as skipped if the runtime library is unavailable.

## Design glyphs and metrics

`ctest --test-dir build/reference -R statelesstype-design --output-on-failure`
compares every glyph with FreeType, including outline commands, implied
midpoints, horizontal metrics, axis flags, names, instance coordinates and
MVAR. Supply additional files directly to `build/reference/tests/test-design`.
The generated design.ttf exercises a hidden axis, the optional PostScript
name, all nine MVAR tags and an odd maxPoints scratch boundary. Each
coordinate set uses a fresh FreeType face. SitkaVF.ttf selects the specific
optical size and weight in the msdfgen report for its third pass.

## Damaged fonts

`statelesstype-damaged` compares 55 fonts to FreeType, each with one defect
or a rare but valid structure. It checks acceptance, glyph counts, the
character map, line metrics, underline and OS/2 metrics, and advances and
outlines of all glyphs, unhinted, native and in design units,
at up to four coordinate sets. Statuses must agree for glyphs that fail.
Further checks cover repeated axis tags, auto-hinter setup in caller
storage and sbix origins. Configure with `-DFT_DISABLE_HARFBUZZ=ON` to
include auto-hinted outlines. FreeType's HarfBuzz support classifies
glyphs differently. Run one case by name from the test build directory:

```sh
./test-damaged damaged.bin cmap-overlap
```

When fixing a difference, add a case to `tests/stt/make-damaged.py`. Pass
the generator a directory as the fifth argument to save individual fonts.

## CMake consumption

The separate C++-only project under `tests/consumer` checks embedding
alongside a preexisting freetype target and static or shared package use.
Use fresh directories. For shared installations add `-DEXPECT_SHARED=ON`
to the last configure command. Pass any additional Brotli dependency
prefix via the environment.

```sh
cmake -S tests/consumer -B build/embed -DEMBED=ON
cmake --build build/embed
ctest --test-dir build/embed --output-on-failure
cmake --install build/reference --prefix "$PWD/build/installed"
cmake -S tests/consumer -B build/use -DCMAKE_PREFIX_PATH="$PWD/build/installed"
cmake --build build/use
ctest --test-dir build/use --output-on-failure
```

## Parallel use and allocations

`statelesstype-stress` exercises the production library. `statelesstype-heap`
uses a separate static build with the engine's malloc, calloc, realloc and
free redirected to test hooks. The guard checks create/destroy as a positive
control, then aborts on any such call in caller-owned setup, path extraction,
preparation, copy, stroke, affine transform or rasterization. Test code and
external libraries are outside the hooks. Both tests use eight native
threads and default to 64 iterations per worker and configuration.
Set `STT_STRESS_ROUNDS=2500` in the environment for a million prepare/draw
pairs per test. Select them with `ctest -R 'statelesstype-(stress|heap)'`.

## Shared installation and macOS

Install a Release shared build with `cmake --install build/shared --prefix "$PWD/build/installed"`.
Run `python3 -B tests/scripts/check-install.py build/installed` with C and C++
compilers plus nm or a Visual Studio developer prompt with dumpbin. This
checks the default lib layout, compares exports with the installed header
and compiles, links and runs two small consumers.

On a Mac use a full checkout containing the pinned Git object, Apple command
line tools, Python 3.9+, CMake, Brotli, HarfBuzz and libpng. Make dependencies
discoverable via CMAKE_PREFIX_PATH if needed. Run `sh tests/scripts/check-macos.sh`
from the root or set STT_MACOS_RUNNER to the tag of a provisioned GitLab
shell runner. The script runs both linkages, the install check and both
reference probes against the candidate. The external issue-1063 fixture
remains optional. Check the configure output for omitted tests.

## Embedded Brotli export

After building `test-stt-woff2` in build/reference, use a fresh pair of
build directories to check a parent-owned static export. Add
`-DPROVIDER=ON` to both configurations to test an explicit target override.
Use `-G "Ninja Multi-Config"` and repeat build, install and test with
Debug and Release for a multi-configuration prefix. Match the MSVC runtime
to the triplet. Use the same Brotli provider on both sides.

```sh
cmake -S tests/brotli -B build/host -DFIXTURE_DIR="$PWD/build/reference/tests"
cmake --build build/host
ctest --test-dir build/host --output-on-failure
cmake --install build/host --prefix "$PWD/build/host/install"
cp -R build/host/install build/relocated
cmake -S tests/brotli -B build/host-use -DHOST_PREFIX="$PWD/build/relocated" -DFIXTURE_DIR="$PWD/build/reference/tests"
cmake --build build/host-use
ctest --test-dir build/host-use --output-on-failure
```

The consumer verifies the exported link interface and decodes all four
WOFF 2 fixtures. To exercise manual discovery with a vcpkg prefix, add
`-DCMAKE_DISABLE_FIND_PACKAGE_unofficial-brotli=ON` to both configure calls.

## WOFF 2

`statelesstype-woff2` builds four fixtures with a Python-only stored Brotli
block. Cases include transformed glyf/loca and hmtx, CFF2, a two-face
collection with shared tables, and transformed hmtx alone. When Brotli is
unavailable or disabled this test checks the unsupported status. When
enabled, it checks short storage, malformed input, all glyphs through
both initialization paths, and reuse of the temporary suffix.

Use `-DSTT_REQUIRE_BROTLI=ON -DFT_REQUIRE_BROTLI=ON` to require both decoders.
The test executable also accepts additional single-face WOFF 2 files
after the four generated paths.

## Variable composites

`statelesstype-varc` links only STT. It checks private-axis visibility,
condition thresholds and negation, component coordinate resets, translation
deltas, static CFF2/gvar outlines and nested transforms. Four lanes alternate
glyphs on one font with isolated workspaces and verify byte-identical copies
and unchanged font storage. With OpenMP disabled the lanes run serially.
The separate `varc` test is FreeType's original regression.

## Geometry, spans and metadata

Run `ctest --test-dir build/checkpoint-static -R statelesstype --output-on-failure`.
The effects and metadata executables also accept local font paths. Use
`test-effects` to compare transformed and stroked outlines and reconstructed coverage,
and `test-metadata` to check SFNT properties, names, metric records and
horizontal kerning. The latter expects default FreeType kerning settings.
The WOFF 1 fixtures wrap the generated TrueType, CFF and CFF2 fonts in
reverse table order with both stored and compressed data. The main test
checks all decoded table bytes, both setup paths and malformed inputs.
See [validation](../docs/VALIDATION.md) for the installed-font commands.

## Embedded images and color

The strike test runs generated raw, compound, color, sbix and bitmap-only
fonts. Configure FreeType with `-DFT_REQUIRE_PNG=ON` and libpng/zlib
available to compare decoded pixels as well as the fixed expected results.
These dependencies are only for the local reference. StatelessType always
uses its own private inflate path.

Run from the build tree's tests directory (adjust executable path for
multi-config builds):

```sh
./test-strikes strikes.ttf strikes-color.ttf strikes-apple.ttf strikes-only.ttf --bench
./test-strikes C:/Windows/Fonts/seguiemj.ttf
```

The optional survey checks every COLR base with v0 layers at four offsets.
The microbenchmark first checks output, then alternates engine order and
reports the median of seven batches using C clock ticks. Times include
lookup and rendering or decoding with reusable STT buffers. The tiny
fixtures isolate call overhead. PNG timing requires the PNG-enabled reference.
