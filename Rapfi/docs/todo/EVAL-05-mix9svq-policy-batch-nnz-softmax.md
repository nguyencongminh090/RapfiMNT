# EVAL-05 — `mix9svq` policy head: register-resident 4-cell batched `evaluatePolicy`, NNZ `policy_l2` & `mapConv`, and AVX-512 `applySoftmax`

**Status:** done (2026-12-22): slices 1 and 3 landed, slice 2 measured and rejected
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

### Test list as implemented (2026-12-22, written before code; replaces the three groups above)

New file `tests/mix9svq_policy_tests.cpp`. Reference for the cell kernel is the previous one-cell-at-a-time code, compared bitwise.

`evaluatePolicyCells` (free function, Slice 1; batched on AVX-512, previous loop elsewhere, so the same tests cover the fallback build):
- `evaluatePolicyCells_countsCoveringAllTails_matchesSingleCellReferenceBitwise` — counts `0..9, 15, 16, 17, 225`
- `evaluatePolicyCells_extremeFeaturesAndWeights_matchesSingleCellReferenceBitwise` — int16 / int32 wrap edges
- `evaluatePolicyCells_scatteredCells_writesOnlyListedCells`
- `hsum4_floatLanes_matchesReduceaddBitwise` — AVX-512 only
- `listPolicyCells_randomFlagsAllBoardSizes_matchesScalarScan` — board sizes 5..22, 0 / 3 / 50 / 100 % flags (added after profiling showed the cell scan at a fifth of `evaluatePolicy`)

`linearSkipZeroChunks` and `sortPolicyHiddenChannels` (Slice 2; passed, then removed together with the rejected slice):
- `linearSkipZeroChunks_sparseInputs_matchesDenseLinear` — 0 %, 50 %, 100 % zero chunks, single nonzero byte in a chunk
- `sortPolicyHiddenChannels_randomWeights_keepsNetworkOutputIdentical` — full `l1 -> crelu -> l2` through the real preprocess chain, sorted vs unsorted
- `sortPolicyHiddenChannels_deadRows_areGroupedFirst`
- `sortPolicyHiddenChannels_calledTwice_isIdempotent`

`PolicyBuffer::applySoftmax` (Slice 3):
- `applySoftmax_randomLogitsAndTemperatures_matchesScalarReference`
- `applySoftmax_extremeLogits_underflowsToZeroWithoutNaN`
- `applySoftmax_sortedLogits_keepsNonDecreasingOrder` — "strict" cannot hold once values underflow or tie
- `applySoftmax_uncomputedCells_areUntouched`
- `applySoftmax_noComputedCell_leavesBufferUnchanged`

## Verification

1. `rapfi_tests --check-asserts-live` aborts and all tests pass on AVX512VNNI and AVX2 builds.
2. Slices 1 & 2: `mix9svq` AB `BENCH` **bit-identical** (`4587838 / 4447fd06`) and MCTS 1T golden **bit-identical**! (Check float reduction associativity in Slice 1 — see instruction pitfalls!)
3. Slice 3: check whether MCTS 1T golden stays identical (or record max probability delta `< 1e-6` and verify 0 policy-rank inversions across 100 positions).
4. Retrained PGO+LTO `perf stat` & `perf report` deltas recorded in the todo doc.

## Results (2026-12-22)

Machine: i7-1165G7, clang 21.1.8, preset `x64-clang-AVX512VNNI`, PGO + LTO on both sides, base = `0b6e1ae` sources.

### What changed

1. **Slice 1, cell kernel** (`evaluatePolicyCells`, `F32Op::hsum4`): 4 cells per group, relu applied once per `mapConv` row, then `vpdpwssd zmm, zmm, m32{1to16}`. No weight is reloaded inside the 64-instruction block.
2. **Slice 1, cell list** (`listPolicyCells`): AVX-512 flag test + `vpcompressd` per board row, 495 -> 173 cycles per call at 15x15. No active cell: return before the hypernetwork.
3. **Slice 3** (`PolicyBuffer::applySoftmax`): vector max / exp / normalise. The exp reproduces glibc's `expf()` algorithm in double precision (0 mismatches in 86M sampled inputs on [-104, 0], glibc 2.43) and the sum stays in cell order, so the result is **bit-identical**, not only within a tolerance.

AVX2, SSE and other builds keep the previous arithmetic; AVX-512 without VNNI uses `vpbroadcastd` + `vpmaddwd`.

