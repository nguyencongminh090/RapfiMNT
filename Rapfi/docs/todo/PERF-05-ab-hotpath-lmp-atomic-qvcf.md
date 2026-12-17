# PERF-05 — AB hot-path micro-bottlenecks: LMP `idivl` & early `break`, single-writer `numNodes`, QVCF 0/1-move skip

**Status:** done (2026-12-17)
**Class:** B (search loop & move-picker hot path). Pure instruction/branch elimination; **must remain 100% bit-identical** on built-in `BENCH` (`17621937 / 8c1f72e5`) and `mix9svq` `BENCH` (`4587838 / 4447fd06`).

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md).

## Decision note (what / expected / how measured)

- **What:**
  1. `search/ab/parameter.h` (`futilityMoveCount`): replace `FutilityMC[std::max(int(d), 0)] / (2 - improving)` with `FutilityMC[std::max(int(d), 0)] >> (!improving)`. Disassembly of `search<(Rule)1, NonPV>` showed Clang spilling `(2 - improving)` across `MovePicker::operator()` and emitting a 25-cycle `cltd; idivl` on every move (**20.4% of `search()`**).
  2. `search/ab/search.cpp` (`search()` move loop, line ~1749): under `#ifndef POLICY_TRAINING`, change move-count pruning (`moveCount >= futilityMoveCount(depth, improvement > 0)`) from `continue;` to `break;`, and hoist an early pre-`mp()` guard at the top of the `while` loop (`if (!RootNode && !db.checkChild && !skipMove && bestValue > VALUE_MATED_IN_MAX_PLY && moveCount + 1 >= futilityMoveCount(depth, improvement > 0)) break;`). Once move-count pruning fires, `moveCount` strictly increases, `depth` never increases, `improvement` is constant, and `bestValue` never decreases, so all remaining moves are guaranteed pruned. At `depth = 1..2, !improving` (`lmpLimit == 2`), breaking before `mp()` skips `MAIN_REMAINDER` sorting and (after `ttMove`) skips `MAIN_MOVES` generation/policy evaluation completely.
  3. `search/ab/search.cpp` (`search`, `vcfsearch`, `vcfdefend` at lines ~1375, ~2214, ~2484): replace `thisThread->numNodes.fetch_add(1, std::memory_order_relaxed)` (which emits a ~20-cycle `lock incq` store-buffer barrier per node) with single-writer `thisThread->numNodes.store(thisThread->numNodes.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed)` (C++17 data-race-free under TSan; `thisThread` is the sole writer of its own `numNodes`).
  4. `search/movepick.cpp` (`QVCF_MOVES`, line ~715): guard `scoreAllMoves<CLASSICAL_ONLY>()` and `fastPartialSort(...)` with `if (endMove - curMove > 1)`. V3_PTR PERF-08 measured ~75% of QVCF lists have 0 or 1 move.
- **Expected:** 5–9% fewer cycles/node on built-in Classical AB `BENCH`, 2–4% on `mix9svq` AB `BENCH`, 1–2% on MCTS (`SimpleVCF`), with 0 `idivl` on the hot LMP path and 0 `lock incq` in AB `search`/`vcfsearch`.
- **How measured:** Interleaved `perf stat` (cycles:u, instructions:u, branch-misses:u) on PGO+LTO `x64-clang-AVX512VNNI` for both built-in and `mix9svq` `BENCH` + MCTS 1T/4T; `objdump -d` check for `idivl`/`lock incq`; TSan multi-thread run for `numNodes`.

## Scope

- `search/ab/parameter.h` — `futilityMoveCount`
- `search/ab/search.cpp` — LMP early `break` + pre-`mp()` guard (`#ifndef POLICY_TRAINING`); single-writer `numNodes` increment helper on `SearchThread` (or inline helper)
- `search/movepick.cpp` — `QVCF_MOVES` `endMove - curMove > 1` guard
- `tests/` — unit tests covering every modified helper/path

## Function → test-case list (write before code)

`Search::AB::futilityMoveCount(Depth, bool)`:
- `futilityMoveCount_allDepthsAndImprovingFlags_matchesDivisionFormula` — exhaustively test `d ∈ [-5, MAX_MOVES]` × `improving ∈ {false, true}`, assert `shift` equals `FutilityMC[std::max(int(d), 0)] / (2 - improving)`.

`Search::AB::canEarlyBreakMoveCountPruning(...)` (extract pure helper for the pre-`mp()` condition):
- `canEarlyBreakMoveCountPruning_depth1NotImprovingAfterOneNonLosingMove_returnsTrue` — `moveCount=1, lmpLimit=2, !root, !dbCheckChild, !skipMove, bestValue=0` → true.
- `canEarlyBreakMoveCountPruning_whenLosingBestValue_returnsFalse` — `bestValue <= VALUE_MATED_IN_MAX_PLY` → false (never prune when only mates seen).
- `canEarlyBreakMoveCountPruning_whenSkipMoveOrRootOrDbCheck_returnsFalse` — each guard independently blocks early break.
- `canEarlyBreakMoveCountPruning_belowLimit_returnsFalse` — `moveCount + 1 < lmpLimit` → false.

`MovePicker` (`QVCF_MOVES` empty & singleton fast path):
- `qvcfPicker_emptyAndSingletonLists_matchScoredOrderAndReturnSameMoves` — Freestyle, Standard, Renju positions with 0, 1, and 2+ VCF moves; assert exact move sequence and `curMoveScore()` consistency (note: verify whether any QVCF caller reads `curMoveScore()` on a 1-move list!).

`SearchThread::incrementNodes()` (if extracted as a helper):
- `incrementNodes_singleWriterMultiReader_tsanCleanAndExactCount` — worker increments N times while observer thread loads concurrently; exact final count, zero TSan reports.

