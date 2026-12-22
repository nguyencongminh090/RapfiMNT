# Deep Performance Research Audit — Rapfi_V2 (2026-12-17)

Date: 2026-12-17. Scope: research-only audit of `Rapfi_V2` (`5f9cb4a`, PGO+LTO `x64-clang-AVX512VNNI`) across Classical AB, `mix9svq` AB, and `mix9svq` MCTS, cross-referenced against sibling fork `Rapfi_V3_PTR` (`fd688ff` + working tree `PERF-05..10`, `MEM-01..08`). No engine sources were modified.

**Knowledge notes consulted (`SKILLS_TREE`):** queried `SKILLS_TREE/tools/find -k knowledge` (`quality-performance` matched at high confidence on general trade-off framing; no engine-specific Gomoku/NNUE/SIMD note exists in `SKILLS_TREE`, so all engine recommendations below are grounded directly in hardware profiling, disassembly, and weight/activation measurements on this host).

---

## 1. Host & Measurement Environment

- **CPU:** 11th Gen Intel Core i7-1165G7 (Tiger Lake / Willow Cove), 4C/8T, AVX-512F/BW/VL/VBMI/VBMI2/VNNI/BMI2, L1d 48 KiB/core, L2 1.25 MiB/core, L3 12 MiB shared.
- **Binary:** `Rapfi/build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi` (Clang PGO+LTO, not stripped, built from `5f9cb4a`).
- **Networks:** `Rapfi/build/yixin-net/mix9svq{freestyle_bsmix,standard_bs15,renju_bs15_black,renju_bs15_white}.bin.lz4` + `model260809.bin`.
- **Reference baselines (must remain bit-identical for all pure-optimization tasks):**
  - Built-in classical AB `BENCH`: **Nodes `17621937`, Hash `8c1f72e5`**
  - `mix9svq` AB `BENCH` (`config_ab.toml`): **Nodes `4587838`, Hash `4447fd06`**

---

## 2. Diff vs `Rapfi_V3_PTR`

`Rapfi_V2` synced upstream `b8455f7` on 2026-12-14 (which already brought linear `Board::undo`, SIMD `p4Count`, VCF row scans, classical `MAIN_REMAINDER`, cached weighted history, deferred complexity, MCTS `BoardPath` / `AdmittedRootEdges`, and `mix9svq` paired updates / regional value cache). What `Rapfi_V3_PTR` has beyond `Rapfi_V2`:

| V3_PTR item | Status in V2 | Transfer value to V2 |
|---|---|---|
| `PERF-09` (`Board::move` 4-dir unroll) | **Missing** | **High** (−5.32% cyc/node, −9.12% insn/node on V3_PTR PGO built-in) |
| `MEM-01` (Linux `MAP_HUGETLB` large pages) | **Missing** (still THP `madvise`) | **High** (page-walk 3.2% → 0.1% on TT; in V2 ALSO covers 18 MiB `VQMapping`!) |
| `MEM-04` / `MEM-05` (`alignas(CacheLineSize)` on `SearchThread`/`TTBucket`) | **Missing** | Hygiene / prevents future false-sharing & split-line regressions |
| `MEM-07` (`hugetlbRegistry` static-init-order fix) | N/A until `MEM-01` | Mandatory when porting `MEM-01` under LTO |
| `MEM-02` (conditional TT probe write) | Missing | **Skip** — measured null in V3_PTR |
| `PERF-07` (cached weighted history) | **Already in V2** (via `b8455f7`) | Done; only `generateClassicalMain` loop hoisting remains |
| `PERF-08` (tactical movegen 0/1-move skip) | Row scans in V2; **0/1-move skip missing** | **Easy win** in `MovePicker::QVCF_MOVES` (75% of lists have ≤1 move) |
| `PERF-10` (avoid unused AB search work) | Complexity deferred; **LMP `idivl` + `continue` bug present** | **Major win** discovered directly via disassembly in §3 |

---

## 3. Hardware Counter Baselines (`perf stat`, user-mode)

