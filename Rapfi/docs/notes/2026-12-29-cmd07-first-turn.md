# CMD-07 · Foreground AB turn timing · 2026-12-29

[Task](../todo/CMD-07-first-turn-budget.md) · [Procedure](../instruction/CMD-07-first-turn-budget.md)

## Decision

Keep `charge_setup = true` under `[search.timectl]` opt-in. Omit it on a fresh
process or set it to false to roll back. No weights move to START. The rule can
arrive after START, and the existing worker already checks rule and size before
reusing an evaluator.

The previous worker clock began after board parsing, evaluator construction,
root generation and dispatch. A copied clock could start even later when
SEARCH-25 restored a reported balance. The protocol now passes the monotonic
millisecond reading taken after extracting the BEGIN, TURN or BOARD token.
For BOARD even the wait for DONE counts. The protocol cannot observe time
spent before token receipt or after flushing the reply. The external timer
still runs from immediately before sending BOARD through reading the move.

Only timed foreground AB play with no explicit depth, candidate range, node
limit or VCN uses that origin. Analysis and swap calls supply no play timestamp.
The worker resets the origin for every dispatch including ponder. A reported
bank is still an input to planning. Elapsed time includes setup once, without
changing either cap or applying a second reserve. The local remaining balance
uses the same origin in the completion callback. After trivial replies, database
moves and clock replanning, an expired request takes the first filtered root
and skips PV reporting. Synchronous setup cannot be preempted by this change.

## Reproduction

The private output directory is `Rapfi/build/cmd07`. It holds the dirty baseline
snapshot and candidate engine snapshot, `status`, `revision`, `base.sha`, `cand.sha`,
`compiler`, `cpu`, `net.sha`, `binaries.sha`, build logs, CMake caches, raw JSONL
and validation scripts. HEAD was `1d9f311aef40c392970e9eedb3deffa07042919c`.
Clang 21.1.8, i7-1165G7, Ninja, x64-clang-AVX512VNNI, LTO, separate PGO
cycles trained on built-in and yixin-net BENCH. The final test driver and
reporting scripts were completed separately from the candidate PGO snapshot.
The engine sources match that snapshot. SHA-256 of the two PGO binaries:

- Base `0dadd90a5a76e261b7dd0a549fdcc1a1e5f43433df514131231f4da3b206dd32`
- Candidate `c6dcf73319e63e9078e55fe3e6f736bef5988d9f1a25e7e985fdebc12d73788e`

From Rapfi, after building the two snapshots with
`PGO_NET_DIR=build/yixin-net bash scripts/pgo_build.sh x64-clang-AVX512VNNI`,
set BASE and CAND to their absolute executable paths. Set CFG to a private
copy of build/yixin-net, MATCH to build/momoku100/match, TEST to rapfi_tests
and OUT to a fresh output directory. Use the separate timing patch only in
a diagnostic copy (apply `patch -p1 < tests/experiments/cmd07-timing.patch`,
configure the same preset with LTO off and no PGO, set TRACE to that executable).

```sh
sed '/^\[search.timectl\]/a charge_setup=true' "$CFG/config.toml" > "$CFG/charged.toml"
python3 scripts/first_turn.py "$MATCH"
NET_DIR="$CFG" BENCH_DIR="$OUT/verify" python3 scripts/engine_bench.py verify "$BASE" "$CAND"
bash tests/vcn_measure.sh "$BASE" > "$OUT/base-vcn.txt"
bash tests/vcn_measure.sh "$CAND" > "$OUT/cand-vcn.txt"
python3 scripts/first_turn.py "$MATCH" --engine "$BASE" --config "$CFG/config.toml" --workers 4 > "$OUT/base.jsonl"
python3 scripts/first_turn.py "$MATCH" --engine "$CAND" --config "$CFG/charged.toml" --workers 4 > "$OUT/cand.jsonl"
for cfg in config charged; do
  python3 scripts/first_turn.py "$MATCH" --engine "$TRACE" --config "$CFG/$cfg.toml" --warm --rules standard freestyle renju --limit 2 > "$OUT/diag-$cfg.jsonl"
done
```

