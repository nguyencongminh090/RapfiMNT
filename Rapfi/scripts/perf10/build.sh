#!/usr/bin/env bash
# Run from Rapfi/. Keep each snapshot independent of the checkout and installed binaries.
set -euo pipefail
d=${PERF10_DIR:-build/perf10}
s=scripts/perf10
preset=x64-clang-AVX512VNNI
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-5}
export PGO_NET_DIR="${NET_DIR:-$PWD/build/yixin-net}"
mkdir -p "$d"
d=$(realpath "$d")

case ${1:-} in
prepare)
    # Select just PERF-09. PERF09_REF can name a later commit containing these same files.
    git diff --no-ext-diff --relative --abbrev=7 b4b774b ${PERF09_REF:+"$PERF09_REF"} -- \
        eval/evaluator.{h,cpp} game/{bitboard,board}.h search/history.h search/movepick.{h,cpp} \
        tests/movesort_tests.cpp > "$d/perf09.patch"
    (cd "$d" && echo '0971dc97581cccb5c665d5ca697e5a217300cdd8cc9c7d9530b073a5917040a4  perf09.patch' | sha256sum -c -)
    for b in A B C; do
        rev=b4b774b
        if [[ $b == A ]]; then rev=d4a1bc3; fi
        mkdir "$d/$b"
        git -C .. archive "$rev" Rapfi | tar -x --strip-components=1 -C "$d/$b"
        if [[ $b == C ]]; then patch -F0 -d "$d/$b" -p1 < "$d/perf09.patch"; fi
        patch -F0 -d "$d/$b" -p1 < "$s/benchmark.patch"
        cp "$s/window.h" "$d/$b"
        dst=$d/diag-$b
        cp -r "$d/$b" "$dst"
        cp "$s/work.h" "$dst"
        search=later
        picker=second
        if [[ $b == A ]]; then search=early; fi
        if [[ $b == C ]]; then picker=eight; fi
        for change in work "$search" "$picker"; do
            patch -F0 --batch --no-backup-if-mismatch -d "$dst" -p1 < "$s/$change.patch"
        done
    done
    patch -F0 -d "$d/diag-C" -p1 < "$s/tests.patch"
    cp "$s/work_test.cpp" "$d/diag-C/tests/"
    ;;
clean)
    for b in A B C; do
        bash "$d/$b/scripts/pgo_build.sh" "$preset" > "$d/$b.log" 2>&1
        cp "$d/$b/build/$preset-pgo-use/pbrain-rapfi" "$d/$b.clean"
    done
    date > "$d/built"
    ;;
work)
    for b in A B C; do
        (cd "$d/diag-$b"
         cmake --preset "$preset" -B build -DCMAKE_CXX_FLAGS=-DPERF10_WORK \
               -DBUILD_TESTS=ON -DENABLE_LTO=OFF
         cmake --build build --target rapfi) > "$d/$b-work.log" 2>&1
        cp "$d/diag-$b/build/pbrain-rapfi" "$d/$b.work"
    done
    date > "$d/work-built"
    ;;
tests)
    ulimit -c 0
    clang++ -std=c++17 -O2 -UNDEBUG -pthread "$s/window_test.cpp" -o "$d/window-test"
    taskset -c 2 "$d/window-test"
    python3 "$s/test_analysis.py"
    t=$d/diag-C/build
    cmake --build "$t" --target rapfi_tests > "$d/test-build.log" 2>&1
    "$t/rapfi_tests" --check-asserts-live > "$d/assert.log" 2>&1 && exit 1 || test $? -eq 134
    grep -q 'sentinel' "$d/assert.log"
    "$t/rapfi_tests" > "$d/tests.log" 2>&1
    tail -1 "$d/tests.log"
    date > "$d/tested"
    ;;
*) echo "Usage: bash $s/build.sh prepare|clean|work|tests" >&2; exit 2 ;;
esac