| Metric | Classical AB `BENCH` (17.62M nodes) | `mix9svq` AB `BENCH` (4.59M nodes) | `mix9svq` MCTS 1T (250K nodes, Std) | `mix9svq` MCTS 4T (600K nodes, Std) |
|---|---:|---:|---:|---:|
| Throughput | 1.398M NPS | 283.7K NPS | 100K NPS | 352K NPS |
| Cycles (`cycles:u`) | 50.62G | 49.13G | 10.24G | 23.81G |
| Instructions (`instructions:u`) | 138.95G | 96.90G | 18.46G | 35.14G |
| **Cycles / node** | **2,873** | **10,708** | **40,958** | **39,682** |
| **IPC** | **2.745** | **1.972** | **1.803** | **1.476** |
| Branch misses | 334.7M (3.24%) | 131.2M (1.98%) | 61.7M (4.42%) | 119.5M (4.52%) |
| **L1d load miss rate** | **2.58%** (738M / 28.6B) | **19.51%** (5,595M / 28.7B) | **17.62%** (956M / 5.4B) | **18.58%** (1,917M / 10.3B) |
| **L1d misses / node** | **41.9** | **1,219.5** | **3,825.6** | **3,195.7** |
| **dTLB load misses** | **59.1K** | **2,923.9K (50×)** | **1,195.3K** | **2,468.1K** |
| **LLC load misses** | **599.5K** | **9,069.6K (15×)** | **1,785.9K** | **5,389.0K** |

**Key macro diagnosis:** Classical AB is compute/frontend-balanced (IPC 2.75, 2.6% L1d misses). `mix9svq` (both AB and MCTS) is **severely memory-hierarchy bound** (IPC drops to 1.48–1.97, **18%–19.5% L1d miss rate**, 50× dTLB misses, 15× LLC misses) driven by two structures:
1. The **17.8 MiB `VQMapping`** (`rows[2][65536][64]` = 16 MiB > 12 MiB L3 + `indices[2][442503]` = 1.77 MiB) accessed in random k-means cluster order on 4 KB pages.
2. The **5.7 MiB/thread CoW `MixAccumulatorState`** (`mapConv` 1.52 MiB + `mapSum` 979 KiB + index tables × 2 perspectives > 1.25 MiB L2), cold-allocating 10.8 KiB/move in `prepareMoveMaps`.

---

## 4. Per-Function Cycle Breakdown (`perf record -e cycles:u -F 999`)

### 4.1 `mix9svq` AB `BENCH` vs `mix9svq` MCTS (4T 600K)

| Component | `mix9svq` AB | `mix9svq` MCTS 4T | Root cause found via `perf script` + `objdump` |
|---|---:|---:|---|
| `Accumulator::move<VQMapping>` | **24.54%** | **22.00%** | Random L2/L3/dTLB misses on `w.mapping.rows` (`vpsubw/vpaddw` 11.9%) & `indices` (5.9%), cold `mapSum` RFO writes, prefetch only `i+1` |
| `MixAccumulatorState::prepareMoveMaps` | **12.10%** | **13.29%** | 65% in `vmovaps` zeroing/copying 169 cold 64B `mapConv` rows (`10.8 KiB`/move) + copying 1 KB index tables; 14% of 13×13 box untouched |
| `poolMove` + `finishDeferred` | **6.28%** | **6.98%** | Re-reading 169 scattered old `mapConv` rows across 1.52 MiB + writing 169 new rows |
| *Subtotal: NNUE incremental update* | ***42.92%*** | ***42.27%*** | |
| `evaluateValue` (`evaluateGroup` + `quad` + `l1..3`) | **12.66%** | **8.96%** | Unfused AVX-512 `starBlock` (stack spills + 5 `vpermd`), 1-slot `group` cache thrashes on siblings, **zero caching on `value_quad`** |
| `evaluatePolicy` + `Affine<528,64>` | **7.59%** | **4.21%** | **48.5%** of `evaluatePolicy` in serial `F32Op::reduceadd` chain; reloads 1 KB `pwconvWeighti16` 225× instead of keeping in 16 ZMMs; dense 33,792 MACs in `policy_l2` |
| `PolicyBuffer::applySoftmax` + `__expf_fma` | ~0% | **3.14%** | 200+ scalar `std::expf` calls per leaf |
| `Board::move` (`NORMAL` + `NO_EVAL`) + `undo` | **17.92%** | **15.49%** | Unrolled 4-dir missing (`PERF-09`); MCTS runs `NORMAL` computing unused `deltaValueBlack` (6.38%) + `SimpleVCF` `NO_EVAL` (7.58%); redundant unchanged-color `PCODE` lookup |
| Move sorting (`radix`/`insertion` in AB; `std::sort Policy` in MCTS) | **3.69%** | **9.49%** | MCTS `PolicyComparator` still uses `std::sort`! AB `mix9svq` sorts all 200 moves eagerly (no lazy `MAIN_REMAINDER`); `radixSortByScore` runs 2 redundant `pos` passes |
| AB `search` body / MCTS tree ops | **4.85%** | **~4.1%** | AB: `idivl` in `futilityMoveCount`, LMP `continue` instead of `break`, `lock incq` on `numNodes`; MCTS: `BoardPath::materialize` before `NodeTable` lookup |

