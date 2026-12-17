# EVAL-04 — `mix9svq` value head: AVX-512 fused `starBlock`, multi-slot `group` & `quad` cache, and channel-sorted NNZ skipping

**Status:** open (2026-12-17)
**Class:** B (eval SIMD kernels & caching, **`mix9svq` only, no retraining**). **Must remain 100% bit-identical** on `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS golden outputs.

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md) (§4.1, §5.2, §5.3, §6).

**Scope guard:** `eval/mix10nnue.*` is **out of scope** (zero diff).

## Decision note (what / expected / how measured)

- **What:**
  `evaluateValue` takes **12.66% of `mix9svq` AB** and **8.96% of `mix9svq` MCTS** (90.6% of its MACs are in the 13 `starBlock<64, 64>` calls: 9 regional groups + 4 quadrants).
  1. **AVX-512 fused `starBlock` (`eval/mix9svqnnue.cpp:324-476`):** Currently only `IT == simd::AVX2` has a fused `starBlock`; AVX-512 falls into the unfused `else` path which runs `linear(up1) -> crelu(up1) -> linear(up2) -> crelu(up2) -> dot2`, broadcasting `input[64]` twice, spilling `upi32[128]` / `up1[128]` / `up2[128]` to stack, and executing 5 cross-lane `vpermd` permutes. On AVX-512 (32 ZMM registers!), keep all 8 ZMM accumulators of `up1` AND all 8 ZMM accumulators of `up2` in registers simultaneously (16 ZMMs), broadcast each 4-byte `input` chunk ONCE, pre-permute `up1`/`up2` rows at load time (`preprocess(StarBlockWeight&)`) so `vpackssdw` + `vpacksswb` lands in exact `dot2` lane order with **0 `vpermd` permutes** and **0 stack spills**, feed `dotsum` directly to `value_corner_down` (keeping `EVAL-01` `+128` input-bias trick!).
  2. **Benchmark sparse `up2` (`up1 > 0`, 59.8% zero on `quad`, 46.1% overall) vs fused dense `up1+up2`:** Because `InSize = 64 B = 1 ZMM`, computing `up1` first and running 1-ZMM row-dots + `hsum4` only on active rows (`up1[r] > 0`) cuts `quad.up2` MACs by **−59.8%** bit-exactly. Benchmark on AVX-512 VNNI against fused dense `up1+up2` (especially on `value_quad`); keep whichever is faster!
  3. **Multi-slot (2-way / 4-way LRU) cache for `group[3][3]` AND new cache for `value_quad[2][2]` with 9-bit `dirtyGroupMask` (`eval/mix9svqnnue.cpp:191-195, 724-784`):**
     - Current 1-slot `group` cache thrashes on sibling moves in AB (moving away from parent + reverting back = 2× misses; 1-slot 7.0% → 2-slot 12.9% → 4-slot 17.6% even on center-clustered positions, higher on spread boards; 4 slots = only 4.6 KiB in L1d!).
     - `value_quad` currently has **zero caching** (runs all 4 `starBlock`s unconditionally). Track a 9-bit `dirtyGroupMask` during `evaluateGroup`; if `(dirtyGroupMask & quadMask[q]) == 0 && sameBucket` (or on 2/4-slot input hit after `avg`), copy the cached 64-byte `quadOutput[q]` into `layer0` in **1 ZMM load+store**, skipping `avg` and `starBlock` completely!
  4. **Load-time channel permutation + 4-byte NNZ chunk skipping (`word == 0`) on `value_l1` (320→64), `value_l2` (64→64), `value_l3` (64→4):** Permuting `value_quad` output channels (and `value_l1` / `value_l2` hidden channels) by zero-rate at load time raises 4-byte all-zero chunk rates (`z4`) from **10.4% → 22.9%** (`value_l1`), **12.5% → 24.8%** (`value_l2`), **15.2% → 29.4%** (`value_l3`), skipping `vpdpbusd` on zero chunks (`if (word == 0) continue` or NNZ index list) bit-exactly! Benchmark NNZ skip overhead vs dense on PGO+LTO and keep only layers where it gives a net cycle win.
- **Expected:** **~3–5% fewer cycles/node** on `mix9svq` AB `BENCH` and `mix9svq` MCTS, 100% bit-identical.
- **How measured:** `simd_linear_tests.cpp` parity tests against scalar reference; interleaved PGO+LTO `perf stat` & `perf report` on `mix9svq` AB `BENCH` and MCTS 1T/4T.

## Scope

- `eval/mix9svqnnue.cpp` — AVX-512 fused `starBlock` + load-time lane prepack in `MixWeightLoader::preprocess(StarBlockWeight&)`, 2/4-way `group` & `quad` caches with `dirtyGroupMask`, optional `value_l1..3` NNZ channel permutation
- `eval/simd/linear.h` — optional opt-in NNZ chunk-skipping affine helper (leaving `mix10` callers untouched)
- `tests/simd_linear_tests.cpp` — bit-exact tests for AVX-512 fused `starBlock`, sparse `up2` (if kept), NNZ linear, and multi-slot `group`/`quad` cache

## Function → test-case list (write before code)

`starBlock` (AVX-512 fused + prepacked `StarBlockWeight`):
- `starBlock_avx512Fused_randomAndBoundaryInputs_matchesUnfusedScalarReference` — 1,000 randomized `u7` inputs + all-0, all-127, extreme biases/weights; assert every output byte matches unfused reference bit-for-bit.
- `starBlock_avx512Fused_preservesEval01BiasedDownProjection` — confirm `foldValueCornerDownInputBias` + `linearInputBiased128` still matches scalar signed reference after `up1`/`up2` prepacking.
- `starBlock_nonAvx512Build_stillCompilesAndMatchesReference` — verify AVX2-only and non-VNNI builds stay bit-identical.

Multi-slot `group` & `quad` cache (`Accumulator::evaluateValue`):
- `evaluateValue_siblingSequenceWithMultiSlotGroupAndQuadCache_matchesUncachedReference` — evaluate parent + 20 siblings (touching different corners/edges/center) + bucket switch (`cachedGroupBucket` invalidation); assert every `(win, loss, draw)` tuple is bit-identical to uncached evaluation.
- `evaluateValue_cleanQuadrantMask_skipsStarBlockAndReturnsExactOutput` — verify a move touching only corner `(0,0)` leaves quadrants `q01`, `q10`, `q11` clean and produces bit-identical output.

NNZ channel-permuted `value_l1..3` (if kept after benchmark):
- `linearNNZ_sparseAndDenseInputs_matchesDenseAffineBitIdentical` — all-zero, sparse, and dense inputs with `OutSize=64, InSize=320` and `64×64`.

## Verification

1. `rapfi_tests --check-asserts-live` aborts and all tests pass (test both AVX512VNNI and AVX2-only builds!).
2. `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS 1T golden bit-identical.
3. Retrained PGO+LTO `perf stat` & `perf report` showing `evaluateGroup` + `evaluateValue` cycle reduction recorded in the todo doc.
