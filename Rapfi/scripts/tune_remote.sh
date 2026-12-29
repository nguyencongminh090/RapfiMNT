#!/usr/bin/env bash
# TUNE-03 on a rented machine. tune_bundle.sh puts this file at the root of the archive.
#
#   ./tune.sh check     host facts, file digests, optimizer parity, speed under full load
#   ./tune.sh start     run everything below in the background. Repeat it to continue after a stop.
#   ./tune.sh status    progress
#   ./tune.sh pack      results.tgz, also while the run is active
#
# Steps of start: plan, run, replay, validate, pool, pack. Each one can be called alone.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"

RULE=standard
WORKERS=${WORKERS:-64} TURN_MS=${TURN_MS:-150} SEED=${SEED:-33001}
UPDATES=${UPDATES:-100} PAIRS=${PAIRS:-128} MAX_ATTEMPTS=${MAX_ATTEMPTS:-13300}
SHARD_PAIRS=${SHARD_PAIRS:-1100}
RUNS=runs PILOT=runs/spsa CHECKER=$PWD/bin/checker
if [[ -z ${ENGINE:-} ]]; then
    ENGINE=$PWD/bin/engine-avx2
    ! grep -qw avx512_vnni /proc/cpuinfo || ENGINE=$PWD/bin/engine-avx512
fi
export PYTHONPATH=$PWD/scripts PYTHONDONTWRITEBYTECODE=1
ulimit -n 8192 2>/dev/null || true
mkdir -p "$RUNS"

check() {
    lscpu | grep -E '^(Model name|CPU\(s\)|Thread|Core|Socket|L3)'
    echo "engine      $(basename "$ENGINE")"
    echo "cpu.max     $(cat /sys/fs/cgroup/cpu.max 2>/dev/null || echo unknown)"
    echo "memory      $(free -g | awk '/^Mem/ {print $7 " GB available"}')"
    echo "open files  $(ulimit -n)"
    grep -qw avx2 /proc/cpuinfo || { echo "this CPU has no AVX2"; exit 1; }
    python3 -c 'import sys; print("python     ", sys.version.split()[0]); sys.exit(sys.version_info < (3, 11))' ||
        { echo "Python 3.11 or newer is needed"; exit 1; }
    sha256sum --quiet -c SHA256SUMS && echo "files       match SHA256SUMS"
    RAPFI_TESTS=$CHECKER RAPFI_ENGINE=$ENGINE python3 tests/test_spsa.py Optimizer
    python3 scripts/host_check.py --engine "$ENGINE" --config net/config.toml \
        --book books/stc_$RULE.json --rule $RULE --searches "${SEARCHES:-1,16,32,48,$WORKERS}"
    # A judgement, not a proven limit. The laptop of TUNE-01 varied from 53000 to 133000 with 4.
    echo "Go on if median_nps at $WORKERS searches is 70000 or more. Else try fewer WORKERS."
}

plan() {
    [[ ! -e $PILOT/manifest.json ]] || { echo "plan exists: $PILOT"; return; }
    python3 scripts/spsa.py plan --output $PILOT --engine "$ENGINE" --checker "$CHECKER" \
        --config net/config.toml --book books/stc_$RULE.json --rule $RULE --group policy \
        --seed "$SEED" --updates "$UPDATES" --pairs "$PAIRS" --lr 2.0 \
        --max-attempts "$MAX_ATTEMPTS" --turn-ms "$TURN_MS" --grace-ms 5000 --workers "$WORKERS"
}

run() { python3 scripts/spsa.py run --output $PILOT --checker "$CHECKER"; }

replay() { python3 scripts/spsa.py replay --output $PILOT --checker "$CHECKER" >$RUNS/replay.json; }

validate() {
    local i=0 book out
    for book in books/shard_*.json; do
        i=$((i + 1))
        out=$RUNS/shard$i
        [[ ! -e $out/match/report.json ]] || continue
        # Stopped with the machine: no report was written. Keep the pieces, play the shard again.
        [[ ! -e $out ]] || mv "$out" "$out.interrupted.$(date +%s)"
        # The exit code reports the test decision, which does not matter for a fixed size.
        python3 scripts/spsa.py validate --output $PILOT --checker "$CHECKER" --validation "$out" \
            --book "$book" --seed $((SEED + 100 + i)) --turn-ms "$TURN_MS" --grace-ms 5000 \
            --workers "$WORKERS" --min-pairs "$SHARD_PAIRS" --max-pairs "$SHARD_PAIRS" \
            --elo0 0 --elo1 10 || true
        [[ -e $out/match/report.json ]] || { echo "shard $i did not finish"; exit 1; }
        # An invalid shard cannot be replayed to a decision, pool_matches.py lists it instead.
        python3 scripts/paired_match.py replay --output "$out/match" --checker "$CHECKER" \
            >"$out/replay.json" || echo "shard $i: replay exit $?"
    done
}

pool() { python3 scripts/pool_matches.py $RUNS/shard[0-9]/match | tee $RUNS/pooled.json; }

status() {
    [[ ! -e $RUNS/tune.log ]] || grep -E '^(step|update|FAILED|DONE)' $RUNS/tune.log | tail -n 3 || true
    local log
    for log in $RUNS/shard[0-9]/match/games.jsonl; do
        [[ ! -e $log ]] || echo "$log: $(($(wc -l <"$log") / 2)) of $SHARD_PAIRS pairs"
    done
    echo "load $(cut -d' ' -f1-3 /proc/loadavg)"
}

pack() {
    local snap
    snap=$(mktemp -d)
    mkdir -p "$snap/$RUNS/spsa"
    # The checkpoint first: one that is ahead of the log is refused, one behind it is fine.
    cp $PILOT/checkpoint.json "$snap/$RUNS/spsa/"
    (cd $RUNS && find . -type f ! -path ./spsa/checkpoint.json -print0) |
        while IFS= read -r -d '' f; do
            mkdir -p "$snap/$RUNS/$(dirname "$f")"
            cp "$RUNS/$f" "$snap/$RUNS/$f"
        done
    tar czf results.tgz -C "$snap" $RUNS
    rm -r "$snap"
    ls -la results.tgz
}

all() {
    trap 'echo "FAILED, see above. Run ./tune.sh start again to continue."' ERR
    set -E
    # Ends with this shell. It must not hold the lock of start.
    while kill -0 $$ 2>/dev/null; do
        echo "$(date +%s) $(cat /proc/loadavg)"
        sleep 30
    done >>$RUNS/load.log 9>&- &
    local step
    for step in plan run replay validate pool pack; do
        echo "step $step $(date -Is)"
        "$step"
    done
    echo "DONE $(date -Is)"
}

start() {
    exec 9>$RUNS/lock
    flock -n 9 || { echo "already running"; exit 1; }
    setsid nohup "$PWD/tune.sh" all >>$RUNS/tune.log 2>&1 </dev/null &
    echo "started, see ./tune.sh status and $PWD/$RUNS/tune.log"
}

case ${1:-} in
check | plan | run | replay | validate | pool | status | pack | all | start) "$1" ;;
*) sed -n '2,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
