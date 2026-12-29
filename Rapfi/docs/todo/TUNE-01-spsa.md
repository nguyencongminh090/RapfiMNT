# TUNE-01 — Pilot rule-specific SPSA tuning

**Status:** done 2026-12-27 · candidate favored in LTC, defaults unchanged

**Class:** B (offline search parameter experiments)

**Suggested Codex effort** · High

[Execution guide](../instruction/TUNE-01-spsa.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Decision

Pilot simultaneous perturbation stochastic approximation (SPSA) on a small
set of Rapfi search parameters. Test whether adjusting interacting values
together yields a measurable strength gain within a declared game budget.
Start with one rule, evaluator and time control. Keep separate settings and
results for every additional combination.

Extract the seeded perturbation, bounded rounding and update steps from
Momoku’s `cmd_spsa`. Adapt them to a Rapfi parameter manifest and add
resumable checkpoints. Share the match runner with TEST-02.

Use [TEST-01](TEST-01-opening-books.md) for disjoint opening sets and
[TEST-02](TEST-02-paired-sprt.md) for paired games and independent validation.
Wait for a stable search baseline. Leave shipping defaults unchanged during
the pilot.

## Tests to write before implementation

| Proposed function | Test cases |
|---|---|
| `loadParameters` | `loadParameters_invalidRange_rejectsSpec`, `loadParameters_wrongRule_rejectsGroup`, `loadParameters_currentValues_reproducesBaseline` |
| `perturb` | `perturb_sameSeed_repeatsSigns`, `perturb_nearBound_respectsLimits`, `perturb_integerRounding_detectsCollapsedPair` |
| `updateParameters` | `updateParameters_knownOutcome_movesInExpectedDirection`, `updateParameters_drawnPair_keepsCenter`, `updateParameters_invalidPair_skipsUpdate` |
| Optimizer parity | `updateParameters_pinnedSeedAndOutcomes_matchesMomokuStep` |
| `resumeRun` | `resumeRun_interruptedBatch_matchesUninterruptedRun`, `resumeRun_fractionalCenter_preservesPrecision`, `resumeRun_changedManifest_refusesResume` |
| `makeValidationRun` | `makeValidationRun_tuningOpening_rejectsOverlap`, `makeValidationRun_frozenCandidate_preservesSettings` |

Added 2026-12-27 before implementation. C++ cases in `tests/ab_tuning_tests.cpp`, Python cases in
`tests/test_spsa.py`. “ON” needs a build with `AB_TUNING=ON`, “OFF” a normal build.

| Function | Test cases |
|---|---|
| `policyReduction`, `policyPruningScore` (both builds) | `policyReduction_defaults_matchesFrozenTables`, `policyPruningScore_defaults_matchesFrozenTables` |
| `setTuningValue` (ON) | `setTuningValue_eachParameter_changesOnlyItsFunctionAndRule`, `setTuningValue_rangeLimits_accepted`, `setTuningValue_outOfRange_rejectsAndKeepsValue`, `setTuningValue_unknownName_rejects` |
| `describeTuning` (ON) | `describeTuning_defaults_reportsEveryRuleAndParameter`, `describeTuning_changedValue_reportsLiveValue` |
| `readSearch` (ON) | `readSearch_tuningTable_appliesToNamedRule`, `readSearch_invalidTuning_rejectsWholeConfig` |
| `readSearch` (OFF) | `readSearch_tuningTableInNormalBuild_rejectsConfig` |
| `check_effective` | `checkEffective_normalBuild_refuses`, `checkEffective_tuningBuild_reportsVector`, `checkEffective_differentValue_refuses` |
| `tuned_config` | `tunedConfig_vector_appendsOneTable`, `tunedConfig_existingTable_refuses` |
| `run_pilot` | `runPilot_failedPair_retriesSameOpeningAndChargesBudget`, `runPilot_budgetExhausted_stopsWithoutUpdate`, `runPilot_quadraticObjective_movesTowardOptimum`, `runPilot_changedEngineCopy_refuses` |
| `resume` | `resumeRun_tornLastRecord_replaysOnlyThatSlot`, `resumeRun_checkpointAheadOfLog_refuses`, `resumeRun_completedRun_playsNothing` |
| `replay_run` | `replayRun_loggedOutcomes_rebuildsVector`, `replayRun_editedResult_rejects`, `replayRun_editedVector_rejects` |
| `makeValidationRun` | `makeValidationRun_unfinishedPilot_refuses`, `makeValidationRun_candidateEqualsBaseline_refuses` |

Added after the implementation, following a final review (2026-12-27):

| Function | Test cases |
|---|---|
| `tuningRule` (ON) | `tuningRule_configNames_mapsToRules`, `tuningRule_unknownName_rejects` |
| `sweep`, `search_summary` (ON) | `sweep_smallBooks_reportsNodesAndLeavesOtherRulesUnchanged` |

## Completion criteria

- Publish a parameter manifest, baseline revision, seed, game and compute
  budget, update schedule and replayable pilot command. Reproduce the same
  final vector from logged outcomes after an interrupted run.
- Check default settings against all ten search comparisons. Verify every
  exposed parameter reaches its intended branch and tuning is opt-in.
- Freeze one candidate before independent, clocked LTC validation. Record
  the rule, evaluator, cost, effect estimate, pair counts and stopping
  decision. Any proposal to ship new defaults requires a separate review.

## Implementation · 2026-12-27

- CMake option `AB_TUNING` (default OFF). ON turns four policy parameters per rule into runtime
  values in `SearchConfig::abTuning`, set by `[search.ab_tuning.<rule>]`. The config holds integers.
  The two depths are hundredths and converted once by division, so 360 gives exactly `3.60f`.
  An unknown rule or key, a value that is no integer, or one outside 0–1000 rejects the whole
  config. A normal build rejects the table too. `YXTUNING` (ON only) prints the live values.
- [`scripts/spsa.py`](../../scripts/spsa.py) (`sweep`, `plan`, `run`, `replay`, `validate`) and
  [`scripts/spsa_params.json`](../../scripts/spsa_params.json). `perturb`, `sample_openings` and
  `update_parameters` adapted from `cmd_spsa` in mglyn/momoku
  `ec762459468a8b76e6039a806317c781e4e791c3`, group selection tests adapted from
  `tests/test_match_integrity.py`. GPL-3.0-only notices kept.
- `tests/spsa_parity.json` holds 14 updates of the unmodified pinned `cmd_spsa` with a scripted
  W/D/L sequence, including clamped, drawn and fractional centers. Regenerate it with
  `python3 tests/make_spsa_parity.py ../../momoku > tests/spsa_parity.json`. Signs, vectors,
  openings and the full-precision center match exactly.
- The log is the only source of state. `run` rebuilds the center and the generator from it, then
  compares with `checkpoint.json`, so an update cannot be applied twice.

### Parameters

Group `policy`, Freestyle, mix9svq, one thread, clock or fixed nodes. `c = max(1, step / k^0.101)`.
The gain is `lr * step * ((A + 1) / (A + k))^0.602` with `A = max(10, updates / 10)`. Values are
rounded to the nearest integer, ties to even, after clamping to the range.

| Name in config | Table in `parameter.h` | Unit | Default | Range | Step |
|---|---|---|---:|---:|---:|
| `policy_reduction_scale` | `PolicyReductionScale` | 0.01 plies per 0.1 policy score | 360 | 180–540 | 50 |
| `policy_reduction_bias` | `PolicyReductionBias` | 0.01 plies | 253 | 120–400 | 40 |
| `policy_prune_bias` | `PPBias` | move score | 372 | 200–540 | 40 |
| `policy_prune_scale` | `PPScale` | move score per ply | 48 | 10–100 | 10 |

Razor and futility were left out: Freestyle razor and no-TT values of 11 to 16 give steps of only a
few units, and `razor_tests.cpp` fixes hand-worked boundaries of the razor tables.

Sweep at fixed depth 16, one thread, first 48 STC openings per rule, one parameter moved by one
step. Nodes in % of the default (2,442,330). In Standard and Renju 0 of 48 searches changed for all
eight vectors.

| Parameter | − step | + step | Searches changed | Best moves changed (− / +) |
|---|---:|---:|---:|---:|
| `policy_reduction_scale` | −11.60 | +6.57 | 48/48 both | 6 / 9 |
| `policy_reduction_bias` | +0.28 | −21.68 | 48/48 both | 8 / 10 |
| `policy_prune_bias` | +10.40 | −5.13 | 48/48 both | 9 / 7 |
| `policy_prune_scale` | −17.54 | −12.25 | 48/48 both | 3 / 8 |

## Protocol frozen before play · 2026-12-27

The user set no game budget. The budget below is this task's own choice.

- **Baseline.** Commit `d0bb6a0` plus uncommitted work (PERF-09, TT-01, TT-02, SEARCH-21, CMD-04,
  EVAL-06), so the commit alone does not identify it. The source archive, tracked diff and
  untracked files are in `build/tune01/baseline/`. Baseline engine SHA-256
  `0d8d3dcff27ea9335ae9fe189d180e59c0c49e1b8a0869b9a8a4b2843b195778`.
- **Players.** Both sides use one `AB_TUNING=ON` engine in STC and LTC, SHA-256
  `c13524b7fe3aacf695d4481ed03daf44a22566473e6bcaf3c95dc6d28d04ee98`, checker
  `723bbce5107a1f5d01ae0734249c7ffde76347de53087f8fa70b0faa92ea634c` (`build/tune01/frozen/`).
  Clang 21.1.8, preset `x64-clang-AVX512VNNI`, no PGO or LTO. Only the config differs.
- **STC tuning.** `stc_freestyle` (2048 openings), 50 ms per turn (20 ms search after the 30 ms
  reserve), 5000 ms external grace, 128 MiB, draw ply 225, 4 workers. Seed 31001, 320 updates of 8
  pairs, lr 0.5. A failed pair is replayed on the same opening. Every started pair counts toward a
  hard cap of 2720 attempts. Smoke runs on other seeds cost 1.27 s per pair, so about 55 minutes.
- **Interruption.** Kill the run once with SIGKILL after update 160 and resume it.
- **Candidate.** The rounded final center, not the best-looking iterate. If it equals the default
  vector, report that and skip LTC.
- **LTC validation.** `ltc_freestyle` (1024 openings, no canonical position shared with the STC
  book), 150 ms per turn (120 ms search), same other settings, seed 31002. TEST-02 SPRT, H0 = 0,
  H1 = +25 Elo, α = β = .05, minimum 32 and maximum 600 pairs, about 9.2 s per pair, at most about
  95 minutes. LTC results are not used for anything but this decision.
- **Invalid LTC run.** One failed leg voids a TEST-02 run. Then allow one new run, seed 31003, on
  the LTC openings not yet played, never pooled, and only within the total time cap.
- **Time.** Stop all play at 3.5 hours. No protocol change after the first scored game.

**What this can show.** Simulated from the pair spread in SEARCH-21 (score SD 0.25 to 0.30), the
SPRT ends before 600 pairs in about 84 to 90% of runs if the true gain is 0, 72 to 85% if it is +25
and 63 to 80% if it is +12.5. At a true gain of +10 it accepts H1 in only about 23% and H0 in about 50%.
H0 therefore does not exclude a gain near +10 Elo. In a simulated tuning run without any gradient,
the noise alone moves the center by about 0.4 steps per parameter. The final vector may be mostly noise.
Whatever the result, shipping defaults stay unchanged.

## Run log

- 2026-12-27 00:33: STC started. From about 00:42 at the latest, two other sessions of the user loaded
  the same 8 logical CPUs heavily. The run was neither stopped nor changed.
- 2026-12-27 00:55: LTC will start only when the machine is quiet, on request. This moves the start time.
  Candidate rule, seed, clock, bounds, pair cap and the 3.5 hour play limit stay as frozen.
- 2026-12-27 01:03: planned SIGKILL inside update 161. Resumed after update 160. Four started pairs
  were lost and replayed on the same openings.
- 2026-12-27 01:32: STC complete. **Candidate frozen before any LTC game: `290, 296, 375, 60`**
  (`policy_reduction_scale`, `policy_reduction_bias`, `policy_prune_bias`, `policy_prune_scale`),
  default `360, 253, 372, 48`.
- 2026-12-27 01:35: LTC started after five samples over two minutes showed 92 to 99% idle CPU.
- **Correction to the frozen text, written during LTC.** “Without any gradient … about 0.4 steps” is
  wrong. That simulation pulled the center back to the default with a quadratic loss. With no
  gradient at all, 300 simulated runs of this plan move a parameter by 0.87 steps (root mean square).
  This changes how to read the STC movement, not the protocol.

## STC pilot result · 2026-12-27

320 updates, 2560 valid pairs, 2564 of 2720 attempts, no failed game. 58.5 minutes, 1.37 s per pair
against 1.27 s in the smoke run. Plus against minus W/D/L 2148/821/2151, LL LD split WD WW
416/323/1077/336/408, pair score SD 0.311.

| After update | scale | bias | prune bias | prune scale |
|---:|---:|---:|---:|---:|
| 0 | 360 | 253 | 372 | 48 |
| 40 | 335.1 | 267.6 | 384.3 | 56.6 |
| 80 | 324.4 | 276.4 | 376.4 | 61.1 |
| 160 | 314.9 | 295.0 | 375.3 | 59.4 |
| 240 | 304.2 | 293.2 | 376.3 | 56.8 |
| 320 | 290.278 | 295.796 | 375.448 | 60.326 |
| Moved, in steps | −1.39 | +1.07 | +0.09 | +1.23 |
| Null runs that move as far | 13% | 24% | 90% | 15% |

- **The movement is not distinguishable from noise.** 22% of the simulated runs without any gradient
  end at least as far from the default over all four parameters. The candidate is a vector to
  test, not a found optimum.
- **Limitation: external load.** Other sessions kept the 1-minute load average at 34 to 61 in most samples from
  00:43 (first sample) to 00:58, and at 13 to 29 around 00:59 to 01:00. It was at most 10 from
  01:01 on (`build/tune01/load.log`, which starts 9 minutes after the run). This covers roughly updates 50 to 145. Median turn times stayed at
  21.9 to 23.2 ms, the 90th percentile rose from 27 to 31 ms, and both sides had the same distribution in
  every block. The game log holds no depth or node counts, so a loss of nodes per turn is likely but not
  measured. The run was kept.
- `replay` rejudged all 5120 games and rebuilt the same vector from the log. The log at the moment of
  the SIGKILL is an exact prefix of the final log, and no pair was scored twice.
- The same kill test at 5000 fixed nodes (6 updates of 8 pairs, killed after 19 pairs) ended with the
  same games, trajectory and full-precision center as a run that was never stopped.

## Independent LTC validation · 2026-12-27

Candidate `290, 296, 375, 60` against the defaults. Freestyle, mix9svq, 1 thread, 150 ms per turn,
seed 31002, SPRT [0, +25] with α = β = .05, bounds ±2.944.

| Pairs | W/D/L | LL LD split WD WW | Score | Elo ± err95 | LLR | Decision |
|---:|---:|---|---:|---:|---:|---|
| 369 | 261/269/208 | 25 81 130 82 51 | 53.59% | +25.0 ± 19.9 | +3.047 | **H1** |

- Stopped at the first crossing, pair 369 of at most 600. Pairs 370 to 372 were in flight and are kept
  apart. No failure or exclusion. 56.8 minutes, 9.2 s per pair. Replay gives the same report.
- **How to read it.** The candidate was better than the defaults under these conditions. The size is
  uncertain: a test that stops on a crossing overstates the gain on average, and in the simulation a
  true gain of +10 Elo also ended in H1 in about 23% of runs. H1 is not a proof of +25 Elo.
- The STC movement alone did not stand out from noise. Only this match supports the vector.
- External load was light: 57 samples, 1-minute load average 5.2 on average and 8.6 at most,
  including the four engines of the match. Turn times were equal for both sides (median 121.7 and 121.8 ms,
  maximum 457 and 418 ms).
- **Not tested:** Standard, Renju, classical evaluation, more threads, longer clocks, UHO books, a PGO build.

**Shipping defaults are unchanged.** New Freestyle defaults need their own review. A useful basis
would be a second match with a new seed at a longer clock, with several threads, and the ten search
checks with new reference values.

## Verification · 2026-12-27

| Check | Result |
|---|---|
| `engine_bench.py verify`, baseline vs default build | 10/10 identical, `13847260 / faff749a`, `3640842 / d0c6a886` |
| The same, baseline vs `AB_TUNING=ON` at defaults | 10/10 identical |
| ON build with all 12 keys written at their defaults | equal to the baseline on 10/10 apart from paths |
| `search.cpp.o`, default build vs baseline | byte-identical |
| C++ tests, asserts live | OFF 500/500, ON 509/509 |
| CTest (C++, books, matches, SPSA) | OFF 4/4, ON 4/4. 33 SPSA cases, of which 2 (OFF) or 1 (ON) need the other build |
| Source of the played engine | clean ON build in a new directory gives the same engine SHA-256 |

Evidence is in `build/tune01/` (untracked, and `build/` gets cleaned). To repeat:

```sh
T=build/tune01
python3 scripts/engine_bench.py verify $T/baseline/engine $T/off/pbrain-rapfi
python3 scripts/engine_bench.py verify $T/baseline/engine $T/on/pbrain-rapfi
python3 scripts/spsa.py replay --output $T/stc --checker $T/frozen/checker
python3 scripts/paired_match.py replay --output $T/ltc/match --checker $T/frozen/checker
```

## Deviations

- A failed pair is replayed and charged to a hard cap, where Momoku aborts. No game failed.
- Momoku's one-unit fallback for equal plus and minus values is an error here.
- `updateParameters_invalidPair_skipsUpdate` is a guard in the function. The runner never applies an
  incomplete batch.
- The LTC start waited for a quiet machine. STC ran partly under heavy load (see above).
- One statement in the frozen protocol about noise was wrong (see the run log).
