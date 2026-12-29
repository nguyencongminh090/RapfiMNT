#!/usr/bin/env bash
# One foreground engine at a time during collection. Run from Rapfi/.
set -euo pipefail
d=$(realpath "${PERF18_DIR:-build/perf18}")
cpu=${CPU:-2}
bin=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
export NET_DIR=$d/net BENCH_DIR=$d/verify
unset PERF11_BOOK RAPFI_CACHE_STATS
python3 scripts/perf11/positions.py | cmp - "$d/book.txt"
(cd "$d"; sha256sum -c digests >/dev/null)
step=$1
test ! -e "$d/$step.done"
if [[ $step != counts ]]; then sha256sum -c "$d/worker.built"; fi
cd "$NET_DIR"
if [[ $step == pairs || $step == installed ]]; then sha256sum -c "$d/base.built"; fi
if [[ $step == verify ]]; then
    sha256sum -c "$d/base.built"
    cd "$d/frozen"
    python3 scripts/engine_bench.py verify "$d/base/$bin" "$d/worker/$bin" | tee "$d/identity"
    for name in base worker; do
        bash tests/vcn_measure.sh "$d/$name/$bin" 8 > "$d/$name.vcn"
        awk 'NR>1 {if(NF!=7 || $5!~/^[0-9]+$/) exit 1; print $1,$2,$3,$4,$5,$7}
             END {if(NR!=25) exit 1}' "$d/$name.vcn" > "$d/$name.rows"
    done
    diff -u "$d/base.rows" "$d/worker.rows"
elif [[ $step == counts ]]; then
    for suite in bench book; do
        if [[ $suite == book ]]; then export PERF11_BOOK="$d/book.txt"; fi
        RAPFI_CACHE_STATS=1 taskset -c "$cpu" "$d/diag/build/rapfi_tests" --cache-bench \
            <<<BENCH > "$d/$suite.counts" 2> "$d/$suite.cache"
    done
else
    case "$step" in
        profile) trials=(1 2);;
        pairs) trials=(1 2 3 4 5);;
        installed) trials=(1);;
        *) echo "Usage: $0 counts|verify|profile|pairs|installed" >&2; exit 2 ;;
    esac
    mkdir "$d/$step"
    for trial in "${trials[@]}"; do
        suites=(bench book)
        arms=(a b)
        if ((trial % 2 == 0)); then arms=(b a); fi
        if [[ $step == profile ]]; then
            arms=(sample)
            if ((trial == 2)); then suites=(book bench); fi
        elif [[ $step == installed ]]; then
            arms=(base installed)
            suites=(bench)
        fi
        for suite in "${suites[@]}"; do
            unset PERF11_BOOK
            if [[ $suite == book ]]; then export PERF11_BOOK="$d/book.txt"; fi
            for arm in "${arms[@]}"; do
                tag=$d/$step/$suite.$trial.$arm
                if ps -eo comm= | grep -E '^(pbrain|rapfi|momoku|compare|ninja|cmake|clang|perf$|ab-|verify-)'; then
                    echo "host busy before $tag" >&2; exit 1
                fi
                echo "$(date) $tag"
                { uptime; head -9 /proc/stat; cat /sys/class/powercap/intel-rapl:0/constraint_*_power_limit_uw; } \
                    > "$tag.host"
                exe=$d/worker/$bin
                if [[ $step == profile ]]; then
                    taskset -c "$cpu" perf record --clockid mono -e cycles:u -c 300007 \
                        -o "$tag.data" "$exe" <<<BENCH > "$tag.log" 2> "$tag.record"
                elif [[ $suite == bench ]]; then
                    # Avoid opening a second PMU group on the worker.
                    exe=$d/base/$bin
                    if [[ $arm == installed ]]; then exe=$d/installed; fi
                    taskset -c "$cpu" perf stat -x, -e '{cycles:u,instructions:u,branches:u,branch-misses:u}' \
                        -o "$tag.stat" "$exe" <<<BENCH > "$tag.log"
                else
                    taskset -c "$cpu" "$exe" <<<BENCH > "$tag.log"
                fi
                head -9 /proc/stat >> "$tag.host"
                grep -E 'Nodes:|Hash:' "$tag.log"
            done
        done
    done
fi
date > "$d/$step.done"
