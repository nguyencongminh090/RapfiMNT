# PERF-06 — execution guidance

Task: `docs/todo/PERF-06-radix-policy-sort-and-lazy-pick.md`.

## Approach (recommended order)

1. **Slice 1 — MCTS `radixSortByPolicy` (biggest MCTS win, ~8–10%):**
   - Check `fastPartialSort` in `search/movesort.h`: in MCTS, `fastPartialSort(curMove, endMove, 0, ScoredMove::PolicyComparator {})` is called at `movepick.cpp:272` and `:589`.
   - For `nMoves > InsertionSortLimit && nMoves <= SortLimit` (the common 15×15 `full_board` case: `122..323` moves!), dispatch `PolicyComparator` to `radixSortByPolicy(begin, nMoves)`!
   - Careful with `nMoves <= InsertionSortLimit`: `fastPartialSort` only sorts moves with `p->score >= limit` (which `SEARCH-11` documented). Do NOT alter `nMoves <= InsertionSortLimit` semantics unless preserving exact `p->score >= limit` partition behaviour (leaving `nMoves <= InsertionSortLimit` untouched or using `insertionBranch`-equivalent keeps MCTS golden 100% bit-identical!).
   - Inside `radixSortByPolicy`: pack `(orderedU32(policy), pos)` — normalize `-0.0f` (`if (bits == 0x80000000u) bits = 0`), flip sign/bits (`mask = -int32_t(bits >> 31) | 0x80000000u; ordered = ~(bits ^ mask)` so ascending `ordered` = descending `policy`). Do 2 LSD passes on `ordered >> 16` (high 16 bits of float, skipping constant-digit passes), then a single linear insertion-sort pass using `PolicyComparator` to settle any identical top-16-bit collisions and tie-break by `pos`. If any key has exponent `0xFF` (NaN/Inf), check `std::isnan` and fall back to `std::sort`.
2. **Slice 2 — 2-pass `posSorted` `radixSortByScore`:**
   - During the pack/histogram loop in `radixSortByScore`, track `bool posSorted = true; int prevPos = INT_MIN;` and update `posSorted &= (int(begin[i].pos) > prevPos); prevPos = int(begin[i].pos);` (strict `>` guarantees distinct ascending `pos`, so ties preserve exact `pos` order!).
   - Wait: if we only need `hist[0..1]` when `posSorted`, we can check `posSorted` in a tiny 1-cycle scan or compute all 4 histograms only when `!posSorted` (cheaper: check `posSorted` first in a tight loop of `n <= 225` `int16_t` loads — ~30 cycles — OR compute `hist[2]` & `hist[3]` always and only compute `hist[0..1]` in the rare `!posSorted` fallback!). Even better: **compute `hist[2]`/`hist[3]` (the score bytes) + `posSorted` in pass 1; if `!posSorted`, run a quick second pass to build `hist[0..1]` and execute passes 0..1!** Zero wasted histogram writes on the 95%+ common path!
3. **Slice 3 — Evaluator lazy `MAIN_REMAINDER` (+ measure Pick-2):**
   - Look closely at `movepick.cpp:516-525` and `:628-658`: when `MAIN_MOVES` picks `best` lazily, `moves` MUST remain in generation order until `MAIN_REMAINDER` runs `fastPartialSort(moves, endMove, 0, ScoreComparator{})`, and `curMove = moves + 1` assumes the best move delivered at `MAIN_MOVES` will land at `moves[0]` after sorting!
   - **CRITICAL TRAP:** Verify the `n <= InsertionSortLimit && bestScore < 0` rule! In `fastPartialSort` with `limit = 0`, when `n <= InsertionSortLimit` and EVERY move has `score < 0`, `moves[0]` stays pinned at `moves[0]` (even if another move had a higher negative score)! That is why `generateClassicalMain()` returns `moves` (not `best`) when `size_t(out - moves) <= InsertionSortLimit && bestScore < 0`. Reproduce that EXACT rule in the evaluator lazy path (and if `best` was skipped as `ttMove` or Renju forbidden, fall through to `MAIN_REMAINDER` exactly like line 642 does!).
   - Benchmark Pick-2 separately after Pick-1; keep Pick-2 ONLY if PGO `perf stat` shows a clear net cycle win (avoid extra branch complexity if gain is <0.5%).
4. **Slice 4 — `generateClassicalMain` loop hoisting:**
   - Benchmark `policyCrossActive_` + `mainHistory` hoisting and all-dead `pattern2xs == 0` fast path independently on PGO `BENCH`; keep only sub-changes that reduce cycles/node cleanly.

## Pitfalls

- **`ScoredMove` union bytes:** `m.score` and `m.policy` live in the same 8-byte `ScoredMove`. In `radixSortByPolicy`, NEVER clobber `m.score` (or `m.pos`); carry the full 64-bit `ScoredMove` word.
- **Duplicate `pos` stability:** `DEFEND_FOUR + generateVCFMoves` can emit duplicate `pos` entries; `posSorted` MUST use strict `>` (not `>=`) so duplicates take the 4-pass path.
- **Renju forbidden top move:** On Renju Black, `best` returned by `MAIN_MOVES` may be rejected by `pickNextMove` (`isForbidden == true`) or equal `ttMove`. Notice `movepick.cpp:642`: if `pickNextMove<Next>(curMove + 1, ...)` returns `Pos::NONE`, `stage` is already `MAIN_REMAINDER` and `goto top` sorts the full array — WAIT: if `curMove` was `best` (which was `ttMove` or forbidden), after `MAIN_REMAINDER` sorts `moves[0..end)`, `curMove = moves + 1` skips `moves[0]` (which IS that rejected `best` move!). Verify this invariant holds identically for the evaluator path (including when `best` was pinned at `moves[0]` because `bestScore < 0`)!

## Do not touch

- `InsertionSortLimit` (`MAX_MOVES / 4`) or `SortLimit` (`MAX_MOVES * 2 / 3`) thresholds (changing them can shift tie/unsorted-tail behaviour and break `BENCH` hash!).
- `PolicyComparator` / `ScoreComparator` definitions in `game/movegen.h`.
- `eval/mix10nnue.*` or `search/ab/history.cpp`.

## Definition of done

1. All unit tests in `tests/movesort_tests.cpp` pass with asserts live.
2. Built-in `BENCH` (`17621937 / 8c1f72e5`), `mix9svq` `BENCH` (`4587838 / 4447fd06`), and MCTS 1T golden are bit-identical.
3. Retrained PGO+LTO `perf stat` numbers (AB built-in, AB `mix9svq`, MCTS 1T/4T) recorded in the todo doc.
