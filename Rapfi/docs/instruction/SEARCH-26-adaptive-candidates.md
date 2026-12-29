# SEARCH-26 — Test narrower candidates at shallow AB nodes

[Task and tests](../todo/SEARCH-26-adaptive-candidates.md) · [Run order, controls and handoff](momoku-handoff.md)

[Completed experiment and reproduction commands](../notes/2026-12-29-search26-adaptive-candidates.md) · 2026-12-29 · Keep disabled by default.

## Split the implementation

Claude Opus Max owns the scalar reference and search logic. Give Codex the pre-move histories, expected masks, ordered positions, raw scores, cache hit/miss outcomes and fallback traces. Codex XHigh handles any SIMD optimization and checks the cost of constructing the mask. Compare the optimized path with the scalar candidate at the same settings, then measure the candidate against the original full-board control separately.

## Measure before filtering

1. Read [TEST-05](TEST-05-momoku-replay.md), [board.h](../../game/board.h), [MovePicker](../../search/movepick.cpp) and [AB search](../../search/ab/search.cpp). In Momoku inspect `src/position.cpp` masks, `src/move.cpp` and `src/search.cpp` around `wideRange` and `tryExpandWide`. Its depths are half-plies. A played root move inside a mask gives no interior-node recall guarantee.
2. Freeze a deterministic diagnostic set of opening, middlegame, tactical and endgame roots. Sample eligible nodes of the unchanged search before candidate scoring. Compare the full snapshot against `SQUARE3_LINE4` first, then `SQUARE2_LINE3` as a separate variant. Count misses for raw and history-adjusted rankings, actual searched moves, fail-high moves and forced replies. Log denominators, positions, depth and ply. Do not perturb TT, history, evaluator queues or tie order. Verify identical fixed-work results with diagnostics enabled.
3. Stop if mask construction erases plausible savings. For a prototype choose one mask and one cutoff before play, initially depth ≤ 2 plies. Do not tune on the confirmation book.

## Keep the mask local

4. Add an opt-in switch with a legacy default. Pass eligibility explicitly from the AB caller to `MovePicker::ExtraArgs<MAIN>`. `useSmallPolicy` alone does not encode all exclusions. Limit to ordinary quiet non-PV full-board Mix9SVQ nodes. Exclude check or defence stages, including transitions back from `DEFENDB4F3_MOVES`, singular verification, database, VCN, pass, normalized policy, training, analysis restrictions and non-full configured ranges. Leave Renju out of the first trial.
5. Compute a local subset of `Board::candidateIterSet()` using existing stones and an independent geometric test oracle. Include both sides’ fours, threes, immediate finishes and legal defensive replies. Explicitly enumerate the Pattern4 categories before coding. Preserve the legal TT move at its current stage even outside the subset. No edits to `candidatesBB`, move/undo state, Zobrist or position identity. Persistent masks require class A review.
6. Use the exact same bitset for evaluator flags, scalar and SIMD enumeration, raw cache lookup/store and scoring. Keep ascending Pos order, score alignment, history and lazy-tail semantics. Test 0, 1, 15, 16, 17 and maximum counts, negative scores, both cache states and same-board mask changes.

## Prevent synthetic mates

7. Keep the original set and track moves actually emitted. If no legal move survives or all usable results are losing, exhaust the omitted legal alternatives before declaring mate. Account for `canEarlyBreakMoveCountPruning`, TT duplication, skipped moves, filters, blocked scores, search interruption and the no-move branch. Do not let a pruning break bypass recovery. A conservative first implementation can restart the node once with the original set if it correctly isolates TT, PV, history and stack effects. Prefer an explicit one-way expansion with no repeated moves.
8. Replay a fixture with one distant legal escape and another with no escape. Compare legal sets against a full generator, including a TT move outside the stencil. Validate masks under move, undo and sibling changes. Run [shared checks](momoku-handoff.md#freeze-and-validate) and a fixed-node diagnostic before comparing equal-time strength. Report speed and tactical differences separately.