## Evidence

The historical plan (seed 100, 50 pairs) and book hashes matched the logs.
Selecting each engine's first turn by actual opening parity gives 76/100
Rapfi replies above 1,000 ms and zero past the extra 5,000 ms grace. The other
engine had zero strict misses. Those logs cannot separate loading from polling.

The old PGO binary still searched 67 ms (depth 17) after a 250 ms BOARD stall
on a 100 ms turn. The new protocol test checks for one unscored legal reply.
A fake 80 ms of setup leaves 890 ms under a 1,000 ms cap with 30 ms reserved.
The fake clock also exercises a copied SEARCH-25 plan and an interrupted load.

### Diagnostic phase breakdown

Each cell shows off / on, two legs per rule and condition. Times are median ms,
except for the maximum (also nearest-rank p95 at n=2). This separate diagnostic
uses the current budgeted policy cache setting. The probes feed the historical
positions to all rules for timing only. The warm input is the next historical
position for that color, so continuation is possible only if the move matches.
Both Renju weight filenames appeared on each cold start. No warm row reloaded.

| Rule | State | Setup | Search | Completed depth | External | Max | Strict misses |
|---|---|---:|---:|---:|---:|---:|---:|
| Standard | cold | 39 / 28 | 970 / 943.5 | 21 / 21 | 1010.1 / 973.1 | 1025.3 / 973.8 | 1 / 0 |
| Standard | warm | 0 / 0 | 970 / 972 | 21.5 / 20.5 | 971.3 / 973.4 | 971.4 / 973.6 | 0 / 0 |
| Freestyle | cold | 28 / 23 | 936 / 931.5 | 21.5 / 21 | 964.9 / 955.9 | 997.1 / 973.0 | 0 / 0 |
| Freestyle | warm | 0 / 0.5 | 970.5 / 971 | 21.5 / 22 | 971.7 / 972.3 | 972.4 / 972.6 | 0 / 0 |
| Renju | cold | 36 / 38.5 | 971 / 933 | 19 / 19 | 1008.0 / 971.9 | 1010.2 / 972.3 | 2 / 0 |
| Renju | warm | 0 / 0 | 970.5 / 970 | 20 / 18.5 | 971.6 / 971.1 | 972.4 / 971.1 | 0 / 0 |

All three diagnostic misses were cold. Standard used 54 ms setting up, 970
searching and 1.259 external residual. Renju used 38 + 971 + 1.190 and
34 + 971 + 0.820 ms. On those three turns parsing and output each measured
0 ms at millisecond resolution. All three entered search with zero elapsed.
With charging, elapsed at search entry equalled setup on all 12 rows. No
setup alone exhausted 970 ms. The residual includes pipe transport, scheduling
and clock rounding. The trace cannot isolate scheduler delay within a phase.
The 250 ms sender stall is independently infeasible under a 100 ms cap.

### Fixed work

`engine_bench.py verify` returned `identical`. Built-in 13849671 / b3f429d2,
network 3678521 / 6c2f3346, both MCTS edge cuts for each rule and both VCN
goldens matched. All 24 VCN measurement rows agreed on score, depth, nodes
and move. The raw diff includes elapsed time. The test target used -UNDEBUG
and the isolated assertion sentinel aborted as expected.

### Standard confirmation

Each fresh run replayed all 100 recorded inputs up to the candidate's first
turn. One process per leg, four workers, one engine thread, 128 MiB, 1,000 ms.
The original plan used the file now named config_ab.toml (SHA-256 starts
13618384). The current config.toml differs by enabling budgeted_policy_cache.
Both arms used the same setting within each trial. All five model hashes match
the plan. For the historical config, repeat the two release commands with
config_ab.toml and a copy called charged_ab.toml containing charge_setup=true.
The paired referee did not adjudicate these independent latency probes.