### 4.2 Classical AB `BENCH` (Built-in)

| Component | % Cycles | Primary bottlenecks |
|---|---:|---|
| `Board::move` (Rule 0/1/2 + `NO_EVAL`) | **41.21%** | Unrolled 4-dir (`PERF-09`), `PATTERN2x`/`PCODE`/`EVALS` lookups |
| `AB search` body (Rule 0/1/2) | **14.57%** | **`idivl` in `futilityMoveCount` = 20.4% of `search()`**; LMP `continue` loops over 150+ pruned moves; `lock incq` on `numNodes` |
| `MovePicker::generateClassicalMain` | **12.63%** | Per-candidate `policyCrossActive_` branch (3.2%), `mainHistory` null check, duplicate `p4` reads, `PCODE` lookup even for all-dead cells |
| `radixSortByScore` + `insertionBranchByScore` | **9.94%** | 4-pass radix (2 passes on already-ascending `pos` are redundant!); `MAIN_REMAINDER` runs full sort even when `lmpLimit == 2..3` |
| `HashTable::probe` + `store` | **5.07%** | 4 KB page walks without `MAP_HUGETLB` (`MEM-01`) |
| `Board::undo` | **4.88%** | Already linear journal |

---

## 5. `mix9svq` Exact Weight, Activation Sparsity & Locality Analysis (No Retrain)

Measured directly by decompressing `mix9svqstandard_bs15.bin.lz4` (and cross-checked on `mix9svqfreestyle_bsmix.bin.lz4`) and running an exact integer forward pass over 40 diverse 15×15 game positions (6–48 stones, 69K mapping lookups).

### 5.1 Deterministic Static `VQMapping` Codebook Reordering (100% Bit-Exact)

Scoring codebook rows `0..65535` statically at load time from 0/1/2-stone border-aware 15×15 line counts (zero runtime instructions, ~20 ms load-time cost):

| Prefix of `VQMapping::rows` | Footprint (`int16`) | `mapping[0]` hit: orig → **reordered** | `mapping[1]` hit: orig → **reordered** |
|---|---:|---:|---:|
| First 256 rows | **32 KiB** (L1d!) | 0.5% → **62.9%** | 0.1% → **60.0%** |
| First 512 rows | 64 KiB | 0.7% → **69.5%** | 0.5% → **68.1%** |
| First 1,024 rows | **128 KiB** (L2!) | 1.0% → **74.6%** | 4.8% → **77.0%** |
| First 2,048 rows | **256 KiB** (L2!) | 1.9% → **75.8%** | 6.1% → **81.3%** |
| First 8,192 rows | 1,024 KiB (L2) | 14.3% → **78.1%** | 12.7% → **83.0%** |

Adding 3-stone center shapes pushes the top 4,096 rows (512 KiB) higher still. Note: only 0.5% of actually accessed hot rows fit in `int8` (`[-128, 127]`), so full exact 10-bit precision must be preserved (either reordered `int16` or exact 10-bit split-packed 80 B/row = 10 MiB total < 12 MiB L3).

### 5.2 Exact Static Dead Neurons & Load-Time Channel-Permuted NNZ Sparsity (100% Bit-Exact)

