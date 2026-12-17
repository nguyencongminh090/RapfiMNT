# EVAL-04 — execution guidance

Task: `docs/todo/EVAL-04-mix9svq-starblock-avx512-and-caching.md`.

## Approach (recommended order)

1. **Slice 1 — AVX-512 fused `starBlock` (`#ifdef USE_AVX512`):**
   - Study the existing AVX2 fused `starBlock` (`mix9svqnnue.cpp:281-301` & `329-410`) to see the exact row-permutation trick that cancels `vpackssdw`/`vpacksswb`'s 128-bit lane interleaving!
   - On AVX-512, `OutSize * 2 = 128` outputs = **8 ZMM int32 accumulators** per up-projection (`acc1[0..7]` + `acc2[0..7]` = 16 ZMMs total out of 32 ZMMs!).
   - Load-time row prepack for AVX-512: permute the 128 rows of `value_corner_up1` and `value_corner_up2` (in lockstep, preserving every `dot2` pair `(2k, 2k+1)`!) so that packing `acc[0..3]` → `zmm_lo` (`vpackssdw` + `vpsraw $7` + `vpacksswb`) and `acc[4..7]` → `zmm_hi` produces consecutive `(2k, 2k+1)` pairs in-register for `_mm512_maddubs_epi16`, and then packing the two `int16` `dot2` vectors with `_mm512_packs_epi16` produces `dotsum` in exact `value_corner_down` input order (or permute `value_corner_down`'s input columns to match `vpacksswb`'s lane layout — eliminating the final permute in `dot2` too!!).
   - **CRITICAL ORDERING WITH `EVAL-01`:** Permute `value_corner_down`'s columns BEFORE `foldValueCornerDownInputBias` and `simd::preprocessLinear` (note: row sums are invariant under column permutation, so `foldValueCornerDownInputBias` gives the exact same bias either way, and `preprocessLinear` must still run LAST!).
   - Verify with unit test `starBlock_avx512Fused_randomAndBoundaryInputs_matchesUnfusedScalarReference`!
2. **Slice 2 — Benchmark sparse `up2` (`up1 > 0`) on `value_quad`:**
   - Because `value_quad` has **59.8% zero `up1` rows** (vs 39–42% on `corner/edge`), prototype 1-ZMM row-dot (`_mm512_dpbusd_epi32(zero, input_zmm, W_up2_row[r])`, 4 rows at a time + `hsum4`) ONLY for `value_quad` (or templated `SparseUp2`). Compare cycles on PGO `mix9svq` `BENCH` against Slice 1's fused dense `starBlock`; keep ONLY if measurably faster!
3. **Slice 3 — Multi-slot `group[3][3]` & `value_quad[2][2]` cache + `dirtyGroupMask`:**
   - Replace the 1-slot `groupInput[3][3]`/`groupOutput[3][3]` with a 2-way (or 4-way — benchmark 2 vs 4!) associative cache per `(y, x)`, plus a matching cache for `quad[4]` (`quadInput[4][K][64]`, `quadOutput[4][K][64]`).
   - Compare 64-byte keys using **1 single AVX-512 compare** (`_mm512_cmpneq_epi8_mask(a, b) == 0` — 1 instruction instead of calling `std::memcmp`!!).
   - Track `uint16_t dirtyGroupMask` (bit `y*3 + x` set whenever `groupOutput[y][x]` changed vs the last evaluated state!). For each quadrant `q ∈ 0..3`, if `sameBucket && (dirtyGroupMask & quadMask[q]) == 0`, copy `lastQuadOutput[q]` directly with 1 ZMM move without even running `avg`! Otherwise compute `avg`, probe the 2/4-way `quad` cache (1 ZMM compare per way!), and only run `starBlock(value_quad)` on miss!
4. **Slice 4 — Optional `value_l1..3` NNZ channel skipping:**
   - Only worthwhile if branchless or NNZ-list skipping beats dense `vpdpbusd` on `value_l1` (64×320 = 80 chunks × 4 ZMMs). Measure before keeping (`value_l1` is only ~6.9% of value-head MACs).

## Pitfalls

- **Non-VNNI / AVX2 builds:** Keep the `#if defined(USE_AVX512)` prepack and kernel gated on the EXACT same condition (`IT == simd::AVX512`) so AVX2, SSE, NEON, and WASM builds stay untouched and bit-identical!
- **Cache invalidation on bucket/weight pointer change:** Always key validity on `cachedGroupBucket == &bucket` (or reset slot tags when `cachedGroupBucket != &bucket`), and initialize `dirtyGroupMask = 0x1FF` when `!sameBucket`.
- **AVX-512 `memcmp` replacement:** Make sure the 64-byte cache slots are `alignas(64)` so `_mm512_load_si512` never faults on unaligned addresses.
- **Do NOT approximate `up1 > threshold`:** Audit §6 proved approximate thresholding hurts winrate up to 1.9–3.5% for negligible extra sparsity. Keep 100% bit-exact math!

## Do not touch

- `eval/mix10nnue.*`.
- Existing AVX2 fused `starBlock` (`IT == simd::AVX2`) and `EVAL-01` bias-fold contract on non-VNNI builds.
- On-disk `.bin.lz4` weight format.

## Definition of done

1. All unit tests pass with asserts live on BOTH `x64-clang-AVX512VNNI` and `x64-clang-AVX2` builds.
2. `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS 1T golden are 100% bit-identical.
3. Retrained PGO+LTO `perf stat` & `perf report` deltas recorded in the todo doc.
