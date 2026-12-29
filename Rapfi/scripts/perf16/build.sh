#!/usr/bin/env bash
# From Rapfi/. Keep the current engine and all instrumentation in separate trees.
set -euo pipefail
s=$PWD/scripts/perf16
d=${PERF16_DIR:-build/perf16}
preset=x64-clang-AVX512VNNI
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-5}
unset PERF11_BOOK RAPFI_CACHE_STATS
mkdir -p "$d"
d=$(realpath "$d")

mkdir "$d/frozen" "$d/net"
git status --short > "$d/status"
git ls-files -co --exclude-standard -z -- . | tar --null -T - -cf - | tar -xf - -C "$d/frozen"
(cd "$d/frozen"
 { find command core database eval external game search tuning -type f
   printf '%s\n' CMakeLists.txt CMakePresets.json config.cpp config.h internalConfig.cpp \
       main.cpp scripts/{pgo_build.sh,engine_bench.py}
 } | LC_ALL=C sort | xargs sha256sum > "$d/engine.files")
cp "${NET_DIR:-build/yixin-net}"/{config*.toml,*.bin,*.lz4} "$d/net/"
python3 scripts/perf11/positions.py > "$d/book.txt"
sha256sum "$d"/{book.txt,engine.files,net/*} > "$d/digests"

# The PERF-11 patch predates the switch to foreground BENCH.
sed '/^         Search::Engine.startThinking/i\         // Untimed analysis already runs to depth. Train the foreground AB path in PGO.
     s/options, true/options, false/
     s/-165,8 +201,18/-165,9 +201,19/' "$s/../perf11/benchmark.patch" > "$d/benchmark.patch"
cp -r "$d/frozen" "$d/base"
cp -r "$d/frozen" "$d/worker"
patch --batch --no-backup-if-mismatch -F0 -p1 -d "$d/worker" < "$d/benchmark.patch"
cp "$s/../perf10/window.h" "$d/worker/"
cp -r "$d/worker" "$d/diag"
cp "$s/centers.h" "$d/diag/"
patch --batch -F0 -p1 -d "$d/diag" < "$s/counts.patch"

(cd "$d/diag"
 ulimit -c 0
 cmake --preset "$preset" -B build -DENABLE_LTO=OFF -DBUILD_TESTS=ON
 cmake --build build --target rapfi_tests
 grep -q -- '-UNDEBUG' build/build.ninja
 build/rapfi_tests --check-asserts-live > ../sentinel 2>&1 && exit 1 || test $? -eq 134
 grep -q sentinel ../sentinel
 build/rapfi_tests > ../green 2>&1
 tail -1 ../green)
for name in base worker; do
    (cd "$d/$name"
     PGO_NET_DIR="$d/net" scripts/pgo_build.sh "$preset" > "$d/$name.log" 2>&1)
    date > "$d/$name.built"
done
