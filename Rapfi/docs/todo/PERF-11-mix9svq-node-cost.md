# PERF-11 — Reduce mix9svq accumulator and value head cost

**Status:** done 2026-12-27

**Class:** B (bit-exact evaluator optimization)

[Execution guide](../instruction/PERF-11-mix9svq-node-cost.md) · [PERF-10 measurements](../notes/2026-12-27-perf10-ab-node-cost.md#which-operations-account-for-the-gap)

## Result

[Measurements and replay commands](../notes/2026-12-27-perf11-mix9svq-node-cost.md)
· [Position results](../notes/2026-12-27-perf11-positions.csv)
· [Paired counters](../notes/2026-12-27-perf11-runs.csv)
· [Patches and tools](../../scripts/perf11/)

**Keep the original kernels.** The table gives changes in median worker
cycles per node. A gain requires all five pairs on both sets to use fewer
cycles. No change passed, so there was no combined test.

| Experiment | BENCH | 144 positions | Decision |
|---|---:|---:|---|
| Pair, two independent sums | −1.07%, 5/5 lower | −0.31%, 2/5 lower | Drop, book gain not shown |
| Wide, signed word pairs | +0.15%, 3/5 lower | +0.93%, 0/5 lower | Drop, book and classical regressions |
| Cache, packed comparison | −0.92%, 3/5 lower | −0.09%, 4/5 lower | Drop, gain not shown |

All four builds passed 515/515 tests on AVX-512 with and without VNNI,
501/501 on AVX2 and 515/515 with ASan. Assertions were live. Accumulator,
value and requested policy traces matched byte for byte. Each comparison
passed all ten search checks. All 154 roots and work counts matched.
Sixteen runner tests passed. The release evaluator is unchanged.

The extra Wide variant tests a different reduction after the first
interleaved loop introduced integer spills. Both pool variants and the
cache patch have separate PGO training. Each network BENCH invocation
records both worker and process counters to pair them on the same run.
The baseline caller profile separates group and quadrant starBlock calls.

## Decision

Reduce network alpha-beta search cycles at fixed depth by making each
physical accumulator update and value evaluation cheaper. Keep the search
tree, evaluation requests, weights and output unchanged.

In PERF-10 build C, exclusive samples attributed 3,369 of 7,684 worker
cycles/node to `Accumulator::move` and 1,568 to the value head including
`starBlock`. Together they accounted for about 64% of search worker cycles.
The newer tree called both more often per node. Cost per move was nearly
flat and cost per value call fell. The extra 437 cycles/node across trees
therefore give no estimate of the savings available here.

Try two independent changes in [mix9svqnnue.cpp](../../eval/mix9svqnnue.cpp).

1. **Accumulator first.** Interleave two independent outputs within one
   pooling group to overlap indirect row loads and shorten the running
   sum dependency. Keep the existing versioned rows and constant-time undo.
2. **Value head.** Check whether the nine group lookups materialize the
   same 64 bytes twice. If so, compare the packed input in registers and
   write it once on a miss. Preserve the existing cache hit rule.

Profile the current release before each change. Record the relevant
instructions or samples and skip a proposal if the compiler already does
the work or the cost is negligible. Measure the candidates separately
against one frozen baseline. Retest the combination if both win.

## Tests to write before implementation

| Function or proposed helper | Test cases |
|---|---|
| `Accumulator::move` | `move_emptyAndSingletonGroups_matchOracle`, `move_oddGroupTail_preservesNextGroup`, `move_pairedOutputs_wrapBeforeRelu`, `move_pairSumExceedsInt16_matchesWideSum` |
| `Accumulator::move` with undo | `move_siblingAfterUndo_restoresParentRows`, `move_multiPlyFlush_preservesIntermediateVersions` |
| Group input comparison | `updateGroupInput_firstUse_populatesAllLanes`, `updateGroupInput_equalQuantizedBytes_hits`, `updateGroupInput_oneChangedByteAtEachOffset_misses`, `updateGroupInput_differentBucket_misses` |
| `Accumulator::evaluateValue` | `evaluateValue_mixedGroupHits_matchesUncachedHead`, `evaluateValue_siblingAfterUndo_matchesUncachedHead` |
| `Accumulator::evaluatePolicy` | `evaluatePolicy_afterPairedUpdates_matchesFreshReplay` |
| Additional position runner | `loadPositions_missingOrDuplicateId_rejectsSet`, `comparePositions_changedRootOrNodes_rejectsPair`, `summarizePositions_unequalPositionSizes_usesTotalsAndReportsMedian` |
| `load_positions`, `compare_positions`, `summarize_positions` (Python names for the runner above) | `loadPositions_bookBoundaries_preservesFileOrderAndCoordinates`, `comparePositions_changedRuleMovesDepthOrCounts_rejectsPair`, `summarizePositions_singleOutlier_reportsInfluence` |
| Isolated BENCH driver and diagnostic counters | `readRun_changedOrMissingRecord_rejectsRun`, `readRun_invalidGroupHistogram_rejectsRun`, `readRun_emptyWindow_rejectsRun`. Compare all roots and work counts with the frozen engine. |
| Test fixture for `evaluateGroup` (the group input cases above) | `updateGroupInput_negativeAndSaturatedSums_matchesCrelu`, `evaluateValue_changedHead_refreshesAllGroups`. Use the actual cache branch for hit detection. |
| `read_process`, `position_rows` | `readProcess_partialOrWrongControl_rejectsRun`, `positionRows_swappedOrder_keepsPairsTogether` |
| `star_callers` | `starCallers_otherThreadsAndAmbiguousOffsets_excludesOrLeavesUnassigned` |
| `run_rows` | `runRows_workerSums_countsEveryNodeOnce`, `runRows_wholeProcess_leavesWorkerFieldsEmpty` |
| `compare_mcts` | `compareMcts_timeOnly_acceptsPair`, `compareMcts_missingMoveOrChangedSearch_rejectsPair` |

Use the [accumulator oracle](../../tests/mix9svq_acc_tests.cpp) and
[value tests](../../tests/mix9svq_value_tests.cpp). Map names to the final
helpers and extend this list before writing code. Cover both perspectives,
VQ and dense mappings, the optimized path and the fallback.

## Acceptance

- Require bitwise equality of accumulator state, value and requested policy
  outputs. Pass live-assert tests on AVX-512 VNNI and AVX2, ASan, all ten
  `engine_bench.py verify` cases and per-position search identity.
- Keep a change only when total network AB worker cycles fall in every
  alternating pair (at least five per suite) on both the ten BENCH positions
  and a separate 144-position set. Require no reproducible slowdown in whole-process network AB,
  single-thread MCTS or the classical control. Apply the same rule to the
  final combined build. Report an inconclusive range as “not shown”.
- Publish the baseline, patches, repeatable commands, per-position results
  and keep/drop decisions in a dated note. Keep the original code for
  rejected or inconclusive experiments. A documented negative result is
  useful. Keep diagnostics out of default builds.

Changes to pruning, history, evaluation frequency, policy selection, model
format, accumulator representation and persistent caches are out of scope.
No Elo claim follows from this task.
