#!/usr/bin/env bash
# Run from Rapfi/ after build.sh. Reuse engine_bench's exact configs and perf driver.
set -euo pipefail
d=$(realpath "${PERF10_DIR:-build/perf10}")
export BENCH_DIR=$d/bench
export NET_DIR=${NET_DIR:-$PWD/build/yixin-net}
unset PERF10_CACHE
python3 -c 'from scripts import engine_bench as bench; bench.setup()'
configs() {
    cfg=$BENCH_DIR/classical
    if [[ $1 == mix ]]; then cfg=$BENCH_DIR/net; fi
}

conditions() {
    date
    uptime
    cat /sys/class/powercap/intel-rapl:0/constraint_*_power_limit_uw
}

case ${1:-} in
check)
    for b in B C; do
        bash tests/vcn_measure.sh "$d/$b.clean" 8 > "$d/$b.vcn"
        awk 'NR>1 {if (NF != 7 || $7 !~ /^[0-9]+,[0-9]+$/) exit 1; print $1,$2,$3,$4,$5,$7}
             END {if (NR!=25) exit 1}' "$d/$b.vcn" > "$d/$b.masked"
    done
    diff -u "$d/B.masked" "$d/C.masked"
    scripts/engine_bench.py verify "$d/B.clean" "$d/C.clean" | tee "$d/identity.log"
    date > "$d/checked"
    ;;
counts)
    for b in A B C; do
        for w in classical mix; do
            configs "$w"
            (cd "$cfg"; taskset -c 2 "$d/$b.work" <<<BENCH) > "$d/$b-$w.work"
        done
    done
    date > "$d/counted"
    ;;
pairs)
    for p in AB BC AC; do
        conditions > "$d/$p.before"
        taskset -c 2 scripts/engine_bench.py ab "$d/${p:0:1}.clean" "$d/${p:1:1}.clean" \
            "$p" classical:5 mix:5 | tee "$d/$p.log"
        conditions > "$d/$p.after"
    done
    date > "$d/paired"
    ;;
profile)
    conditions > "$d/profile.before"
    perf list --details mem_load_retired.l{1,2,3}_miss > "$d/events.txt"
    grep -q 'i7-1165G7' /proc/cpuinfo || { echo "Check the raw encodings in window.h"; exit 1; }
    for w in classical mix; do
        configs "$w"
        for pass in 1 2; do
            order="A B C"
            if [[ $pass == 2 ]]; then order="C B A"; fi
            for b in $order; do
                tag=$d/$b-$w-$pass
                (cd "$cfg"; PERF10_CACHE=1 taskset -c 2 perf record --clockid mono \
                    -e cycles:u -c 300007 -o "$tag.data" "$d/$b.clean" <<<BENCH) \
                    > "$tag.cache" 2> "$tag.record"
                tail -1 "$tag.cache"
            done
        done
    done
    conditions > "$d/profile.after"
    date > "$d/profiled"
    ;;
*) echo "Usage: bash scripts/perf10/collect.sh check|counts|pairs|profile" >&2; exit 2 ;;
esac
