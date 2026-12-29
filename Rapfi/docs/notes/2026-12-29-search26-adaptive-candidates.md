# SEARCH-26 · Shallow Standard candidates

**Keep the experiment off.** The selected mask removed 26.92% of the cells in
eligible generated lists. Neither five-pair series shows a reliable
speedup. The two short pilots cannot establish a playing-strength advantage.

## Scope and safety

Set `compact_candidates = true` in `[search]` to opt in. A missing key,
including a reload without the table, restores the full picker. Only a foreground
Standard 15×15 Mix9SVQ full-board AB search with unrestricted roots can opt in.
The worker excludes pondering, database, training, VCN, analysis, skill, swaps,
balance and MultiPV. The node must be NonPV, depth in (0, 2] after reductions,
at most 80 stones, with no pass in the history. A singular verification and its
descendants use the original picker. Defence starts, including fallback from
B4F3 defence, stay full. Other searchers never request narrowing.

Each bit represents one padded Pos. Union the occupied rows at vertical
distance ≤3, dilate horizontally by three, add the eight ray endpoints at
distance four and intersect with the original candidate snapshot. Any Standard
three or stronger requires two stones in the same five-cell segment through
the move. At least one is within line distance three. The geometric oracle,
both colors' actual Pattern4 values, undo and sibling tests check this property.
No board state, hash or cache format changes. The existing scalar and AVX-512
scorers consume the same list in ascending Pos order. The raw cache already
checks every bit of the list. History is applied after lookup.

The legal TT move still comes first. A fully drained compact list accounts
for every local move because Standard has no forbidden cells, the search has
no skipped move and the picker filters its TT duplicate. Both pruning guards
require a non-losing result. If no such result exists at exhaustion, rebuild
the same mask after undo and score its complement once. The second list skips
the TT move too. A valid fail-high can still stop the search. It supplies a
lower bound and cannot prove a forced loss.

[Tests](../../tests/compact_candidates_tests.cpp) seed child TT entries for
a real 1.5-ply NonPV call on a board with one center stone. Only (14,14)
escapes in one case. Removing recovery from the call site failed that test.
With recovery both pickers returned +10 and the TT named the corner.
The all-losing case visited all 224 children. Interrupting the second policy
call left the parent entry without a bound. These are controlled child
scores. No natural sole escape was established in the replay.

Momoku `ec762459468a8b76e6039a806317c781e4e791c3`, masks in
`src/position.cpp`, `tryExpandWide` in `src/move.cpp` and `wideRange` in
`src/search.cpp` supplied behavioral references only. This implementation
uses Rapfi plies, a local mask and full-board recovery. No code was copied.
[SEARCH-18](../todo/SEARCH-18-shallow-candidate-pruning-experiment.md) stays closed.

## Full-search observations

TEST-05 was still open. Its frozen momoku100 match replayed as 20/55/25
over 50 valid Standard pairs. The [driver](../../scripts/search26.py)
selects 21 pre-move histories from pairs 1–6 before inspecting scores.
There are six openings, six middlegames, six unique-block roots and three
late boards. A new process per history gets 30,000 nodes, 1 thread and
128 MiB TT with the budgeted cache disabled. The observer never asks the
evaluator for an extra score. It copies the ordinary MAIN list before
the first pick and records returned child scores before updating alpha.

The initial survey counted 27,535 completed nodes and 11,718 cutoffs.
Excluding the entire singular verification subtree removed 611 nodes and
575 cutoffs. The following counts use that final gate. The observer also
samples positions past stone 80 for the density check.

| Measure | Through stone 80 | All densities |
|---|---:|---:|
| Completed nodes | 2,159 | 26,924 |
| Generated MAIN lists | 1,854 | 23,759 |
| Full cells | 317,680 | 1,362,813 |
| SQUARE3_LINE4 cells | 232,162 | 1,277,295 |
| SQUARE2_LINE3 cells | 191,826 | 1,236,959 |
| Searched moves | 2,337 | 27,102 |
| Alpha raises / cutoffs | 1,231 / 1,231 | 11,143 / 11,143 |
| Median mask ns, radius 3 / 2 | 151 / 132 | 169 / 138 |

