#!/usr/bin/env bash
# Linux, from Rapfi/. One foreground engine at a time during profiling and timing.
set -euo pipefail
d=$(realpath "${PERF11_DIR:-build/perf11}")
s=scripts/perf11
export NET_DIR=${NET_DIR:-$PWD/build/yixin-net}
unset PERF11_BOOK
export BENCH_DIR=$d/bench
python3 -c 'from scripts import engine_bench as bench; bench.setup()'
python3 "$s/positions.py" | cmp - "$d/book.txt"
cpu=${CPU:-2}
conditions() {
    date
    uptime
    cat /sys/class/powercap/intel-rapl:0/constraint_*_power_limit_uw
    head -9 /proc/stat
}
step=$1
shift
for v in "$@"; do
    case "$step" in
    counts)
        (cd "$d/bench/net"
         taskset -c "$cpu" "$d/$v.work" <<<BENCH > "$d/$v.bench.counts"
         PERF11_BOOK="$d/book.txt" taskset -c "$cpu" "$d/$v.work" <<<BENCH > "$d/$v.book.counts")
        python3 "$s/report.py" "$d" --counts "$v"
        ;;
    profile)
        for p in 1 2; do
            tag=$d/$v.$p
            (cd "$d/bench/net"; taskset -c "$cpu" perf record --clockid mono -e cycles:u \
                -c 300007 -o "$tag.data" "$d/$v.bin" <<<BENCH) > "$tag.profile" 2> "$tag.record"
        done
        ;;
    callers)
        test "$v" = base
        (cd "$d/bench/net"; taskset -c "$cpu" perf record --clockid mono -e cycles:u \
            -c 300007 --user-callchains --call-graph dwarf,256 -o "$d/callers.data" \
            "$d/base.bin" <<<BENCH) > "$d/callers.profile" 2> "$d/callers.record"
        ;;
    check)
        BENCH_DIR="$d/verify-$v" scripts/engine_bench.py verify "$d/base.bin" "$d/$v.bin" \
            | tee "$d/$v.identity"
        grep -q '13847260 / faff749a' "$d/$v.identity"
        grep -q '3640842 / d0c6a886' "$d/$v.identity"
        ;;
    pairs)
        grep -qx identical "$d/$v.identity"
        python3 "$s/report.py" "$d" --counts "$v"
        conditions > "$d/$v.before"
        # Each mix trial also writes the ten worker windows to the raw engine log.
        taskset -c "$cpu" scripts/engine_bench.py ab "$d/base.bin" "$d/$v.bin" \
            "$v" mix:5 mcts1t:5 classical:5 | tee "$d/$v.ab"
        for round in 0 1 2 3 4; do
            order=(base "$v")
            if ((round % 2)); then order=("$v" base); fi
            for side in "${order[@]}"; do
                tag=$d/$v.book.$round.$side
                (cd "$d/bench/net"; PERF11_BOOK="$d/book.txt" taskset -c "$cpu" \
                    "$d/$side.bin" <<<BENCH) > "$tag.log"
                grep -q 'Hash: aab4b3de' "$tag.log"
                echo "$v book $round $side $(date)"
            done
        done
        conditions > "$d/$v.after"
        ;;
    *) echo "Usage: $0 counts|profile|callers|check|pairs label..." >&2; exit 2 ;;
    esac
    date > "$d/$v.$step.done"
done
