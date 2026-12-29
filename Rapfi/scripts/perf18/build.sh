#!/usr/bin/env bash
# Run from Rapfi/. PGO training never sees the diagnostic counters or book.
set -euo pipefail
s=$PWD/scripts/perf18
d=${PERF18_DIR:-build/perf18}
preset=x64-clang-AVX512VNNI
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-5}
unset PERF11_BOOK RAPFI_CACHE_STATS
mkdir -p "$d"
d=$(realpath "$d")

case "$1" in
prepare)
    mkdir "$d/frozen" "$d/net"
    git status --short > "$d/status"
    git rev-parse HEAD > "$d/revision"
    git ls-files -co --exclude-standard -z -- . | tar --null -T - -cf - | tar -xf - -C "$d/frozen"
    (cd "$d/frozen"
     { find command core database eval external game search tuning -type f
       printf '%s\n' CMakeLists.txt CMakePresets.json config.cpp config.h internalConfig.cpp \
           main.cpp scripts/{pgo_build.sh,engine_bench.py}
     } | LC_ALL=C sort | xargs sha256sum > "$d/engine.files"
     find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > "$d/source.files")
    cp "${NET_DIR:-build/yixin-net}"/{config*.toml,*.bin,*.lz4} "$d/net/"
    cp "${INSTALLED:-build/yixin-net/pbrain-rapfi}" "$d/installed"
    python3 scripts/perf11/positions.py > "$d/book.txt"
    # PERF-11 predates foreground BENCH. Preserve the current startThinking call.
    sed '/^         Search::Engine.startThinking/i\         // Untimed analysis already runs to depth. Train the foreground AB path in PGO.
         s/options, true/options, false/
         s/-165,8 +201,18/-165,9 +201,19/' "$s/../perf11/benchmark.patch" > "$d/benchmark.patch"
    cp -r "$d/frozen" "$d/worker"
    patch --batch --no-backup-if-mismatch -F0 -p1 -d "$d/worker" < "$d/benchmark.patch"
    cp "$s/../perf10/window.h" "$d/worker/"
    (cd "$d"; sha256sum source.files engine.files book.txt net/* installed benchmark.patch \
        worker/{command/benchmark.cpp,window.h} > digests)
    ;;
worker|base)
    tree=$d/$1
    if [[ $1 == base ]]; then
        test ! -e "$tree"
        cp -r "$d/frozen" "$tree"
    fi
    test ! -d "$tree/build"
    (cd "$tree"; PGO_NET_DIR="$d/net" scripts/pgo_build.sh "$preset") > "$tree.log" 2>&1
    sha256sum "$tree/build/$preset-pgo-use/pbrain-rapfi" > "$tree.built"
    ;;
tests)
    mkdir "$d/diag"
    cp -r "$d/frozen/." "$d/diag"
    cd "$d/diag"
    cp "$d/worker/command/benchmark.cpp" command/
    cp "$s/work.h" .
    patch --batch -F0 -p1 < "$s/tests.patch"
    ulimit -c 0
    cmake --preset "$preset" -B build -DBUILD_TESTS=ON -DENABLE_LTO=OFF \
        -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_CXX_FLAGS=-DPERF11_WORK
    cmake --build build --target rapfi_tests
    ninja -C build -t commands rapfi_tests > "$d/commands"
    grep 'testmain.cpp.o -c ' "$d/commands" | grep -q -- '-UNDEBUG'
    build/rapfi_tests --check-asserts-live > ../sentinel 2>&1 && exit 1 || test $? -eq 134
    grep -q sentinel ../sentinel
    build/rapfi_tests > ../red 2>&1 && exit 1 || test $? -eq 134
    grep -q lookup_hitAndMiss_countsCandidates ../red
    patch --batch -F0 -p1 < "$s/counts.patch"
    cmake --build build --target rapfi_tests rapfi
    build/rapfi_tests > ../green 2>&1
    tail -1 ../green
    ctest --test-dir build --output-on-failure
    ;;
*) echo "Usage: $0 prepare|worker|base|tests" >&2; exit 2 ;;
esac
