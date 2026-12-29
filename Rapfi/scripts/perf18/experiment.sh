#!/usr/bin/env bash
# Run from Rapfi/ after the profile and A/A screen.
set -euo pipefail
s=$PWD/scripts/perf18
d=$(realpath "${PERF18_DIR:-build/perf18}")
preset=x64-clang-AVX512VNNI
bin=build/$preset-pgo-use/pbrain-rapfi
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-5}
unset PERF11_BOOK RAPFI_CACHE_STATS
ulimit -c 0
case "$1" in
red)
    test ! -e "$d/candidate"
    cp -r "$d/frozen" "$d/candidate"
    cd "$d/candidate"
    patch --batch -F0 -p1 < "$s/sparse-tests.patch"
    cmake --preset "$preset" -B build/test -DENABLE_LTO=OFF -DBUILD_TESTS=ON
    cmake --build build/test --target rapfi_tests
    build/test/rapfi_tests > ../sparse.red 2>&1 && exit 1 || test $? -eq 134
    grep -q starBlock_sparsePackets_skipsOnlyZeros ../sparse.red
    ;;
prepare)
    grep -q starBlock_sparsePackets_skipsOnlyZeros "$d/sparse.red"
    patch --batch -F0 -p1 -d "$d/candidate" < "$s/sparse.patch"
    cp -r "$d/frozen" "$d/other"
    patch --batch -F0 -p1 -d "$d/other" < "$s/sparse-tests.patch"
    patch --batch -F0 -p1 -d "$d/other" < "$s/sparse.patch"
    patch --batch -F0 -p1 -d "$d/other" < "$d/benchmark.patch"
    cp "$d/worker/window.h" "$d/other/"
    cmp "$d/worker/command/benchmark.cpp" "$d/other/command/benchmark.cpp"
    cmp "$d/candidate/eval/mix9svqnnue.cpp" "$d/other/eval/mix9svqnnue.cpp"
    ;;
candidate|other)
    cd "$d/$1"
    PGO_NET_DIR="$d/net" scripts/pgo_build.sh "$preset" > "$d/$1.log" 2>&1
    sha256sum "$d/$1/$bin" > "$d/$1.built"
    ;;
test|avx2|asan)
    cd "$d/candidate"
    b=build/$1
    isa=$preset
    asan=OFF
    if [[ $1 == avx2 ]]; then isa=x64-clang-AVX2; fi
    if [[ $1 == asan ]]; then asan=ON; fi
    cmake --preset "$isa" -B "$b" -DENABLE_LTO=OFF -DBUILD_TESTS=ON -DUSE_ASAN="$asan"
    cmake --build "$b" --target rapfi_tests
    ninja -C "$b" -t commands rapfi_tests > "$d/$1.commands"
    grep 'testmain.cpp.o -c ' "$d/$1.commands" | grep -q -- '-UNDEBUG'
    "$b/rapfi_tests" --check-asserts-live > "$d/$1.sentinel" 2>&1 && exit 1 || test $? -eq 134
    grep -q sentinel "$d/$1.sentinel"
    "$b/rapfi_tests" > "$d/$1.results" 2>&1
    tail -1 "$d/$1.results"
    date > "$d/$1.done"
    ;;
verify|time)
    # Reuse PERF-16's fixed workloads and run order in their own output directory.
    export PERF16_DIR=$d/gates
    sha256sum -c "$d"/{base,worker,candidate,other}.built
    if [[ $1 == verify ]]; then
        mkdir "$PERF16_DIR"
        ln -s "$d"/{base,worker,candidate,other,net,frozen,book.txt,*.built,test.done,avx2.done,asan.done} "$PERF16_DIR/"
        ln -s "$d/candidate/$bin" "$d/candidate/build/test/pbrain-rapfi"
        ctest --test-dir "$d/candidate/build/test" --output-on-failure
    fi
    bash scripts/perf16/gates.sh "$1"
    ;;
*) exit 2 ;;
esac
