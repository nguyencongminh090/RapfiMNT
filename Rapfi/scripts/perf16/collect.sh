#!/usr/bin/env bash
# Run from Rapfi/ after build.sh. The trace and the two releases are independent.
set -euo pipefail
d=$(realpath "${PERF16_DIR:-build/perf16}")
cpu=${CPU:-2}
unset PERF11_BOOK RAPFI_CACHE_STATS
python3 scripts/perf11/positions.py | cmp - "$d/book.txt"
bin=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
case "$1" in
counts)
    (cd "$d/net"
     for suite in bench book; do
        if [[ $suite == book ]]; then export PERF11_BOOK="$d/book.txt"; fi
        PERF16_TRACE="$d/$suite.trace" RAPFI_CACHE_STATS=1 \
            taskset -c "$cpu" "$d/diag/build/rapfi_tests" --cache-bench <<<BENCH \
            > "$d/$suite.counts" 2> "$d/$suite.cache"
     done)
    python3 scripts/perf16/counts.py "$d"
    scripts/perf16/kernel.sh
    ;;
time)
    test -f "$d/worker.built"
    cp "${INSTALLED:-build/yixin-net/pbrain-rapfi}" "$d/installed"
    cd "$d"
    for suite in bench book; do
        awk -F, -v suite="$suite" '$1==suite{print $4, $5}' counts.csv |
            taskset -c "$cpu" ./screen "$suite" > "$suite.csv"
    done
    taskset -c "$cpu" "$d/base/$bin" <<<BENCH > classical.bench
    grep -q 'Nodes: 13849671' classical.bench
    grep -q 'Hash: b3f429d2' classical.bench
    cd net
    for name in base installed; do
        exe="$d/base/$bin"
        if [[ $name == installed ]]; then exe="$d/installed"; fi
        taskset -c "$cpu" perf stat -x, -e '{cycles:u,instructions:u,branches:u,branch-misses:u}' \
            -o "$d/$name.stat" "$exe" <<<BENCH > "$d/$name.bench"
    done
    grep -q 'Nodes: 3678521' "$d/base.bench"
    grep -q 'Hash: 6c2f3346' "$d/base.bench"
    for suite in bench book; do
        if [[ $suite == book ]]; then export PERF11_BOOK="$d/book.txt"; fi
        taskset -c "$cpu" perf record --clockid mono -e cycles:u -c 300007 \
            -o "$d/$suite.data" "$d/worker/$bin" <<<BENCH \
            > "$d/$suite.profile" 2> "$d/$suite.record"
    done
    ;;
*) exit 2 ;;
esac
date > "$d/$1.done"
