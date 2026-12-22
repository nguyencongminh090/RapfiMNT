# EVAL-04 — `mix9svq` value head: AVX-512 fused `starBlock`, multi-slot `group` & `quad` cache, and channel-sorted NNZ skipping

**Status:** done (2026-12-22): Slice 1 landed with a gain at the limit of what can be measured; Slices 2, 3 and 4 rejected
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

### Test list as implemented (2026-12-22, written before code; replaces the three groups above)

New file `tests/mix9svq_value_tests.cpp`. The reference is plain scalar loops over the raw weights; the tested side gets the same weights through the real `preprocessStarBlock`. Inputs stay in `0..127`, the range the network produces. The same tests run on every build.

`starBlock` + `preprocessStarBlock` (Slice 1):
- `starBlock_randomWeightsAndInputs_matchesScalarReference` - 40 weight sets, 1,000 inputs
- `starBlock_boundaryInputs_matchesScalarReference` - all 0, all 127, one nonzero byte at each of the 64 positions
- `starBlock_extremeWeightsAndBiases_matchesScalarReference` - weights at the int8 limits, biases that saturate each pack
- `starBlock_singleActivePair_reachesOnlyItsOutput` - one `up1`/`up2` row pair at a time, so a wrong row order names the row
- `preprocessStarBlock_downProjection_biasFoldedOnlyWithVnni` - the EVAL-01 fold survives the row permutation of `up1`/`up2`

`GroupCache` (Slice 3; passed on the AVX512VNNI build, then removed together with the rejected slice):
- `groupCache_siblingSequence_matchesUncachedOutput` - parent and 20 siblings per group, revisits included
- `groupCache_poisonedStorageAfterBind_isNeverRead` - storage filled with a valid-looking key and a wrong output before the first `bind`; this covers uninitialised reads, which ASan does not report
- `groupCache_weightSwitch_invalidatesEveryWay` - fill all ways with weights A, bind B, ask for the same inputs

Not written: `evaluateValue` over whole positions (the one-slot cache there is unchanged), tests for a quad cache, `dirtyGroupMask` and NNZ layers (rejected on the Step 0 numbers, see below).

## Step 0: measurements before any kernel (2026-12-22)

Counted with a throwaway instrumented copy of HEAD `eec7476` (goldens unchanged). `mix` is the network `BENCH` (1,014,140 value evaluations), `mcts1t` a 250K-node Standard search (141,877).

| Hit rate, key = input, LRU | `mix` 1 / 2 / 4 / 8 ways | `mcts1t` 1 / 2 / 4 / 8 ways |
|---|---:|---:|
| `group` (9 per evaluation) | 14.1 / 17.0 / 19.2 / 20.9 % | 0.7 / 1.0 / 1.3 / 1.6 % |
| `quad` (4 per evaluation) | 0.43 / 0.58 / 0.73 / 0.84 % | 0.00 % at any size |
| Quadrants whose four groups are all clean | 0.23 % | 0.00 % |

MCTS Freestyle and Renju: `group` 1.0 / 1.4 / 1.8 % and 1.4 / 2.1 / 2.8 % at 1 / 2 / 4 ways, `quad` 0.00 %.

| `up1 == 0` (`mix` / `mcts1t`) | rows | pairs `(2k, 2k+1)` | groups of 4 rows | groups of 4, pairs sorted by rate | tiles of 16 rows |
|---|---:|---:|---:|---:|---:|
| corner | 35.1 / 32.7 % | 13.0 / 10.1 % | 2.5 / 0.4 % | 5.3 / 5.0 % | 0.0 % |
| edge | 37.1 / 37.2 % | 14.9 / 12.7 % | 3.8 / 2.7 % | 4.2 / 6.1 % | 0.0 % |
| center | 50.4 / 58.6 % | 25.7 / 33.9 % | 7.2 / 10.8 % | 10.9 / 21.8 % | 0.0 % |
| quad | 51.8 / 53.8 % | 27.6 / 31.8 % | 8.2 / 10.9 % | 9.4 / 18.3 % | 0.0 % |

| All-zero 4-byte input chunks | `mix` | `mcts1t` |
|---|---:|---:|
| `value_l1` / `value_l2` / `value_l3` | 5.5 / 8.0 / 14.7 % | 7.5 / 10.1 / 13.6 % |

`starBlock` alone, real weights and recorded `mix` inputs, `perf stat` counters per call (single runs, spread about 3 cycles on an idle machine). "Mixed" cycles through all four weight blocks in recorded order (82 KiB, more than L1); "quad" uses one block:

