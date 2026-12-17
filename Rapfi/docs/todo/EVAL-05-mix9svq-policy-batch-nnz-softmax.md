# EVAL-05 — `mix9svq` policy head: register-resident 4-cell batched `evaluatePolicy`, NNZ `policy_l2` & `mapConv`, and AVX-512 `applySoftmax`

**Status:** open (2026-12-17)
**Class:** B (eval SIMD policy head & softmax, **`mix9svq` only, no retraining**). Slices 1–2 are **100% bit-identical** on `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS golden; Slice 3 (AVX-512 fast `applySoftmax`) is separated so float-ULP equivalence can be verified independently.

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md) (§4.1, §5.2, §6).

**Scope guard:** `eval/mix10nnue.*` is **out of scope** (zero diff).

## Decision note (what / expected / how measured)

- **What:**
  Policy evaluation + softmax takes **7.59% of `mix9svq` AB** (`evaluatePolicy` 6.02% + `Affine<528,64>` 1.57%) and **7.35% of `mix9svq` MCTS** (`evaluatePolicy` 3.42% + `Affine<528,64>` 0.79% + `applySoftmax` + `__expf_fma` 3.14%).
  1. **Slice 1 — Register-resident 16-ZMM, 4-cell batched `evaluatePolicy` (`eval/mix9svqnnue.cpp:847-881`):**
     - `perf` disassembly proved **48.5% of `evaluatePolicy`** is pure serial dependency stall in `F32Op::reduceadd` (`vextractf64x4 -> vaddps -> vextractf32x4 -> vaddps -> vshufpd -> vaddps -> vmovshdup -> vaddss -> vaddss bias` = ~28 cycles/cell × 200 cells!), while reloading all 1 KiB of `pwconvWeighti16` (`16 × 32 × 2B`) from L1 on every single cell!
     - On AVX-512, **`pwconvWeighti16` is EXACTLY 16 ZMM registers (`zmm0..zmm15`)**! Load `pwconvWeighti16` into 16 ZMM registers ONCE before the cell loop, keep `pwconvBiasi32` (`zmm16`), `policy_output_weight` (`zmm17`), and `zero` (`zmm18`) in registers, collect active `(innerIdx, mapConvPtr)` entries into a flat buffer (eliminating `getComputeFlag` branch misses!), and process **4 cells simultaneously** (`acc0..acc3` in `zmm19..zmm22`) with **0 weight memory loads across all 200+ cells** and a **4-way parallel SIMD horizontal float reduction** (`hsum4` on 4 ZMM float vectors → 4 cells' policy logits written at once)!
  2. **Slice 2 — Exact static dead-neuron pruning + NNZ chunk skipping in `policy_pwconv_layer_l2` (33,792 MACs) and `mapConv`:**
     - Real `mix9svq` weights have **8 statically zero rows** in `policy_l1` (and 8 zero cols / 32 zero rows in `policy_l2`!) and **62.0% element sparsity** in `policy_l1` output (`layer1[64]`). Permuting `policy_l1` output rows & `policy_l2` input columns at load time by static/typical zero-rate raises 4-byte NNZ chunk skipping (`z4`) from **18.1% → 45.6%** — skipping nearly HALF of `policy_pwconv_layer_l2`'s 33,792 MACs (`Affine<528,64>`, `1.57%` of AB) bit-exactly!
     - Similarly, `mapConv_relu` has **57.9% zero channels** (`z2`: 32.8% → **48.7%** after permuting `dwconv` channels `0..31` consistently across `mapping.rows`, `dwconv`, `policy_l2` output blocks, and `group/global` input cols `0..31` — evaluate whether `z2` NNZ skipping stacks cleanly with Slice 1's 4-cell batched kernel, or if Slice 1's register-resident 16-ZMM kernel is already faster dense!).
  3. **Slice 3 — Vectorized AVX-512 `PolicyBuffer::applySoftmax` (`eval/evaluator.cpp:94-118`, `3.14%` of MCTS):**
     - Replace 200+ scalar `std::expf` calls with a 16-lane AVX-512 range-reduced polynomial `expf` (Estrin degree-5/6 minimax on `[-ln2/2, ln2/2]`, max error < 1–2 ULP) over packed active entries, with vectorized max-reduction, exp+sum, and normalize passes! Verify impact on MCTS golden & exact `PolicyBuffer` tolerances.
- **Expected:** **~4–6% fewer cycles/node** on `mix9svq` AB `BENCH` and `mix9svq` MCTS (`evaluatePolicy` 3–5× faster, `Affine<528,64>` ~40% faster, `applySoftmax` ~6–8× faster).
- **How measured:** Unit tests comparing batched `evaluatePolicy`, NNZ `policy_l2`, and AVX-512 `applySoftmax` against scalar reference; interleaved PGO+LTO `perf stat` & `perf report` on `mix9svq` AB `BENCH` and MCTS 1T/4T.

## Scope

- `eval/mix9svqnnue.cpp` — AVX-512 register-resident 4-cell batched `evaluatePolicy`, load-time static dead-channel & NNZ channel permutation for `policy_l1`/`policy_l2` (and benchmark `mapConv` channel perm)
- `eval/simd/linear.h` — opt-in NNZ chunk-skipping `Affine<528, 64>` path (zero diff for `mix10`)
- `eval/evaluator.cpp` — AVX-512 vectorized `PolicyBuffer::applySoftmax` (Slice 3)
- `tests/simd_linear_tests.cpp` — unit tests for batched `evaluatePolicy`, NNZ `policy_l2`, and `applySoftmax` accuracy

## Function → test-case list (write before code)

`evaluatePolicy` 4-cell batched AVX-512 kernel (Slice 1):
- `evaluatePolicy_4CellBatchedAvx512_randomFlagsAndCounts0To225_matchesScalarReference` — test active cell counts `0, 1, 2, 3, 4, 5, 7, 15, 16, 17, 225` (covering all tail remainders `n % 4 ∈ {0,1,2,3}`!), assert every computed cell matches current `evaluatePolicy` within exact float equality (Note: check `-ffp-contract=off` and float summation order so `hsum4` matches `reduceadd` bit-for-bit!).
- `evaluatePolicy_nonAvx512Build_usesUnchangedFallback` — verify AVX2-only build compiles and passes.

NNZ `policy_pwconv_layer_l2` + dead-channel permutation (Slice 2):
- `policyL2NNZ_permutedWeightsWithDeadAndSparseChannels_matchesOriginalDenseBitIdentical` — randomized `layer0` → `policy_l1` → `policy_l2` with statically zero rows/cols and sparse `layer1`; assert exact `int32_t` equality on all 528 outputs!

`PolicyBuffer::applySoftmax` AVX-512 (Slice 3):
- `applySoftmax_avx512Vectorized_randomAndExtremeLogits_matchesStdExpWithin2Ulp` — test logits spanning `[-80, +80]`, `-inf`/underflow clamping (`x - max < -88`), temperatures `{0.5f, 0.9f, 1.0f, 1.05f, 2.0f}`, `n ∈ {0, 1, 15, 16, 17, 225}`; assert probabilities sum to `1.0 ± 1e-6`, preserve strict monotonic ordering, and match `std::expf` within `< 1e-6` abs / `<= 2 ULP` relative.

## Verification

1. `rapfi_tests --check-asserts-live` aborts and all tests pass on AVX512VNNI and AVX2 builds.
2. Slices 1 & 2: `mix9svq` AB `BENCH` **bit-identical** (`4587838 / 4447fd06`) and MCTS 1T golden **bit-identical**! (Check float reduction associativity in Slice 1 — see instruction pitfalls!)
3. Slice 3: check whether MCTS 1T golden stays identical (or record max probability delta `< 1e-6` and verify 0 policy-rank inversions across 100 positions).
4. Retrained PGO+LTO `perf stat` & `perf report` deltas recorded in the todo doc.