Permuting hidden channels at load time (sorting output rows of layer `L` and matching input columns of layer `L+1` by zero-frequency) is a **100% bit-identical** isomorphism that concentrates zeros into 4-byte (`vpdpbusd`) and 2-`int16` (`vpmaddwd`) SIMD chunks:

| Layer / Tensor | MACs | Static dead rows/cols | Element zero % | Chunk zero %: orig → **permuted** |
|---|---:|---|---:|---:|
| `policy_pwconv_layer_l1` `(64,64)` | 4,096 | **8 dead rows**, 2 zero cols | 5.5% (`p0`) | 0.0% → 0.0% |
| `policy_pwconv_layer_l2` `(528,64)` | **33,792** | **32 zero rows, 8 zero cols** | **62.0%** (`p1`) | `z4`: 18.1% → **45.6%** |
| `mapConv_relu` (`32` ch × 200 cells) | **~102,400** | — | **57.9%** | `z2`: 32.8% → **48.7%** |
| `value_l1` `(64,320)` | 20,480 | — | 47.1% | `z4`: 10.4% → **22.9%** |
| `value_l2` `(64,64)` | 4,096 | — | 58.2% | `z4`: 12.5% → **24.8%** |
| `value_l3` `(4,64)` | 256 | — | 57.1% | `z4`: 15.2% → **29.4%** |
| `starBlock.up1` (13 calls) | 106,496 | 3–10 zero rows each | 39–59% (`up1`) | Exact `up1 > 0` skips **46.1%** of `up2` rows (**59.8%** on `quad`) |

### 5.3 Multi-Slot Regional & Quadrant Caching (15 Sibling Moves / Parent)

- `group[3][3]` hit rate on clustered center positions: **1-slot 7.0% → 2-slot 12.9% → 4-slot 17.6%** (even higher on edge/spread positions where 3–5 groups are untouched).
- `value_quad[2][2]` currently has **0% caching** (recomputed unconditionally 4× every `evaluateValue`); adding a 9-bit `dirtyGroupMask` + 2/4-slot cache eliminates unnecessary `avg` + `starBlock(value_quad)` whenever a quadrant's 4 groups are clean.

### 5.4 Exact Geometry of `OutputBox` vs 3×3 DWConv Scatter

- At board center `(7,7)`: 41 changed `mapSum` cells touch **145** unique `mapConv` cells out of `13×13 = 169` box cells (24 wasted = 14.2%).
- Average over 15×15: 30.0 `mapSum` cells touch **90.4** `mapConv` cells out of 104.0 box cells (13.2% wasted).
- Therefore the dominant cost of `prepareMoveMaps` (12.1%–13.3% of total cycles!) is **copy-on-write cold-memory allocation & copy traffic** across the 1.52 MiB `mapConv` arena, not merely box corners — justifying an **in-place L1/L2-resident accumulator + 1-ply leaf overlay** (`EVAL-03`).

---

## 6. Rejected / Dead-End Approaches (Do Not Re-Explore Without Retraining)

1. **SVD low-rank weight factorization (`mix9svq`, no retrain):** 99%-energy effective rank is 51–58 / 64 across all `StarBlock` `up1/up2` and `policy_l2` matrices (break-even rank is <42). Cannot cut MACs without severe accuracy degradation.
2. **Approximate `up1 > threshold` pruning in `starBlock` (no retrain):** Exact `up1 > 0` already yields 46.1% sparsity with 0.000% error; thresholding at `4..12` adds only +3.6%..+10.5% sparsity while causing 1.9%–3.5% max winrate error.
3. **INT8 quantization of dynamic `pwconvWeighti16` (`evaluatePolicy`, no retrain):** Weights fill `[-32768, 32767]` (`p99 = 31011`, `std = 8896`) and `mapConv_relu` reaches `4817`; lossy int8 is unnecessary once register-resident 16-ZMM 4-cell batching + `z2` NNZ skipping speeds up exact `int16` by ~3–5×.
4. **Pure `int8` `VQMapping::rows`:** Only 0.5% of accessed hot rows fit in `[-128, 127]`; exact 10-bit precision is required.
5. **16-row tile-all-zero skipping in `starBlock` `up2`:** Even after pair-sorting, 16-row tiles are all-zero only 0%–3% of the time.
6. **Conditional TT generation write (`V3_PTR MEM-02`), selective `StateInfo` copy & BMI2 `PEXT` (`V3_PTR PERF-09`):** Already measured null or regression in V3_PTR.
7. **`break` on `policyPruningScore` (`search.cpp:1770`):** **UNSAFE** — moves are sorted by `score` (`rawScore + history`), while policy pruning tests `curMoveScore()` (`rawScore`), so a later move can have higher `rawScore` and must NOT be skipped. Only `moveCount >= futilityMoveCount(...)` is provably monotonic and safe to `break`.