| Kernel | cycles mixed | cycles quad | port 0 | port 5 | instructions |
|---|---:|---:|---:|---:|---:|
| HEAD (unfused) | 418 | 383 | 345 | 99 | 633 |
| Fused, shared with the AVX2 tile code (kept) | 414 | 377 | 345 | 92 | 625 |
| Fused, one loop over 16 accumulators, forced memory broadcast in `down` | 423 | 382 | 345 | 43 | 526 |
| Sparse `up2`, row-major, first version (*) | 750 | 642 | 401 | 277 | 1474 |
| Sparse `up2`, in-place results, no store-forwarding stalls (*) | 808 | 766 | 445 | 352 | 1665 |

(*) Timed with a lighter loop in which HEAD reads 380 cycles, 337 port 0 and 96 port 5 on `quad`. The loop of the first three rows adds about 8 port 0 operations per call.

What this says about the slices:

1. **The floor is port 0.** 512-bit VNNI runs only on port 0 here (port 1 gets no 512-bit work, port 5 has no VNNI): 320 `vpdpbusd` + 17 other operations = 337 port 0 cycles in a call of about 380 to 420. Fusing cannot remove a multiply, so Slice 1 can recover at most the overhead above that.
2. **The unfused code has no stack spills.** Clang already keeps all accumulators in registers after inlining `linear` + `crelu` + `dot2`; the audit's spill claim does not hold for this binary.
3. **Sparse `up2` cannot win.** The zeros are spread over single rows, so only a row-by-row kernel can skip them. That saves 66 port 0 operations on `quad`, but each of the 62 active rows needs a horizontal sum of about 3 port 0/5 operations plus index handling. Both versions are 1.7 to 2 times slower than the dense kernel.
4. **Quad cache and `dirtyGroupMask`:** 0.3 points more hits and 0.23 % clean quadrants, under 0.05 % of AB cycles. MCTS: nothing.
5. **Group cache:** +2.9 points at 2 ways and +5.1 at 4 ways on AB, about 0.25 % and 0.45 % of AB cycles before the cost of the extra compares. MCTS: under 1.5 points.
6. **`value_l1..3`:** the zero rates are half of the audit's figures.

## Verification

