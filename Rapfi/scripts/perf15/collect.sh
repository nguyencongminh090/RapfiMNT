#!/usr/bin/env bash
# From Rapfi/, after build.sh. Only the counts step uses rapfi_tests.
set -euo pipefail
d=$(realpath "${PERF15_DIR:-build/perf15}")
cpu=${CPU:-2}
installed=${INSTALLED:-$PWD/build/yixin-net/pbrain-rapfi}
base=$d/base/build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
diag=$d/diag/build/rapfi_tests
unset PERF11_BOOK RAPFI_CACHE_STATS
python3 scripts/perf11/positions.py | cmp - "$d/book.txt"
test -f "$d/base.built"
if [[ $1 == profile || $1 == process ]]; then
    python3 scripts/perf15/rows.py "$d" --counts-only
fi
cd "$d/net"

case "$1" in
counts)
    for suite in bench book; do
        if [[ $suite == book ]]; then export PERF11_BOOK="$d/book.txt"; fi
        RAPFI_CACHE_STATS=1 taskset -c "$cpu" "$diag" --cache-bench <<<BENCH \
            > "$d/$suite.counts" 2> "$d/$suite.cache"
    done
    ;;
profile)
    test -f "$d/counts.done"
    for suite in bench book; do
        if [[ $suite == book ]]; then export PERF11_BOOK="$d/book.txt"; fi
        for i in 1 2; do
            tag=$d/$suite.$i
            taskset -c "$cpu" perf record --clockid mono -e cycles:u -c 300007 \
                -o "$tag.data" "$base" <<<BENCH > "$tag.profile" 2> "$tag.record"
        done
    done
    ;;
process)
    cp "$installed" "$d/installed"
    for bin in "$base" "$d/installed"; do
        tag=$d/$(basename "$bin")
        taskset -c "$cpu" perf stat -x, -e '{cycles:u,instructions:u,branches:u,branch-misses:u}' \
            -o "$tag.stat" "$bin" <<<BENCH > "$tag.bench"
    done
    (cd "$d"; taskset -c "$cpu" "$base" <<<BENCH > classical.bench)
    grep -q 'Hash: b3f429d2' "$d/classical.bench"
    grep -q 'Nodes: 13849671' "$d/classical.bench"
    ;;
*) exit 2 ;;
esac
date > "$d/$1.done"
