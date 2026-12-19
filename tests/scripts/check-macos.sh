#!/bin/sh
# Run from the repository root with Apple command line tools and CMake.
set -eu
test "$(uname -s)" = Darwin
export STT_BASELINE_DIR=baseline-macos
export STT_STRESS_ROUNDS=2500
for shared in OFF ON; do
    dir=build/macos-$shared
    cmake -S . -B "$dir" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS="$shared" \
        -DFT_BUILD_TESTS=ON -DSTT_REQUIRE_BROTLI=ON -DFT_REQUIRE_BROTLI=ON
    cmake --build "$dir" --parallel 4
    ctest --test-dir "$dir" --output-on-failure
done
cmake --install build/macos-ON --prefix "$PWD/build/macos-install"
python3 -B tests/scripts/check-install.py build/macos-install
python3 -B tests/baseline/build.py --brotli
python3 -B tests/baseline/run.py build/macos-ON/tests/square.woff2 \
    build/macos-ON/tests/cff2.woff2 build/macos-ON/tests/collection.woff2
for mode in variations auto dark; do
    python3 -B tests/baseline/run.py "--$mode-only"
done