| Config | Arm | Median ms | p95 ms | Max ms | Misses | Median load ms | Median depth | Median startup + move ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Original log | historical Rapfi | 1015.584 | 1055.673 | 1122.237 | 76 | — | — | — |
| Historical config | fresh base | 1019.991 | 1050.884 | 1064.508 | 84 | 49 | 18 | 1296.177 |
| Historical config | charged | 972.486 | 976.687 | 978.297 | 0 | 44.5 | 18 | 1223.389 |
| Budgeted cache | fresh base | 1015.030 | 1033.430 | 1056.055 | 82 | 42 | 18 | 1170.727 |
| Budgeted cache | charged | 973.013 | 975.844 | 981.089 | 0 | 46 | 18 | 1148.037 |

No startup or protocol failures. The historical-config base reported enough
search plus weight loading to exceed 1,000 ms in 79 of 84 misses. The other
five crossed the boundary with remaining overhead (at most 4.28 ms beyond
reported search and load across this arm). The slowest base reply, pair 15
black, took 93 ms loading and 970 ms on the worker clock. The slowest charged
reply, pair 16 black, included 50 ms loading in 977 ms on the worker clock,
plus 1.297 ms outside it. With the budgeted cache the corresponding slowest
rows were pair 7 black (83 + 970 + 3.055 ms) and pair 26 black (980 ms
including 48 ms loading, plus 1.089 ms). Polling and final reporting can
overshoot the internal 970 ms cap. The reserve absorbed that overrun in
this sample. The four raw rows are in `{base,cand}{-ab,}-slowest.txt` under
the private output directory. Runs were sequential by arm. Startup and
scheduler variation limit causal comparisons of small time differences.

### Held-out pilot procedure

Use the unchanged scripts/paired_match.py runner and the archived
`pilot-checker` (SHA-256 starts a9eb8f19). Seed 707 selects
ltc-standard-0484-opengen-9ply, outside the historical 50 pairs. Repeat with
one_pass_block, increment_plan and half_ply all true in both configs, in a
fresh directory. The candidate differs in charge_setup and the engine patch.

```sh
python3 scripts/paired_match.py run --checker "$TEST" --output "$RUN" \
  --book build/openings/ltc_standard.json --base "$BASE" --candidate "$CAND" \
  --config "$CFG/config_ab.toml" --candidate-config "$CFG/charged_ab.toml" \
  --threads 1 --workers 1 --memory-mb 128 --clock-ms 10000 --inc-ms 100 \
  --grace-ms 0 --seed 707 --min-pairs 1 --max-pairs 1 --elo0 0 --elo1 10 \
  --alpha 0.05 --beta 0.05
python3 scripts/paired_match.py replay --checker "$TEST" --output "$RUN"
```

Both pairs drew both legs at 225 plies. No time loss, startup failure or
exclusion occurred. Both saved reports were identical to replay. Candidate
first replies took 815.961 ms as black and 974.471 ms as white with SEARCH-25
off, then 732.916 and 819.284 ms with all three switches enabled. The raw
plans and games live in `paired707ab_ab` and `paired707ab-plan`. Four games
on one held-out opening do not establish strength non-regression. A powered
paired trial with an agreed non-regression margin is still needed before
changing the default. No preloading change was tested.

## Review files

The isolated diff against the dirty baseline is `build/cmd07/cmd07.patch`.
`final-files.sha` records the final changed files, including the extra tests
added after freezing the PGO engines. The trial uses command/gomocup.cpp,
config.cpp, search/searchconfig.h, search/searchengine.{cpp,h},
search/timecontrol.{cpp,h} and search/ab/search.cpp. Test and measurement
changes are in tests/game_clock_tests.cpp, tests/analyzeMoves_tests.cpp,
tests/test_first_turn.py, tests/experiments/cmd07-timing.patch,
scripts/first_turn.py and CMakeLists.txt.

Final CTest run passed 8/8 groups, including 806/806 C++ cases and all ten
first-turn Python tests. The test build used the candidate PGO executable for
protocol integration. The final checker hash is in `finaltest.sha`.