### Correctness

- `rapfi_tests`, asserts live (`--check-asserts-live` exits 134): AVX512VNNI **375/375**, AVX-512 without VNNI **375/375**, AVX2 **367/367**, ASan **375/375** with 0 reports. 10 new tests in `tests/mix9svq_policy_tests.cpp` (`hsum4` is AVX-512 only).
- `scripts/engine_bench.py verify`: **identical** on all 10 cases (built-in `17621937 / 8c1f72e5`, network `4587838 / 4447fd06`, 8 MCTS goldens).
- `eval/mix10nnue.*`, `eval/evaluator.h` and `eval/simd/linear.h`: zero diff.

### Speed, base -> final (`scripts/engine_bench.py ab`, ratio of medians, pair range)

| Workload | Pairs | `cycles:u` | `instructions:u` | `branch-misses:u` |
|---|---:|---:|---:|---:|
| `mix` (network AB `BENCH`) | 7 | **-2.90 %** (-3.52 to -1.96) | -2.59 % | -9.71 % |
| `mcts1t` Standard | 5 | **-4.66 %** (-5.56 to -3.93) | -5.29 % | -13.90 % |
| `mcts1t_free` | 3 | **-4.28 %** (-5.10 to -4.08) | -5.47 % | -15.35 % |
| `mcts1t_ren` | 3 | **-4.06 %** (-4.57 to -3.91) | -4.76 % | -11.74 % |
| `mcts4t` | 7 | -7.02 % (-12.89 to -1.94), not deterministic | -6.48 % | -14.72 % |
| `classical` | 7 | -0.47 % (-1.10 to -0.01), code not touched | 0.00 % | -0.32 % |

`evaluatePolicy` went from 6.86 % to 4.07 % of network AB cycles.

A first `classical` run read +10.67 % cycles at 0.00 % instructions, and a first `mcts4t` run had a pair at -26.65 %. Other load was present: base against itself also gave a pair at +14.91 %. Both workloads were repeated; the table holds the repeats.

### Decisions by slice

| Step | Compared with | Network AB cycles | MCTS 1T cycles | Decision |
|---|---|---:|---:|---|
| Slice 2: static channel order + zero-chunk skipping in `policy_l2` | slices 1+3 | -0.75 % (-6.93 to +0.44, n=6): not shown | +0.23 % (-1.06 to +1.09): not shown | **Rejected** |
| Slice 3: exact exp + ordered sum | slice 1 | not called | **-2.41 %** (-3.17 to -1.54, n=6) | **Kept** |
| Slice 3 alternative: float polynomial + vector sum | exact version | not called | -0.12 % (-0.76 to +0.56, n=6): not shown | **Rejected**, also changes the Standard goldens |

### Deviations from the instruction, and claims that did not hold

1. **The `reduceadd` chain was not the bottleneck.** The planned kernel (4 cells, `vpmaxsw` + `vpmaddwd` + `vpaddd`) gained only 41 -> 38 cycles per cell in isolation: out-of-order execution already overlaps the reductions of neighbouring cells, and the limit is port 0. The gain comes from the embedded-broadcast `vpdpwssd` (41 -> 23). Clang 21 does not emit it from intrinsics (it splits the operation and spills the weights), so the kernel uses inline asm. See `docs/fix-log.md`.
2. **Zero-chunk rate of `policy_l1` output:** measured 9 to 11 % in the original order, 20 to 30 % with the static score `bias + 0.5 * sum(w)`, 36 to 55 % with a measured-activity oracle (four weight files, 16.5K samples), not 18.1 % -> 45.6 %.
3. **`mapConv` channel permutation not implemented:** a pair is zero in all 4 cells of a group in 15 % (AB) to 25-31 % (MCTS) of cases, so a data-dependent skip has little to win.
4. **Softmax tests:** order is checked as non-decreasing (underflow and ties make "strict" impossible) and values bitwise on glibc, `1e-6` elsewhere.
5. The softmax is not profiled by `pgo_build.sh` (alpha-beta only); the gain above is with it compiled as cold code.

### Observation for later work

About half of the network AB `evaluatePolicy` calls (372K of 771K) have fewer than 16 active cells, yet pay for the whole `policy_l1` / `policy_l2` hypernetwork. That fixed cost, not the cells, dominates those calls.
