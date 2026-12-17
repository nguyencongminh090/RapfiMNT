# PERF-05 — execution guidance

Task: `docs/todo/PERF-05-ab-hotpath-lmp-atomic-qvcf.md`.

## Approach (recommended order)

1. **Write failing/reference unit tests first** in `tests/` (`futilityMoveCount` exhaustive check, `canEarlyBreakMoveCountPruning` edge cases, QVCF 0/1-move picker test).
2. **Apply each sub-change one at a time** and verify `BENCH` bit-identity (`17621937 / 8c1f72e5` and `4587838 / 4447fd06`) after each step so any hash drift is localized immediately:
   - Step 1: `futilityMoveCount` shift (`>> (!improving)`).
   - Step 2: `numNodes` single-writer relaxed `store(load(relaxed) + 1, relaxed)` across all 3 sites in `search/ab/search.cpp`.
   - Step 3: LMP `continue` → `break` + pre-`mp()` early break under `#ifndef POLICY_TRAINING`.
   - Step 4: `QVCF_MOVES` `if (endMove - curMove > 1)` guard in `search/movepick.cpp`.
3. **Verify disassembly & PGO measurements:** rebuild with `PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI`, run interleaved `perf stat`, check `objdump -d` for `lock incq` and `idivl`.

## Pitfalls

- **NEVER change `policyPruningScore` (`search.cpp:1770`) from `continue` to `break`.** Moves are ordered by `score` (`rawScore + history`), while policy pruning tests `curMoveScore()` (`rawScore`). Breaking there changes search results.
- **Keep `#ifdef POLICY_TRAINING` intact.** When `POLICY_TRAINING` is defined, the trace expects every remaining candidate to be tagged `MoveCountPruned`; guard the early `break` and pre-`mp()` break with `#ifndef POLICY_TRAINING`.
- **Do NOT omit `!skipMove` from the pre-`mp()` guard.** Inside the loop, `move == skipMove` continues *without* incrementing `moveCount`; skipping `mp()` when `skipMove != Pos::NONE` is only safe after the loop sees a non-skipped move.
- **Check `QVCF_MOVES` readers of `lastMove` / `rawScore`:** verify whether `vcfsearch` or `SimpleVCF::vcfsearch` reads `mp.curMoveScore()` on a 1-move list before skipping `scoreAllMoves<CLASSICAL_ONLY>()` when `endMove - curMove == 1`. If any caller reads `rawScore` (even on 1 move), guard `endMove == curMove` for `scoreAllMoves` and `endMove - curMove > 1` for `fastPartialSort` (or set `curMove->score = 0` only when unread).
- **Check `POLICY_TRAINING` builds still compile** with `-DENABLE_POLICY_TRAINING=ON`.
- **Single-writer invariant for `numNodes`:** grep the entire codebase for `.numNodes` to confirm no other thread ever writes another thread's `numNodes` (only `reset`/init on idle threads and `load(relaxed)` during search).

## Do not touch

- `policyPruningScore` (`continue` must remain `continue`).
- `RootNode` and `db.checkChild` branches.
- MCTS visit counters (`SEARCH-08` atomics are multi-writer across threads and MUST stay atomic RMW).

## Definition of done

1. All tests in `docs/todo/PERF-05-ab-hotpath-lmp-atomic-qvcf.md` pass with asserts live (`--check-asserts-live`).
2. Built-in `BENCH` (`17621937 / 8c1f72e5`) and `mix9svq` `BENCH` (`4587838 / 4447fd06`) bit-identical.
3. TSan clean on multi-thread AB search (`numNodes` change).
4. PGO+LTO before/after `perf stat` numbers recorded in the todo doc.