---

## 7. Prioritized Implementation Roadmap

| Order | Task | Class | Bit-identical? | Primary targets & estimated impact |
|---:|---|---|---|---|
| 1 | `PERF-05` | B | **Yes** | AB LMP `idivl` + pre-`mp()` `break`, single-writer `numNodes`, QVCF 0/1-move skip (**~5–9% Classical AB, ~2–4% `mix9svq` AB, ~1–2% MCTS**) |
| 2 | `PERF-06` | B | **Yes** | MCTS `PolicyComparator` float radix sort (**~8–10% MCTS!**), 2-pass `radixSortByScore`, `mix9svq` lazy Pick-1/Pick-2, `generateClassicalMain` hoisting (**~4–6% Classical AB, ~2.5–3.5% `mix9svq` AB**) |
| 3 | `PERF-07` | B | **Yes** | `Board::move` 4-dir unroll (`V3_PTR PERF-09`), MCTS `EVALUATOR_ONLY` + unchanged-color `PCODE` skip, MCTS zero-materialize hash probe (**~5–7% Classical AB, ~2.5–4% `mix9svq` AB, ~4–6% MCTS**) |
| 4 | `MEM-01` | C | **Yes** | Linux `MAP_HUGETLB` (covers 18 MiB `VQMapping` + TT) + `SearchThread`/`TTBucket` `alignas` (**~2–4% on fragmented Linux / large TT**) |
| 5 | `EVAL-02` | B | **Yes** | `mix9svq` deterministic static `VQMapping` codebook reordering + prefetch tuning + evaluate 10-bit split packing (**~6–12% `mix9svq` AB & MCTS**) |
| 6 | `EVAL-05` | B | **Yes** (slice 1–2) | Register-resident 16-ZMM 4-cell batched `evaluatePolicy` + `policy_l2` (45.6%) & `mapConv` (48.7%) NNZ skipping + AVX-512 `applySoftmax` (**~4–6% `mix9svq` AB & MCTS**) |
| 7 | `EVAL-04` | B | **Yes** | AVX-512 fused `starBlock` (no spills/permutes) + 2/4-way `group` & `quad` cache (`dirtyGroupMask`) + `value_l1..3` NNZ (**~3–5% `mix9svq` AB & MCTS**) |
| 8 | `EVAL-03` | B | **Yes** | In-place L1/L2-resident `mix9svq` accumulator (`51 KiB` vs `5.7 MiB`) + 1-ply leaf overlay (**~12–20% `mix9svq` AB & MCTS** — biggest single win, highest complexity) |
| 9 | `SEARCH-18` | B | **No (SPRT)** | Shallow NonPV candidate-range restriction (`useSmallPolicy` / `square3_line4` vs `full_board`), MCTS distant-cell policy gating, `classicalEvalMargin` sweep |

---

## 8. Progress Addendum — 2026-12-17 (`PERF-05` & `PERF-06` completed)

Both `PERF-05` and `PERF-06` are complete, 100% bit-identical (`17621937 / 8c1f72e5`, `4587838 / 4447fd06`, 4/4 MCTS 1T 200K goldens), and passing 345/345 live-assert tests (TSan & `POLICY_TRAINING` clean). Full tables and slice A/B decisions are recorded in [`docs/notes/2026-12-17-perf05-perf06-results.md`](../notes/2026-12-17-perf05-perf06-results.md).

