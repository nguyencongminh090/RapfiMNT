# EVAL-03 — Versioned mix9svq accumulator with a fused convolution update

**Status:** done (2026-12-24). Kept versioned rows and fused the convolution update with pooling. Network AB used 12.92% fewer cycles and Standard MCTS 1T used 12.15% fewer cycles than `b94de52`. All 10 search checks matched. See the [implementation](#revised-decision-2026-12-24) and [release measurements](#release-measurements).
**Class:** B (eval accumulator state architecture, **`mix9svq` only, no retraining**). **Must remain 100% bit-identical** on `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS golden outputs.

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md) (§3, §4.1, §5.4).

**Scope guard:** Keep `eval/mix10nnue.*` and `eval/mixcommon.h` unchanged. Only mix9svq changes how it fills the shared version stack.

## Original proposal (superseded)

The proposal and first two slices below document the original cost hypothesis.
The arena turned out to be hot at the depths that matter. The
[fix log](../fix-log.md#2026-12-23--preparemovemaps-costs-14--of-network-ab-cycles-eval-03)
records why the in-place journal missed the original 12–20% target.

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

## Original scope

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

## Premise check at `b94de52` (2026-12-23, before code)

Base binary: `build/eval03-base/pbrain-rapfi`, PGO + LTO from `b94de52` sources (`PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI`), network `BENCH` `4587838 / 4447fd06`.

### Flush shapes (throwaway instrumented build, counters in `flushMoveCache`, 1 thread)

U = undos, F = forwards in the queue of the flushed perspective.

| | network AB `BENCH` | `mcts1t` (Standard, 250K) |
|---|---:|---:|
| flushes for value / for policy | 1,014,140 / 770,901 | 141,877 / 69,270 |
| empty flushes | 211,180 | 16,889 |
| most common shapes (U,F) | (0,2) 474K, (1,1) 378K, (3,1) 167K, (2,2) 143K, (4,2) 111K | (1,1) 35K, (2,2) 23K, (1,3) 19K, (3,1) 17K, (0,2) 14K |
| flushes with U+F >= 6 (long jumps) | 319K, holding 1.48M undos and 0.84M forwards | 86.8K, holding 373K undos and 340K forwards |
| Slice 1: committed undos / forwards | 2,792,563 / 2,792,775 | 522,806 / 522,843 |
| Slice 2 (overlay the last forward of every value flush): committed undos / forwards | 2,054,125 / 2,054,336 (74 %) | 399,272 / 399,309 (76 %) |
| what follows an overlay: cancelled by an undo / committed by a deeper move / committed by `evaluatePolicy` | 738,438 / 77,389 / 197,762 | 123,534 / 1,454 / 16,889 |

So the overlay saves the journal and the undo copy on about a quarter of the moves, in AB and MCTS alike. A first child normally arrives with two pending forwards (each perspective is flushed only when it is to move), which is why the overlay takes the *last* forward of any flush, not only a lone forward.

### Where the base spends (`perf record -F 999`, PGO base, `cycles:u` / `L1-dcache-load-misses:u` / `LLC-load-misses:u` share)

| Function | network AB `BENCH` (40.0G cycles) | `mcts1t` |
|---|---|---|
| `Accumulator::move` | 23.38 % / 23.77 % / 58.49 % | 23.85 % / 30.02 % / 9.04 % |
| `prepareMoveMaps` | **14.28 %** / 9.66 % / 5.91 % | **14.82 %** / 11.47 % / 0.83 % |
| `poolMove` | 6.23 % / 8.26 % / 4.93 % | 7.08 % / 9.65 % / 0.84 % |
| `finishDeferred` | 0.59 % / 0.85 % / 3.77 % | 0.90 % / 1.60 % / 0.95 % |
| `starBlock` | 13.36 % / 25.39 % / 1.64 % | 9.18 % / 22.72 % / 0.10 % |
| `Accumulator::evaluatePolicy` | 3.80 % / 3.20 % / 2.28 % | 2.89 % / 2.10 % / 0.06 % |

`prepareMoveMaps` costs about 2,050 cycles per forward move in AB (5.71G / 2.79M). The LLC misses sit in `move` (mapping row loads), which this change does not touch. Break-even: the in-place undo and journal must cost less than `prepareMoveMaps` + the part of `poolMove` that disappears; the estimate is a mid-single-digit gain, not 12-20 %.

## Test list (written before code, `tests/mix9svq_acc_tests.cpp`)

Synthetic random weight files (raw, all rules, board sizes 1..22; one with large depthwise weights so the int16 convolution sums wrap). The oracle recomputes line shapes, `mapSum`, the full depthwise convolution and the value sums from the stones on the board (shares no code with `move()`); outputs are compared with a freshly synced evaluator.

- `starMaskRows_centreStone_equalsUnionOfApronsWith145Cells`
- `listTouchedOuterCells_allCellsAndSizes_equalClippedApronUnion` (sizes 1, 5, 9, 13, 15, 19, 20, 22, every cell, never a border cell)
- `accumulator_randomMoveUndoTree_stateAndOutputsMatchOracle` (sizes 9/13/15/19/20/22, both nets, jumps of 0..4 undos and 1..4 moves, corners and edges drawn often, value and policy)
- `accumulator_longJump_matchesOracle` (undo 14, play 13)
- `clear_afterMoves_restoresExactEmptyState`
- `evaluateValue_twoPendingMoves_commitsFirstAndOverlaysLast` (BLACK and WHITE perspective)
- `evaluateValue_leafOverlayThenUndo_restoresParentStateExactly` (undo past an active overlay)
- `evaluateValue_siblingsAfterOverlay_reuseCommittedBaseUnchanged` (`[undo, +B]`, `[undo, +C]`, ... for both perspectives)
- `evaluatePolicy_afterLeafOverlay_commitsAndMatchesOracle`
- `evaluateValue_deeperMovesAfterOverlay_commitOverlayFirst`
- `evaluateValue_undoThenReplaySameMove_overlayStaysValid`
- `tryContinueRoot_overlayActiveAfterSearch_acceptsExtensionAndMatchesFresh`
- `tryContinueRoot_divergentPassOrLeafState_rejected`
- `accumulator_denseMapping_matchesOracle` (`DenseMapping` via `makeDenseEvaluator`, 15x15)

Confirmed failing before the implementation: the file does not compile at `b94de52` (no `AccumulatorDump`, `dumpAccumulator`, `starMaskRows`, `listTouchedOuterCells`).

## First experiments (2026-12-23)

Machine: i7-1165G7, clang 21.1.8, preset `x64-clang-AVX512VNNI`, PGO + LTO on every side (`PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh`), base = `build/eval03-base/pbrain-rapfi` (`b94de52`). Binaries: Slice 1 `build/eval03-s1/`, Slice 1+2 `build/eval03-s12/`, versioned-row variant `build/eval03-hybrid/`.

### In-place implementation tested on 2026-12-23

1. `mix9svq::Accumulator` no longer derives from `MixAccumulatorState`. The live board is in the first N*N rows of `mapSum` / `indexTable` and the first (N+2)^2 rows of `mapConv`; the rows after them form a journal stack, one frame per stone (bounded by `MaxInnerChanges` / `MaxOuterChanges`). `valueSumTable` stays versioned. `clear()` copies an empty-board snapshot back.
2. One move kernel: scatter the depthwise deltas into a 13x13 scratch (unclipped, so no border branch), then one pass over the exact star mask clipped to `[1..N]^2` pools `relu(new) - relu(old)` and writes the rows. `Commit` writes new rows in place and old rows to the frame; the overlay writes new rows to the frame and leaves the board untouched, its value sum at `valueSumTable[v + 1]`. Undo of a committed move copies the frame back and subtracts the shape codes; dropping an overlay is free; committing it swaps frame and live rows.
3. Own flush (`Accumulator::flush`) called from `MixEvaluator::evaluateValue` / `evaluatePolicy`: drop the overlay on the first undo, undo the rest, commit an active overlay before new forwards, commit all forwards but the last, overlay the last for value, commit everything for policy. `evaluatePolicy` reads `mapConv[outerIdx]` through an identity table, so `listPolicyCells` and its tests are unchanged. `matchesRoot` is const and reads a per-stone history (`frames`) up to `currentVersion + overlayActive`.
4. Test hooks: `AccumulatorDump`, `dumpAccumulator`, `starMaskRows`, `listTouchedOuterCells` (`eval/mix9svqnnue.h`).

### Correctness

- `rapfi_tests`, asserts live (`--check-asserts-live` exits 134): AVX512VNNI **394/394**, AVX2 **386/386**, ASan (AVX512VNNI) **394/394**, 0 reports. 14 new tests in `tests/mix9svq_acc_tests.cpp`. Mutation check: a clipped star mask column, an incomplete `mapConv` undo, and dropping an overlay instead of committing it each make the new tests abort.
- `scripts/engine_bench.py verify`: **identical** on all 10 cases for Slice 1, for Slice 1+2 and for the versioned-row variant (built-in `17621937 / 8c1f72e5`, network `4587838 / 4447fd06`, 8 MCTS goldens).
- `eval/mix10nnue.*` and `MixAccumulatorState` (`eval/mixcommon.h`): zero diff.
- NOT RUN: 8-thread MCTS stress with a `FORCE_ASSERTION=ON` engine, TSan. Not run because the gate fired.

### Speed (`scripts/engine_bench.py ab`, ratio of medians, pair range, pairs)

| Workload | Slice 1 vs base | Slice 1+2 vs base | versioned-row variant vs base |
|---|---|---|---|
| `mix` cycles | +3.98 % (+3.15 to +4.12, n=5) | +0.93 % (+0.61 to +3.12, n=5) | **-4.21 %** (-4.86 to -3.47, n=5) |
| `mix` instructions / branch-misses | +1.76 % / +2.94 % | +0.77 % / +4.21 % | -1.27 % / -3.68 % |
| `mcts1t` cycles | +3.06 % (+0.95 to +4.99, n=5) | +0.59 % (-0.02 to +0.83, n=5) | **-4.38 %** (-6.63 to -3.88, n=5) |
| `mcts1t` instructions / branch-misses | +2.32 % / -1.79 % | +0.65 % / -1.05 % | -1.66 % / -6.48 % |
| `mcts1t_free` cycles | +2.72 % (+1.94 to +4.40, n=3) | +0.58 % (+0.35 to +1.41, n=3) | not run |
| `mcts1t_ren` cycles | +3.29 % (+2.58 to +3.48, n=3) | +0.88 % (-1.29 to +1.64, n=3) | not run |
| `classical` cycles (control, code untouched) | +0.31 % (-1.17 to +1.39, n=5) | +1.17 % (-0.15 to +2.08, n=5) | +0.29 % (-0.10 to +2.42, n=5) |

Slice 1+2 is within the noise of the untouched control (+1.17 %): **no gain shown**.

### Per-function breakdown, network AB `BENCH` (`perf record -F 999`, `cycles:u`)

| Function | base (40.0G) | Slice 1+2 (40.2G) |
|---|---:|---:|
| `move` (base) / `move<true>` | 23.38 % | 23.27 % |
| `move<false>` (overlay) | | 11.44 % |
| `prepareMoveMaps` | 14.28 % | |
| `poolMove` + `finishDeferred` | 6.82 % | (in `move`) |
| `flush` (includes the in-place undo) | | 4.87 % |
| `memset` (the 13x13 scratch zeroing, a libc call) | 0.65 % | 2.16 % |
| `applyShapes` / `commitOverlay` | | 1.52 % / 0.63 % |
| `starBlock` | 13.36 % | 14.30 % |
| `Accumulator::evaluatePolicy` | 3.80 % | 4.15 % |
| `HashTable::probe` (untouched; one recording) | 0.40 % | 2.18 % |

L1d load misses rose from 5.55G to 6.15G; LLC load misses fell from 2.57M to 1.15M.

Per call (cycles / count from the premise table): base `move` + `prepareMoveMaps` + `poolMove` about 6,290 per forward; `move<false>` about 4,540; `move<true>` about 5,260; in-place undo (`flush` + `applyShapes`) about 1,250 per committed undo; scratch `memset` about 310 per move; `commitOverlay` about 900 each. The new kernel is cheaper than the old one, and the in-place undo, the double store of a commit and the overlay commits use the saving up.

### Decisions by slice

| Step | Compared with | Network AB cycles | MCTS 1T cycles | Decision |
|---|---|---:|---:|---|
| Slice 1 (in place + journal, no overlay) | base | +3.98 % | +3.06 % | slower; kept only as the base for Slice 2 |
| Slice 1+2 (+ leaf overlay) | base | +0.93 %, not shown | +0.59 %, not shown | no gain, rejected |
| Versioned-row variant (experiment) | base | **-4.21 %** | **-4.38 %** | basis for the revised design |

The versioned-row variant keeps the per-version `uint16_t` index tables of the old arena (one 1 KB copy per move) but uses the new kernel: old rows are read through the version tables, new `mapSum` / shape / `mapConv` rows are written once into the next free rows (only the <= 145 star-mask cells, not the 169-cell box), with the L1 scratch, the clipped star mask and the fused pool pass, and the scratch zeroing kept inline (`no_builtin("memset")`). Undo is `currentVersion--` again, `clear()` is version 0, and no overlay is needed. Its `eval/mix9svqnnue.cpp` is in `build/eval03-hybrid/` (full file and a patch against `b94de52`; it still carries the unused overlay code and needs the header, `mixevaluator.h` and test changes of the working tree). The revised decision below resolves the original constraint on index tables.

### Deviations from the todo and the instruction

1. The overlay takes the last forward move of any value flush, not only a lone forward or `[undo, +move]`: a first child arrives with two pending forwards (each perspective is flushed only when it is to move).
2. `clear()` restores an empty-board snapshot built once; with in-place rows, resetting the version is not enough.
3. No paired First/Second pooling and no sibling reuse for mix9svq.
4. `matchesRoot` stays const: effective depth `currentVersion + overlayActive`, history of (x, y, perspective colour) per stone. Pass and non-canonical roots are handled as before by `isCanonicalRoot` / `seedMoveCaches`.
5. The journal is the tail of the `mapSum` / `mapConv` allocations, bounded by `MaxInnerChanges` / `MaxOuterChanges`, allocated once per accumulator.
6. `listPolicyCells` gets an identity outer table, so the EVAL-05 kernel and its tests are unchanged.
7. `moveCache` in `GroupedEvaluator` (`eval/mixevaluator.h`) moved from `private` to `protected` so mix9svq can flush with its own policy. Access only; `flushMoveCache` and `applyPairedMoveCache` are unchanged and still used by mix10.
8. The depthwise scatter writes into an unclipped 13x13 scratch (no border branch); only the clipped star-mask cells are read, journaled and pooled, so the `mapConv` border ring is never written.
9. Tests drive the public evaluator with synthetic weight files (raw format, all rules, sizes 1..22) instead of an accumulator built in the test, and compare against a scalar recompute rather than a frozen copy of the CoW accumulator. `DenseMapping` is covered through `makeDenseEvaluator`.

### Claims that did not hold

- "~12-20 % fewer cycles/node": Slice 1+2 gave none. The recorded cause (cold copy-on-write arena allocation) is not what the 14 % of `prepareMoveMaps` paid for; see `docs/fix-log.md` 2026-12-23.
- "`evaluatePolicy` gather eliminated": `evaluatePolicy` did not get faster (3.80 % -> 4.15 %).

## Revised decision (2026-12-24)

Keep versioned rows. The journal spent the saving on undo and the extra stores. The
versioned prototype won both the original paired run and a separate review run
(`review-hybrid.json`). Reuse the original `MixAccumulatorState` for allocation, clear,
history and constant-time undo. Change only how mix9svq produces the next version.
Use a precomputed list of the affected cells and fuse the output write with pooling.
Round each depthwise product individually and preserve int16 wrap before ReLU.
The decision depends on whole-engine cycles for both network AB and MCTS 1T,
with identical search output. The first versioned prototype provides a second
comparison to separate the effects of the subsequent optimizations.

### Revised test list before implementation

Keep the scalar oracle, clipping, random walk, dense mapping, long jump, clear and
root rejection tests. Replace the overlay-specific expectations with these checks.

- `evaluateValue_twoPendingMoves_materializesBothVersions` (both sides)
- `evaluateValue_twoUndos_restoresParentExactly`
- `evaluateValue_siblingsAfterUndo_matchOracle`
- `evaluatePolicy_afterValue_preservesVersionAndMatchesFresh`
- `evaluateValue_descendAndUnwind_restoresEarlierVersion`
- `evaluateValue_undoThenReplaySameMove_preservesVersion`
- `tryContinueRoot_pendingLeafUndos_acceptsExtensionAndMatchesFresh`
- `accumulator_fullBoardThenRewind_matchesOracle` (allocation limits and return to version zero)
- `accumulator_sharedVqRows_shapesAndSumsMatchOracle` (different line codes can select the same row)
- `evaluateValue_passAndUndoPass_keepBothPerspectivesConsistent` (no version for a pass)
- `accumulator_extremeDirectChannels_matchWideOracle` (signed 10-bit limits on the largest board)

The direct half of the 64-channel sum can use a narrow **per-move** group delta.
At most eight cells of each line intersect any one group on a 22x22 board.
Off-center, one row changes by at most 1023 per channel. At the center, four rows
are replaced and the ReLU result is in [0, 2044]. Thus even an arbitrary partial
sum fits in a signed 16-bit lane (32 × 1023 without the center or 28 × 1023 + 2044
with it). Keep all persistent sums and all convolution group deltas in int32.

### Implementation and deviations from the plan

- `MixAccumulatorState` already provides allocation, version 0, the row indices, root
  checks and undo. Reuse those parts unchanged. The two mix9svq heads use
  `applyMoveCache` instead of the paired flush. Every stone produces a complete
  version. A sibling or a jump into the middle of a run needs no deferred pool,
  journal swap, shape replay or special history. The only change in `GroupedEvaluator`
  is protected access to the pending queues. Mix10 still uses its paired path.
- Build one immutable `MovePlan` per square, once per board size across perspectives
  and workers. Each plan lists up to 40 off-center inputs and the clipped union of
  at most 145 playable outputs. Grouping outputs in advance lets each pool sum stay
  in registers. The center uses the four new features directly, saving four old
  mapping loads. Off-center lookups prefetch the two rows when resolving the codes.
- Accumulate depthwise differences at padded **board** coordinates. Consume and clear
  each playable slot as part of writing its single new row. The next move therefore
  starts with zero deltas even after a clear, undo or sibling change. The border
  can accumulate arbitrary deltas because no playable coordinate ever aliases it.
  This removes the separate 169-row scratch clear. A move still copies both index
  tables (1,028 bytes on 15×15). It does not copy or zero a rectangle of output rows.
- Memory trade-off on x86-64: the original arenas stay allocated. Each perspective
  adds a 36 KiB scratch (18,496 bytes addressed on 15×15), plus a pointer. A
  15×15 table of 225 × 624 bytes adds about 137 KiB shared by all workers. Tables
  for other sizes are allocated on first use and live until process exit.
- No weight changes, approximations, search changes or head changes. The dump and
  geometry hooks compile only into `rapfi_tests`. The old overlay failed the new
  oracle check at `d.version == board.nonPassMoveCount()` before the implementation.

### Experiments used to select the kernel

1. A first PGO version grouped the outputs but still cleared a 13×13 scratch. It
   tested for equal codebook rows. Against the 2026-12-23 versioned prototype,
   AB ran 11.22% fewer instructions but had 10.55% more branch misses. AB cycles
   fell 1.74% (−3.33 to −0.11, two pairs). Standard MCTS 1T cycles were inconclusive
   (−0.45%, −4.45 to +0.99, three pairs). The PGO counters showed equal rows in
   only 49,586 of 96,925,922 off-center updates (0.051%). Drop the branch.
2. For screening only, replayed 281,152 forward moves from a 115K Standard MCTS 1T
   trace three times per invocation, resetting the two version depths to match
   the trace. The narrow direct sums with the 13×13 clear took 4.65–4.92G cycles.
   Consuming and clearing deltas by board coordinate took 4.38–4.68G in the same
   two pairs. A flat output loop cut branch misses but cost more than the grouped
   pool. These are local kernel experiments with test objects. The decision below
   uses whole-engine PGO runs.

### Geometry correction before final verification

The previous mask test shared the assumption that clipping a dilated star
equals dilating the clipped inputs. Exhaustively check the inverse relation
instead. For each playable output, scan its on-board 3×3 neighborhood for an
input that lies on one of the four lines at distance at most five. Cover all
3,795 stone positions on sizes 1..22.

- `listTouchedOuterCells_centerStone_touches145Cells`
- `listTouchedOuterCells_allCellsAndSizes_equalClippedApronUnion` (exact per-square plans)

The inverse test failed on the clipped mask (`count == int(expected.size())`).
At size 15, 144 positions had one to three extra outputs, 240 in total.
The final constructor expands only playable inputs, then enumerates the marked
outputs in the nine disjoint group rectangles. The exact total across all
stones is 20,329 playable convolution rows, plus 289 initial rows.
The edge correction removes redundant work and leaves outputs unchanged.

### Verification on the revised implementation

- Clang 21.1.8, AVX-512 VNNI **398/398**, AVX2 **390/390**, including 18 accumulator
  tests. Both `--check-asserts-live` sentinels aborted with status 134. The random
  walks use 200 steps per board size and weight set. A full-board run includes
  an initial pass on odd sizes so the same perspective traverses the whole stack
  and rewinds it.
- 8 threads, `FORCE_ASSERTION=ON`, MCTS with edge mass 0.99, 32 MiB
  (`INFO MAX_MEMORY 33554432`), the three-stone `engine_bench.py` position.
  Each of Freestyle, Standard and Renju reached 400K nodes, reclaimed four
  times, returned a move and exited 0.
- ASan passed **398/398** with no reports. Both sanitizer builds aborted on
  `--check-asserts-live` as expected. The unsuppressed TSan suite completed all
  398 tests and reported 2,847 race warnings, all in `search/hashtable.cpp`.
  The unsuppressed 8-thread Standard engine at 20K nodes and 32 MiB reproduced
  the same sites on both sides. The baseline reported 336 warnings and the
  candidate 440, all at lines 66, 208, 212, 213 or 281. Both returned a move
  and exited 66. Suppressing only `Search::HashTable::` and `Search::TTEntry::`
  for a repeat of the candidate engine yielded no reports and exit 0. The
  existing transposition-table races remain open and outside EVAL-03.
- Retrained the Clang AVX-512 VNNI PGO+LTO binary with both built-in and
  network BENCH. `scripts/engine_bench.py verify` matched `b94de52` in **10/10**
  cases. Built-in BENCH returned `17621937 / 8c1f72e5` and network BENCH
  returned `4587838 / 4447fd06`. Both cover Freestyle, Standard and Renju.
  The six 200K 1T MCTS cases at edge mass 0.99 and 1.0 matched after masking
  timing fields, including one to nine graph reclaims per case. The two 50K
  Standard VCN cases (VC3 and VC2) matched as well.

## Release measurements

Intel Core i7-1165G7, Clang 21.1.8, `x64-clang-AVX512VNNI`, PGO+LTO.
The baseline is the 2026-12-23 build of `b94de52`. The first prototype is
the versioned variant from that day. Each has its own profile. The candidate
uses a fresh profile from the final sources.

```sh
PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI
base=build/eval03-base/pbrain-rapfi
new=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
scripts/engine_bench.py verify "$base" "$new"
scripts/engine_bench.py ab "$base" "$new" exact mix:5 mcts1t:5 mcts1t_free:3 mcts1t_ren:3 classical:3 mcts4t:3
scripts/engine_bench.py ab build/eval03-hybrid/pbrain-rapfi "$new" vsHybrid mix:3 mcts1t:3
```

Interleaved `perf stat` pairs with order reversed on alternate pairs. Entries
are the percent change in the ratio of medians followed by the minimum and
maximum paired changes in brackets. “Not shown” means the pair range crosses
zero. MCTS uses edge mass 0.99 at 250K nodes (1T) or 600K (4T). The stock
driver inherits 32 MiB from `default_tt_size_kb`. All 11 timed 1T pairs across
three rules matched after masking timing fields and each run reclaimed twice.

| Reference | Workload | Pairs | Cycles (%) | Instructions (%) | Branch misses (%) |
|---|---|---:|---:|---:|---:|
| `b94de52` | Network AB | 5 | **−12.92** [−15.25, −10.37] | −16.36 [−16.36, −16.36] | +4.52 [+3.71, +5.22] |
| `b94de52` | Standard 1T | 5 | **−12.15** [−14.77, −2.94] | −18.46 [−18.46, −18.46] | +3.53 [+2.48, +5.66] |
| `b94de52` | Freestyle 1T | 3 | −15.58 [−22.22, −13.94] | −18.68 [−18.68, −18.68] | +4.18 [+2.09, +4.74] |
| `b94de52` | Renju 1T | 3 | −19.71 [−23.06, −11.43] | −18.09 [−18.09, −18.09] | −0.07 [−1.44, +1.64] not shown |
| `b94de52` | Built-in AB | 3 | +1.30 [−1.94, +4.41] not shown | +0.34 [+0.34, +0.34] | −0.55 [−0.86, −0.35] |
| `b94de52` | Standard 4T | 3 | −9.05 [−12.82, −5.24] | −17.84 [−17.93, −16.87] | +3.06 [+2.91, +3.74] |
| First prototype | Network AB | 3 | −8.53 [−9.22, −6.71] | −15.29 [−15.29, −15.29] | +8.79 [+8.03, +9.42] |
| First prototype | Standard 1T | 3 | −10.84 [−13.00, −8.11] | −17.09 [−17.09, −17.09] | +10.03 [+9.97, +10.80] |
| `b94de52`, 256 MiB | Standard 1T | 3 | −10.49 [−12.94, −5.29] | −18.87 [−18.87, −18.87] | +3.56 [+3.31, +4.67] |

With 4,587,838 search nodes, network BENCH went from **9,390 to 8,176
cycles/node** (43.080G to 37.512G total, including initialization and the move
benchmark). The classical control shows no consistent change in cycles.
4T is directional only because scheduling changes the work done. Use the
deterministic AB and 1T comparisons for the decision.

The last row repeats the 250K search with `INFO MAX_MEMORY 268435456`
immediately after `START 15`. All three pairs matched with zero reclaims.
The additional `perf stat` counters showed no consistent difference in misses.
L1d load misses were +0.10% [−0.07, +0.87] and LLC load misses +11.16%
[−2.34, +23.90], both not shown. The cycle saving held with and without
graph reclamation.

The separate release check against the December 14 binary in
`build/yixin-net/pbrain-rapfi` matched the network signature in all three
pairs. Cycles changed by −24.00% [−25.00, −22.19], instructions by −30.21%
[−30.21, −30.21] and branch misses by −14.36% [−14.96, −14.34]. This
comparison includes other work since that release. Only the comparisons
against `b94de52` isolate EVAL-03.

### Where the cycles went

`perf record -F 999 -e cycles:u,L1-dcache-load-misses:u,LLC-load-misses:u`,
then `perf report --stdio --no-children`. For network AB the recording order
was base, candidate, candidate, base. Both recordings per side had the correct
signature. The table gives mean self-sample shares for AB and one profile per
side for Standard 1T at 256 MiB. Dashes indicate that the separate passes
disappeared from the mix9svq call path.

| Function | AB cycles, base → final | AB L1d misses, base → final | AB LLC misses, base → final | MCTS cycles, base → final |
|---|---:|---:|---:|---:|
| `Accumulator::move` | 25.55% → 37.91% | 24.05% → 43.14% | 58.11% → 71.18% | 24.69% → 37.16% |
| `prepareMoveMaps` | 13.93% → — | 9.54% → — | 4.39% → — | 16.03% → — |
| `poolMove` | 6.25% → — | 8.04% → — | 5.00% → — | 7.12% → — |
| `finishDeferred` | 0.56% → — | 0.93% → — | 2.76% → — | 0.91% → — |
| **Four functions combined** | **46.29% → 37.91%** | 42.57% → 43.14% | 70.27% → 71.18% | **48.75% → 37.16%** |
| `starBlock` | 12.32% → 14.50% | 25.84% → 25.57% | 2.98% → 3.24% | 9.72% → 11.06% |
| `Accumulator::evaluatePolicy` | 3.90% → 4.88% | 2.95% → 3.12% | 1.98% → 2.79% | 2.71% → 3.19% |
| `HashTable::probe` | 0.31% → 0.90% | <0.1% → <0.1% | 0.08% → 0.21% | 1.02% → 1.10% |

The four update functions account for roughly **20.06G → 14.38G cycles**
in AB, down 28.3% across the two profiles per side. This estimate excludes
out-of-line libc copies. The total sampled AB counts averaged 43.35G → 37.94G
cycles, 5.580G → 5.563G L1d load misses and 8.85M → 8.26M LLC load misses.
The instruction reduction and the nearly flat L1d counts point to less work
per move. A smaller arena was unnecessary. The unchanged TT probe measured
0.27% and 0.34% on the baseline, 0.90% and 0.89% on the candidate. These
profiles do not establish a cause for that shift.

### Decision

Keep the fused versioned update. It beat both the original engine and the first
versioned prototype in every paired network AB and Standard 1T run. The added
scratch space and higher branch-miss count are the costs. Keep the original
undo and root logic. Drop the in-place journal and leaf overlay. Search output
matched, so no self-play or playing-strength claim is needed. The performance
measurements apply to this AVX-512 VNNI machine. AVX2 was checked for correctness.
