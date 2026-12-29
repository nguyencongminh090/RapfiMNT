# SEARCH-29 — Reduce compact candidate cost and test depth 3

[Task and tests](../todo/SEARCH-29-compact-candidate-cost.md) · [SEARCH-26 reproduction](../notes/2026-12-29-search26-adaptive-candidates.md#verification-and-reproduction) · [Shared checks](momoku-handoff.md#freeze-and-validate)

## Freeze the controls

Schedule after SEARCH-27 and hold its settings fixed in every arm. Freeze the actual working tree, configs, models and binaries. Reproduce the 21 SEARCH-26 roots and the 12-root worker benchmark on the same baseline. Include `b3k10g2`, `o8o7a8` and `o8a8o7` as separate development checks. Verify that interior nodes actually use the mask. Root replies alone cannot establish coverage.

| Arm | Candidate set | Remaining depth after reductions |
|---|---|---|
| A | Full board, switch off | All |
| B | Current SEARCH-26 | (0, 2] |
| C | Faster construction, identical bits to B | (0, 2] |
| D | Same implementation as its depth-2 control | (0, 3] |

## Measure and optimize the mask

1. In a private diagnostic build count eligible nodes, TT cutoffs before generation, generated lists, cells, cache hits and recoveries. Measure mask, policy and ordering costs as shares of all worker cycles. The previous 151 ns median included timer overhead. Estimate the maximum possible saving before choosing a kernel. Skip C if marginal savings cannot justify it.
2. Compare local row operations or SIMD with [the scalar reference](../../search/compact.h) and an independent geometric oracle. If exploring precomputed masks maintained across move and undo, first follow the [class A process](../process/change-process.md). Include initialization, passes, copies, undo, siblings, memory and overhead with the feature off.
3. Require B and C to agree on bitsets, order, scores, cache behavior, searched moves, completed nodes, PVs and replies at fixed work. Check both cache settings. Repeat CTest with live assertions, BENCH, MCTS and VCN. Time fresh matching PGO releases without instrumentation on an idle pinned worker. Use at least five interleaved pairs and report raw counters, medians and paired ranges for B/A, C/B and C/A.

## Isolate the depth change

4. Use B as D's control unless C passed identity and speed checks. Extend the private [observer](../../tests/experiments/search26-observe.patch) and [summary](../../scripts/search26/summarize.py) to cover (2, 3] explicitly. Before filtering, measure that band separately for top-1/3/5/9 misses, searched moves, alpha raises, cutoffs, forced replies and sole escapes. Keep the same radius and all exclusions. Check fractional depths on both sides of 2 and 3.
5. Compare D with its depth-2 control and A. Inspect the first divergence at fixed nodes, including distant defence, interrupted recovery and TT moves outside the mask. Report nodes and time to fixed depth when trees differ. Cycles per node alone cannot establish a gain.
6. For a viable candidate, predeclare the hypothesis, power, pair cap and clock before play. Use color-reversed Standard openings disjoint from development, with identical setup charging, reserve, threads, memory and cache policy. Check cold starts before choosing a clock. Replay all games and audit losses. Confirm against A on independent LTC openings before recommending a default change. Record commands, results and the decision in a new measurement note.