**Updated post-PERF-05/06 baselines (PGO+LTO `x64-clang-AVX512VNNI`, baseline for `PERF-07`):**
- **Classical AB `BENCH` (17.62M):** `49.33G → 39.67G` cool cycles (**-19.6%**; 3× interleaved: **-20.32% cycles**, **-20.31% insns** `138.95G → 110.73G`, `2800 → 2251 cyc/node`, `radixSortByScore` 6.87% → 3.24%).
- **`mix9svq` AB `BENCH` (4.59M):** `46.63G → 45.51G` cycles (**-2.41%**), **-6.73% insns** (`96.91G → 90.39G`), **-8.71% branch-misses** (`128.5M → 117.3M`). Remaining runtime is dominated by `VQMapping` / CoW accumulator memory stalls (`MEM-01`, `EVAL-02..05`).
- **`mix9svq` MCTS 1T (250K Std):** `12.05G → 10.74G` cycles (**-10.84%**, `48182 → 42960 cyc/node`), **-48.74% branch-misses** (`79.6M → 40.8M`); `std::sort<PolicyComparator>` 12.25% → `radixSortByPolicy` 3.52% (~3.9× speedup even without MCTS PGO training).
- **`mix9svq` MCTS 4T (600K Std):** `28.18G → 23.49G` cycles (**-16.64%**), **-50.84% branch-misses** (`188.9M → 92.8M`).
- **Audit updates from implementation:** (1) `Board::pcodePair` BMI2 `_pext_u32` (exploiting `PCODE` direction symmetry) was a major win (-6.50% Classical AB cycles with `NO_INLINE` hoisted `generateClassicalMain`), whereas the all-dead `pattern2xs == 0` guard regressed (+1.24% cycles / +5.25% branch-misses) and was rejected; (2) Lazy Pick-2 (`MAIN_PICK2` AVX-512 `pickBestExcluding`) beat Pick-1 by -1.90% Classical AB / -1.28% `mix9svq` AB cycles and was kept; (3) `SearchStack::moveP4` is implicitly read across singular extension (`skipMove`) and null-move siblings (`(ss - 2)->moveP4`), requiring `skipMove` to keep `continue` and `!oppo4` early-break to clear `ss->moveP4 = {NONE, NONE}` for bit-identity.

---

## 9. Progress Addendum — 2026-12-17 (`PERF-07` completed)

`PERF-07` is complete, 100% bit-identical (`17621937 / 8c1f72e5`, `4587838 / 4447fd06`, 6/6 MCTS 1T goldens across Standard/Renju × mass 0.99/1.0 and VCN VC2/VC3), and passing 352/352 live-assert tests (+7 new in `tests/board_move_mcts_path_tests.cpp`, non-BMI2 fallback 345/345). Full slice-by-slice A/B decisions and interleaved `perf stat` tables are recorded in [`docs/todo/PERF-07-board-move-unroll-and-mcts-path.md`](../todo/PERF-07-board-move-unroll-and-mcts-path.md).

**Updated post-PERF-07 baselines (PGO+LTO `x64-clang-AVX512VNNI` vs `366dbeb`, baseline for `MEM-01`):**
- **Classical AB `BENCH` (17.62M):** `39.825G → 37.197G` cycles (**-6.60%**, pairs `-6.88..-3.91%`, `2260 → 2111 cyc/node`), **-12.36% insns** (`110.734G → 97.047G`).
- **`mix9svq` AB `BENCH` (4.59M):** `45.132G → 44.147G` cycles (**-2.18%**, pairs `-3.11..-1.88%`), **-5.58% insns** (`90.381G → 85.334G`).
- **`mix9svq` MCTS 1T (250K Std / 250K Renju / 100K VC3):** **-4.08%** (`8.952G → 8.587G`, **-11.22% bm**) / **-3.90%** (`10.875G → 10.451G`) / **-4.16%** (`3.885G → 3.724G`, **-12.10% bm**); **-6.1%..-6.3% insns**.
- **`mix9svq` MCTS 4T (600K Std):** `21.429G → 20.245G` cycles (**-5.52%**), **-6.48% insns**, **-11.11% bm**.
- **Audit updates from implementation:** (1) Unchanged-color `PCODE` skip branch in `!ComputeClassicalValue` regressed MCTS by +2.92..+3.98% cycles / +26..27% branch-misses and was rejected; (2) Loading the 4-byte `pattern2xs[posi]` row **before** writing `p2x[dir]` (eliminating the store-to-load forwarding stall that likely caused `V3_PTR PERF-09` to reject PEXT) and indexing `PCODE`/`PCODERenjuBlack` via two BMI2 `_pext_u32` calls + compile-time nibble-XOR (`ComputeClassicalValue`) or byte-splice (`!ComputeClassicalValue`) delivered an extra -4.83% Classical AB / -1.83% `mix9svq` AB / -1.56..-2.14% MCTS 1T win; (3) `dir`-outer with exact `bestLastP4I` tie-breaking was bit-identical but regressed +2.73% Classical AB cycles vs `i`-outer `#pragma unroll 4` and was rejected; (4) `mctsChildNodeKey` requires `Hash::zobristSide[BLACK] ^ Hash::zobristSide[WHITE]` in addition to `Hash::zobrist[side][move]`.

