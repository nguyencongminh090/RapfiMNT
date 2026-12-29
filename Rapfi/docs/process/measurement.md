# Measurement: identity, speed, strength

Detail for [`../../CLAUDE.md`](../../CLAUDE.md). Read it before you run a benchmark, a golden
comparison or self-play, and before you explain a surprising result. Each rule comes from a wrong or
wasted measurement in this repo; the source is linked.

Tool for identity and speed: [`scripts/engine_bench.py`](../../scripts/engine_bench.py) (usage at the
top of the file).

## 1. Which check covers which code

With the built-in and network configs `BENCH` runs alpha-beta only. An unchanged `BENCH` says nothing about `search/mcts/`.

| Changed code | Required identity check |
|---|---|
| Alpha-beta, move ordering, classical eval, board | built-in `BENCH` |
| NN evaluator (`eval/mix9svq*`, `eval/simd/`) | network `BENCH` + MCTS goldens |
| `search/mcts/`, policy path | MCTS goldens (both edge-cut settings, all three rules) |
| VCN | `vc3-std`, `vc2-std` goldens + `tests/vcn_measure.sh` |
| Shared code (`Board`, `movepick`, `movesort.h`, hash, memory) | all of the above |
| `game/wincheck.h` | all of the above + [`scripts/search22`](../notes/2026-12-28-search22-five-ply-wins.md#reproduce). All ten cases stayed the same while 5 of 160 Renju searches changed |

Reference values are in [change-process.md](change-process.md) "Regression baselines".

```
scripts/engine_bench.py verify <base-bin> <new-bin>            # all cases
scripts/engine_bench.py verify <base-bin> <new-bin> std-099    # selected cases
```

- Goldens are 1 thread with a fixed node count. With 2 or more threads the search is not
  deterministic, so a difference there is not a regression signal.
- Root prints triggered by time differ between two runs of the same binary (SEARCH-13). The script
  prints by node count only.
- Identical output on every suite is an empirical result, not a proof
  ([PERF-05/06 note](../notes/2026-12-17-perf05-perf06-results.md) section 4.3).

## 2. Driving the engine

- **Which config is loaded:** the engine reads `config.toml` from the working directory or from its
  own folder. A binary run from `build/yixin-net` uses the network config; copy it to an empty
  directory for the built-in `BENCH`.
- **Wait for the `x,y` move line before you send `END`.** `END` in a static pipe aborts the search
  after about 100 nodes.
- **Do not run `BENCH` with `config_mcts.toml`.** It did not finish in 15 minutes.
- **Coordinates:** the GUI config has `coord_conversion_mode = "flipY_X"`; use `"none"` for piskvork
  coordinates, self-play and scripts.
- **Memory:** always send `INFO MAX_MEMORY` in an MCTS experiment. Without it `default_tt_size_kb`
  (32 MB in the shipped configs) is also the MCTS graph limit.
- **Memory and threads:** with `budgeted_policy_cache` every worker reserves memory before the hash
  table gets any. In Standard 15×15, 64 MiB leaves a 1 KiB table from four threads on, and 128 MiB
  leaves 6 MiB with eight ([SEARCH-28](../notes/2026-12-29-search28-multithread-clock.md#the-64-mib-limit-removes-the-hash-table)).
  Give parallel runs enough memory and write down the table size.

### Before you explain an MCTS result

Check the graph budget first. When the budget is reached the search changes character: the node rate
jumps (seen: 0.4M to 13M nodes/s), proofs never finish, and one root move can take all visits. Since
SEARCH-16 the search reclaims nodes instead (`mcts_reclaim_target_percent = 50`; `0` restores the closed
graph), but a full budget still loses information. This was the real cause twice, after another cause had been written down
([fix-log](../fix-log.md), SEARCH-13 and VCN-04). Repeat the run with a larger `MAX_MEMORY`; if the
result changes, the budget is the cause.

## 3. Speed

```
scripts/engine_bench.py ab <base-bin> <new-bin> <label> classical:5 mix:5 mcts1t:5
```

1. **Same build kind.** PGO against PGO, same preset, profile regenerated from the exact sources.
   Building only one side with PGO measures the profile, not the change.
2. **Confirm the binary is new.** `ninja a b` aborts when one target does not exist in that build
   directory and leaves the old engine in place (PERF-02). Check the modification time, or that the
   instruction count moved.
3. **Idle machine.** Another session may be building or measuring in this folder: check
   `ps`. The same binary against itself read +10 % `cycles:u` during a parallel build, while
   `instructions:u` read 0.00 %.
4. **Interleaved pairs with swapped order, in one session.** Do not compare or multiply figures from
   different sessions: the same build read 44.8G and 51.8G cycles on one day.
5. **Report** the ratio of medians, the pair range and the number of pairs, for `cycles:u`,
   `instructions:u` and `branch-misses:u`. If the pair range contains 0, write "not shown".
   4-thread MCTS spread from -35 % to +4 %, so use 1 thread to decide.
6. **NPS on this laptop falls about 33 % after 10 to 25 s** (24 W power limit, see
   [notes.md](../notes/notes.md)). Compare NPS only over the same time window and power limit:
   `cat /sys/class/powercap/intel-rapl:0/constraint_*_power_limit_uw`.
7. **Release check:** compare network `BENCH` with the installed release, not only the built-in one.
   A profile trained without `PGO_NET_DIR` made the network 6 to 11 % slower while built-in rose 23 %.
8. **MCTS-only functions are not in the PGO training** (it runs `BENCH`), so they are optimised as
   cold code. Keep this in mind when an MCTS change shows no gain.
9. **Label cycles per node by scope.** For AB, `engine_bench.py ab` counts the entire
   process, including Move Bench. The reported nodes and NPS cover only Search Bench.
   Report both signatures, total cycles, search time and node counts when trees differ.
   Measure the search interval separately before attributing a gap to a search operation.
   The caller can load weights and generate root moves inside `startThinking`.
   Record the worker separately when excluding that setup. The
   [PERF-10 harness](../notes/2026-12-27-perf10-ab-node-cost.md#reproduction-and-checks)
   measures the caller and worker over the same interval and filters cycle samples by both
   worker TID and timestamps. See the [PERF-09 example](../notes/2026-12-26-perf09-node-cost.md).
10. **A branch-miss gap of up to about 5% between two builds can be code placement alone.** Six
    layouts of identical search code ranged from 64.3 to 67.3 M misses, and no difference in cycles
    was shown ([PERF-14](../notes/2026-12-28-perf14-branch-misses.md)). Before you explain such a gap, run
    `PERF14_DIR=build/<task> scripts/perf14/pad.py BUILD_DIR 1 2 3 4`. It relinks that build with 16 to
    64 bytes of padding and checks that only addresses changed. Measure those layouts in the same
    session. A later source edit may move the code again.
11. **Check the specific loop before recommending alignment.** Relinking moves many functions
    together. Record the loop's first and last byte offsets, verify the jump and its target in
    disassembly, and compare placements with other branches fixed when possible. In the
    [PERF-14 follow-up](../notes/2026-12-28-perf14-local.md), offset 7 recovered the low miss
    count on the i7-1165G7. Process misses fell 3.47%, but only three of five pairs used fewer
    cycles. Use the paired cycle results to decide whether to ship a change.

## 4. Strength (self-play)

Use the [paired match and replay commands](../instruction/TEST-02-paired-sprt.md#run-and-replay)
with a predeclared clock, hypotheses and pair cap. Budget for first-move network loading,
especially both Renju weights. At 100 ms per turn a grace of 250 ms failed after 101 pairs
([SEARCH-22](../todo/SEARCH-22-false-five-ply-wins.md#strength)). Use 5,000 ms and report the slow turns with
`scripts/search22/turns.py`. Retain failed runs and their logs separately.

Needed when search output changes. Not needed when output is identical.

To tune several search parameters together, use [`scripts/spsa.py`](../instruction/TUNE-01-spsa.md#commands)
with an `AB_TUNING=ON` build. Log the machine load during clocked runs: the game log has no node counts.

- **Openings:** `pbrain-rapfi opengen`, or the user's balanced list. Each opening is played with both
  colours. Depth-filtered random openings were badly balanced.
- **Sample size:** 62 games swing by about +-55 Elo and 120 games by about +-24 Elo (one standard
  error). Do not report a gain or a loss from such a run; use SPRT or several rounds.
- **Match the conditions to the claim.** Rule, threads, time and memory change the answer: SEARCH-05
  tied at 1 thread / 2 s (0.51) and scored 0.81 at 4 threads and 0.95 at 8 s, where the old default
  probably ran out of memory.
- **Threads and clocks:** with as many search threads as logical CPUs the main thread, which checks the
  clock, can wait more than 50 ms for a CPU on a desktop. A 30 ms reserve does not cover that
  ([SEARCH-28](../notes/2026-12-29-search28-multithread-clock.md#low-balances)).
- **Time forfeits:** the engine sometimes does not answer `START` (open, cause unknown). Exclude the
  whole pair and report how many were excluded.
- State what was not tested (rules, threads, time control).

## 5. Harness hygiene

- **Reusable scripts go in `scripts/` or `tests/` and are committed.** `build/` is not tracked and is
  cleaned: the harness directories of PERF-03/04, SEARCH-08 to SEARCH-16, VCN-03/04 and CMD-01 are
  gone, so those runs cannot be repeated. Only outputs belong in `build/`; the numbers that matter go
  into the todo file.
- **Stop processes by PID.** `pkill -f <pattern>` also matches your own shell. Stop only what you
  started.
- **Long runs:** write a marker file at the end, and check `uptime` before you reason about elapsed
  time; the machine may have been off.
- For a suspected race, trace the code first, then write a test that forces the order. That found
  CMD-01 without the planned 4 to 6 hour stress run.
