#!/usr/bin/env bash
# SEARCH-22. PGO builds of the three versions of game/wincheck.h, for matches and for cost.py.
#
# Usage (from Rapfi/): scripts/search22/pgo.sh OUT NET_DIR [VERSION...]
#
# OUT must not exist. NET_DIR has the network config and weights for the training. For each VERSION
# (default: base narrow fallback) it copies the tree and writes
#   OUT/VERSION      the plain engine
#   OUT/w-VERSION    the engine with the PERF-11 worker window
#   OUT/pad-VERSION  bin/pad01 to pad03, the latter relinked 16, 32 and 48 bytes further
# Engines are in build/x64-clang-AVX512VNNI-pgo-use/. CMAKE_BUILD_PARALLEL_LEVEL limits the jobs.
set -euo pipefail
[[ $# -ge 2 && ! -e $1 ]] || { sed -n '2,11s/^# \{0,1\}//p' "$0" >&2; exit 2; }
root=$PWD preset=x64-clang-AVX512VNNI
config=$(realpath -e "$2/config.toml")
export PGO_NET_DIR=${config%/*}
mkdir -p "$1"
out=$(realpath "$1")
shift 2
unset PERF11_BOOK

[ $# -gt 0 ] || set -- base narrow fallback
for version in "$@"; do
    for tree in "$out/$version" "$out/w-$version"; do
        mkdir "$tree"
        tar -c --exclude=./build --exclude=./.codegraph . | tar -x -C "$tree"
        [ "$version" = fallback ] || patch -s "$tree/game/wincheck.h" "scripts/search22/$version.patch"
    done
    # The PERF-11 patch predates the switch to foreground BENCH, see scripts/perf16/build.sh.
    sed '/^         Search::Engine.startThinking/i\         // Untimed analysis already runs to depth. Train the foreground AB path in PGO.
         s/options, true/options, false/
         s/-165,8 +201,18/-165,9 +201,19/' scripts/perf11/benchmark.patch | patch -s -p1 -d "$out/w-$version"
    cp scripts/perf10/window.h "$out/w-$version/"
    for tree in "$version" "w-$version"; do
        echo "$(date +%T) $out/$tree.log"
        (cd "$out/$tree" && scripts/pgo_build.sh $preset > "$out/$tree.log" 2>&1)
    done
    PERF14_DIR=$out/pad-$version python3 "$root/scripts/perf14/pad.py" "$out/w-$version/build/$preset-pgo-use" 1 2 3
done