1. `rapfi_tests --check-asserts-live` aborts and all tests pass (test both AVX512VNNI and AVX2-only builds!).
2. `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS 1T golden bit-identical.
3. Retrained PGO+LTO `perf stat` & `perf report` showing `evaluateGroup` + `evaluateValue` cycle reduction recorded in the todo doc.

## Results (2026-12-22)

Machine: i7-1165G7, clang 21, preset `x64-clang-AVX512VNNI`, PGO + LTO on both sides, base = HEAD `eec7476` sources.

### What changed

1. **Slice 1:** AVX-512 now runs the fused tile code that AVX2 already had. `UpTile` is 64 on AVX-512 (four registers) and the row order in `preprocess(StarBlockWeight&)` is written for any register width. `value_corner_down`, its bias fold and the weight file are untouched. SSE, NEON and WASM keep the unfused path.
2. **Test access:** `starBlock` and `preprocessStarBlock` are free functions in `Evaluation::mix9svq`, and `evaluateValue` calls the same `starBlock` as the tests.
3. **Tests:** 5 new ones in `tests/mix9svq_value_tests.cpp`, against scalar loops over the raw weights.

### Correctness

- `rapfi_tests` with asserts live (`--check-asserts-live` exits 134): AVX512VNNI **380/380**, AVX-512 without VNNI **380/380**, AVX2 **372/372**, ASan (AVX512VNNI) **380/380** with 0 reports.
- Three deliberate faults (wrong fold factor, relu on `up2`, bias not permuted on AVX2) each made a test fail.
- `scripts/engine_bench.py verify`: **identical** on all 10 cases (built-in `17621937 / 8c1f72e5`, network `4587838 / 4447fd06`, 8 MCTS goldens).
- AVX2: the machine code of `mix9svqnnue.cpp` (test build) is the same before and after, except for 10 assert line numbers.
- `eval/mix10nnue.*` and `eval/simd/`: zero diff.

### Speed, base -> final (ratio of medians, pair range)

| Workload | Pairs | `cycles:u` | `instructions:u` | `branch-misses:u` |
|---|---:|---:|---:|---:|
| `mix` (network AB `BENCH`) | 7 | -0.48 % (-1.38 to +1.34): not shown | -0.21 % | +0.05 % (-0.84 to +2.06) |
| `mcts1t` Standard | 7 | -0.46 % (-1.17 to +0.57): not shown | -0.11 % | +1.05 % (-0.08 to +1.80) |
| `mcts1t_free` | 5 | +0.02 % (-1.46 to +0.55): not shown | -0.12 % | +0.89 % (-6.49 to +1.58) |
| `mcts1t_ren` | 5 | -0.47 % (-1.48 to +0.09): not shown | -0.12 % | +0.30 % (-2.69 to +0.97) |
| `mcts4t` | 7 | +1.64 % (-4.20 to +12.61), not deterministic | -0.06 % | +1.01 % (-0.12 to +2.62) |
| `classical` (control, code not touched) | 5 | -0.89 % (-1.02 to -0.10) | -0.35 % | +0.57 % (+0.26 to +0.60) |

**The control moved as much as the network workloads.** The PGO build of the new source also compiles unrelated code differently (0.35 % fewer instructions in `classical`), so the engine-level figures do not prove a gain from the kernel. The isolated kernel is about 1 to 1.5 % faster per call, which is worth 0.1 to 0.2 % of AB cycles.

Value head share of network AB cycles (`perf report`, two runs each): `starBlock` 13.0 / 13.4 % -> 13.0 / 12.5 %, `evaluateValue` 1.8 / 1.6 % -> 2.0 / 1.9 %.

### Decisions by slice

The deciding session (`sess4`) had its rule written down before it ran: keep a slice only if the `mix` range excludes 0 and `mcts1t` shows no regression. All four binaries interleaved, against HEAD code with the test wrappers.

| Step | Network AB cycles (n=9) | MCTS 1T cycles (n=7) | `classical` control (n=3) | Decision |
|---|---:|---:|---:|---|
| Slice 1: fused kernel | **-0.30 %** (-0.77 to -0.02) | -0.30 % (-1.20 to +0.48) | -0.32 % (-0.73 to -0.05) | **Kept**, barely; see the control |
| Slice 3: 2-way group cache | -0.21 % (-0.49 to +0.01): not shown | -0.20 % (-0.40 to +1.05) | -0.08 % (-0.85 to +0.81) | **Rejected** |
| Slice 3: 4-way group cache | -0.13 % (-0.48 to +0.35): not shown | +0.53 % (-0.42 to +0.93) | +0.70 % (-0.34 to +1.03) | **Rejected** |
| Slice 3: quad cache, `dirtyGroupMask` | not built | not built | | **Rejected** on the hit rates of Step 0 |
| Slice 2: sparse `up2` on `value_quad` | not built | not built | | **Rejected**, 1.7 to 2 times slower in isolation |
| Slice 4: NNZ in `value_l1..3` | not built | not built | | **Rejected**: 5.5 / 8.0 / 14.7 % zero chunks in 8.5 % of the head's MACs is under 0.1 % of AB cycles |

All sessions: `sess1` and `sess2` were stopped because other programs used the CPU. `sess3` (0.35 to 0.97 cores of other load) showed nothing: Slice 1 +0.05 % (-1.30 to +1.69), with 2 ways -0.43 % (-1.13 to +2.06), with 4 ways -0.47 % (-2.68 to +0.35), n=11. `sess4` was a second look on a quieter machine (0.25 to 0.5 cores).

### Deviations from the instruction

1. The AVX-512 kernel reuses the AVX2 tile code (two tiles of 8 accumulators) instead of one loop over 16 accumulators. The 16-accumulator version was not faster, because the limit is port 0 and not the number of broadcasts.
2. Slice 2 was rejected on the isolated kernel, without a PGO A/B.
3. Quad cache and `dirtyGroupMask` were rejected on their hit rates, without code.
4. The "corner move leaves three quadrants clean" test was not written; there is no mask. The premise fails anyway: 0.23 % of quadrants are clean on AB and none on MCTS.
5. `memcmp` was kept in the cache prototype; clang compiles it to one vector compare.

### Claims that did not hold

1. "3 to 5 % fewer cycles": the kernel is worth 0.1 to 0.2 %.
2. "Stack spills" in the unfused path: there are none in the release binary (`docs/fix-log.md`).
3. Sparse `up2` skips 59.8 % of the `quad` MACs: 52 to 54 % of single rows are zero, but only 8 to 11 % of groups of 4 rows and no tile of 16, and a horizontal sum per row costs more than the skipped multiply.
4. Zero chunks in `value_l1..3`: 5.5 / 8.0 / 14.7 %, not 10.4 / 12.5 / 15.2 %.
5. Group hit rates (7.0 / 12.9 / 17.6 %): 14.1 / 17.0 / 19.2 % on `BENCH`, 0.7 / 1.0 / 1.3 % on MCTS.

### Observation for later work

An incremental update of the `up1` / `up2` accumulators has little to work with: between two evaluations of the same slot, 10.9 of 16 input chunks change on AB and 14.2 on MCTS (`quad`: 14.7 and 15.9), and a changed chunk costs two multiplies.
