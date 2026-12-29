# SEARCH-25 — Execution guide

[Task](../todo/SEARCH-25-game-clock.md) · [Evidence](../notes/2026-12-28-momoku-upstream-review.md) · [Measurement guide](../process/measurement.md)

## Direct code reuse

You may copy implementation code and tests directly from upstream Rapfi `test` or Momoku.
List each imported helper and its dedicated test in the task before coding.

Upstream [`17e9e7d`](https://github.com/dotb1ue/rapfi/commit/17e9e7d9c1b54cfe76a285814882c81329cc60b7) supplies the
protocol handling, `TimeControl::planIncrement`, stop checks and alpha-beta iteration loop.
Keep the four slices separate and retain CMD-05's input handling. You may also copy Momoku's
`TimeManagement::init` from [`src/time_management.cpp`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/time_management.cpp)
and `test_clock_time_management_budget` from
[`tests/search_tests.cpp`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/tests/search_tests.cpp#L1700)
with any necessary adaptations. Compare the horizon and rounding against the schedule in slice 3.
Follow the [provenance instructions](#provenance) for code and tests from both projects.

## Measure first

Run the setup block of the review note first. It makes the private config: the installed one flips the Y
axis, so the replayed positions would be wrong.

```sh
python3 "$E"/clock_replay.py --games "$R"/build/momoku100/match/games.jsonl --base 10 --inc 0.1 -- "$ENGINE"
python3 "$E"/clock_replay.py --games "$R"/build/momoku100/match/games.jsonl --base 14 --inc 0 -- "$ENGINE"
```

Setting `num_iteration_after_singular_root = 4` in a private config is a proxy. It also changes
other singular roots and analysis. The script replays one side from ply five even on longer
openings. Inspect credit use and the forced subset separately from paired strength.

## Slice 1 — protocol and eligibility

Read `git show 17e9e7d` in a clone with the [upstream change](https://github.com/dotb1ue/rapfi/commit/17e9e7d9c1b54cfe76a285814882c81329cc60b7)
and check its [protocol](https://github.com/dotb1ue/rapfi/blob/17e9e7d9c1b54cfe76a285814882c81329cc60b7/docs/Protocol.md).
Keep a pending increment distinct from the active setting. A pending value can precede `START`
or `RULE`. A restart or rule/opening change clears the active credit and old balance freshness.
Apply a pending value on the next search. Zero or negative disables it. Keep CMD-05's rejection
semantics for malformed lines.

Capture the balance separately from `setTimeControl`, which overwrites `timeLeft` on either
timeout. Consume freshness once on search dispatch. Never use the engine's subsequent deduction
as a manager report or deduct from the unlimited sentinel. Preserve legacy budgeting until the
new path is enabled. Do not credit increments already reflected by the manager a second time.

For the first experiment require ordinary, full-strength, single-thread NNUE alpha-beta play,
time limits enabled, a positive finite fresh balance, positive match limit and equal turn and
match limits. Exclude database, ONNX, pondering, analysis (including `YXNBEST 1` and `YXANALZ`),
VCN, multiple PVs, balance, swap openings, blocked or whitelisted roots, explicit depth or node
limits, nondefault search-depth settings and explicit candidate overrides. Track the current
command's purpose directly. `isAnalysisMode()` alone misses timed analysis. Use the current
call's swap flag and intent. The options object can still contain the previous move's fields.
A `BOARD` rebuild for the current turn must keep its fresh balance. Preserve all other paths.

## Slice 2 — one scored block

Additionally require a binding clock (`!ampleMatchTime`), one legal root move, no own five, exactly
one opposing `A_FIVE` and a root move on that square. Positive increment is optional only for this
experiment. Upstream gates even the block on its increment path. Keep hard stops active. Publish
the completed depth, score, PV and next-turn time feedback through normal iteration completion.
Avoid making a ponder search available on a stopped or ineligible path.

## Slice 3 — increment schedule

Require a positive increment. Reset the iteration share in `TimeControl::init`. Compute available
plies as the smaller of empty cells and `maxMoves - nonPassMoveCount()`. Upstream keeps the
ordinary allocation for ample time, at most two plies or `min(turn, bank) <= reserve`.
Use nonnegative configured reserve and safe widening, multiplication and conversion for large
times. The shared initialization and MCTS stop must retain their original behavior outside scope.
For a reference test, use upstream's order of operations before rounding, including
`pool * 106 * phase / (100.0 * T)` in Freestyle. Test exact millisecond boundaries.

| Quantity in ms unless stated | Upstream reference |
|---|---|
| Planned turns `T` | 19 for Freestyle, 20 otherwise |
| Future credits | `min(T − 1, floor((pliesLeft − 1) / 2))` |
| Pool | `bank + increment × credits − 10 × (T + 2)` |
| Phase | `0.75 + 0.80 / (1 + exp((ply − 52) / 14))` |
| Target | `max(1, floor(pool × (1.06 or 1.00) × phase / T))` |
| Cap | Minimum of `min(turn, bank) − reserve`, `max(1, floor(4 × bank / 5) − 10)` and `bank − 1`. When `turn < bank` also cap at `max(0, turn − 10)`. |
| Optimum and maximum | Cap the target and separately cap `floor(target × (4.09 or 4.00))` |
| Iteration stop | Capped optimum × (0.756 or 0.720) × falling, stability, change and dominance factors, truncated and capped by maximum |

Match the factors and clamps in `TimeControl::checkStop(IterParams, ...)`. Ignore missing or
decisive scores for the falling factor. Test stability through 12 plies, changes, the strict 88%
leader threshold, depth 6 and four stable plies. Never allow forecast credits to fund the
current move. The hard stop still needs actual clock tests with setup, I/O and polling latency.

## Slice 4 — half plies

Keep the positive-increment eligibility separate from whether `planIncrement` could allocate a
new budget. Upstream keeps half steps even on an allocation fallback. Use a fractional loop
depth and pass it to aspiration search. Truncate only when reporting whole depths. Measure
stability and mate/singular distances by subtracting fractional depths **before** truncating.
Check the local `completedDepth`, PV node counters, hard stop and strength-limit paths.
More frequent iteration checks do not guarantee a better result. Apply the task's comparison plan.

## Provenance

Upstream Rapfi uses GPL-3.0-or-later. Momoku `58bb61d` labels
[`search_params.h`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/search_params.h),
[`time_management.cpp`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/time_management.cpp)
and [`search.cpp`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/search.cpp) GPL-3.0-only.
The default parameters, `TimeManagement::init` and the search loop account for the overlap.
The soft shares are `1.20 × 0.63` and `1.20 × 0.60`. Momoku blends the previous and average
scores and uses a different credit horizon. Similar constants alone do not establish copying.

Record the actual source, commit, symbols and destination. Distinguish numerical reference from
code or test adaptation. For material taken from Momoku follow the [reuse guide](../notes/2026-12-26-momoku-reuse.md#how-to-port-a-slice),
preserve notices, mark changes and date, keep imported material GPL-3.0-only and use the common
GPLv3 terms for a distributed combination, including corresponding source and build scripts
([GPLv3 sections 4–6 and 14](https://spdx.org/licenses/GPL-3.0-only.html)).
Preserve Rapfi's own notices. Resolve uncertain provenance before distribution.

## Diagnostic declaration, 2026-12-28, before any new pair

One fixed color-swapped pair per row, one worker per runner, at most two runners,
one thread per engine, 128 MiB each, no pondering, no grace, 225 ply draw cap,
120000 ms timeout. Use AVX512VNNI Clang network-trained PGO throughout. Freeze
binary, checker, config, weights and book hashes before launch. A single pair
only checks runner integration, clock use and replay. No decisions from pilots.
The runner records logistic Elo hypotheses and alpha = beta = 0.05 per row.
A flag, failure or replay discrepancy invalidates that row. Keep all failed runs.

| ID | Rule | Clock | Candidate vs control | Book split | Seed | H0 / H1 (Elo) |
|---|---|---|---|---|---:|---|
| f2 | Freestyle | 10+0.1 | block vs protocol | stc | 25001 | -5 / 0 |
| f3 | Freestyle | 10+0.1 | plan vs protocol | stc | 25001 | 0 / 20 |
| f4 | Freestyle | 10+0.1 | plan + half vs plan | stc | 25001 | 0 / 20 |
| f5 | Freestyle | 10+0.1 | all vs original | stc | 25001 | 0 / 20 |
| f0 | Freestyle | 14+0 | block vs protocol | stc | 25002 | -5 / 0 |
| fl | Freestyle | 60+0.6 | all vs original | ltc | 25003 | 0 / 20 |
| s5 | Standard | 10+0.1 | all vs original | stc | 25004 | 0 / 20 |
| r5 | Renju | 10+0.1 | all vs original | stc | 25005 | 0 / 20 |

The proposed primary strength comparison is the full package against protocol.
Keep the final package vs original check separate. Per rule use block vs protocol
at all three clocks, then plan vs protocol, plan + half vs plan, primary and final
at the two increment clocks. Use -5 / 0 for non-regression and 0 / +20 for gains.
Use independent STC and LTC openings, exclude diagnostic openings, and predeclare
the exact manifests, seeds and stopping rules separately before any acceptance run.

### Private replay and match configs

All switches default to false. Enable them only in a private config. The harness
uses the installed coordinate convention only as an input to the conversion below.
The official match runner also makes its own private copy. Run from Rapfi/.

```sh
R=$PWD
S=$R/build/search25
E=$R/docs/notes/2026-12-28-momoku-upstream-review
# Use only when creating the original private directories.
mkdir -p "$S/s0/net"
ln -s "$R"/build/yixin-net/*.lz4 "$R"/build/yixin-net/*.bin "$S/s0/net/"
sed -e 's/^coord_conversion_mode = .*/coord_conversion_mode = "none"/' \
    -e 's/^default_thread_num = .*/default_thread_num = 1/' \
    build/yixin-net/config.toml > "$S/s0/net/config.toml"
for i in 1 2 3 4 5; do
    mkdir -p "$S/s$i/net"
    ln -s "$R"/build/yixin-net/*.lz4 "$R"/build/yixin-net/*.bin "$S/s$i/net/"
    block=false
    plan=false
    half=false
    if [ "$i" = 2 ] || [ "$i" = 5 ]; then block=true; fi
    if [ "$i" -ge 3 ]; then plan=true; fi
    if [ "$i" -ge 4 ]; then half=true; fi
    sed -e 's/^coord_conversion_mode = .*/coord_conversion_mode = "none"/' \
        -e 's/^default_thread_num = .*/default_thread_num = 1/' \
        -e "/^\\[search.timectl\\]/a one_pass_block = $block\\nincrement_plan = $plan\\nhalf_ply = $half" \
        build/yixin-net/config.toml > "$S/s$i/net/config.toml"
done
```

### Rebuild and regression

The original measurement archives are under `build/search25`. Each of s0 to
s4 contains a source snapshot, with its own PGO generation and use directories.
s0 is the pre-edit working tree, s1 the protocol control, s2 the isolated block,
s3 the isolated increment plan and s4 the half-ply comparison. s5 uses the s4
binary with all three switches. Rebuilding a past slice requires that snapshot,
including untracked sources. The default branch alone does not reproduce s0.
On the final source the configs also allow the experiments to be compared with
one common binary. That is a different build comparison.

Use an unused output root for a repeat. The following commands show the snapshot
step at each boundary and the procedure for rebuilding retained snapshots into
a fresh directory. Keep the installed network files and the original TEST-04
directories read-only. Copy each engine before another PGO run cleans its build subdirectories.

```sh
R=$PWD
S=$R/build/search25
# Snapshot once at each boundary with i set to 0, 1, 2, 3 or 4.
# mkdir -p "$S/s$i"
# rsync -a --exclude=/build --exclude=/.codegraph ./ "$S/s$i/src/"
D=$(mktemp -d "$R/build/search25-repeat.XXXXXX")
for i in 0 1 2 3 4; do
    d=$D/s$i
    mkdir "$d"
    rsync -a --exclude=/build "$S/s$i/src/" "$d/src/"
    (cd "$d/src" && CMAKE_BUILD_PARALLEL_LEVEL=4 PGO_NET_DIR="$R/build/yixin-net" \
        scripts/pgo_build.sh x64-clang-AVX512VNNI) > "$d/pgo.log" 2>&1 || exit 1
    cp "$d/src/build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi" "$d/engine"
    bash tests/vcn_measure.sh "$d/engine" > "$d/vcn.log"
    awk 'NR>1{print $1,$2,$3,$4,$5,$7}' "$d/vcn.log" > "$d/vcn.keys"
    diff -u "$D/s0/vcn.keys" "$d/vcn.keys"
    if [ "$i" = 0 ]; then continue; fi
    BENCH_DIR="$d/bench" python3 -B scripts/engine_bench.py verify "$D/s0/engine" "$d/engine"
    (cd "$d/src" && cmake --preset x64-clang-AVX512VNNI -B "$d/check" \
        -DBUILD_TESTS=ON -DENABLE_LTO=OFF)
    ninja -j4 -C "$d/check" rapfi_tests
    cp "$d/engine" "$d/check/pbrain-rapfi"
    cp "$d/check/rapfi_tests" "$d/rapfi_tests"
    "$d/check/rapfi_tests"
    (ulimit -c 0; "$d/check/rapfi_tests" --check-asserts-live) # expect SIGABRT
    ctest --test-dir "$d/check" --output-on-failure
done
PYTHONPATH=scripts python3 -B tests/test_search25_replay.py
python3 -B build/test04/verify_partial.py build/test04/bin/rapfi_tests build/test04/momoku-freestyle/match
```

### Replays

In the retained run s0/net links to `build/search25/net`. s1 through s5 use
the configs above. For a repeat without rebuilding, set D to a fresh output
directory and copy the retained binaries using the commented commands below.
The reference script does not request INFO detail. Use the second script for
per-turn JSON including the last complete PV, score, depths, cumulative node
counts, internal speed, bank and wall margin. Keep its percentages separate
because INFO detail adds output. A measured deadline miss makes a replay
unsuitable for a safety claim even though the diagnostic continues.

```sh
# D=$(mktemp -d "$R/build/search25-repeat.XXXXXX")
# for i in 0 1 2 3 4; do mkdir "$D/s$i"; cp "$S/s$i/engine" "$D/s$i/"; done
# cp "$S/s4/rapfi_tests" "$D/s4/"
mkdir -p "$D/s5"
cp "$D/s4/engine" "$D/s5/engine"
for i in 0 1 2 3 4 5; do
    mkdir -p "$D/s$i/net"
    cp "$S/s$i/net/config.toml" "$D/s$i/net/"
    ln -s "$R"/build/yixin-net/*.lz4 "$R"/build/yixin-net/*.bin "$D/s$i/net/"
done
bash tests/search25_clock.sh "$D" > "$D/fixed.log"
sh build/test04/load_log.sh "$D/detail-load.log" $$ &
for i in 0 2; do
    (cd "$S/s$i/net" && python3 -B "$E/clock_replay.py" \
        --games "$R/build/momoku100/match/games.jsonl" --base 10 --inc 0.1 \
        -- "$D/s$i/engine") > "$D/s$i/ref10"
    (cd "$S/s$i/net" && python3 -B "$E/clock_replay.py" \
        --games "$R/build/momoku100/match/games.jsonl" --base 14 --inc 0 \
        -- "$D/s$i/engine") > "$D/s$i/ref14"
done
for i in 0 1 2 3 4 5; do
    d=$D/s$i
    (cd "$S/s$i/net" && python3 -B "$R/scripts/search25_replay.py" "$d/engine" \
        "$R/build/momoku100/match/games.jsonl" 10000 100) > "$d/std10.jsonl"
    if [ "$i" -le 2 ]; then
        (cd "$S/s$i/net" && python3 -B "$R/scripts/search25_replay.py" "$d/engine" \
            "$R/build/momoku100/match/games.jsonl" 14000 0) > "$d/std14.jsonl"
    fi
    (cd "$S/s$i/net" && python3 -B "$R/scripts/search25_replay.py" "$d/engine" \
        "$R/build/test04/momoku-freestyle/match/games.jsonl" 10000 100 --first15 \
        --pick 0,1,3,13) > "$d/free15.jsonl"
done
```

### Paired pilot commands

Use a new M for every repeat. The block records the original launch. For
reproduction replace `D=$S` with the repeat directory from the previous step. The TEST-04 runner
records the effective config hash including its brief-mode transformation.
The two parallel lanes run different rows. Each pair plays its legs serially.

```bash
set -e
R=$PWD
S=$R/build/search25
D=$S
M=$D/pilots
mkdir "$M"
sha256sum "$D"/s{0,1,2,3,4,5}/engine "$D/s4/rapfi_tests" \
    "$S"/s{0,1,2,3,4,5}/net/config.toml build/yixin-net/*.{lz4,bin} \
    build/openings/{stc_freestyle,stc_standard,stc_renju,ltc_freestyle}.json \
    scripts/{match_game,paired_match,sprt,piskvork}.py > "$M/inputs.sha256"
sh build/test04/load_log.sh "$M/load.log" $$ &
search25_pair() {
    local id=$1 rule=$2 split=$3 seed=$4 ms=$5 inc=$6 control=$7 trial=$8 h0=$9 h1=${10}
    date -Is > "$M/$id.start"
    python3 -B scripts/paired_match.py run --checker "$D/s4/rapfi_tests" \
        --output "$M/$id" --book "build/openings/${split}_${rule}.json" \
        --base "$D/s$control/engine" --candidate "$D/s$trial/engine" \
        --config "$S/s$control/net/config.toml" --candidate-config "$S/s$trial/net/config.toml" \
        --threads 1 --workers 1 --memory-mb 128 --seed "$seed" --clock-ms "$ms" --inc-ms "$inc" \
        --grace-ms 0 --timeout-ms 120000 --draw-ply 225 --min-pairs 1 --max-pairs 1 \
        --elo0 "$h0" --elo1 "$h1" --alpha 0.05 --beta 0.05 > "$M/$id.run" || echo "$id invalid"
    python3 -B scripts/paired_match.py replay --checker "$D/s4/rapfi_tests" \
        --output "$M/$id" > "$M/$id.replay" || echo "$id invalid replay"
    cmp "$M/$id.run" "$M/$id.replay"
    date -Is > "$M/$id.done"
}
search25_pair f2 freestyle stc 25001 10000 100 1 2 -5 0 & worker=$!
search25_pair f3 freestyle stc 25001 10000 100 1 3 0 20
wait "$worker"
search25_pair f4 freestyle stc 25001 10000 100 3 4 0 20 & worker=$!
search25_pair f5 freestyle stc 25001 10000 100 0 5 0 20
wait "$worker"
search25_pair fl freestyle ltc 25003 60000 600 0 5 0 20 & worker=$!
search25_pair f0 freestyle stc 25002 14000 0 1 2 -5 0
search25_pair s5 standard stc 25004 10000 100 0 5 0 20
search25_pair r5 renju stc 25005 10000 100 0 5 0 20
wait "$worker"
sha256sum --check "$M/inputs.sha256" > "$M/recheck"
date -Is > "$M/done"
```

### Recheck the historical sample

Run from Rapfi/. The partial verifier above checks the games. This second
calculation uses Freestyle windows independent of the review's fives function.
Printed columns are engine, blocks, block seconds, share in percent, seconds
through own move 15, forced seconds in that interval and mean divergence ms.

```sh
python3 - <<'PY'
import csv, json
from collections import defaultdict
from pathlib import Path

games = [json.loads(line) for line in Path('build/test04/momoku-freestyle/match/games.jsonl').read_text().splitlines()]
pairs = list(csv.DictReader(open('build/test04-review/pairs.csv')))
assert len(games) == 2 * len(pairs) == 140
windows = defaultdict(list)
for x in range(15):
    for y in range(15):
        for dx, dy in [(1,0),(0,1),(1,1),(1,-1)]:
            w = frozenset((x+k*dx, y+k*dy) for k in range(5))
            if all(0<=a<15 and 0<=b<15 for a,b in w):
                for p in w:
                    windows[p].append(w)

for name in ('rapfi', 'momoku'):
    total = count = forced = early = saved = divergence = 0
    for g in games:
        row = pairs[g['pair'] - 1]
        assert g['opening_id'] == row['opening']
        start = len(g['moves']) - len(g['turns'])
        first = start + int(row['first_difference_after_book']) - 1
        assert ' '.join(f'{a},{b}' for a,b in g['moves'][:first]) == row['position_xy_from_black']
        side = int(g['candidate'] == 'white') ^ int(name == 'momoku')
        stones, wins = [set(),set()], [{},{}]
        for ply, xy in enumerate(g['moves']):
            if ply >= start and ply % 2 == side:
                turn = g['turns'][ply-start]
                t = turn['us']
                total += t
                if ply == first:
                    assert turn['reply'] == row[name+'_move'] and t/1000 == float(row[name+'_ms'])
                    assert not any(wins)
                    divergence += t
                block = not wins[side] and len(set(wins[1-side].values())) == 1
                if block:
                    count += 1
                    forced += t
                if ply < start+30:
                    early += t
                    saved += t * block
            p = tuple(xy)
            stones[ply%2].add(p)
            for w in windows[p]:
                for c in (0,1):
                    wins[c].pop(w,None)
                    if not w & stones[1-c] and len(w & stones[c])==4:
                        wins[c][w] = next(iter(w-stones[c]))
    print(name, count, forced/1e6, forced*100/total, early/140e6, saved/140e6, divergence/70000)
PY
```

### Recheck per-turn summaries

Point D at the directory holding the JSONL replays. Read the rows as slice,
phase means in ms, block count and time percent, seconds per game, mean and
minimum end bank, minimum sent balance, minimum margin, flags, searched turns,
mean reported depth, nodes, NPS and moves changed against control. Exclude
zero-node direct replies from search statistics. Evaluate the last complete
INFO for each turn. A partially searched deeper pass can add wall time.

```sh
python3 - "$D" <<'PY'
from pathlib import Path
import json
import sys
from statistics import mean

root = Path(sys.argv[1])
for label, count in [('std10',6), ('std14',3), ('free15',6)]:
    print(label)
    data = {}
    for i in range(count):
        path = root / f's{i}/{label}.jsonl'
        rows = [json.loads(line) for line in path.read_text().splitlines()]
        assert len(rows) == (60 if label == 'free15' else 182)
        data[i] = {(r['game'],r['ply']): r['move'] for r in rows}
        ref = data[[0,0,1,1,3,0][i]]
        assert ref.keys() == data[i].keys()
        changes = sum(v != ref[k] for k,v in data[i].items())
        blocks = [r for r in rows if r['forced']]
        total = sum(r['used'] for r in rows)
        spent = sum(r['used'] for r in blocks)
        valid = [r for r in rows if r['passes'] and int(r['totalnodes']) > 0]
        if i in (2,5):
            assert all(r['passes']==1 and r['depth']=='2' and r['eval'] and
                       r['bestline'].split()[0]==r['move'] and r in valid for r in blocks)
        depths = mean(int(r['depth']) for r in valid)
        nodes = sum(int(r['totalnodes']) for r in valid)
        nps = 1000*nodes/sum(int(r['totaltime']) for r in valid)
        phase = [round(mean(r['used'] for r in rows if a<=r['ply']<b))
                 for a,b in zip([5,15,25,35,45,60,80],[15,25,35,45,60,80,226])
                 if any(a<=r['ply']<b for r in rows)]
        ends = list({r['game']:r['left'] for r in rows}.values())
        print(i, phase, len(blocks), round(100*spent/total,3), round(total/4000,3),
              round(mean(ends)), round(min(ends)), int(min(r['bank'] for r in rows)),
              round(min(r['margin'] for r in rows),1), sum(r['margin']<=0 for r in rows),
              len(valid), round(depths,2), nodes, round(nps), changes)
PY
```

### Planning a separate acceptance run

The pilots cap each row at one pair. Do not pool them or extend their
manifests. The full proposal has 33 cells across three rules, 15 cells
at each increment clock and three at 14+0. The 2048 STC and 1024 LTC book
entries per rule permit an illustrative ceiling of 1000 pairs per cell
after reserving these pilots. Check for any further overlap with selection
data before choosing the confirmation set. Freeze the actual cap only after
checking available independent openings and likely power, especially for
the narrow non-regression interval.

At that ceiling, 33000 pairs with two runners need up to roughly 1260 hours
of play plus overhead. This uses per-pair clock allowances of 84.8, 508.8
and 56 seconds for 10+0.1, 60+0.6 and 14+0 respectively, allowing 112
credits per player per game. Early decisions and short games reduce this.
Allow two dedicated physical cores plus headroom for the referee and OS,
four live engine processes with 128 MiB each plus their weights and process
overhead, and disk for the frozen inputs, plans, logs and replays. Start
with Freestyle STC, evaluate the block separately on 14+0, then use
independent LTC pairs. Keep the other rules separate. No acceptance
campaign was started. See [measured outcomes](../todo/SEARCH-25-game-clock.md#measurements-on-retained-builds).

### Standard only, 2026-12-29, declared before new play

For the current run, use one PGO executable (CMD-07 candidate `c6dcf73319e6`,
unchanged production sources) for every arm. Both charge setup and use PERF-17.
s0 omits the switches, s1 explicitly disables all three. Only s1 is the control.
Use one worker per row, up to two concurrent rows, one thread per engine, 15×15,
128 MiB (62 MiB TT, 16,384 policy slots), 30 ms reserve, 0 grace, 120 s watchdog,
no ponder, draw at 225. Replay each row independently. Any time loss, failure,
incomplete pair or report difference invalidates the row. Keep the input hashes,
load log, outputs and failed attempts in the new private directory.

These are **integration checks**, one swapped pair per row, α = β = .05.
They have no strength decision and must never enter a future SPRT. The same
opening per clock makes each contrast start at the same position. Remove all
three openings from both splits before any subsequent strength run.

| Clock | Split / seed / first ID | Candidate vs control | Logistic hypotheses |
|---|---|---|---|
| 10+0.1 | STC 25291 stc-standard-tune05-003-1026 | block vs s1, plan vs s1, plan + half vs plan, all vs s1 | −5 / 0 for block, 0 / +20 otherwise |
| 14+0 | STC 25292 stc-standard-tune05-003-966 | block vs s1 | −5 / 0 |
| 60+0.6 | LTC 25293 ltc-standard-new3-0695-5ply | block vs s1, all vs s1 | −5 / 0 for block, 0 / +20 for all |

The proposed primary comparison remains all three vs s1. The original pre-CMD-07
binary is for historical reproduction only. No current clock comparison uses
that binary. Keep the isolated schedule and half-step LTC rows for confirmation
after a successful screen.

### Reproduce the Standard checks

See [results and frozen hashes](../notes/2026-12-29-search25-standard.md).
Run from Rapfi. For an exact input repeat, use the retained private root.
For a new test, substitute a fresh matching PGO/checker and freeze new hashes.
Keep both `charge_setup` and `budgeted_policy_cache` true. Use the same engine
for assignments s0 through s5. s0 here checks omitted keys on the current
engine. Historical s0 is only for the earlier baseline reproduction.

```bash
set -eu
R=$PWD
F=$R/build/search25-resume.EQ6JGK
D=$(mktemp -d "$R/build/search25-standard.XXXXXX")
E=$R/docs/notes/2026-12-28-momoku-upstream-review
G=$R/build/momoku100/match/games.jsonl
cp "$F/engine" "$F/rapfi_tests" "$D/"
for i in 0 1 2 3 4 5; do
    mkdir -p "$D/s$i/net"
    cp "$F/s$i/net/config.toml" "$D/s$i/net/"
    ln -s "$F/src/build/yixin-net/"*.{lz4,bin} "$D/s$i/net/"
    ln -s "$D/engine" "$D/s$i/engine"
done
bash tests/search25_clock.sh "$D" standard > "$D/fixed.log"
for i in 1 2; do
    (cd "$D/s$i/net"
     python3 -B "$E/clock_replay.py" --games "$G" --base 10 --inc 0.1 -- "$D/engine" > ../ref10 &
     pid=$!
     python3 -B "$E/clock_replay.py" --games "$G" --base 14 --inc 0 -- "$D/engine" > ../ref14
     wait "$pid")
done
for i in 2 1 3 4 5; do
    (cd "$D/s$i/net"
     python3 -B "$R/scripts/search25_replay.py" "$D/engine" "$G" 10000 100 > ../std10.jsonl
     if [ "$i" -le 2 ]; then
         python3 -B "$R/scripts/search25_replay.py" "$D/engine" "$G" 14000 0 > ../std14.jsonl
     fi)
done
PYTHONPATH=scripts python3 -B - "$D" <<'PY'
import json, sys
from pathlib import Path
from search25_replay import check_blocks
for clock in (10, 14):
    data = {}
    for i in range(1, 6 if clock == 10 else 3):
        path = Path(sys.argv[1]) / f"s{i}/std{clock}.jsonl"
        rows = data[i] = [json.loads(line) for line in path.read_text().splitlines()]
        assert len(rows) == 182 and sum(r["forced"] for r in rows) == 23
        assert min(r["margin"] for r in rows) > 0
        if i in (2, 5):
            print(clock, i, check_blocks(data[1], rows))
PY
```

The original INFO runs paired the two clocks within s2 and s1, then ran
s3 beside s4, then s5 alone. The serial INFO example avoids competing for
CPU. Compare pass counts and deadlines before interpreting elapsed times.

### Prepare fresh Standard pairs

Run [search25_books.py](../../scripts/search25_books.py) after play ends.
It expects the local `build/tune05/{known,valid}.json`, TUNE-03/05
`openings-raw/*.txt` and paired match logs with their book files. It uses
TEST-01's D4 key, drops both legs including late games, excludes the tuning
book and reserves unused validation openings for LTC. Preserve old logs.
Audit any other selection data outside this local tree separately.

```bash
python3 -B scripts/search25_books.py build "$D/books"
sha256sum "$D"/{engine,rapfi_tests,s*/net/config.toml,books/*.json} \
    "$F"/src/build/yixin-net/*.{lz4,bin} scripts/{match_game,paired_match,sprt,piskvork,opening_books}.py \
    > "$D/inputs.sha256"
```

To reproduce a **pilot**, use `BOOKS=$F` and the row declared above. The
following example uses the 14+0 block row. For the remaining rows replace
the clock, seed, split, arms and hypotheses from the table. Use a fresh
output directory for every row. For a strength test use a separate plan
and fresh books, never these pilots or a continuation of their manifests.

```bash
BOOKS=$F
RUN=$D/block14
python3 -B scripts/paired_match.py run --checker "$D/rapfi_tests" \
    --output "$RUN" --book "$BOOKS/stc.json" --base "$D/engine" --candidate "$D/engine" \
    --config "$D/s1/net/config.toml" --candidate-config "$D/s2/net/config.toml" \
    --threads 1 --workers 1 --memory-mb 128 --seed 25292 --clock-ms 14000 --inc-ms 0 \
    --grace-ms 0 --timeout-ms 120000 --draw-ply 225 --min-pairs 1 --max-pairs 1 \
    --elo0 -5 --elo1 0 --alpha 0.05 --beta 0.05 > "$RUN.run"
python3 -B scripts/paired_match.py replay --checker "$D/rapfi_tests" --output "$RUN" > "$RUN.replay"
cmp "$RUN.run" "$RUN.replay"
sha256sum -c "$D/inputs.sha256"
```
