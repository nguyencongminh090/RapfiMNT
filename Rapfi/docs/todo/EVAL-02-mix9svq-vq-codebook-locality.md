# EVAL-02 — `mix9svq` VQMapping hot-row codebook reordering, prefetch tuning & 10-bit compact evaluation

**Status:** done (2026-12-17)
**Class:** B (eval weight layout & incremental update, **`mix9svq` only, no retraining**). Pure cache/locality optimization; **must remain 100% bit-identical** on `mix9svq` AB `BENCH` (`4587838 / 4447fd06`), built-in `BENCH` (`17621937 / 8c1f72e5`), and MCTS golden outputs.

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md) (§3, §4.1, §5.1).

**Scope guard:** `eval/mix10nnue.*` is **out of scope** (zero diff). On-disk `.bin.lz4` format is unchanged.

## Decision note (what / expected / how measured)

- **What:**
  1. **Deterministic static `VQMapping` codebook reordering at load time (`eval/mix9svqnnue.cpp`, `VQMapping::read` / `MixWeightLoader::load`):** Currently `w.mapping.rows[2][65536][64]` (**16 MiB**, exceeding Tiger Lake's 12 MiB L3 cache) is stored in random k-means cluster order, causing `5.6B` L1d load misses (`19.51%` miss rate!), `2.92M` dTLB misses, and `9.07M` LLC misses on `mix9svq` AB `BENCH`. At load time, score every codebook row `r ∈ [0, 65536)` deterministically from the 15×15 border-aware 0-, 1-, 2- (and center 3-) stone line-shape counts mapping to `r`, sort `rows[m]` in descending hotness order, and remap `indices[m][s] = newIdx[oldIdx]`. Measured on `mix9svqstandard_bs15.bin.lz4`: hits in the first **256 rows (32 KiB = L1d!)** jump from **0.5% → 62.9%** (`mapping[0]`) and **0.1% → 60.0%** (`mapping[1]`), and hits in the first **2,048 rows (256 KiB = L2!)** jump from **1.9–6.1% → 75.8–81.3%** — at **zero runtime instructions**!
  2. **Earlier & deeper prefetching in `Accumulator::move` (`eval/mix9svqnnue.cpp:576-688`):**
     - Currently `multiPrefetch` only prefetches `i + 1` (too shallow for a 40–180 cycle L2/L3/DRAM miss), and `updateLines` issues no prefetches for `w.mapping.indices[dir/2][newShape]` (5.9% of `Accumulator::move`!) or the first 4 `changeTable` rows.
     - Prefetch `changeTable[0..3]`'s `oldRow`/`newRow` right as `updateLines` produces them, and sweep prefetch lead distance `d ∈ {2, 3, 4}` in the main loop (measuring L1d/LLC misses and cycles/node).
  3. **Optional Slice 3 (Benchmark-gated): exact 10-bit split-packed `VQMapping::rows`:** Every codebook entry is natively a signed 10-bit integer `[-512, 511]` (`readPackedMapping`). Packing 4 rows as `uint8_t low[4][64] + uint8_t hi[4][16]` = 320 B (5 cache lines → **1.25 cache lines/row** instead of 2.00, total table **10.0 MiB < 12 MiB L3**!) with an AVX-512 ~5-instruction exact unpack trades ~2 cycles of ALU for −37.5% memory footprint & bandwidth. Benchmark Slice 3 **after** Slice 1+2; ship Slice 3 ONLY if PGO+LTO `perf stat` shows a net cycle reduction on top of hot-row reordering!
- **Expected:** **~6–12% fewer cycles/node** on `mix9svq` AB `BENCH` and `mix9svq` MCTS, with sharp drops in L1d/LLC/dTLB load misses and higher IPC (from 1.97 toward 2.2+).
- **How measured:** Interleaved PGO+LTO `perf stat` (`cycles:u`, `instructions:u`, `L1-dcache-load-misses:u`, `LLC-load-misses:u`, `dTLB-load-misses:u`) on `mix9svq` AB `BENCH` (1T & 4T) and MCTS 1T/4T; startup load time measured separately (target < +50 ms).

## Scope

- `eval/mix9svqnnue.cpp` — `reorderVQCodebook(VQMapping&)` called from `MixWeightLoader<VQMapping>::load`, prefetch tuning in `Accumulator::move`, and (if Slice 3 wins) 10-bit split-packed unpacker under `#ifdef USE_AVX512`
- `tests/` — unit tests verifying exact mapping identity before/after reordering (and 10-bit pack/unpack round-trip if Slice 3 is kept)

## Function → test-case list (write before code)

`Evaluation::mixnet::getBorderEncoding(int left, int right)`:
- `getBorderEncoding_allLeftRightPairsAndMaxStones_inBoundsAndMatchesInitIndexTable` — verify all `6×6` `(left, right)` pairs produce exact border codes matching `MixAccumulatorState::initIndexTable()` on a 15×15 board, and that placing maximum trits (`2`) at every valid offset `dist + 5 ∈ [5 - right, 5 + left]` never exceeds `ShapeNum - 1`.

`Evaluation::mix9svq::reorderVQCodebook(int16_t (*rows)[65536][64], uint16_t (*indices)[mixnet::ShapeNum])`:
- `reorderVQCodebook_everyShape0ToShapeNum_mapsToBitIdenticalFeatureRow` — construct synthetic `VQMapping` with randomized distinct rows and indices; snapshot `rows[m][indices[m][s]]` for all `s ∈ [0, ShapeNum)`, call `reorderVQCodebook`, assert every single `(m, s)` resolves to the exact same 64 `int16_t` values.
- `reorderVQCodebook_emptyAndOneStoneShapes_placedAtLowestCodebookIndices` — verify 0-stone and 1-stone border-encoded shapes map into the hot prefix of `rows[m]` (interior 0-stone at index 0, all 0-stone before 1-stone, all 0/1-stone in the lowest prefix).
- `reorderVQCodebook_duplicateIndicesAndUnusedRows_preservesBijectionWithoutCorruption` — verify unused codebook slots and shared indices remap cleanly as an exact permutation of all 65,536 rows without losing rows or out-of-bounds access.
- `reorderVQCodebook_calledTwice_isDeterministicAndPreservesAllMappings` — verify calling `reorderVQCodebook` a second time leaves hot indices sorted and preserves exact feature identity for all `2 × ShapeNum` shapes.

(If Slice 3 is implemented) `unpack10BitSplitRow(...)`:
- `unpack10BitSplitRow_allSigned10BitExtremesAndRandom_matchesInt16Reference` — test `-512`, `-511`, `-128`, `-1`, `0`, `1`, `127`, `255`, `511`, plus 10,000 random 64-element rows against exact `int16_t` reference.

## Verification

1. `rapfi_tests --check-asserts-live` aborts and all tests pass.
2. `mix9svq` AB `BENCH` bit-identical: **Nodes `4587838`, Hash `4447fd06`** (also verify Renju dual-weight black/white load!).
3. Built-in `BENCH` bit-identical: **Nodes `17621937`, Hash `8c1f72e5`**.
4. MCTS 1T golden (Freestyle, Standard, Renju) bit-identical with time masked.
5. Measure weight load time overhead (< +50 ms) and PGO+LTO `perf stat` cycle/cache/TLB deltas; record in the todo doc.

## Deviations from instruction

1. **Hot-only fixed-point bijection in `reorderVQCodebook` (`eval/mix9svqnnue.cpp`):** Instead of running `std::stable_sort` over all 65,536 rows (which shifts ~60,000 zero-score cold rows and copies all 16 MiB), `reorderVQCodebook` collects and sorts the hot rows (`score > 0`, ties broken deterministically by original index) into `[0, numHot)`, keeps cold rows already in `[numHot, 65536)` as zero-copy fixed points, and moves evicted low-index cold rows into the vacated high-index hot slots in ascending order via in-place cycle permutation. This remains a 100% deterministic, idempotent, lossless bijection with zero 8 MiB RSS spike while cutting load-time overhead to **+1 ms** per single weight (**+2 ms** for Renju dual weights).
2. **Local `RESTRICT` pointers + AVX-512 `convWeights[0..8]` ZMM hoisting (`eval/mix9svqnnue.cpp`):** Disassembly of `Accumulator::move<VQMapping>` showed Clang reloading both `w.head.feature_dwconv_weight[0..8]` and `this->mapConv` 9× per cell (~369 reloads/move) due to pointer aliasing while `zmm7..zmm31` sat unused. Hoisting `indexTablePtr`/`mapSumPtr`/`mapConvPtr` as `RESTRICT` locals and hoisting `convWeights[0..8]` into 9 local SIMD registers under `if constexpr (IT == simd::AVX512 && ConvB::NumBatch == 1)` eliminated all 369 weight & pointer reloads with zero spills and delivered `-2.00%` `mix9svq` AB / `-1.64%..-2.22%` MCTS 1T cycles.
3. **Slice 3 (10-bit split-packed rows) benchmark-gated and closed as unneeded:** Prototyped and verified bit-identical under `USE_AVX512` using a 320 B 4-row bit-plane block (`low[4][64] + bit8[4] + bit9[4]`, 10.0 MiB total) unpacked via `vpmovzxbw` + 2 masked `vpaddw` instructions (`__mmask32`). After Slice 1+2, `LLC-load-misses:u` on `mix9svq` AB was already down to `1.12M` (`0.80M` in `Accumulator::move`, ~0.3% of cycles), so the +7.3–8.3% extra unpack instructions regressed **+4.27%..+4.89% cycles** across all 4 workloads. Slice 3 was reverted and closed.

## Results (2026-12-17)

### Correctness

- **Unit tests (`x64-clang-AVX512VNNI`, `-UNDEBUG`):** **365/365 passed** (+5 new tests in `tests/mix9svq_vq_tests.cpp`: `getBorderEncoding_allLeftRightPairsAndMaxStones_inBoundsAndMatchesInitIndexTable`, `reorderVQCodebook_everyShape0ToShapeNum_mapsToBitIdenticalFeatureRow`, `reorderVQCodebook_emptyAndOneStoneShapes_placedAtLowestCodebookIndices`, `reorderVQCodebook_duplicateIndicesAndUnusedRows_preservesBijectionWithoutCorruption`, `reorderVQCodebook_calledTwice_isDeterministicAndPreservesAllMappings`). TDD red-green confirmed prior to implementation.
- **Asserts live (`rapfi_tests --check-asserts-live`):** Aborted as expected (exit 134).
- **ASan / LSan (`-DUSE_ASAN=ON -DBUILD_TESTS=ON`):** **365/365 passed**, zero sanitizer errors and zero leaks.
- **Non-AVX512 fallback (`-DUSE_AVX512=OFF -DUSE_VNNI=OFF -DUSE_AVX2=ON -DBUILD_TESTS=ON`):** **358/358 passed** (all 5 EVAL-02 tests pass; `!HoistConvWeights` path builds cleanly with zero warnings).
- **Scope guard:** `eval/mix10nnue.*`, `eval/weightloader.h`, and on-disk `.bin.lz4` format have zero diff.
- **Disassembly check (`objdump -d`, PGO+LTO):** `Accumulator::move<VQMapping>` keeps `feature_dwconv_weight[0..8]` resident in `zmm0..zmm8` across the entire loop (`vpmulhw %zmm13/%zmm12, %zmm8..%zmm0`) with zero reloads of `feature_dwconv_weight` or `this->mapConv`.
- **Regression & MCTS goldens (clean PGO+LTO `x64-clang-AVX512VNNI`):**
  - Classical AB `BENCH`: **Nodes `17621937`, Hash `8c1f72e5`** (bit-identical)
  - `mix9svq` AB `BENCH`: **Nodes `4587838`, Hash `4447fd06`** (bit-identical)
  - MCTS 1T goldens (**8/8 byte-identical**, time/speed/loadtime masked): Freestyle 200K (`mass=0.99`, `1.0`), Standard 200K (`mass=0.99`, `1.0`), Renju 200K (`mass=0.99`, `1.0`), VCN VC3 50K Std, VCN VC2 50K Std.

### Weight load-time overhead (5 trials each, clean PGO+LTO `base` → `final`)

| Weight config | Reported load time (median `base` → `final`) | Delta | Process wall time (median) |
|---|---:|---:|---:|
| `mix9svqfreestyle_bsmix.bin.lz4` | 10 ms → **11 ms** | **+1 ms** | 47.3 ms → 46.3 ms |
| `mix9svqstandard_bs15.bin.lz4` | 10 ms → **11 ms** | **+1 ms** | 47.1 ms → 47.6 ms |
| `mix9svqrenju_bs15_{black,white}.bin.lz4` (dual) | 19 ms → **21 ms** | **+2 ms** | 56.2 ms → 58.1 ms |

### Slice-by-slice PGO+LTO interleaved A/B decisions (`x64-clang-AVX512VNNI`)

| Sub-experiment | Baseline → Variant | `mix9svq` AB Δ cyc | MCTS 1T Std Δ cyc | MCTS 1T Renju Δ cyc | MCTS 4T Std Δ cyc | Decision |
|---|---|---:|---:|---:|---:|---|
| Slice 1 (`s1`: 0/1/2-stone + interior 3-stone hot-only reorder) | `base` → `s1` | **-7.21%** *(LLCm -40.7%, TLBm -33.4%)* | -0.05% | +0.06% | **-9.29%** *(LLCm -19.8%)* | **Kept** |
| Slice 1b (`s1b`: full 397K-shape mixture prior, 58K rows moved) | `s1` → `s1b` | +0.26% *(LLCm +23.1%, load +14 ms)* | +0.22% | +0.79% | +2.72% | **Rejected** |
| Slice 2a (`s2a`: AVX-512 `convWeights[0..8]` ZMM hoist + `RESTRICT`) | `s1` → `s2a` | **-2.00%** *(-2.47% insns)* | **-1.64%** *(-2.85% insns)* | **-2.22%** *(-2.74% insns)* | -0.21% *(-3.69% insns)* | **Kept** |
| Slice 2b `lead=3` (`s2b_d3`: center + `changeTable[0..2]` early prefetch, `i+3`) | `s2a` → `s2b_d3` | **-1.16%** *(L1m -1.43%, LLCm -35.7%)* | **-0.31%** *(L1m -1.20%)* | **-1.46%** *(L1m -1.54%, LLCm -7.8%)* | **-3.94%** *(LLCm -9.4%)* | **Kept** |
| Slice 2b `lead=2` (`s2b_d2`) | `s2b_d3` → `s2b_d2` | +0.13% *(NPS -1.51%)* | +0.17% | -0.43% | — | **Rejected** (`lead=3` cleaner) |
| Slice 2b `lead=4` (`s2b_d4`) | `s2b_d3` → `s2b_d4` | -0.17% *(L1m +0.05%)* | -0.47% | +0.21% *(LLCm +3.5%)* | — | **Tied** (`lead=3` kept) |
| Slice 2c (`s2c`: decoupled `w.mapping.indices` prefetch pass in `updateLines`) | `s2b_d3` → `s2c` | +1.65% *(+2.04% insns, LLCm -47%)* | +1.68% *(+2.48% insns)* | +1.24% *(+2.39% insns)* | +2.02% | **Rejected** |
| Slice 3 (`s3`: AVX-512 10-bit bit-plane split-packed `PackedBlock4`, 10 MiB) | `s2b_d3` → `s3` | **+4.27%** *(+7.30% insns, LLCm -8.5%)* | **+4.64%** *(+8.30% insns)* | **+4.89%** *(+8.14% insns)* | **+4.27%** *(+7.86% insns)* | **Rejected / Closed** |

### Final interleaved `perf stat` (`base` post-MEM-01 → clean PGO+LTO `EVAL-02`, ratio of medians)

| Workload | Pairs | `cycles:u` (`base` → `EVAL-02`) | Δ cycles (pair range) | Δ insns | IPC | `L1-dcache-load-misses:u` | `LLC-load-misses:u` | `dTLB-load-misses:u` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `mix9svq` AB `BENCH` (4.59M) | 5 | 42.470G → 41.190G *(9257 → 8978 cyc/n; NPS 425.3K → 443.8K, **+4.35%**)* | **-3.01%** (-3.21..-2.88%) | **-2.51%** | 2.009 → 2.020 | 5613.8M → 5533.3M (**-1.43%**) | 1.96M → 1.12M (**-43.06%**) | 53.3K → 41.0K (**-22.98%**) |
| `mix9svq` MCTS 1T Std (250K) | 5 | 8.294G → 8.056G | **-2.87%** (-3.76..-1.46%) | **-3.01%** | 1.892 → 1.889 | 913.0M → 903.2M (**-1.07%**) | 1.39M → 1.32M (**-4.51%**) | 632.7K → 656.5K (+3.75%) |
| `mix9svq` MCTS 1T Free (250K) | 3 | 8.293G → 8.020G | **-3.30%** (-3.30..-3.00%) | **-3.04%** | 1.918 → 1.923 | 933.1M → 923.4M (**-1.04%**) | 1.40M → 1.28M (**-8.15%**) | 680.7K → 666.9K (-2.03%) |
| `mix9svq` MCTS 1T Renju (250K) | 3 | 9.982G → 9.601G | **-3.82%** (-3.96..-2.98%) | **-2.87%** | 1.821 → 1.839 | 1069.9M → 1057.0M (**-1.20%**) | 1.91M → 1.71M (**-10.28%**) | 738.4K → 710.2K (-3.82%) |
| `mix9svq` MCTS 4T Std (600K) | 5 | 17.770G → 17.385G | **-2.16%** (-7.56..+0.39%) | **-2.26%** | 1.907 → 1.906 | 2008.7M → 1998.7M (-0.50%) | 3.50M → 3.43M (-1.91%) | 2087.1K → 2107.1K (+0.96%) |
| Classical AB `BENCH` (17.62M) | 3 | 37.280G → 37.369G | +0.24% (+0.20..+0.42%) | -0.04% | 2.603 → 2.596 | 680.0M → 700.1M (+2.96%) | 0.13M → 0.13M (-5.22%) | 52.2K → 42.4K (-18.77%) |

- **Per-function `perf record` (`mix9svq` AB `BENCH`):** `Accumulator::move<VQMapping>` cycles fell from **10.58G → 9.49G (-10.3%)** and retired L2 misses inside `Accumulator::move` fell from **38.1M → 26.8M (-29.7%)**.
- **Why total cycles moved -3.0%..-3.8% vs the audit's 6–12% estimate:** On the unfragmented post-`MEM-01` host, THP already eliminated most 4 KB page-walk misses (`dTLB` `53K` vs `2.92M` in the fragmented audit run), and `VQMapping::rows` represents ~15–20% of total `mix9svq` L1 misses; the remaining memory traffic is dominated by `prepareMoveMaps`/`poolMove`/`mapConv` (`EVAL-03`) and value/policy heads (`EVAL-04`/`EVAL-05`).