## Verification

1. `rapfi_tests --check-asserts-live` aborts (asserts live) and all tests pass.
2. Built-in `BENCH` bit-identical: **Nodes `17621937`, Hash `8c1f72e5`**.
3. `mix9svq` `BENCH` bit-identical: **Nodes `4587838`, Hash `4447fd06`**.
4. MCTS golden output (1T, fixed nodes) bit-identical with time fields masked.
5. `objdump -d` confirms 0 `lock incq` in `search`/`vcfsearch` and 0 `idivl` on the `FutilityMC` path.
6. Retrained PGO+LTO (`PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI`) interleaved `perf stat` comparison recorded here.

## Findings & deviations from instruction

1. **Bit-identity under singular extension (`skipMove != Pos::NONE`) and null-move pruning (`SearchStack::moveP4`):**
   - Singular extension (`search/ab/search.cpp:1811`) reuses the caller's `SearchStack` frame (`ss`, not `ss + 1`). Breaking inside the move loop when `skipMove != Pos::NONE` changed `BENCH` (`16503806 / a135e8bb`, `3406697 / a3b65e93`) because the original `continue;` loop walked to the end of `MovePicker` and overwrote `ss->moveP4`, which the parent then observed after singular extension returned. Keeping `continue;` for the rare `skipMove` case (<0.5% of nodes, `depth >= 6.85`) restored `mix9svq` bit-identity (`4587838 / 4447fd06`).
   - Null-move pruning (Step 9) sets `ss->currentMove = Pos::PASS` without clearing `ss->moveP4`, so a subsequent sibling at the same ply exposes the previous node's leftover `ss->moveP4` via `(ss - 2)->moveP4`. Breaking before `mp()` without updating `ss->moveP4` shifted built-in `BENCH` to `17497391 / f7602bfa`. Clearing `ss->moveP4[BLACK] = ss->moveP4[WHITE] = NONE;` when `!oppo4` right before `break;` avoids calling `mp()` while restoring 100% bit-identity on both built-in (`17621937 / 8c1f72e5`) and `mix9svq` (`4587838 / 4447fd06`).
2. **`QVCF_MOVES` under `POLICY_TRAINING`:** Verified neither `vcfsearch` nor `SimpleVCF::vcfsearch` reads `mp.curMoveScore()`; singleton moves retain deterministic `score = 0` from `ScoredMove::operator=(Pos)`. Under `#ifdef POLICY_TRAINING`, singletons still score/trace when `policyTraceSession() != nullptr`.

## Results (2026-12-17)

- **Unit tests:** 7 new tests in `tests/ab_hotpath_tests.cpp`; `337/337` passing (`345/345` after PERF-06), `rapfi_tests --check-asserts-live` aborts as required.
- **`POLICY_TRAINING` compile:** `-DENABLE_POLICY_TRAINING=ON` compiles `search/ab/search.cpp` and `search/movepick.cpp` cleanly.
- **TSan:** `incrementNodes_singleWriterMultiReader_tsanCleanAndExactCount` clean; 4-thread AB search under TSan reported **0** warnings on `numNodes`/`incrementNodes` (only pre-existing lock-free TT races).
- **Regression:**
  - Built-in `BENCH`: **Nodes `17621937`, Hash `8c1f72e5`** (bit-identical).
  - `mix9svq` AB `BENCH`: **Nodes `4587838`, Hash `4447fd06`** (bit-identical).
  - MCTS 1T 200K golden (Standard + Renju, `mcts_edge_policy_mass` 0.99 & 1.0): all 4 byte-identical (time/speed masked).
- **Disassembly (`objdump -d`, PGO+LTO `x64-clang-AVX512VNNI`):**
  - `lock incq` / `lock add` across all 27 AB `search`/`vcfsearch`/`vcfdefend` instantiations: **27 → 0**.
  - `idivl` on `FutilityMC` path: **0** (replaced by 1-cycle BMI2 `sarx`; only the cold DB ply-modulo `idivl` remains).
- **PGO+LTO interleaved `perf stat` (3× interleaved, baseline `5f9cb4a` → PERF-05):**

| Workload | `cycles:u` (base → PERF-05) | Δ cycles | `instructions:u` | Δ insns | `branch-misses:u` | Δ bm | Median NPS |
|---|---:|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 49.33G → 44.27G (2800 → 2512 cyc/n) | **-10.27%** | 138.95G → 122.89G | **-11.56%** | 331.4M → 313.0M | **-5.57%** | 1.503M → 1.737M (**+15.62%**) |
| `mix9svq` AB `BENCH` (4.59M) | 45.79G → 44.82G (9981 → 9770 cyc/n) | **-2.11%** | 96.91G → 92.77G | **-4.27%** | 127.3M → 123.2M | **-3.24%** | 392.0K → 412.2K (**+5.16%**) |
| `mix9svq` MCTS 1T (250K Std) | 11.93G → 11.94G (47702 → 47745 cyc/n) | +0.09% | 21.48G → 21.63G | +0.70% | 79.6M → 76.9M | **-3.37%** | — |
| `mix9svq` MCTS 4T (600K Std) | 29.37G → 28.73G (48943 → 47890 cyc/n) | **-2.15%** | 51.78G → 51.93G | +0.29% | 194.6M → 187.1M | **-3.85%** | — |

Re-measured 2026-12-17 against the pre-PERF-05 release (PERF-05+06 cumulative): Classical AB -19.3% cycles, `mix9svq` AB -5.1%, MCTS 1T -9.1%, MCTS 4T about -11% (noisy). See [the results note, section 4](../notes/2026-12-17-perf05-perf06-results.md).
