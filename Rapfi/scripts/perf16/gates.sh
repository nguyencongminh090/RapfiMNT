#!/usr/bin/env bash
# From Rapfi/. Run verify before timing. Only the worker pair has search-window counters.
set -euo pipefail
d=$(realpath "${PERF16_DIR:-build/perf16}")
bin=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
export NET_DIR="$d/net" BENCH_DIR="$d/bench"
cpu=${CPU:-2}
unset PERF11_BOOK RAPFI_CACHE_STATS
base=$d/base/$bin
new=$d/candidate/$bin
test -f "$d/candidate.built"
case "$1" in
verify)
    scripts/engine_bench.py verify "$base" "$new" | tee "$d/verify"
    for name in base candidate; do
        (cd "$d"; bash "$d/frozen/tests/vcn_measure.sh" "$d/$name/$bin" 8) > "$d/$name.vcn"
        awk 'NR>1 {if(NF!=7 || $5!~/^[0-9]+$/) exit 1; print $1,$2,$3,$4,$5,$7}
             END {if(NR!=25) exit 1}' "$d/$name.vcn" > "$d/$name.rows"
    done
    cmp "$d/base.rows" "$d/candidate.rows"
    ;;
time)
    for gate in test avx2 asan gates-verify; do test -f "$d/$gate.done"; done
    test -f "$d/other.built"
    python3 scripts/perf11/positions.py | cmp - "$d/book.txt"
    # Add the fourth counter to the same process invocation, without modifying the shared driver.
    sed 's/"instructions:u", "branch-misses:u"/"instructions:u", "branches:u", "branch-misses:u"/' \
        "$d/frozen/scripts/engine_bench.py" > "$d/ab.py"
    taskset -c "$cpu" python3 "$d/ab.py" ab "$base" "$new" perf16 mix:5 classical:5 mcts1t:5 |
        tee "$d/ab.log"
    cd "$NET_DIR"
    for trial in 1 2 3 4 5; do
        order="worker other"
        if ((trial % 2 == 0)); then order="other worker"; fi
        for name in $order; do
            PERF11_BOOK="$d/book.txt" taskset -c "$cpu" "$d/$name/$bin" <<<BENCH \
                > "$d/$name.$trial.book"
            grep -q 'Hash: bb5a3c68' "$d/$name.$trial.book"
        done
    done
    for name in worker other; do
        taskset -c "$cpu" "$d/$name/$bin" <<<BENCH > "$d/$name.check"
    done
    ;;
*) exit 2 ;;
esac
date > "$d/gates-$1.done"
