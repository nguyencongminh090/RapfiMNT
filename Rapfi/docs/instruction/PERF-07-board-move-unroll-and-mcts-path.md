# PERF-07 — execution guidance

Task: `docs/todo/PERF-07-board-move-unroll-and-mcts-path.md`.

## Approach (recommended order)

1. **Slice 1 — `Board::move` 4-direction unroll (and direction-outer A/B):**
   - Port V3_PTR `PERF-09`'s unroll (`#pragma clang loop unroll_count(4)`) on the inner `dir = 0..3` loop of `Board::move` first; measure PGO+LTO cycles/node on built-in `BENCH`.
   - Then A/B test direction-outer (`for dir = 0..3` unrolled via `constexpr` helper, `for i = -L..L`). Remember: changing cell visit order (`dir`-outer vs `i`-outer) can change `st.setLastPattern4(...)` overwrite order if two cells along different directions both have `A_FIVE`/`B_FLEX4`/`C_BLOCK4_FLEX3`! **CHECK THIS FIRST!** If `BENCH` hash moves under `dir`-outer, `st.lastPattern4` order changed — keep `i`-outer + 4-dir unroll (which is guaranteed bit-identical, as proven in V3_PTR `PERF-09`)!
2. **Slice 2 — Unchanged-color `PCODE` skip (`!ComputeClassicalValue`) + `MoveType::EVALUATOR_ONLY`:**
   - Add `EVALUATOR_ONLY` to `Board::MoveType` (plus explicit template instantiations in `game/board.cpp` and overload helper on `Board::move(Rule, Pos)` / `Board::undo(Rule)` if needed).
   - Guard `deltaValueBlack` with `constexpr bool ComputeClassicalValue = (MT == MoveType::NORMAL || MT == MoveType::NO_EVALUATOR)`.
   - Guard `evaluator_->beforeMove/afterMove/beforeUndo/afterUndo/afterPass/afterUndoPass` with `constexpr bool NotifyEvaluator = (MT == MoveType::NORMAL || MT == MoveType::EVALUATOR_ONLY)`.
   - When `!ComputeClassicalValue`, compute `p4Black = (newP2x.patBlack == oldP2x.patBlack) ? Pattern4(p4Pair & 0xF) : rowBlack[newP2x.patBlack].pattern4()` (and analogously for White). Beware branch misprediction — measure on PGO `NO_EVAL` / MCTS! Only keep if PGO `perf stat` shows a clear win.
   - Audit EVERY caller under MCTS (`evaluateNode`, `expandNode`, `widenNode`, `SimpleVCF`, `VcnPassTest`, `MovePicker` with evaluator) to confirm ZERO reads of `st.valueBlack` before switching `BoardPath::materialize` to `EVALUATOR_ONLY`. (Note: if MCTS ever runs *without* an evaluator — e.g. classical MCTS fallback? Check if MCTS allows `evaluator == nullptr`; if it can, gate `EVALUATOR_ONLY` on `board.evaluator() != nullptr`!)
3. **Slice 3 — Zero-materialize MCTS child hash probe:**
   - Inspect `mctsNodeKey(board, options, rootDefenderPasses)` in `search/mcts/search.cpp`!
   - Confirm exact definition: `board.zobristKey() ^ Vcn::hashXor(options, vcnLevel)` (where `vcnLevel` is constant across the entire MCTS graph since VCN-04 removed pass edges!).
   - Track `Color rootSide` in `BoardPath` (so side to move at `ply` is `Color(rootSide ^ (ply & 1))` — assert this matches `board.sideToMove()` in debug builds!).
   - Compute `HashKey hash = node.getHash() ^ Hash::zobrist[side][move]` BEFORE `allocateOrFindNode`, and call `path.materialize(ply + 1)` inside `if (allocatedNode)` right before `evaluateNode` (and keep `assert(childNode->getHash() == mctsNodeKey(path.board, ...))`!).

## Pitfalls

- **`st.setLastPattern4` order sensitivity:** Never reorder the `(i, dir)` loop if it shifts `lastPattern4` ties (`findPattern4Pos` starts from `lastPattern4`, affecting defence move order!). Keep `i`-outer + 4-dir unroll unless verified 100% hash-identical across all 3 rules.
- **Unchanged-color `PCODE` branch misprediction:** If `newP2x.patBlack == oldP2x.patBlack` is ~50/50 unpredictable, a branch can cost more than a cache-hit `PCODE` load! Measure `branch-misses:u` and `cycles:u` on PGO MCTS before keeping Slice 2's branch (cf. `PERF-06`: the `(row & 0x0F0F0F0Fu) == 0` guard in `pcodePair` regressed +1.24% cycles / +5.25% branch-misses because `PCODE[0]` is L1-hot; see `docs/notes/2026-12-17-perf05-perf06-results.md`).
- **MCTS PGO blind spot:** `scripts/pgo_build.sh` trains on AB `BENCH` only, so MCTS-only paths compile without PGO counts; verify MCTS changes with interleaved `perf stat` and per-trial reporting (see `docs/notes/2026-12-17-perf05-perf06-results.md` §3).
- **MCTS root with `Pos::PASS` in history or overridden `sideToMove`:** Never assume `rootSide == (rootPly & 1)`! Always capture `rootSide = board.sideToMove()` when constructing `BoardPath` at root, and assert `move != Pos::PASS` on MCTS edges (VCN-04 invariant).
- **Do NOT import V3_PTR WALL/Portal/Torus/Caro code:** V2 has plain rectangular boards only (`CLAUDE.md`).

## Do not touch

- `game/pattern.h` bitkey encoding or LUT contents (not Class A).
- `Board::move<R, NORMAL>` classical value calculation (AB with `mix9svq` STILL reads `st.valueBlack` in `eval/eval.cpp:238-250` for lazy `classicalEvalMargin` gating!).
- `eval/mix10nnue.*`.

## Definition of done

1. All unit tests pass with asserts live (`--check-asserts-live`).
2. Built-in `BENCH` (`17621937 / 8c1f72e5`), `mix9svq` `BENCH` (`4587838 / 4447fd06`), and MCTS 1T golden (normal + VCN) bit-identical.
3. Retrained PGO+LTO `perf stat` comparison recorded in the todo doc.
