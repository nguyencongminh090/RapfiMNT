# EVAL-03 — execution guidance

Task: `docs/todo/EVAL-03-mix9svq-inplace-accumulator-overlay.md`.

## Revised approach (2026-12-24)

Use the [revised decision and measurements](../todo/EVAL-03-mix9svq-inplace-accumulator-overlay.md#revised-decision-2026-12-24)
for the implementation. Keep the version stack and constant-time undo. The journal and
leaf overlay below lost their performance comparison.

- Build per-size plans from playable line inputs. Expand those inputs to 3×3 footprints
  and enumerate the marked outputs in group order. Clipping only the final mask of an
  unbounded star does extra work near the edges.
- Keep a private padded delta board for each perspective. Clear each playable slot in
  the pool that consumes it. Every intermediate version has complete value sums, so
  mix9svq can use the existing single-move flush for both heads.
- The signed 10-bit bound only applies to per-move direct-channel deltas. Round each
  depthwise product separately, add the convolution delta with int16 wrap before
  ReLU, and widen the difference before pooling. Recheck the bounds if the network
  format or maximum board size changes.
- Verify every square at sizes 1 through 22, including clipped diagonals. Compare the
  state to the scalar oracle, check both BENCH signatures, all MCTS goldens and
  multi-threaded stress. Compare the release build against the original versioned
  engine and the first versioned prototype.

## Original experiment (superseded)

1. **Do NOT modify `MixAccumulatorState` in `eval/mixcommon.h`** — `mix10nnue.cpp` inherits from it. Instead, decouple `mix9svq::Accumulator` from `MixAccumulatorState` (giving `mix9svq::Accumulator` its own private in-place state inside `eval/mix9svqnnue.cpp`) while keeping `mix9svq::MixEvaluator` implementing `Evaluation::Evaluator` (or `GroupedEvaluator`).
2. **Precompute exact star-mask geometry:**
   - For any stone at `(x, y)` on `boardSize`, the touched inner cells are the center + up to 40 line cells (`dist ∈ [-5, 5]`), and the touched padded `mapConv` cells `(ox, oy) ∈ [1..boardSize]²` are the exact union of 3×3 aprons around those cells (a compile-time 13×13 relative bitmask of `145` set bits out of `169`, clipped to `[1..boardSize]`!).
   - Map each touched `(ox, oy)` in the clipped 13×13 box to a compact slot `0..touchedCount-1` (or index a fixed `13×13 = 169` L1-hot `alignas(64) int16_t deltaConv[169][32]` = 10.8 KiB scratch array directly by `(oy - box.y0) * 13 + (ox - box.x0)` — zero indirection in the 3×3 scatter loop!! — and only zero/commit/journal the `touchedCount ≤ 145` masked slots!!).
   - **Pro tip:** Addressing `deltaConv` by `(dy_rel) * 13 + (dx_rel)` keeps the scatter inner loop 100% branchless and direct-indexed, while iterating only the 13 row bitmasks `uint16_t rowMask[13]` (via `pop_lsb`) during zeroing, commit, and pooling skips the 24 untouched corner slots with ~13 instructions total!
3. **Build Slice 1 first, verify 100% bit-identity & measure:**
   - Undo journal sizing: max game ply is `boardSize * boardSize` (225 on 15×15, 484 on 22×22), max 41 inner + 145 outer cells per ply — wait: in `move()`, `MaxInnerChanges[15] = 7646`, `MaxOuterChanges[15] = 23699` (wait: an actual game places at most 225 stones and early/late stones clip against edges, OR just allocate a flat bump-stack of `undoInner[MAX_PLY * 41]` or `std::vector` reserved to `MaxInnerChanges[boardSize]` / `MaxOuterChanges[boardSize]`? Wait: `41` inner × `128B` = 5.2 KiB/ply; across search depth ≤ 40 plies, only the top ~5–10 plies (~150 KiB) are ever active in L2!! Allocate `MAX_BOARD_SIZE*MAX_BOARD_SIZE` capacity via `alignedArrayAlloc` once per worker, and only the active top-of-stack plies are ever touched in cache!).
   - Verify `mix9svq` AB `BENCH` (`4587838 / 4447fd06`) and MCTS golden are 100% bit-identical after Slice 1, and record Slice 1 PGO `perf stat` numbers!
4. **Build Slice 2 (1-ply leaf overlay) on top of Slice 1:**
   - Add an `Overlay` member on `Accumulator`:
     - `bool active = false; Color pieceColor; int8_t x, y;`
     - `int changeCount; OnePointChange changes[41];` (or `(innerIdx, newIndexRow, newMapSum[64])`)
     - `int touchedCount; uint16_t touchedOuterIdx[145];`
     - `alignas(64) int16_t deltaConv[169][32];` (reuse the EXACT same L1-hot scratch buffer!!)
     - `alignas(64) ValueSumType valueSum;`
   - In `MixEvaluator::evaluateValue`: if `moveCache[self]` reduces to **0 undos + 1 forward move** (or **1 undo of the current overlay + 1 forward move** — sibling switch!!):
     - Discard old overlay if any (`overlay.active = false`), run `acc.moveOverlay(weight, color, x, y)` (computes `newSum` into `overlay.newMapSum`, scatters into `overlay.deltaConv`, pools `relu(mapConv[o] + deltaConv) - relu(mapConv[o])` into `overlay.valueSum` WITHOUT touching `mapSum`, `mapConv`, `indexTable`, or the undo journal!), clear `moveCache[self]`, and call `acc.evaluateValue(head)` reading `overlay.valueSum`!
   - If `evaluatePolicy` is called while `overlay.active`, OR if `flushMoveCache` sees additional forward moves while `overlay.active`, call `acc.commitOverlay()` first (copies `overlay.newMapSum` → `mapSum` saving old to undo journal, adds `overlay.deltaConv` → `mapConv` saving old to undo journal, copies `overlay.valueSum` → `valueSumTable[++currentVersion]`, sets `overlay.active = false`).
   - If `flushMoveCache` sees an `undo` while `overlay.active`: just `overlay.active = false` and consume that 1 undo from `moveCache` (**0 cycles!!**)!
5. **Preserve paired-move optimization for multi-move MCTS jumps (`BoardPath::materialize`):**
   - When `moveCache` has 2+ forward moves (common in MCTS jumps), either commit sequentially into L1-hot `mapSum`/`mapConv` (which is already much faster than CoW!) AND optionally accumulate `deltaConv` across consecutive moves before pooling once if `perf` shows `poolMove` is still noticeable in MCTS!

## Pitfalls

- **Sign/rounding identity of `mapConv`:** `int16_t` addition wraps identically ONLY if intermediate sums don't overflow, and `deltaConv` is summed from `mulhi(convW, newFeats) - mulhi(convW, oldFeats)` (which is already how `PoolMode::Single` in `mix9svqnnue.cpp:629-632` computes `deltaConvF` and adds it to `oldF` at line 516!). Verify `int16_t` arithmetic order is 100% identical (wrapping two's-complement addition is associative and commutative!).
- **Padded border apron of `mapConv`:** `scatter` writes to `dy ∈ [0..2], dx ∈ [0..2]` around `(xi, yi)` (inner coords `0..boardSize-1`), which maps to outer coords `ox = xi + dx ∈ [0..boardSize+1]`, `oy = yi + dy ∈ [0..boardSize+1]`. Cells on the 1-cell outer border (`ox == 0 || ox == boardSize+1 || oy == 0 || oy == boardSize+1`) are NEVER read by `poolBox` or `evaluatePolicy`! Guard `1 <= ox && ox <= boardSize && 1 <= oy && oy <= boardSize` when scattering into `deltaConv` (or include the border ring in the 15×15 box if simpler, but NEVER pool border cells into `valueSum`!). Check `mix9svqnnue.cpp:637-647` carefully!
- **`x < 1` or `y < 1` edge coordinates:** Test ALL 4 corners `(0,0)`, `(0,14)`, `(14,0)`, `(14,14)` and non-15 board sizes (`9, 13, 19, 20`) in unit tests!
- **`tryContinueRoot` / `matchesRoot`:** When reusing a worker across consecutive moves, `overlay.active` MUST be accounted for (simplest: commit or discard overlay properly when checking/continuing root!).
- **Two perspectives (`BLACK` and `WHITE`) are independent:** Never share scratch buffers across threads, and each perspective (`accumulator[BLACK]`, `accumulator[WHITE]`) owns its own `overlay`.

## Do not touch

- `eval/mix10nnue.*` and `MixAccumulatorState` in `eval/mixcommon.h` (zero diff for `mix10`).
- `Head` weight structs or value/policy head math (handled in `EVAL-04` and `EVAL-05`).
- `VQMapping` reordering (handled in `EVAL-02`).

## Original verification checklist

1. All differential & edge-case unit tests pass with asserts live (`--check-asserts-live`), ASan clean.
2. `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS 1T golden (Freestyle/Standard/Renju + VCN) are 100% bit-identical.
3. 8-thread MCTS stress test with `FORCE_ASSERTION=ON` passes cleanly.
4. Retrained PGO+LTO `perf stat` & `perf report` numbers recorded for Slice 1 and Slice 2 in the todo doc.
