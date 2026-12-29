# RapfiMNT work after the Momoku comparison

2026-12-28 · Start in `Rapfi/`. Use the [task index](../../TODO.md) and [guide index](../../instruction.md).
These are assignments for future sessions. Effort is a suggested reasoning level. Use the highest available setting for Max or XHigh.

| Order | Task | Implementation | Independent review | First deliverable |
|---|---|---|---|---|
| P0 | [SEARCH-22](../todo/SEARCH-22-false-five-ply-wins.md) · [guide](SEARCH-22-false-five-ply-wins.md) | Claude Opus Max | Codex High | Repair the proof and retain the 2,628 verified wins. |
| P0 | [CMD-07](../todo/CMD-07-first-turn-budget.md) · [guide](CMD-07-first-turn-budget.md) | Claude Opus High | Codex High | Measure cold starts and enforce one deadline across setup and search. |
| P1 | [TEST-05](../todo/TEST-05-momoku-replay.md) · [guide](TEST-05-momoku-replay.md) | Claude Opus High | Codex Medium | Build reproducible positions and measure forced blocks and candidate coverage. |
| P1 | [SEARCH-25](../todo/SEARCH-25-game-clock.md) · [guide](SEARCH-25-game-clock.md) | Claude Opus High | Codex High | Resume validation of existing switches and keep pilot results separate. |
| P1 | [SEARCH-28](../todo/SEARCH-28-multithread-game-clock.md) · [guide](SEARCH-28-multithread-game-clock.md) | Claude Opus Max | Codex XHigh | Extend SEARCH-25 to parallel Standard play and verify the eight-thread Yixin case. |
| P1 | [SEARCH-26](../todo/SEARCH-26-adaptive-candidates.md) · [guide](SEARCH-26-adaptive-candidates.md) | Claude Opus Max | Codex XHigh | Measure missed cutoffs and widen losing lines before deciding. |
| P1 | [SEARCH-27](../todo/SEARCH-27-policy-lmr.md) · [guide](SEARCH-27-policy-lmr.md) | Claude Opus Max | Codex XHigh | Isolate the cap from base LMR, history and policy pruning. |
| P2 | [PERF-17](../todo/PERF-17-budgeted-policy-cache.md) · [guide](PERF-17-budgeted-policy-cache.md) | Codex XHigh | Claude Opus Max | Compare equal TT and equal total budgets separately. |
| P2 | [EVAL-07](../todo/EVAL-07-lazy-eval.md) · [guide](EVAL-07-lazy-eval.md) | Claude Opus High | Codex High | Measure window disagreement before testing a margin change. |
| P3 | [PERF-18](../todo/PERF-18-mix9svq-profile.md) · [guide](PERF-18-mix9svq-profile.md) | Codex XHigh | Claude Opus High | Use current profiles to select or reject one SIMD experiment. |

## Use the remaining Codex time

P0–P3 express project priority. Schedule scarce Codex time by specialization and readiness.

1. **Codex XHigh · PERF-17 first.** Start with the memory planner, byte accounting, allocation boundaries and failure tests in isolation. Document the interface Opus needs for protocol integration. Leave performance conclusions pending until matched TT and total-budget trials can run on an idle host.
2. **Codex XHigh · PERF-18 when profiling is feasible.** While the host is occupied, inspect existing profiles and rejected experiments only. Once idle, use a fresh profile to select at most one kernel. If the search baseline changes, reconfirm on the new baseline before acceptance.
3. **Codex XHigh · SEARCH-26 after the scalar reference.** Opus owns eligibility, tactical exceptions, widening and a scalar reference. Codex owns any SIMD implementation, cache-mask alignment and measurements of cycles per node. Opus reviews the optimized path against the frozen scalar fixtures. Keep the scalar variant available for review.
4. **Opus owns routine validation.** Run replay, regression and long paired matches from frozen manifests. Reserve Codex review time for specific failures, arithmetic boundaries and performance-sensitive changes. Queue other reviews with exact reproducers for the next session. Record pending checks before moving on.

## Start one assignment

**Prompt for Claude Opus**

