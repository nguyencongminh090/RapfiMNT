# EVAL-02 — execution guidance

Task: `docs/todo/EVAL-02-mix9svq-vq-codebook-locality.md`.

## Approach (recommended order)

1. **Slice 1 — Deterministic static `VQMapping` codebook reordering:**
   - Reuse the EXACT `get_border_encoding(left, right)` logic from `MixAccumulatorState::initIndexTable()` (`eval/mixcommon.h:492-526`) — extract it as a shared inline helper in `eval/mixcommon.h` so the border encoding is never duplicated or allowed to drift!
   - **CRITICAL DIRECTION CONVENTION** (verified in our Python audit!): in `Accumulator::move`, `xi = x + dist * DX[dir]` and `newShape = oldShape + dPower3 * Power3[dist + 5]`. For a cell with border distances `(left, right)`, valid stone offsets `dist` are in `[-right, +left]`, so `dist + 5` is in **`[5 - right, 5 + left]`** (NOT `[5 - left, 5 + right]`, which overflows `ShapeNum`!). Assert `shape < ShapeNum` on every enumerated shape!
   - Accumulate `uint64_t score[65536]` for `m ∈ {0, 1}` over all distinct `(left, right)` pairs on a 15×15 board (weighted by multiplicity on 15×15): 0-stone (`+10000`), 1-stone (`+200`), 2-stone (`+5`), plus 3-stone on interior/near-center `(left == 5 && right == 5)` (`+1`) for stones within `[-3, +3]` of center. That takes ~15–25 ms in C++.
   - Stable-sort indices `0..65535` descending by `score`, build `invPerm[old] = new`, permute `rows[m]` into a temporary buffer and copy back, then remap every `indices[m][s] = invPerm[indices[m][s]]`.
   - Call only on `VQMapping` (SFINAE / `if constexpr (std::is_same_v<Mapping, VQMapping>)` in `MixWeightLoader::load`). `DenseMapping` has no `indices` table and is untouched.
2. **Slice 2 — Prefetch lead tuning in `Accumulator::move`:**
   - Prefetch `w.mapping.rows[c.mappingIdx][c.oldRowIdx]` and `newRowIdx` for the first 3–4 entries right inside `updateLines` (or immediately after `updateLines`, before processing center `i = -1`!), then prefetch `i + lead` in the main loop. Sweep `lead ∈ {1, 2, 3, 4}` on PGO+LTO `mix9svq` `BENCH` and keep the empirically best value.
   - Also check whether hoisting `w.head.feature_dwconv_weight[0..8]` into local SIMD registers before the `for (int i = -1; i < changeCount; ++i)` loop removes memory loads in `Accumulator::move` (verify via `objdump -d`!).
3. **Slice 3 (Benchmark-gated) — 10-bit split-packed rows:**
   - Only attempt AFTER Slice 1+2 numbers are recorded! With Slice 1 putting 80%+ of lookups into the first 256 KiB (L2) and 63% into 32 KiB (L1d), the L3 miss rate may already drop dramatically; verify via `perf stat` (`LLC-load-misses:u`) whether Slice 3 still wins net cycles after Slice 1+2 + `MEM-01`! If not, document the measurement and close Slice 3 as unneeded.

## Pitfalls

- **Non-15×15 board sizes (`mix9svqfreestyle_bsmix.bin.lz4`):** `WeightRegistry` caches a single `Weight<VQMapping>` loaded by path (board-size agnostic!). Computing the static prior using `BS = 15` is valid for ALL board sizes because `rows` reordering is a **100% lossless bijection** on all `442,503` shapes — any board size (9×9 .. 22×22) still produces bit-identical results and still gets the 0/1/2-stone interior & border hotness locality!
- **Do NOT touch `eval/mix10nnue.*` or `DenseMapping`:** keep changes strictly scoped to `VQMapping` in `eval/mix9svqnnue.cpp`.
- **Memory peak at load time:** Permuting `rows[m]` one `m` at a time needs only an 8 MiB temporary buffer (freed immediately after `load`), or in-place cycle permutation (0 extra memory!). Prefer in-place cycle permutation so load-time RSS doesn't spike by 8 MiB.

## Do not touch

- `eval/mix10nnue.*`, `eval/weightloader.h`, on-disk `.bin.lz4` format.
- `MixAccumulatorState` version stack (deferred to `EVAL-03`).

## Definition of done

1. All unit tests pass with asserts live (`--check-asserts-live`).
2. `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS 1T golden (Freestyle/Standard/Renju) are bit-identical.
3. PGO+LTO `perf stat` (`cycles:u`, `L1-dcache-load-misses:u`, `LLC-load-misses:u`, `dTLB-load-misses:u`) and load-time delta recorded in the todo doc.
