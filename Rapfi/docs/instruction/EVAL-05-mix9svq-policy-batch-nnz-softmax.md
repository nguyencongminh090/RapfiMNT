# EVAL-05 — execution guidance

Task: `docs/todo/EVAL-05-mix9svq-policy-batch-nnz-softmax.md`.

## Approach (recommended order)

1. **Slice 1 — Register-resident 16-ZMM, 4-cell batched `evaluatePolicy`:**
   - First collect active cells in a single branchless scan: `struct ActiveCell { uint16_t innerIdx; uint16_t mapConvIdx; } active[MAX_MOVES];` (on `EVAL-03` in-place accumulator, `mapConvIdx` is just `outerIdx` directly!).
   - Load all 16 chunks of `pwconvWeighti16` into 16 `__m512i w[16]` local variables (on AVX-512, Clang keeps all 16 in `zmm0..zmm15` — **VERIFY via `objdump -d` that Clang does NOT spill `w[0..15]` to stack!** If register pressure spills, use 2-cell batching instead of 4-cell — 16 + 2 + 3 = 21 ZMMs leaves 11 scratch ZMMs!).
   - Load `bias = _mm512_load_si512(pwconvBiasi32)` and `outW = _mm512_loadu_ps(bucket.policy_output_weight)` ONCE (remember `policy_output_weight` is only 16-byte aligned — `F32LSAlign16`!).
   - Inside the 4-cell loop (`for (int c = 0; c + 4 <= count; c += 4)`):
     - Initialize `acc0 = acc1 = acc2 = acc3 = bias`.
     - For `i = 0..15` (`#pragma unroll`): broadcast `int32_t` pair `i` of `mapConv` for all 4 cells (`in0..in3`), `vpmaxsw(in, zero)` (PreReLU), `vpmaddwd(in, w[i])`, `vpaddd(acc, prod)`.
     - Apply `vpmaxsd(acc, zero)` → `vcvtdq2ps` → `vmulps(featF32, outW)` for all 4 cells → **4-way parallel float horizontal sum**!
     - **CRITICAL FLOAT BIT-IDENTITY CHECK:** Look at `F32Op::reduceadd` in `eval/simd/vec.h`! Exact IEEE-754 floating-point addition is NOT associative! To guarantee **100% bit-identical** `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), make sure the 4-cell parallel reduction sums the 16 float lanes in the **EXACT SAME tree pairing order** as `F32Op::reduceadd`:
       `((lanes 0..7 + lanes 8..15) → (0..3 + 4..7) → (0..1 + 2..3) → (0 + 1)) + bias`!
       With a 4×4 transpose after the 16→4 reduction (`vextractf64x4 + vaddps`, then `vextractf32x4 + vaddps` for each of the 4 cells, then `_MM_TRANSPOSE4_PS` on the four `__m128`s, then `(col0+col2) + (col1+col3) + bias_vec`!), **EVERY SINGLE FLOATING-POINT ADDITION HAS THE EXACT SAME OPERANDS IN THE EXACT SAME ORDER** as scalar `reduceadd`, guaranteeing **100.000% BIT-IDENTICAL FLOAT LOGITS** even with `-ffp-contract=off`!!
2. **Slice 2 — `policy_pwconv_layer_l2` NNZ skipping & static dead-channel pruning:**
   - At weight load time (`MixWeightLoader::preprocess(Head&)`):
     - Identify any `policy_l1` output rows `r` that are statically dead (`max_possible_dot(w[r], b[r]) >> 7 <= 0`, i.e., 8 rows in `mix9svqstandard`!) and place them at the end of the 64 channels (or zero-grouped into full 4-byte chunks!).
     - Even better: compute a deterministic per-channel sparsity score (using row `bias[r] + 0.5 * sum(w[r])` — or check dead/negative-bias ordering — test on `mix9svqstandard`, `mix9svqfreestyle`, `mix9svqrenju`!) and permute `policy_l1` output rows + `policy_l2` input columns BEFORE `preprocessCreluInputCols` / `preprocessLinear`!
     - In `Affine<528, 64>` (opt-in `SkipZeroChunks = true` template parameter used ONLY by `policy_pwconv_layer_l2`): inside `for (int i = 0; i < NumChunks; ++i)`, check `if (word == 0) continue;` (or pre-scan 16 `uint32_t` chunks into a `uint8_t nnzIdx[16]` list using `_mm512_cmpneq_epi32_mask` — **1 single instruction** finds ALL non-zero 4-byte chunks out of 64 bytes with ZERO branch misses inside the tiled loop!!).
     - **PRO TIP (Stockfish NNZ-list trick):** Because `layer1` is `64 bytes = 16 × uint32_t = 1 single ZMM register`, `uint16_t nnzMask = _mm512_cmpneq_epi32_mask(_mm512_load_si512(layer1), zero);` finds ALL non-zero 4-byte chunks in **1 instruction**, and iterating `while (nnzMask) { int i = pop_lsb(nnzMask); ... }` inside EACH tile of `Affine<528, 64>` skips all ~45.6% zero chunks with **ZERO mispredicted `if (word == 0)` branches**!!
   - Also check whether permuting `mapConv` channels (`0..31`) helps Slice 1 — remember in 4-cell batching, a chunk `i` can only be skipped if ALL 4 cells have `pair[i] == 0` (`0.487^4 = 5.6%`), so **do NOT complicate Slice 1 with per-cell NNZ branching** unless benchmarking shows per-cell skipping beats 4-cell dense register-resident batching!
3. **Slice 3 — AVX-512 `PolicyBuffer::applySoftmax`:**
   - First compact active logits into an aligned buffer `float tmp[MAX_MOVES]` (only where `computeFlag[i]` is true), track max with `_mm512_max_ps`, apply 16-wide range-reduced `expf` (clamp `x >= -87.33f`, `k = round(x * log2e)`, `r = x - k * ln2_hi - k * ln2_lo`, degree-5 Estrin polynomial, multiply by `2^k` via integer exponent shift `(k + 127) << 23`!), accumulate sum in a ZMM register, multiply by `1.0f / sum`, scatter back!
   - Keep Slice 3 in a separate commit/step from Slices 1–2 and verify MCTS golden diff!

## Pitfalls

- **Unaligned `policy_output_weight`:** Line 320 of `mix9svqnnue.cpp` warns `policy_output_weight` is only **16-byte aligned**, NOT 64-byte aligned! Always use `_mm512_loadu_ps` (never `_mm512_load_ps`)!
- **Register spilling in 4-cell loop:** Always inspect `objdump -d` on the compiled `evaluatePolicy` loop! If Clang spills any of `w[0..15]` to stack, switch to 2-cell or 3-cell batching (or `__asm__` barrier / tile 2×8 chunks) so zero weights spill.
- **`preprocessCreluInputCols` ordering on `policy_l1` → `policy_l2`:** `policy_l1` uses `crelu<..., NoPermute=true>` whose output lanes are permuted by `vpackssdw`/`vpacksswb`, matched by `preprocessCreluInputCols` on `policy_l2`. Any load-time channel permutation of `policy_l1` outputs MUST run **before** `preprocessCreluInputCols` AND `preprocessLinear`, AND remember that `NoPermute=true` interleaves the 4 quarters of `layer1` into 4-byte chunks! Account for `NoPermute=true`'s exact lane map (`dst = lane*16 + reg*4 + byte`) so the 4 zero-heavy channels actually land in the **SAME** 4-byte chunk after `NoPermute=true` packing!
- **Underflow in AVX-512 `expf`:** `(policy[i] - maxPolicy) * invTemp` can be `< -100.0f` for terrible moves; clamp input `x = max(x, -87.3365f)` before `k = round(x * log2e)` so `(k + 127) << 23` never underflows negative or produces NaN!

## Do not touch

- `eval/mix10nnue.*` and `PolicyBuffer` public API (`evaluator.h`).
- `int16_t` precision of `pwconvWeighti16` (audit §6 confirmed int8 quantization is too lossy).

## Definition of done

1. All unit tests pass with asserts live on AVX512VNNI and AVX2 builds.
2. Slices 1 & 2: `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS 1T golden are **100% bit-identical**.
3. Slice 3: `applySoftmax` accuracy test passes (`<= 2 ULP` / `< 1e-6`), and MCTS golden diff verified.
4. Retrained PGO+LTO `perf stat` & `perf report` deltas recorded in the todo doc.
