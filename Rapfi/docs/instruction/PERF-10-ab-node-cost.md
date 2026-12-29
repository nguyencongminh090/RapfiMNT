# PERF-10 — Execution guide

Read the [task](../todo/PERF-10-ab-node-cost.md), [measurement guide](../process/measurement.md)
and [PERF-09 observations](../notes/2026-12-26-perf09-node-cost.md) first.

The [results and replay commands](../notes/2026-12-27-perf10-ab-node-cost.md)
use the [archived-source runner](../../scripts/perf10/build.sh). Keep the worker
TID and the caller separate. The caller may load weights during
`startThinking`, inside the original BENCH timer.

## Establish the comparisons

| Source | Classical nodes / hash | Network nodes / hash |
|---|---|---|
| A · `d4a1bc3` immediately before SEARCH-19 | `17621937 / 8c1f72e5` | `4587838 / 4447fd06` |
| B · `b4b774b` after SEARCH-20 | `13847260 / faff749a` | `3640842 / d0c6a886` |
| C · PERF-09 applied to B | `13847260 / faff749a` | `3640842 / d0c6a886` |

Record the exact revision or patch digest for C. At planning time PERF-09
was in the working tree. The old installed binary has A's signatures but its
source revision is unconfirmed. Build A from source for causal comparisons.
Use separate build directories and preserve the working tree.

Compare A/B for the combined search changes, B/C for implementation cost,
and A/C for the remaining difference. If separating SEARCH-19 from SEARCH-20
is necessary, add `72d4079` as a control. Keep the network files, compiler,
instruction set, affinity and power limits fixed. Train each clean PGO+LTO
build on both configurations. Use one thread, the ten BENCH positions, depth
19, 16 MiB TT and the benchmark's own candidate range and clearing policy.

## Count work independently of timing

Use opt-in per-thread 64-bit counters. Reset before each search, read after
`waitForIdle()` and emit one record per position outside the timed interval.
Keep setup and root work outside a counted node in a separate bucket. Save
position ID, rule, size, depth, nodes, root value and move with each record.

| Location | Counting rule |
|---|---|
| `search/ab/search.cpp` | Mirror the three `incrementNodes()` sites in `search`, `vcfsearch` and `vcfdefend`. Their sum must equal `nodesSearched()`, even for same-ply handoffs. |
| Cutoffs and threats | Keep events separate from node classes. Record actual TT early returns separately from probes and hits. Count a four-three veto only when the margin and the older consecutive-four test would allow a cut. Count forced replies actually played and recursive counter-checks separately. |
| `search/movepick.cpp` | Count generated lists, scored candidates, picks consumed and full sorts by stage. A TT-only return generates no list. Count candidates once, excluding masked SIMD lanes. Separate the two history reads from history updates in `search/ab/history.cpp`. |
| `eval/eval.cpp`, `eval/mix9svqnnue.cpp` | Distinguish classical skips from actual value and policy head calls. Use the returned `listPolicyCells` count. Count each physical `Accumulator::move` by perspective. A single `applyMoveCache` can apply zero or several moves. |

Use the same event definitions on every revision. Mark missing features and
unsupported counters explicitly. Compare each diagnostic run with its clean
counterpart before interpreting counts. Run all ten identity cases for B/C
and the VCN depth-8 comparison. A/B intentionally search different trees.

## Measure and attribute

1. Reproduce whole-process measurements with `scripts/engine_bench.py ab`.
   Use at least five interleaved pairs per comparison and workload, swapping
   order. Record the ratio of medians and paired range. Report a gain as
   unconfirmed if the range crosses zero.
2. Collect search-only counters across the `startThinking` to `waitForIdle`
   intervals in `command/benchmark.cpp`. Include the worker thread. Exclude
   network loading, Move Bench, setup, printing and teardown. Validate the
   measurement boundaries and overhead. Keep the event-counting build out of
   timing comparisons.
3. Collect cycles, instructions and branch misses in user space. Check the
   available cache events on this CPU and record their exact names. Use
   separate passes if necessary to avoid multiplexing. Use cycle samples with
   exclusive attribution for board, history, ordering, TT, value head, policy
   head and accumulator work. Keep ambiguous or inlined samples unassigned.
4. Divide summed work by summed nodes within each run. Show per-position
   results alongside totals. For each disjoint operation group with reliable
   samples, estimate cycles/node as calls/node × exclusive cycles/call. For
   two builds, split the change into the change in call rate times the mean
   unit cost and the change in unit cost times the mean call rate. Keep
   zero-call groups separate. Report sampling uncertainty and the residual.
   A cache miss count alone cannot establish its cycle cost.
