# PERF-18 — Profile the remaining Mix9SVQ cost

**Status:** done · 2026-12-29 · P3

**Class:** B

**Implementation** · Codex XHigh

**Review** · Claude Opus High

[Execution guide](../instruction/PERF-18-mix9svq-profile.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Result

[Rejected the sparse VNNI experiment](../notes/2026-12-29-perf18-mix9svq-profile.md).
Network BENCH cycles +0.085% (2/5 lower), book worker cycles −0.545%
(5/5 lower). All 154 roots matched. Keep the evaluator unchanged.
The candidate and tests remain in [scripts/perf18](../../scripts/perf18/).

## Decision and scope

Refresh a profile after search changes settle. Select at most one remaining Mix9SVQ kernel with a quantified end-to-end opportunity. Keep model format and evaluator semantics bit-exact. Closing with a measured rejection is useful if prior bottlenecks have disappeared.

## Tests to write before implementation

Proposed helper names can change. Update this list before adding or renaming functions.

| Function | Named cases |
|---|---|
| `aggregate_samples` | `aggregate_samples_callerVsWorker_separated`, `aggregate_samples_outsideWindow_excluded`, `aggregate_samples_emptySample_noEstimate`, `aggregate_samples_overlappingWindows_rejected`, `aggregate_samples_exclusiveLeaves_conserveSamples` |
| `estimate_savings` | `estimate_savings_measuredShare_boundsGain`, `estimate_savings_noSamples_unknown`, `estimate_savings_invalidInputs_rejected` |
| `read_counts` | `read_counts_completeRoot_reconcilesCache`, `read_counts_impossibleWork_rejected`, `read_counts_missingCache_rejected` |
| `summarize_pairs` | `summarize_pairs_swappedOrder_preservesSign`, `summarize_pairs_missingOrDuplicateTrial_rejected` |
| `process_metrics` | `process_metrics_fullCoverage_readsGroup`, `process_metrics_incompleteOrMultiplexed_rejected` |
| Diagnostic copy only | `lookup_hitAndMiss_countsCandidates`, `starBlock_oneNonzeroBytePerPacket_countsZeros`, `evaluateValue_repeatedInput_countsOnlyMissesAndQuads` |
| Diagnostic worker calls | `evaluatePolicy_twoPendingMoves_countsOnlyRequestedCells` covers `Accumulator::move` and `Accumulator::evaluatePolicy` |
| `evaluateValue` | `evaluateValue_edgeAndCenter_matchesScalar`, `evaluateValue_undoSibling_identical`, `evaluateValue_extremeWeights_exact` |
| `evaluatePolicy` | `evaluatePolicy_sparseTail_matchesScalar`, `evaluatePolicy_bothPerspectives_exact`, `evaluatePolicy_emptyMask_safe` |

## Acceptance

Before coding a kernel, add its exact function names and failing tests here. Require scalar agreement, exact search identity and a repeatable full-search speed benefit on the affected hardware. Reject placement-only gains and workloads that repeatedly regress. Archive negative results and leave the evaluator unchanged on failure.

## Profile plan, before collection

Use the PERF-11 root order and worker windows with foreground AB, one thread,
16 MiB TT, no explicit memory cap. Count cache probes, hits, candidates and
actual policy cells in a separate test build. Resolve the search caller by
process ID. Keep other threads, time outside search and unmatched worker
leaves separate. Check the reader against archived PERF-16 samples first.

Collect two fresh cycle profiles per network suite. Measure repeatability
with five unsampled A/A pairs per suite in alternating order. Compare
the optimistic saving from one opportunity with the median absolute
within-pair cycle change and the full range. Use whole-process network
BENCH and book worker cycles for the decision. If a kernel clears the
screen, run five new alternating pairs on each primary workload, classical
BENCH and Standard MCTS 1T, then apply the guide's acceptance criteria.
The evaluator cases above apply if a kernel is attempted.

### Opportunity screen

Measure four-byte all-zero input packets for the two VNNI up projections
in `starBlockImpl`. Use the fraction across actual calls (group cache
misses and four quads per value). For an optimistic estimate, credit each
skipped packet with 1/16 of the entire star leaf including fixed work,
with free detection and scheduling. Compare both profiles with each
suite's median absolute A/A cycle change. Require headroom on both.

### Conditional kernel plan, before A/A completion

If both suites clear the screen, try only `starBlockImpl` in
`eval/mix9svqnnue.cpp`. For AVX-512 VNNI build a 16-bit mask from an
unaligned 64-byte input load and visit active four-byte packets in
ascending order for both up tiles. Keep all existing aligned weight
loads and the down projection. The input is 64 unsigned values in
[0,127]. Signed weights span [−128,127]. A zero packet adds exactly
zero even for wrapping i32 bias accumulation. Keep original packing,
saturation and arithmetic shifts. Mask and index are call-local, with
no change to evaluator state, layouts, indices into stored data, or
other ISA paths. The empty mask retains the biases.

| Function | Named cases in the experimental patch |
|---|---|
| `starBlockImpl` via `starBlock` | `starBlock_sparsePackets_skipsOnlyZeros` (red work count, scalar oracle, unaligned input, empty, full, alternating, first and last packets), existing `starBlock_extremeWeightsAndBiases_matchesScalarReference` |
| `Accumulator::evaluateValue` | `evaluateValue_edgeAndCenter_matchesScalar`, `evaluateValue_undoSibling_identical`, `evaluateValue_extremeWeights_exact` |
| `Accumulator::evaluatePolicy` | `evaluatePolicy_sparseTail_matchesScalar`, `evaluatePolicy_bothPerspectives_exact`, `evaluatePolicy_emptyMask_safe` |

Run five fresh alternating pairs each of network BENCH, book,
classical BENCH and Standard MCTS 1T using the PERF-16 method.
