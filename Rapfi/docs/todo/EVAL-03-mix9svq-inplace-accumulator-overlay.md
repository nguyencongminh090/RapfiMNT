# EVAL-03 — `mix9svq` in-place L1/L2-resident accumulator with 1-ply leaf overlay (replacing CoW `prepareMoveMaps`)

**Status:** open (2026-12-17)
**Class:** B (eval accumulator state architecture, **`mix9svq` only, no retraining**). **Must remain 100% bit-identical** on `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS golden outputs.

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md) (§3, §4.1, §5.4).

**Scope guard:** `eval/mix10nnue.*` and `MixAccumulatorState` (used by `mix10`) are **out of scope** — give `mix9svq::Accumulator` its own dedicated in-place state so `mix10nnue.cpp` stays zero-diff!

## Decision note (what / expected / how measured)

- **What:**
  Currently `MixAccumulatorState` is a copy-on-write versioned bump arena consuming **2.85 MiB per perspective = 5.7 MiB per thread** on 15×15 (`mapConv[23699]` 1.52 MiB, `mapSum[7646]` 979 KiB, `versionOuterIndexTable` 131 KiB, `versionInnerIndexTable` 102 KiB, `indexTable` 122 KiB). On EVERY `move()`, `prepareMoveMaps` copies 1,028 B of index tables and zeroes or copies **169 cold 64-byte `mapConv` rows (10.8 KiB)** — eating **12.10% of `mix9svq` AB** and **13.29% of `mix9svq` MCTS** by itself, plus another **6.28%–6.98%** in `poolMove`/`finishDeferred` re-reading 169 scattered rows across 1.52 MiB!
  Replace `mix9svq::Accumulator`'s CoW arrays with a dedicated **in-place L1/L2-resident board state** (total live working set on 15×15 = **50.9 KiB**: `indexTable[225][4]` 3.6 KiB + `mapSum[225][64]` 28.8 KiB + `mapConv[289][32]` 18.5 KiB — **56× smaller**, fitting in L1d/L2!) in two clean slices:
  - **Slice 1 — In-place `mapSum`/`mapConv`/`indexTable` + exact star-mask delta scratch + compact undo journal:**
    - Eliminate `versionInnerIndexTable`, `versionOuterIndexTable`, and `prepareMoveMaps` completely (**0%**!).
    - Maintain `valueSumTable[currentVersion]` (still versioned, only 2.5 KiB/ply) and a compact per-ply undo journal storing ONLY the `≤41` changed `(innerIdx, oldIndexRow, oldMapSum)` and `≤145` actually-touched `(outerIdx, oldMapConv)` cells (using a precomputed exact 13×13 star mask — skipping the 14% untouched box corners too!).
    - In `move()`: accumulate `deltaConv` in a reusable L1-hot stack/member scratch buffer (`≤145 × 64B = 9.3 KiB`, always warm at the same L1 addresses!), then in ONE fused commit+pool pass: load L1-hot `oldConv = mapConv[outerIdx]`, save `oldConv` to undo journal, store `newConv = oldConv + deltaConv` in place, and accumulate `relu(newConv) - relu(oldConv)` directly into `vSumGroup`!
    - In `undo()`: rewind the top undo frame linearly into L1-hot `mapSum`/`mapConv`/`indexTable` and decrement `currentVersion`.
    - Bonus: `evaluatePolicy` now reads contiguous L1-resident `mapConv[outerIdx]` with ZERO `versionOuterIndexTable` indirection!
    - Also preserve `matchesRoot` / `tryContinueRoot` by storing a tiny `playedMoves[MAX_MOVES]` history vector on `Accumulator` (checking root continuity in O(ply) without `versionInnerIndexTable`!).
  - **Slice 2 — Speculative 1-Ply Leaf Overlay (Zero-Undo Leaves & Cutoffs!):**
    - In AB search (and MCTS leaves), most evaluated nodes are leaves or immediate beta cutoffs that call `evaluateValue()` and then immediately `undo()` without ever descending deeper or calling `evaluatePolicy()`.
    - When `flushMoveCache` sees a single pending forward move `[+move]` (or `[undo, +sibling]`!) before `evaluateValue()`, compute `newSum` (≤41 × 128B = 5.2 KiB), `deltaConv` (≤145 × 64B = 9.3 KiB), and `overlayValueSum` into a permanent L1-resident **1-ply overlay struct** on `Accumulator`, WITHOUT mutating `mapSum`, `mapConv`, `indexTable`, or pushing an undo journal frame!
    - `evaluateValue()` reads `overlayValueSum` directly.
    - If the next event is `undo()` (leaf return / beta cutoff / sibling switch!): simply set `overlayActive = false` (**0 cycles undo, 0 writes to `mapSum`/`mapConv`/undo journal!!**).
    - If the next event is `evaluatePolicy()` or a deeper child `move()`: materialize/commit the overlay into `mapSum`/`mapConv`/`indexTable` + undo journal in one fast L1 pass (no `VQMapping` re-lookup and no DWConv recomputation!).
- **Expected:** **~12–20% fewer cycles/node** on `mix9svq` AB `BENCH` and `mix9svq` MCTS (`prepareMoveMaps` 12–13% eliminated, `poolMove` 6–7% halved, L1d miss rate dramatically reduced, `evaluatePolicy` gather eliminated).
- **How measured:** Differential unit tests comparing every `evaluateValue` and `evaluatePolicy` output against a frozen CoW reference across random move/undo/sibling/pass/root-continue sequences; interleaved PGO+LTO `perf stat` on `mix9svq` AB `BENCH` and MCTS 1T/4T; ASan + TSan clean.

## Scope

- `eval/mix9svqnnue.cpp` — dedicated in-place `Accumulator` state + exact star-mask scatter/commit/pool + Slice 2 1-ply overlay; update `MixEvaluator<Mapping>` flush logic for `mix9svq`
- `eval/mixcommon.h` — leave `MixAccumulatorState` untouched for `mix10nnue.cpp` (only share small pure helpers like `Power3`, `DX`, `DY`, `getBorderEncoding`)
- `tests/` — comprehensive `mix9svq` accumulator differential test suite (`tests/mix9svq_acc_tests.cpp` or inside `tests/simd_linear_tests.cpp`)

## Function → test-case list (write before code)

`mix9svq::Accumulator` (Slice 1 in-place + Slice 2 1-ply overlay):
- `accumulator_randomMoveUndoTree_valueAndPolicyBitIdenticalToFreshSync` — 200-step random DFS tree (depths 1..25, branches, siblings, edge & corner moves, `x=0`, `x=BS-1`) on BS=15 and BS=9/19; at EVERY visited node assert `evaluateValue` and `evaluatePolicy` (all empty cells) are **bit-identical** to a fresh `syncWithBoard` from empty board!
- `accumulator_singleMoveLeafOverlay_evaluateValueThenUndoRestoresExactBase` — verify leaf overlay returns bit-identical value and `undo()` leaves `mapSum`/`mapConv`/`indexTable`/`valueSum` untouched.
- `accumulator_leafOverlayFollowedByEvaluatePolicy_commitsCleanlyAndMatchesFresh` — test `move -> evaluateValue -> evaluatePolicy -> undo` and `move -> evaluateValue -> move(child) -> evaluateValue -> undo -> undo`.
- `accumulator_siblingMovesUnderParent_overlayReusedWithoutMutatingBase` — test parent + 10 siblings (`move A -> eval -> undo -> move B -> eval -> undo ...`) for both `BLACK` and `WHITE` perspectives; verify bit-identical values and policies.
- `accumulator_pairedMultiMoveFlush_matchesSequentialSingleMoves` — test flushing 2, 3, 4+ queued moves at once (including `BoardPath::materialize` long jump in MCTS!) and verify bit-identical values and policies.
- `accumulator_tryContinueRoot_acceptsCanonicalExtensionAndRejectsDivergentOrPassRoot` — verify `tryContinueRoot` works identically to `matchesRoot` with overlay active or inactive, and handles `Pos::PASS` safely.

## Verification

1. `rapfi_tests --check-asserts-live` aborts and all new + existing tests pass (including ASan and 8-thread MCTS stress with `FORCE_ASSERTION=ON`).
2. `mix9svq` AB `BENCH` bit-identical: **Nodes `4587838`, Hash `4447fd06`** (verify Freestyle, Standard, and Renju!).
3. Built-in `BENCH` bit-identical: **Nodes `17621937`, Hash `8c1f72e5`**.
4. MCTS 1T golden (Freestyle, Standard, Renju, normal + VCN + reclaim) bit-identical with time masked.
5. Retrained PGO+LTO `perf stat` + `perf report` deltas (cycles/node, L1d misses, per-function breakdown) recorded in the todo doc.