> Take SEARCH-22 first. Read CLAUDE.md, the assigned task, its execution guide and this handoff. Check the live status. Reproduce the counterexamples, fix the independent oracle and show the red tests before changing quickWinCheck. Work on this task only. Return the smallest reviewable change with failing and passing evidence, unresolved claims and exact validation commands. Leave unrelated work and the live match untouched.

**Prompt for Codex**

> Take PERF-17 first in a separate source copy. Read the task and guide. Trace MAX_MEMORY, HASH_SIZE, TT rounding and cache allocation across workers. Start with failing boundary tests and a pure memory planner. Leave cache admission off by default. Hand off a byte-level accounting example, the smallest reproducible test and the A/B/C measurement plan. While a match is active, limit work to source and offline fixtures. Do not start a long match.

For later sessions replace the ID and goal with the assigned row. Consult the latest status before resuming. The reviewer independently reproduces the highest-risk case and reports findings against the exact source manifest. The implementer owns fixes and index updates. Keep one writer per file.

## Sequence and shared files

1. SEARCH-22 and CMD-07 can be developed in isolated copies. TEST-05 can use completed logs independently. Do not compete for CPU with any live test. Never edit its binaries, configs, logs, plans or build directories.
2. SEARCH-22 already has [fixtures and an oracle procedure](SEARCH-22-false-five-ply-wins.md#oracle-and-differential-checks). Resolve terminal draws and no-legal-reply semantics explicitly. Require the four-corner retention case, post-attack counter checks and restoration after probes. Codex should check both the positive and negative examples independently.
3. SEARCH-25 already has [four implemented slices](../todo/SEARCH-25-game-clock.md#implementation-and-provenance). Check for newer results before resuming. Reproduce the matching frozen baseline first. Its one-pass replay and pilots do not establish Elo. Follow [the existing acceptance plan](SEARCH-25-game-clock.md#planning-a-separate-acceptance-run), including 14+0, 10+0.1 and 60+0.6. If CMD-07 changes timing, rebase both arms onto the same timing code and repeat affected checks. Do not mix old and new clock data.
4. Run SEARCH-28 from the frozen SEARCH-25 implementation before SEARCH-26. Keep the single-thread reference and the multi-thread trials separate. Hold setup charging and memory policy fixed. Disable the parallel clock experiment for unrelated candidate and LMR trials.
5. Freeze a common corrected baseline. Use TEST-05 positions for SEARCH-26 and SEARCH-27 diagnostics. Test each independently against that baseline. Serialize changes to `search/ab/search.cpp`, `searchconfig.h`, `config.cpp` and `movepick.*`. Keep candidate selection fixed in LMR tests. Test a combination only after both individual decisions.
6. PERF-17 shares cache masks with SEARCH-26 and protocol lifecycle with CMD-07. Add a combined correctness check after isolated trials. EVAL-07 uses the same frozen positions. Refresh the profile for PERF-18 after accepted changes. No experiment changes another task's control.

## Freeze and validate

- Read [change process](../process/change-process.md), [unit tests](../process/unit-tests.md), [measurement](../process/measurement.md) and [fix log](../fix-log.md). Record `git status --short` and the revision. Preserve tracked edits and untracked inputs in a private source snapshot excluding build outputs. Record file hashes, compiler, flags, private configs, model hashes, seeds and hardware. A clean HEAD can omit the actual baseline.
- Before code, add tests for each additional function to the task. Reproduce a failure or a missing behavior. For representation changes, complete the class A design and derived-state audit first. Respect the [Momoku reuse instructions](../notes/2026-12-26-momoku-reuse.md). Pin sibling `../../momoku` at `ec762459468a8b76e6039a806317c781e4e791c3` for comparisons. Keep the checkout read-only.
- In each private copy use [the project build procedure](../../CLAUDE.md). Register new C++ test files in `TEST_DRIVER_SOURCES`. Verify `-UNDEBUG` on `rapfi_tests` and the expected assertion failure of `--check-asserts-live` in isolation. Run targeted tests and CTest. Include applicable Python tests. Build fresh matching PGO binaries with the same networks. Never train or time a diagnostic build as the release.
- Use absolute paths below. Run in a private copy with the matching `build/yixin-net`. Record exit status and investigate each changed row. An opt-in branch must be exercised explicitly with its private config as well as tested with defaults off.

```sh
ctest --test-dir "$TEST_BUILD" --output-on-failure
python3 scripts/engine_bench.py verify "$BASE" "$CAND"
bash tests/vcn_measure.sh "$BASE" > "$OUT/base-vcn.txt"
bash tests/vcn_measure.sh "$CAND" > "$OUT/cand-vcn.txt"
diff -u "$OUT/base-vcn.txt" "$OUT/cand-vcn.txt"
```

Require all ten comparisons and VCN checks to agree on unaffected paths. Report changed nodes, moves, scores, PV and first cause on intentional changes. Never update goldens to hide a difference. Run off-path controls for MCTS, VCN, classical, analysis and all rules. Verify deterministic search with one thread. Check lifecycle, memory and legal replies separately with multiple threads.

## Decide whether to keep a change

Use [TEST-02](TEST-02-paired-sprt.md#run-and-replay) and [TEST-04](TEST-04-game-clock-matches.md) for paired self-play. Freeze the rule, opening IDs, seed, workers, threads, exact time mode, grace, reserve, effective TT/cache, models, primary hypothesis, stopping rule and pair cap before the first game. Use valid independent held-out openings for confirmation. Remove overlapping histories and their color-swapped partners from selection data. Keep prior Momoku games for diagnosis.

For new strength experiments the proposed starting design is one thread, Standard 15×15, 128 MiB, 1,000 ms per turn on STC openings. Confirm on disjoint LTC openings at the target clock. Test other rules separately before enabling them. Use the existing SEARCH-25 design for its clock hypotheses. Choose and log a meaningful Elo alternative and a feasible cap before play. A suggested gain test is H0 = 0, H1 = +5 Elo with alpha and beta 0.05. For non-regression declare a tolerated loss versus parity. Estimate power from paired variance before committing compute. Limit selection to one primary candidate per fresh confirmation set or account for multiple tests.

Require valid replay, complete color pairs, no time losses and no unexplained regressions. Report W/D/L, pentanomial, Elo interval, LLR and decision per rule. No boundary at the cap means inconclusive. A tiny pilot, speedup, fixed-node result or favorable individual opening cannot justify a default change. Keep separate defaults until the task's evidence supports promotion. Record a rejection even if a prototype is discarded.

## Run a paired comparison

Use a fresh directory under the private output root. Set the variables from the frozen plan. Both arms here are RapfiMNT builds. Use the same executable twice for a configuration-only comparison. Verify the selected switch actually changes the targeted path using diagnostic counters first.

```bash
set -eu
run="$OUT/paired-$ID-$SEED"
test ! -e "$run"
python3 scripts/paired_match.py run \
  --checker "$CHECKER" --output "$run" --book "$BOOK" \
  --base "$BASE" --candidate "$CAND" --config "$BASE_CFG" --candidate-config "$CAND_CFG" \
  --threads 1 --workers 1 --memory-mb 128 --turn-ms 1000 --grace-ms "$GRACE" \
  --seed "$SEED" --min-pairs "$MIN_PAIRS" --max-pairs "$MAX_PAIRS" \
  --elo0 "$H0" --elo1 "$H1" --alpha 0.05 --beta 0.05
python3 scripts/paired_match.py replay --checker "$CHECKER" --output "$run"
```

For 10+0.1 replace the turn and grace options with `--clock-ms 10000 --inc-ms 100 --grace-ms 0`. For 60+0.6 use `--clock-ms 60000 --inc-ms 600 --grace-ms 0 --timeout-ms 120000`. The watchdog must exceed the legal deadline. Log invalid attempts in their original directories. If the command fails, inspect the saved artifacts before retrying under a new run ID. For a fixed-node diagnostic use `--nodes` instead of a time mode. A replay checks saved outcomes and scoring. It does not rerun time-limited engine decisions.

## Return to the reviewer

Supply the task ID, exact baseline and candidate manifests, changed paths, commands, before/after outputs, test and benchmark results, failed cases, limitations and rollback switch or isolated patch. Put reproducible scripts in `scripts/` or `tests/` and durable findings under `docs/notes/`. Leave unfinished tasks active with the next missing check. Follow [tracking rules](../process/tracking-files.md) for closure. Do not commit or push without a separate request.
