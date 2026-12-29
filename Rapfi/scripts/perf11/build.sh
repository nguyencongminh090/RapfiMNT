#!/usr/bin/env bash
# From Rapfi/. Use a fresh PERF11_DIR. All instrumentation stays in this tree.
set -euo pipefail
d=${PERF11_DIR:-build/perf11}
s=$PWD/scripts/perf11
preset=x64-clang-AVX512VNNI
export PGO_NET_DIR=${NET_DIR:-$PWD/build/yixin-net}
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-5}
unset PERF11_BOOK
mkdir -p "$d"
d=$(realpath "$d")

apply_variant() {
    case "$2" in
        base) ;;
        pair|wide|cache) patch --batch --no-backup-if-mismatch -F0 -p1 -d "$1" < "$s/$2.patch" ;;
        *) exit 2 ;;
    esac
}

step=$1
shift
case "$step" in
prepare)
    rev=d0bb6a0a54cf3dcff5c9e67b22e5545b2770908c
    mkdir "$d/frozen"
    if [[ -n ${PERF11_START_PATCH:-} ]]; then
        echo "b76f996df0ed12bbd4c64937154cdbe89741e856981b61590fa8da03ec727053  $PERF11_START_PATCH" \
            | sha256sum -c -
        git -C .. archive "$rev" Rapfi | tar -x --strip-components=1 -C "$d/frozen"
        patch -F0 --batch -d "$d/frozen" -p1 < "$PERF11_START_PATCH"
    else
        # Include pending changes outside PERF-11. The original timing builds
        # predate the RAPFI_TESTS hooks in the two evaluator files.
        git ls-files -co --exclude-standard -z -- . | tar --null -T - -cf - | tar -xf - -C "$d/frozen"
        for file in eval/mix9svqnnue.{h,cpp}; do
            git show "$rev:Rapfi/$file" > "$d/frozen/$file"
        done
    fi
    (cd "$d/frozen"
     { find command core database eval external game search tuning -type f
       printf '%s\n' CMakeLists.txt CMakePresets.json config.cpp config.h internalConfig.cpp \
           main.cpp scripts/{pgo_build.sh,engine_bench.py}
     } | LC_ALL=C sort | xargs sha256sum > "$d/engine.files")
    echo "aa3ee603b89e155efe7948523cbc3d8b7f06d6073bc2175e6b9ac111a166c02c  $d/engine.files" | sha256sum -c -
    python3 "$s/positions.py" > "$d/book.txt"
    ;;
release)
    for v in "$@"; do
        mkdir "$d/$v"
        cp -r "$d/frozen/." "$d/$v"
        apply_variant "$d/$v" "$v"
        patch -F0 -d "$d/$v" -p1 < "$s/benchmark.patch"
        cp "$s/../perf10/window.h" "$d/$v/"
        bash "$d/$v/scripts/pgo_build.sh" "$preset" > "$d/$v.log" 2>&1
        cp "$d/$v/build/$preset-pgo-use/pbrain-rapfi" "$d/$v.bin"
        date > "$d/$v.built"
    done
    ;;
work)
    if [[ ! -d $d/work ]]; then
        cp -r "$d/frozen" "$d/work"
        patch -F0 -d "$d/work" -p1 < "$s/benchmark.patch"
        cp "$s/work.h" "$d/work/"
    fi
    (cd "$d/work"; cmake --preset "$preset" -B build -DCMAKE_CXX_FLAGS=-DPERF11_WORK \
                      -DENABLE_LTO=OFF) > "$d/work-config.log" 2>&1
    for v in "$@"; do
        cp "$d/$v/eval/mix9svqnnue.cpp" "$d/work/eval/"
        patch -F0 --no-backup-if-mismatch -d "$d/work" -p1 < "$s/work.patch"
        cmake --build "$d/work/build" --target rapfi > "$d/$v.work-build.log" 2>&1
        cp "$d/work/build/pbrain-rapfi" "$d/$v.work"
    done
    date > "$d/work.built"
    ;;
tests)
    ulimit -c 0
    if [[ ! -d $d/unit ]]; then cp -r "$d/frozen" "$d/unit"; fi
    cmp -s eval/mix9svqnnue.h "$d/unit/eval/mix9svqnnue.h" || cp eval/mix9svqnnue.h "$d/unit/eval/"
    cp tests/mix9svq_{acc,value}_tests.cpp "$d/unit/tests/"
    if [[ ${TRACE:-0} == 1 ]]; then
        patch -F0 -d "$d/unit" -p1 < "$s/trace.patch"
    fi
    for isa in ${ISAS:-AVX512VNNI AVX2 AVX512 asan}; do
        target=x64-clang-$isa
        opts=()
        if [[ $isa == asan ]]; then target=$preset; opts=(-DUSE_ASAN=ON); fi
        t=$d/unit/build/$isa
        (cd "$d/unit"; cmake --preset "$target" -B "$t" -DBUILD_TESTS=ON \
            -DENABLE_LTO=OFF "${opts[@]}") > "$d/$isa.config" 2>&1
        for v in "$@"; do
            cp eval/mix9svqnnue.cpp "$d/unit/eval/"
            apply_variant "$d/unit" "$v"
            tag=$d/$v.$isa
            cmake --build "$t" --target rapfi_tests > "$tag.log" 2>&1
            grep -q -- '-UNDEBUG' "$t/build.ninja"
            "$t/rapfi_tests" --check-asserts-live > "$tag.assert" 2>&1 && exit 1 || test $? -eq 134
            grep -q sentinel "$tag.assert"
            PERF11_TRACE="$tag.trace" "$t/rapfi_tests" > "$tag.tests" 2>&1
            if [[ ${TRACE:-0} == 1 ]]; then
                test -s "$tag.trace"
                cmp "$d/base.$isa.trace" "$tag.trace"
            fi
            echo "$v $isa $(tail -1 "$tag.tests")"
        done
    done
    date > "$d/tested"
    ;;
*) echo "Usage: $0 prepare | release|work|tests base pair wide cache" >&2; exit 2 ;;
esac