---

## 10. Progress Addendum — 2026-12-17 (`MEM-01` completed)

`MEM-01` is complete, 100% bit-identical (`17621937 / 8c1f72e5`, `4587838 / 4447fd06`), passing **360/360** live-assert and ASan/LSan tests (+8 new in `tests/mem_alignment_tests.cpp`), and verified for clean static init/teardown exit under both Clang ThinLTO+PGO and GCC LTO (`3/3` built-in + `3/3` `mix9svq` on Clang PGO+LTO; `3/3` built-in + `1/1` `mix9svq` on GCC LTO). Full details and interleaved `perf stat` fallback measurements (`nr_hugepages = 0`: zero regression, instruction counts identical, `mix9svq` AB `44.466G → 44.166G` cycles; explicit `nr_hugepages > 0` pool requires root on host) are recorded in [`docs/todo/MEM-01-linux-hugetlb-and-alignment.md`](../todo/MEM-01-linux-hugetlb-and-alignment.md). Next roadmap item: `EVAL-02`.

---

## 11. Progress Addendum — 2026-12-17 (`EVAL-02` completed)

`EVAL-02` is complete, 100% bit-identical (`17621937 / 8c1f72e5`, `4587838 / 4447fd06`, 8/8 MCTS 1T goldens across Freestyle/Standard/Renju × mass 0.99/1.0 and VCN VC2/VC3), passing **365/365** live-assert and ASan/LSan tests (+5 new in `tests/mix9svq_vq_tests.cpp`) and **358/358** AVX2 non-AVX512 fallback tests, with zero diff on `eval/mix10nnue.*` or on-disk weight format. Full slice-by-slice A/B decisions and interleaved PGO+LTO `perf stat` tables are recorded in [`docs/todo/EVAL-02-mix9svq-vq-codebook-locality.md`](../todo/EVAL-02-mix9svq-vq-codebook-locality.md).

**Updated post-EVAL-02 baselines (clean PGO+LTO `x64-clang-AVX512VNNI` vs post-MEM-01, baseline for `EVAL-05`):**
- **`mix9svq` AB `BENCH` (4.59M):** `42.470G → 41.190G` cycles (**-3.01%**, pairs `-3.21..-2.88%`, `9257 → 8978 cyc/node`, **+4.35% NPS** `425.3K → 443.8K`), **-2.51% insns** (`85.334G → 83.192G`), **-1.43% L1m**, **-43.06% LLCm** (`1.96M → 1.12M`), **-22.98% dTLBm** (`53.3K → 41.0K`). `Accumulator::move<VQMapping>` cycles `-10.3%` (`10.58G → 9.49G`) and L2 misses `-29.7%` (`38.1M → 26.8M`).
- **`mix9svq` MCTS 1T (250K Std / Free / Renju):** **-2.87%** (`8.294G → 8.056G`) / **-3.30%** (`8.293G → 8.020G`) / **-3.82%** (`9.982G → 9.601G`, **-10.28% LLCm**); **-2.87%..-3.04% insns**.
- **`mix9svq` MCTS 4T (600K Std):** `17.770G → 17.385G` cycles (**-2.16%**), **-2.26% insns**.
- **Load-time overhead:** **+1 ms** single weight (`10 → 11 ms`), **+2 ms** Renju dual (`19 → 21 ms`), zero 8 MiB RSS spike.
- **Audit updates from implementation:** (1) Benchmark-gated Slice 3 (10-bit bit-plane split-packed `PackedBlock4`, 10.0 MiB, 3-insn AVX-512 `k`-mask unpack) regressed **+4.27%..+4.89% cycles** (+7.3%..+8.3% insns) on all 4 workloads because Slice 1+2 already dropped `LLC-load-misses` to `1.12M` (~0.3% of cycles), and was closed as unneeded; (2) Decoupled `w.mapping.indices` prefetch in `updateLines` (`s2c`) cut LLCm by -47% but added +2.04..+2.48% insns and regressed +1.24..+2.02% cycles; (3) Full 397K-shape mixture prior (`s1b`) hurt +0.22..+2.72% cycles and +14–28 ms load time vs the compact 0/1/2-stone + center 3-stone hot-only reorder (`s1`); (4) Keeping `feature_dwconv_weight[0..8]` in `zmm0..zmm8` + `RESTRICT` local pointers eliminated 369 reloads/move for -2.00% AB / -1.64..-2.22% MCTS 1T cycles. Next roadmap item: `EVAL-05`.

