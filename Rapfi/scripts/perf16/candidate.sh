#!/usr/bin/env bash
# From Rapfi/, after build.sh. Keep test hooks in RAPFI_TESTS builds only.
set -euo pipefail
d=$(realpath "${PERF16_DIR:-build/perf16}")
preset=x64-clang-AVX512VNNI
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-5}
unset PERF11_BOOK RAPFI_CACHE_STATS
for name in candidate other; do
    test ! -e "$d/$name"
    cp -r "$d/frozen" "$d/$name"
    patch --batch -F0 -p1 -d "$d/$name" < tests/experiments/perf16-first-write.patch
done
patch --batch -F0 -p1 -d "$d/other" < "$d/benchmark.patch"
cp "$d/worker/window.h" "$d/other/"
for name in candidate other; do
    (cd "$d/$name"
     PGO_NET_DIR="$d/net" scripts/pgo_build.sh "$preset" > "$d/$name.log" 2>&1)
    date > "$d/$name.built"
done
cd "$d/candidate"
ulimit -c 0
for test in test avx2 asan; do
    isa=$preset
    asan=OFF
    if [[ $test == avx2 ]]; then isa=x64-clang-AVX2; fi
    if [[ $test == asan ]]; then asan=ON; fi
    b=build/$test
    cmake --preset "$isa" -B "$b" -DENABLE_LTO=OFF -DBUILD_TESTS=ON -DUSE_ASAN="$asan"
    cmake --build "$b" --target rapfi_tests
    grep -q -- '-UNDEBUG' "$b/build.ninja"
    "$b/rapfi_tests" --check-asserts-live > "$d/$test.sentinel" 2>&1 && exit 1 || test $? -eq 134
    grep -q sentinel "$d/$test.sentinel"
    "$b/rapfi_tests" > "$d/$test.results" 2>&1
    tail -1 "$d/$test.results"
    date > "$d/$test.done"
done
