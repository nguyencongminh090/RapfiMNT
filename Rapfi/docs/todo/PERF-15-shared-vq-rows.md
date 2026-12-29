# PERF-15 — Skip redundant Mix9SVQ updates when line shapes share a row

**Status:** done 2026-12-28 · Closed at acceptance item 1, evaluator unchanged

**Class:** B · Bit-exact evaluator optimization

[Execution guide](../instruction/PERF-15-shared-vq-rows.md) · [Measurement rules](../process/measurement.md)

## Decision

Keep the integrated PERF-13 evaluator. On real weights, 33,142 / 85,538,160
BENCH points and 45,303 / 194,586,699 book points shared a row. A generous
model estimates 0.0042% of BENCH process cycles and 0.0026% of book worker
cycles before charging for the check. No candidate or paired timing was
warranted. [Counts, profile, assumptions and reproduction](../notes/2026-12-28-perf15-shared-vq-rows.md).

The isolated AVX-512 VNNI diagnostic passed 710/710 tests with live asserts,
including the three row-count tests. Both Python readers passed 25/25.
All 154 roots agreed in both optimized profiles. Built-in BENCH returned
`13849671 / b3f429d2`, network `3678521 / 6c2f3346` and book
`7866727 / bb5a3c68`. The candidate-only checks below were not run.

## Original question

Do enough off-center line updates select the same VQ row before and after a
move to justify skipping their arithmetic? Measure this on the integrated
PERF-13 engine before building a candidate. The estimate must account for work
that remains on a hit.

[PERF-14](../notes/2026-12-28-perf14-local.md#speed-check) reduced branch
misses by 3.47% without a demonstrated cycle gain. Leave alignment alone.
[PERF-11](../notes/2026-12-27-perf11-mix9svq-node-cost.md#what-the-release-actually-does)
attributed 13.67% of worker samples to shape lookup, prefetch and off-center
map updates and 6.44% to convolution scatter. Only part of that work can be
skipped. Recheck the profile on the current build.

## Hypothesis and scope

In [`Accumulator::move`](../../eval/mix9svqnnue.cpp), each off-center point
replaces one directional feature row. If both shapes resolve to the same
row in the same codebook, the old and new feature sums are identical.
Their direct contribution and all nine convolution differences are zero.
Test one change in the VQ path. Copy the old sum into the new version and
skip this point's arithmetic and scatter. The extra comparison, branch
and copy may cost more than they save.

- Always update the shape and publish the new inner row. A later move can
  distinguish two shapes that currently share a row.
- Keep the center, dense mapping, output plan, pooling and scratch clearing
  unchanged. Other points can contribute to the same convolution output.
- Preserve intermediate versions, constant-time undo, the evaluator queue,
  policy cache, network files, search tree and move order.

## Tests to write before implementation

| Function or fixture | Required cases |
|---|---|
| Diagnostic counts | `countRows_centerExcluded_countsOnlyLinePoints`, `countRows_mixedRows_reconcilesPerRoot`, `countRows_denseMapping_countsNoVqSkips` |
| `Accumulator::move<VQMapping>` | `move_sharedRowThenDivergence_usesUpdatedShape`, `move_sharedRow_copiesAllSumChannels`, `move_sharedAndChangedNeighbors_preservesOverlappingScatter`, `move_allOffCenterRowsShared_updatesCenter` |
| Version and scratch lifetime | `move_cornerUndoSibling_matchesFreshReplay`, `move_multiPlyFlushThenRewind_matchesEveryVersion` |
| Evaluator reads | `evaluateValue_sharedRows_matchesBothPerspectives`, `evaluatePolicy_sharedRowsAfterPass_matchesRequestedScores` |
| Measurement reader, if added | `readRows_missingRoot_rejectsRun`, `readRows_skipsExceedEqualRows_rejectsRun`, `readRows_zeroPoints_reportsUnavailableRate` |
| Diagnostic reader and export | `readRows_mixedDistances_preservesBothSides`, `readRows_inconsistentPointTotal_rejectsRun`, `readRows_wrongSideOrDistance_rejectsRun`, `readRows_nonzeroBaselineSkips_rejectsRun`, `readRows_missingCacheHits_rejectsRun` |
| PERF-11 reader with explicit signatures | `read_run_currentSignature_acceptsOnlyExpectedTree` |

Extend the list for any new helper before coding. Reuse the
[scalar oracle and shared-row fixture](../../tests/mix9svq_acc_tests.cpp).
Prove the shortcut ran with test-only counters. Existing output parity alone
also passes on the baseline.

## Acceptance

1. Publish the diagnostic counts and a cost estimate for both suites. If
   the measured opportunity is too small to justify a candidate, close with
   the evidence and retain the baseline.
2. A candidate must match the oracle, all ten search checks, all 154 roots
   and all 24 VCN rows. Run live-assert AVX2 and AVX-512 VNNI suites and ASan.
3. Require at least 1% fewer whole-process network BENCH cycles by ratio
   of medians, with all five alternating pairs lower. Also require lower
   total worker cycles in every pair on the 144-position book. Reject a
   repeatable slowdown in classical BENCH or Standard one-thread MCTS.
4. Archive the raw counts, paired ranges, per-rule results and decision in
   a dated note. Keep the original evaluator if the evidence is inconclusive.
   No playing-strength claim.