---

## 12. Progress Addendum — 2026-12-22 (`EVAL-05` completed)

`EVAL-05` is complete and identical on all 10 cases of `scripts/engine_bench.py verify`. Tables and per-slice decisions: [`docs/todo/EVAL-05-mix9svq-policy-batch-nnz-softmax.md`](../todo/EVAL-05-mix9svq-policy-batch-nnz-softmax.md).

- **Cycles vs post-EVAL-02 (PGO+LTO, ratio of medians):** network AB **-2.90 %**, MCTS 1T Std / Free / Renju **-4.66 % / -4.28 % / -4.06 %**, classical unchanged (0.00 % instructions).
- **Corrections to this audit:** (1) §4.1 blames 48.5 % of `evaluatePolicy` on the serial `reduceadd` chain. Batching the reduction alone gained 41 -> 38 cycles per cell; the limit was port 0 and the instruction selection, and `vpdpwssd` with an embedded broadcast gives 41 -> 23. (2) The `policy_l1` zero-chunk rate is 9 to 11 %, and 20 to 30 % after a static channel sort, not 18.1 % -> 45.6 %; skipping showed no gain and was rejected. (3) `applySoftmax` can be vectorised bit-identically; a faster approximate version showed no further gain.
- **For `EVAL-04`:** check any figure derived from `perf annotate` stall percentages or from assumed sparsity with an isolated kernel and measured activations before building on it. Next roadmap item: `EVAL-04`.

---

## 13. Progress Addendum — 2026-12-22 (`EVAL-04` completed)

`EVAL-04` is complete and identical on all 10 cases of `scripts/engine_bench.py verify`. Tables, all sessions and per-slice decisions: [`docs/todo/EVAL-04-mix9svq-starblock-avx512-and-caching.md`](../todo/EVAL-04-mix9svq-starblock-avx512-and-caching.md).

- **Cycles (PGO+LTO):** no gain shown at engine level. Network AB -0.48 % (-1.38 to +1.34), MCTS 1T -0.46 % (-1.17 to +0.57), while the untouched classical control read -0.89 %. The fused kernel alone is about 1 to 1.5 % faster per call, 0.1 to 0.2 % of AB.
- **Corrections to this audit:** (1) §4.1: the unfused AVX-512 `starBlock` has no stack spills. It is bound by port 0: 337 port 0 operations in about 380 to 420 cycles, and fusing removes none of the multiplies. (2) §5.2: exact zero rates of `up1` rows are 35 to 52 % on AB, but they are scattered; a row-by-row sparse `up2` is 1.7 to 2 times slower than the dense kernel. Zero chunks of `value_l1..3` are 5.5 / 8.0 / 14.7 %. (3) §5.3: a quad cache would hit 0.4 to 0.8 % on AB and never on MCTS, and 0.23 % of quadrants are clean. The group cache gains 2.9 points at 2 ways and 5.1 at 4 ways on AB, under 1.5 on MCTS; neither showed a speedup.
- **For `EVAL-03`:** the value head stays at about 15 % of network AB cycles. A build-wide PGO layout change moves untouched code by up to 0.9 %, so an effect below about 1 % needs the control read next to it. Next roadmap item: `EVAL-03`.