Median times bracket each construction with steady_clock in the observer,
wide first. They include timer overhead and are indicative only. Past 80
stones neither stencil saved a cell. The first survey therefore selected
80 as the eligibility limit before play.

| Missed slots through stone 80 | Top 1 | Top 3 | Top 5 | Top 9 |
|---|---:|---:|---:|---:|
| Slots | 1,854 | 5,562 | 9,270 | 16,686 |
| Radius 3, raw / adjusted | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| Radius 2, raw / adjusted | 0 / 0 | 0 / 0 | 0 / 0 | 3 / 2 |

Ties use ascending Pos. Neither stencil missed a searched move, alpha
raise or cutoff. No TT exception changed these counts. All 613 nodes with
only losing scores cut off on the first move in a mate window. Zero nodes
exhaustively demonstrated a sole escape. Forced blocks are excluded from
ordinary MAIN. All six forced roots kept their replies.

The selected mask was actually scored at 1,854 nodes. The observer checked
232,162 retained cells, with 211 list hits when PERF-17 was enabled
(62 MiB TT, 16,384 slots). Histories, returned values, raw and adjusted
scores on common cells agreed. All 21 replies, completed iteration nodes,
scores and PVs and final score summaries matched across baseline, observer,
off, two on runs and both cache settings. The two-thread cached smoke run
returned 21 legal replies. Parallel trees are nondeterministic.

## Worker cost

One i7-1165G7 worker on CPU 2, 24 W long limit. Warm the network, then
measure only that worker TID across the twelve opening and middlegame
BOARD requests at depth 16 with a nonbinding node cap. The process is
fresh per arm, TT is shared within the ordered series. Use the same PGO
release, off then on in odd pairs and reverse in even pairs. Each run
searched 731,188 nodes. The digest of moves, scores, nodes and PVs agreed.

| Counter per node | Off median | On median | Change | Range of five pairs |
|---|---:|---:|---:|---:|
| User cycles | 8,335.27 | 8,287.89 | −0.57% | −1.90% to +1.36% |
| Instructions | 12,828.97 | 12,829.85 | +0.0068% | +0.00681% to +0.00682% |
| Branch misses | 14.72 | 14.76 | +0.24% | −0.92% to +2.39% |

Only two pairs used fewer cycles. The branch-miss difference is also
inconclusive. [Raw counters](2026-12-29-search26-worker.jsonl).

Repeat with a [separately trained original engine](2026-12-29-search26-original.jsonl)
as the off arm. All ten runs again matched the same 731,188-node digest.

| Counter per node | Original median | On median | Change | Range of five pairs |
|---|---:|---:|---:|---:|
| User cycles | 8,405.87 | 8,432.86 | +0.32% | −0.30% to +4.35% |
| Instructions | 12,827.43 | 12,829.85 | +0.01885% | +0.018846% to +0.018849% |
| Branch misses | 14.53 | 14.85 | +2.16% | +0.013% to +4.794% |

Only one pair used fewer cycles. Changes are ratios of arm medians.
Individual ranges use the paired ratios. Both series ran with ordinary
desktop activity. Binary layout also differs across builds. These
measurements cannot isolate the cause of the branch misses.

## Equal-time pilots

