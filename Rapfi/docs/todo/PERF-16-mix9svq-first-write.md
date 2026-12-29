# PERF-16 — Remove per-output scratch clears in Mix9SVQ

**Status:** done 2026-12-28 · Rejected after the full trial

**Class:** B · Bit-exact evaluator optimization

[Execution guide](../instruction/PERF-16-mix9svq-first-write.md) · [Measurement rules](../process/measurement.md)

## Decision

Retain PERF-13 with zero-on-consume scratch. The isolated scatter and pool
ran faster with first-write dispatch. In the full engine the network process
used 0.87% more cycles by ratio of medians, and book workers used 1.52%
more. Only one pair out of five was lower on each. Standard single-thread
MCTS slowed by 2.47% with all five pairs higher. No strength claim.

The [experiment and tests](../../tests/experiments/perf16-first-write.patch)
remain isolated. After screening two implementations, the full candidate
encoded the nine-bit mask as a byte indexing 18 patterns. This kept the
change record at 24 bytes and added 40 bytes per plan. The process harness
included the fourth event in its original invocation. The tests extended
the existing accumulator driver. No shipping build or search setting changed.

Live assertions passed 719/719 AVX-512 VNNI, 705/705 AVX2 and 719/719 ASan.
All ten search checks, 154 roots and 24 VCN rows matched. See the
[measurements, disassembly and reproduction](../notes/2026-12-28-perf16-first-write.md).

## Original question

Can the first contribution to each convolution output overwrite its old
scratch value cheaply enough to eliminate the zero store after pooling?
Keep the integrated PERF-13 evaluator unless the candidate passes both
correctness and speed checks.

The [PERF-15 profile](../notes/2026-12-28-perf15-shared-vq-rows.md#what-a-match-could-save)
puts pooling **including** clearing at 19.75% of BENCH worker cycles and
19.60% on the book. The cost of clearing alone is unknown. The current
[EVAL-03 implementation](EVAL-03-mix9svq-inplace-accumulator-overlay.md#implementation-and-deviations-from-the-plan)
already avoids clearing a rectangle. It zeroes one 64-byte scratch row
per playable output as it consumes it.

## Proposed change

Use the existing geometry in [`MovePlan`](../../eval/mix9svqnnue.cpp) to mark
the first input that writes each padded scratch slot. The first contribution
initializes all channels, even when the delta is zero. Subsequent contributors
add as today. The output pass can then leave the scratch row dirty.

This could remove a store per playable output and a load and add per first
write. Reading the masks, selecting the operation and increasing the plan
size may erase the saving. Measure scatter and pooling together.

An initial geometry check over all 225 centers on 15×15 counted 60,705
spatial contributions, 22,937 first writes including the padded border
and 20,329 playable outputs. These counts weight each center equally.
Measure actual search frequencies before projecting a cycle saving.

Keep the input order, clipped output lists, nine group boundaries, versioned
rows, constant-time undo, weight layout and search behavior unchanged.
Exclude global alignment changes, new VQ equality checks and modifications
to Mix10 or the policy cache.

## Tests to write before implementation

| Function or fixture | Required cases |
|---|---|
| `MovePlan::MovePlan` | `movePlan_allSquaresAndSizes_firstWriterMatchesOracle`, `movePlan_clippedRays_coversPaddedCorners`, `movePlan_overlappingInputs_assignsOneFirstWriterPerSlot` |
| `Accumulator::move` and scatter | `move_poisonedScratch_matchesCleanReplay`, `move_zeroFirstDelta_overwritesStaleChannels`, `move_multipleContributors_preservesSeparateRounding`, `move_wrappingDelta_wrapsBeforeRelu` |
| Version and scratch lifetime | `move_undoThenOverlappingSibling_matchesOracle`, `move_clearThenDifferentCenter_matchesFreshState`, `move_multiPlyFlushThenRewind_preservesEveryVersion` |
| Evaluator reads | `evaluateValue_dirtyScratch_matchesBothPerspectives`, `evaluatePolicy_passAndSibling_matchesRequestedScores` |
| Diagnostics, if added | `countWrites_borderExcludedFromClears_countsAllFirstWrites`, `countWrites_incompletePlan_rejectsTotals` |
| Worker histogram | `countCenters_flushAndUndo_countsPhysicalMovesOnly`, `countCenters_otherSize_keepsBucketsSeparate` |
| Screen reader | `readCenters_missingOrWrongSize_rejectsRun`, `readCenters_wrongMoveTotal_rejectsRun`, `readCenters_knownRoot_matchesReference` |
| Standalone cost screen | `scatter_dirtyAndZero_matchesClean`, `scatter_missingBit_detectsPoison`, `pool_groupSums_matchBaseline`, `movePlan_wrongBit_failsOracle` |
| Replay reader | `readReplay_completePairs_sumsByRule`, `readReplay_missingOrDuplicateRoot_rejectsPairs`, `readReplay_zeroCycles_rejectsPairs` |
| Process counters | `readStat_fullCoverage_returnsAllEvents`, `readStat_partialOrMissing_rejectsRun` |
| Plan loader | `load_allPlans_matchesFrozenGroupsAndOrder` |

Add cases for any additional helpers before coding. Use the
[scalar oracle](../../tests/mix9svq_acc_tests.cpp) and a test-only way to
fill scratch with known nonzero values. Confirm the poison case exposes
a stale read and a deliberately wrong mask fails the geometry check.

## Acceptance

- Publish the geometry, measured workload counts, disassembly and cost
  estimate. If handling first writes already consumes the plausible saving,
  document the evidence and stop at the screen.
- For a candidate, require bit-exact state, value and requested policy
  scores. Pass live-assert AVX-512 VNNI and AVX2 tests, ASan, ten search
  identity checks, all 154 roots and 24 VCN rows excluding elapsed time.
- Require at least 1% fewer whole-process network BENCH cycles by ratio of
  medians and fewer cycles in all five alternating pairs. Require lower
  total worker cycles in all five book pairs. Reject a repeatable slowdown
  in classical BENCH or Standard single-thread MCTS.
- Record the raw runs, per-rule results, plan memory cost and keep/drop
  decision in a dated note. Retain the baseline for an inconclusive result.
  No strength claim.
