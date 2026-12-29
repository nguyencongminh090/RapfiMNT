# PERF-14 — Locate the extra branch misses after PERF-13

**Status:** done 2026-12-28, diagnosed, no engine change

**Class:** B (bit-identical search and evaluation)

[Findings](../notes/2026-12-28-perf14-branch-misses.md) · [Execution guide](../instruction/PERF-14-branch-misses.md) · [PERF-13 results](PERF-13-policy-score-cache.md#final-integration-and-independent-confirmation)

## Result (2026-12-28)

**Code placement causes the extra misses, not the policy cache. Integrated PERF-13 stays as it is.**

- **Same session, same code.** `final` has 2.30 M [+0.99, +2.59] more worker misses than `large`
  with the cache on and 1.93 M [+1.28, +2.55] more with it off (ten pairs each). Turning the
  cache on or off inside one binary shows no change in misses.
- **One branch.** The exit test of the pooling loop in `Accumulator::move<VQMapping>` has
  +2.19 ± 0.05 M of the sampled gap of +2.39 ± 0.13 M.
- **Reproduced by moving the code.** The prediction below held. Four relinked layouts of `final`
  were measured with `large` and `final`. Misses are low when the loop starts on a 64-byte boundary
  (`large`, N = 3) and about 2.5 M higher at the three other offsets. Identical code spans 64.3 to 67.3 M.
- **Estimated cost.** About 70 M cycles, 0.24% of a BENCH, at the average price of 30 cycles per miss. Sampled
  cycles in that loop show no difference (+52 ± 37 M and −19 ± 38 M). The gate is 290 M.
- **[Follow-up](../notes/2026-12-28-perf14-local.md).** Moving only the loop from offset 16 to 7
  reduced process misses by 3.47% across five pairs, lower in all five. Exact 64-byte alignment
  was unnecessary here. In a separate test, sampled loop misses rose by 1.50 M from offset 10
  to 11 as the loop's final byte entered a third 64-byte line.
- **Decision.** Keep integrated PERF-13. Process cycles changed by +0.16% [−1.28%, +2.42%],
  lower in three of five pairs. The diagnostic copies failed the 1% speed gate.
- **Side result.** Cache on against off saves 552 ± 77 M cycles (2.0%) over six layouts by medians of
  four rounds, lower in all six. By means it is 521 ± 231 M, lower in five.

Not identified: why the predictor does worse at the other offsets. The
[findings](../notes/2026-12-28-perf14-branch-misses.md) hold the tables, limits and commands.

### Deviations from the guide

- **Step 1, order.** The hit and probe diagnostic ran after the main counter session, not first.
- **Step 5, fresh profile.** No new PGO build was made. The four PERF-13 builds already come from four
  separate profiles (SHA-256 07347ec68c44, 49d5cd343093, ac25b2184d25, de839104a3df), and their misses
  follow the loop offset. The experimental and integrated binaries were both available.
- **Step 3, window.** `scripts/perf10/window.h` was not compiled into `benchmark.cpp`. That edit would move
  code, which is the thing under test. A preloaded shim reads per-thread counters at BENCH's own
  clock calls in unmodified binaries.
- **Step 2, bypass.** The main "off" state refuses the cache's allocation through the same shim, because
  `large` ignores `MAX_MEMORY` in BENCH. The capped command ran as an additional arm.
- **A discarded start.** The first run of the `cost` session was rejected by the coverage check: its
  counter group did not fit beside an outer `perf stat`. That one run was deleted. All 222
  completed runs are in the CSV.
- **Tests after code.** The cases for `mask`, `compare`, `estimates`, `difference`, `merge` and
  three of the four for `parseSample` were written after their functions. They were run once
  against stubs, where all of them fail. All other cases failed before their code existed.

### Checks

| Check | Result |
|---|---|
| `scripts/perf14/test_analysis.py` | 48/48 |
| BENCH signatures | 222/222 original and 26/26 follow-up runs matched `3678521 / 6c2f3346` |
| Hits / probes on ten roots | 105,627 / 343,687, and no probes when capped |
| Relink without padding | same SHA-256 as `final.bin` |
| Repeat with plain `perf stat`, no shim, 16 runs | `final` − `large` +2.37 M misses [+1.73, +3.09] |
| C++ suites, ten identity checks, 24 VCN rows, PGO pairs | not run, no engine change |

## Decision before the diagnosis

Find where the additional branch mispredictions occur and whether avoiding them
reduces network alpha-beta cycles. Keep integrated PERF-13 as the baseline.
Profile before choosing a code change. If the cost cannot be isolated or a
candidate fails the speed check, publish the measurements and keep the baseline.

Both PERF-13 builds used 16,384 entries and searched the same network tree.
Each row compares its build with the uncached reference in its own session.

| Five paired runs | Cycles | Instructions | Branch misses |
|---|---:|---:|---:|
| [Experiment](../notes/2026-12-28-perf13-runs.csv) | −2.17% | −2.35% | +0.15% [−0.31, +0.69] |
| [Integrated](../notes/2026-12-28-perf13-confirm.csv) | −1.77% | −2.35% | +3.39% [+2.92, +3.98] |

The confirmation medians differ by 2,285,734 misses across the entire process.
The diagnostic counted 343,687 policy probes. Even one misprediction on every
hit-or-miss decision would explain only a fraction of the difference. Check
other branches, deferred evaluation work and code layout. The 3.39% figure
is a relative change in the miss count. The original runs did not count branches.

## Tests to specify before implementation

| Potential change | Required cases |
|---|---|
| Counter analysis, if added | `summarize_zeroBranches_rateUnavailable`, `summarize_missingCounter_rejectsPair`, `summarize_swappedOrder_pairsByRound`, `summarize_rangeCrossesZero_changeNotShown` |
| Worker attribution, if added | `attribute_sameTimeOtherThread_excludesCaller`, `attribute_workerOutsideSearch_excludesSetup`, `attribute_unknownAddress_keepsUnattributedSamples` |
| `MainPolicyCache::lookup` or `store`, if implicated | `lookup_alternatingHitAndReplacement_returnsOnlyCurrentScores`, `lookup_equalCountChangedLastRow_misses` |
| `MovePicker::generateEvaluatorMain` or `generateMainBatches`, if implicated | `generateEvaluatorMain_sparseSecondWindow_matchesUncachedOrder`, `generateEvaluatorMain_tiedScoresAfterHit_preservesLazyTail` |

Helpers for the diagnosis scripts (`scripts/perf14/`), listed 2026-12-28 before coding

| Function | Required cases |
|---|---|
| Search windows from the shim's clock log | `windows_evaluatorClockCall_pairsBenchmarkCalls`, `windows_moveBenchCalls_ignored`, `windows_printedTimeDiffers_rejectsRun`, `windows_missingCall_rejectsRun` |
| `perf stat` parsing | `parseStat_fullCoverage_readsCounts`, `parseStat_multiplexed_rejectsRun`, `parseStat_notCounted_rejectsRun` |
| Site mapping between the two builds | `mapSite_shiftedRange_removesShift`, `mapSite_outsideRange_unchanged` |
| `perf script` lines | `parseSample_mainBinary_relativeAddress`, `parseSample_library_nameAndOffset`, `parseSample_unknownMapping_noSite`, `parseSample_vdsoCopy_stableName` |
| Events per pass and their error | `estimates_twoPasses_perPassAndError`, `difference_siteOnlyInOne_keepsSign`, `merge_twoDifferences_meanAndError` |
| Folding of macro-fused compare and jump | `fold_compareBeforeJump_usesJumpAddress`, `fold_jumpItself_unchanged`, `fold_noConditionalJumpNext_unchanged` |
| Code comparison of two builds | `mask_targetsAndHashes_keepsSymbolOffset`, `compare_movedCode_countsShift`, `compare_changedOperand_listsFunction` |
| Check of a relinked layout | `problems_onlyShiftedCode_none`, `problems_changedFunction_reported`, `problems_unevenShift_reported`, `problems_movedData_reported` |
| Spread between layouts and between runs | `spread_runNoiseOnly_noLayoutComponent`, `spread_layoutOffset_exceedsNoise`, `spread_roundDrift_removed`, `spread_missingRun_rejected` |
| Cache effect averaged over layouts | `averageEffect_oppositeLayouts_cancel`, `averageEffect_sameEffect_noSpread` |
| Difference of two groups of passes | `contrast_spreadPasses_errorFromSpread`, `contrast_singlePass_rejected` |
| Direction of a missed branch from branch records | `direction_ownBranchFlagged_taken`, `direction_ownBranchPredicted_notTaken`, `direction_otherBranchOnTop_notTaken`, `direction_noRecord_unknown` |
| Cache switch (`LD_PRELOAD` shim) | `shim_switchOff_refusesOnlyCacheSize`, `shim_switchOn_passesThrough`, `shim_clockCall_logsMainThreadCounters` |

Extend this list for the functions identified by the profile before editing
them. Write failing tests first. Reuse the [PERF-13 cases](../../tests/policy_cache_tests.cpp)
for collisions, eligibility, rescoring, TT moves, allocation fallback and queued updates.

## Prediction for the relinked layouts

Written 2026-12-28T15:01, before any layout was measured. `scripts/perf14/pad.py N` relinks the integrated
build with 16 x N bytes of NOPs ahead of its hot code. In the sampled runs one branch carries the
gap: the back edge of the pooling loop in `Accumulator::move<VQMapping>` (`eval/mix9svqnnue.cpp`,
`for (int i = start; i < end; ++i)`). The table gives the offset of the loop head in its 64-byte line.

| Build | large | final | N = 1 | N = 2 | N = 3 | N = 4 |
|---|---:|---:|---:|---:|---:|---:|
| Offset | 0 | 16 | 32 | 48 | 0 | 16 |

- If this offset decides the count, N = 3 has about as many worker misses as `large`, N = 4 about as
  many as `final` (2 M more), with the cache on and off. N = 1 is at least as high as `final`,
  because PERF-13's 1,024-entry build had offset 32 and 70.5 M misses. No prediction for N = 2.
- If N = 3 does not match `large`, the offset does not explain the gap. Then the result is
  "depends on the layout, mechanism not identified".
- Cycles: no layout differs from another by more than runs of one layout do.

## Completion criteria

- Record the scope, raw counters, per-site evidence and uncertainty. Distinguish
  reproducible changes from differences between builds. An inconclusive diagnosis
  is a valid result.
- Preserve the exact identity checks, 13 MiB total entry budget, TT size,
  MAX_MEMORY bypass, per-root lifetime, evaluator queue and move order.
  Changes to board representation or position identity require separate class A work.
- For an engine change, run the assertion-enabled AVX2 and AVX-512 VNNI suites,
  all ten identity checks and all 24 VCN rows. Check both active and bypassed paths.
- Use PERF-13's acceptance rule against **integrated PERF-13**. Require at least
  1% fewer network BENCH cycles by ratio of medians and fewer cycles in all five
  interleaved pairs. Report branch counts, misses, instructions and control runs.
  A lower miss count alone does not qualify. Make no strength claim.