Each pair plays the same Standard opening twice with reversed colors.
Both sides use the candidate PGO binary. Only the switch differs.
The [plan](../todo/SEARCH-26-adaptive-candidates.md#pilot-plan-before-play)
specifies one thread per engine, 128 MiB, two workers, setup charged,
60 ms reserve, no parallel clock and no budgeted policy cache. Test
0 vs +5 Elo with alpha and beta 0.05, LLR bounds ±2.9444. Both caps are
too small to resolve that difference. Report W/D/L for the enabled side.

| Turn / seed | Pairs | W/D/L | Pentanomial | Elo (approx. 95% interval) | LLR |
|---|---:|---:|---|---:|---:|
| 100 ms / 26029 | 16 | 8/12/12 | 1,6,6,2,1 | −43.7 [−129.1, +41.8] | −0.108 |
| 200 ms / 26030 | 8 | 4/10/2 | 0,2,3,2,1 | +43.7 [−80.0, +167.3] | +0.056 |

Both replays validated all games, with no exclusions, failures, time losses
or turns over the nominal limit. Maximum off/on turn times were 81.0/65.5 ms
and 147.4/146.8 ms respectively. The opening mover played (0,0) in 13/16
off and 11/16 on games at 100 ms. That is consistent with a first-legal
fallback under setup pressure with only 40 ms left after reserve. No
internal timing trace established the cause. The separate 200 ms check
had zero such starts in either arm. The two samples and the six diagnostic
openings have disjoint opening IDs. Keep the results separate.

The [audit](../../scripts/search26/pilot.py) checks immediate wins first
and unique blocks otherwise. At 100 ms, off/on played all 12/8 wins and
191/171 blocks. At 200 ms, they played all 2/4 wins and 123/116 blocks.
At the first differing move of each reversed-color pair, fresh 30,000-node
searches agreed in 16/16 and 8/8 cases, including completed iteration
scores and PVs. This does not explain every later loss. No gain test
passed, no independent review or LTC confirmation took place and the
installed engine and settings stay unchanged.

## Verification and reproduction

From `Rapfi/`, use the frozen working trees at
`1d9f311aef40c392970e9eedb3deffa07042919c` including pre-existing edits.
The local ignored directory `build/search26-20261229` contains source
archives, status, manifests, build logs, release binaries, test binaries,
configs, traces and game records. Models are linked to the original
network directory. The [SHA-256 inventory](2026-12-29-search26-inputs.txt)
lists trials and runtime inputs relative to that directory, then source
files relative to the candidate tree starting at CMakeLists.txt.
The historical games digest is
`9a609587ab28f13ac12e17ad843984a5710b943fff0327c95443861944c5ca01`.

Build each PGO release separately with Clang 21.1.8, O3, ThinLTO and
`-ffp-contract=off`. Use the same private network directory in each copy.
Build tests in the unpatched candidate. Point the test directory's
`pbrain-rapfi` at the candidate release for the protocol tests.

```sh
PGO_NET_DIR=build/yixin-net bash scripts/pgo_build.sh x64-clang-AVX512VNNI
cmake --preset x64-clang-AVX512VNNI -B build/test -DBUILD_TESTS=ON -DENABLE_LTO=OFF
cmake --build build/test --target rapfi_tests
(ulimit -c 0 && build/test/rapfi_tests --check-asserts-live)  # expected abort
build/test/rapfi_tests
ctest --test-dir build/test --output-on-failure
```

The test target had `-UNDEBUG` and the sentinel aborted as expected (134).
The initial red build lacked the new interfaces. Removing just the
expansion call in a private variant reproduced the distant-escape failure.
All 876 C++ tests passed, including 33 new cases, and CTest passed 10/10.

```sh
OUT="$PWD/build/search26-20261229"
MATCH="$PWD/build/momoku100/match"
NET="$OUT/net"
BASE="$OUT/base-engine"
CAND="$OUT/engine"
RUN=$(mktemp -d)
python3 scripts/engine_bench.py verify "$BASE" "$CAND"
bash tests/vcn_measure.sh "$BASE" >"$RUN/base-vcn"
bash tests/vcn_measure.sh "$CAND" >"$RUN/candidate-vcn"
python3 scripts/paired_match.py replay --checker "$OUT/historical-checker" --output "$MATCH"
```

Repeat verify with `NET_DIR` pointing to a private copy with the switch
enabled under `[search]` in config.toml and config_mcts.toml. All ten
checks agreed in both configurations, including MCTS and VC. Classical
BENCH gave 13849671 / b3f429d2, network 3678521 / 6c2f3346. BENCH runs
in an excluded mode. All 24 VCN rows matched apart from time. Off and
on also matched at depth 12 on the first frozen root for Freestyle,
Renju, analysis, YXANALZ, YXVCN 2 and a configured SQUARE2_LINE3 range.

Only in a separate observer copy apply
`patch -p1 < tests/experiments/search26-observe.patch`, configure with
`cmake --preset x64-clang-AVX512VNNI -B build/probe -DENABLE_LTO=OFF`
and run `cmake --build build/probe --target rapfi`. Use the archived
observer below or substitute this build. For off.toml disable
`multi_thread_clock` and `budgeted_policy_cache` in the original Yixin
config. For on.toml add `compact_candidates = true`. The cached pair
retains the original budgeted cache.

```sh
python3 scripts/search26.py "$MATCH" "$OUT/observer" "$NET/on.toml" "$RUN/full" --observe >"$RUN/full.jsonl"
SEARCH26_ACTIVE=1 python3 scripts/search26.py "$MATCH" "$OUT/observer" "$NET/on.toml" "$RUN/active" --observe >"$RUN/active.jsonl"
SEARCH26_ACTIVE=1 python3 scripts/search26.py "$MATCH" "$OUT/observer" "$NET/cached.toml" "$RUN/cache" --observe >"$RUN/cache.jsonl"
python3 scripts/search26/summarize.py "$RUN/full"
python3 scripts/search26/summarize.py "$RUN/full" --limit 80
for mode in active cache; do
    python3 scripts/search26/summarize.py "$RUN/$mode" --active --control "$RUN/full"
done
python3 scripts/search26.py "$MATCH" "$BASE" "$NET/off.toml" "$RUN/control" >"$RUN/control.jsonl"
for mode in off on on2 cached-off cached; do
    python3 scripts/search26.py "$MATCH" "$CAND" "$NET/${mode%2}.toml" "$RUN/$mode" >"$RUN/$mode.jsonl"
done
for mode in full active cache off on on2 cached-off cached; do
    cmp "$RUN/control.jsonl" "$RUN/$mode.jsonl"
done
python3 scripts/search26.py "$MATCH" "$CAND" "$NET/cached.toml" "$RUN/multi" --threads 2
export PYTHONPATH="$PWD/scripts"
taskset -c 2 python3 scripts/search26/worker.py "$MATCH" "$CAND" "$NET/off.toml" "$NET/on.toml"
taskset -c 2 python3 scripts/search26/worker.py "$MATCH" "$CAND" "$NET/off.toml" "$NET/on.toml" --baseline "$BASE"
```

Reproduce each pilot in a new directory. For the second run set
`ms=200`, `seed=26030`, `pairs=8`. For audit alone use the saved
`$OUT/pilot` or `$OUT/pilot200` starting at replay.

```sh
ms=100 seed=26029 pairs=16
trial="$RUN/match-$ms"
python3 scripts/paired_match.py run --checker "$OUT/checker" --output "$trial" \
    --book "$PWD/build/openings/stc_standard.json" --base "$CAND" --candidate "$CAND" \
    --config "$NET/off.toml" --candidate-config "$NET/on.toml" \
    --threads 1 --workers 2 --memory-mb 128 --turn-ms "$ms" --grace-ms 5000 \
    --seed "$seed" --min-pairs "$pairs" --max-pairs "$pairs" \
    --elo0 0 --elo1 5 --alpha 0.05 --beta 0.05
python3 scripts/paired_match.py replay --checker "$OUT/checker" --output "$trial"
python3 scripts/search22/turns.py "$trial" "$ms"
PYTHONPATH=scripts python3 scripts/search26/pilot.py "$trial" "$CAND" "$NET/off.toml" "$NET/on.toml"
```
