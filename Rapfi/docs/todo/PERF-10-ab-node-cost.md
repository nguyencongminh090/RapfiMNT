# PERF-10 — Alpha-beta node cost analysis

**Status:** done 2026-12-27

**Class:** B (search and evaluator diagnostics, identical search required)

## Result

[Report, uncertainty and reproduction](../notes/2026-12-27-perf10-ab-node-cost.md)
· [Per-position data](../notes/2026-12-27-perf10-positions.csv)
· [Collection tools](../../scripts/perf10/)

In the new A/C comparison, 437 of 572 extra network cycles per node
remained on the worker. The position mix shifted away from cheap Renju
nodes. Worker cycles per node rose 6.03% while total worker cycles fell
15.86%. At matching B/C output, worker instructions fell 10.22% on network.
The network cycle gain was not shown across five pairs. Classical worker
cycles fell 5.57% on B/C.

The timing archives change only the BENCH driver. We measured the full
interval and the worker separately because the caller can load weights
inside the interval. Variable desktop activity limited timing precision.
We built A from source because the installed revision is unconfirmed.
Only the pinned PERF-09 diff from the checkout was applied to B to make C.
No shipping code, weights or search settings changed.

All 60 position counts and roots reconciled. B/C passed 10/10 identity
checks and 24/24 VCN comparisons. The C diagnostic test target passed
433/433 with `-UNDEBUG` and the deliberate assertion probe aborted.
Three hardware checks and 20 Python tests passed.

## Original decision

Explain why the installed older engine needed fewer process cycles per network
node while PERF-09 finished the same depth suite sooner. In the [paired runs](../notes/2026-12-26-perf09-node-cost.md),
the medians were 7,449 and 7,953 cycles per node. That difference includes work
outside search. Its size within search and its cause are open questions.

Measure three builds under the same conditions. Separate the change in search
work after [SEARCH-19](SEARCH-19-four-three-futility-guard.md) and
[SEARCH-20](SEARCH-20-upstream-ab-ports.md) from the change in cost at matching
output after [PERF-09](PERF-09-main-move-scoring.md). Use classical AB as a
control for the network path. Keep all search decisions and weights unchanged.

## Questions the report must answer

1. How much of the observed difference remains when measuring only the searches?
2. Per 1,000 counted nodes, how often does each build enter main search, VCF
   attack and VCF defence? How often does a TT cutoff, forced block, reverse
   futility cutoff, four-three veto, counter-check or stand pat occur?
3. How many value heads, policy heads, evaluated cells and physical accumulator
   updates run per 1,000 nodes? How many moves are scored per list and how
   often does the picker reach the full sort?
4. Which operations became more frequent or more expensive? Do instruction,
   branch and L1/L2/LLC miss counts support those explanations? Which positions
   and rules account for most of the difference?

## Tests to write before implementation

| Proposed function or integration point | Test case |
|---|---|
| Node accounting | `recordNode_mainHandsOffToVcf_countsBothEntriesOnce` |
| TT and forced defence | `recordOutcome_ttHitWithoutCutoff_doesNotCountCutoff`, `recordOutcome_counterCheck_keepsDefenceEntryDistinct` |
| Move picker | `recordList_ttOnly_noGeneratedList`, `recordList_sparseMask_countsScoredCellsOnce` |
| NNUE | `recordEvaluation_classicalSkip_noNetworkCall`, `recordFlush_multiplePendingMoves_countsEachAppliedMove` |
| Position boundaries | `finishPosition_twoSearches_excludesMoveBenchAndResetsCounts` |
| Harness | `summarize_unequalNodeCounts_usesRatioOfTotals`, `summarize_missingCounter_reportsUnavailable`, `summarize_signatureMismatch_rejectsPair` |
| Timing windows | `snapshot_idleWorker_noWorkerWork`, `snapshot_activeWorker_includesWorkerOnly`, `snapshot_multiplexed_rejectsReading` |
| Validation | `parse_missingPosition_rejectsRun`, `parse_badNodeSum_rejectsRun`, `parse_changedRoot_rejectsRun`, `parse_valueCalls_preservesRootValue` |
| Samples | `samples_callerOrOutside_excluded`, `classify_ambiguousLeaf_unassigned`, `split_knownCosts_reconcilesDelta`, `split_zeroCalls_keepsSeparate` |
| Pairing | `paired_alternating_usesMedianAndRange`, `paired_crossesZero_gainNotShown` |
| Run accounting | `total_windowAndProcess_distinctScopes`, `compare_shiftedMix_recoversGap`, `attribute_historyWithoutUnit_staysInResidual`, `attribute_inlinedProbes_staysInResidual`, `profile_mismatchedPeriod_rejectsRun` |
| Live work checks | `validate_filteredPick_countsOneExamined`, `validate_cutWithoutHit_rejectsRun`, per-position checks on all three builds |

Use the [execution guide](../instruction/PERF-10-ab-node-cost.md) to place the
counters. Extend this list if the implementation adds other public functions.

## Completion criteria

- Save reproducible collection and analysis tools in `scripts/` or `tests/`.
  Keep raw runs in `build/` and publish commands, revision identifiers, results
  and uncertainty in a dated note linked here.
- Reconcile counts for every position with the engine's node total. Confirm
  diagnostic and clean builds match for each revision. Run the applicable
  [regression checks](../process/measurement.md) and tests with live assertions.
- Report both total search cost and normalized work. Rank measured contributors,
  quantify what remains unexplained and propose the next experiment only if
  the evidence supports one. A disappearing gap is a valid result.
- Leave default builds free of diagnostic work. Pruning changes, new weights,
  disabling continuation history and Elo claims are outside this task.
