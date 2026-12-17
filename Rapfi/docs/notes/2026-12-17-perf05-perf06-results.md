# Note: PERF-05 & PERF-06 implementation results and harness lessons

Date: 2026-12-17. Type: measurement and engineering note. Scope: `PERF-05` ([todo](../todo/PERF-05-ab-hotpath-lmp-atomic-qvcf.md)) and `PERF-06` ([todo](../todo/PERF-06-radix-policy-sort-and-lazy-pick.md)) on top of `5f9cb4a` (`x64-clang-AVX512VNNI` PGO+LTO, `PGO_NET_DIR=build/yixin-net`). Search output is identical on every regression suite that was run; this is an empirical result, not a proof for every position (see section 4.3). Section 4 holds an independent re-measurement; prefer its cycle figures for `mix9svq` AB and MCTS.

## 1. Verification summary

| Check | Result |
|---|---|
| Unit tests (`rapfi_tests`, `-UNDEBUG`) | **345/345 passed** (+7 PERF-05 in `tests/ab_hotpath_tests.cpp`, +8 PERF-06 in `tests/movesort_tests.cpp`) |
| Asserts live (`rapfi_tests --check-asserts-live`) | Aborted as expected (`assert(false)` fired) |
| `POLICY_TRAINING` build (`-DENABLE_POLICY_TRAINING=ON`) | `search/ab/search.cpp` and `search/movepick.cpp` compile cleanly |
| TSan (`-fsanitize=thread`) | `incrementNodes_singleWriterMultiReader_tsanCleanAndExactCount` clean; 4T AB search **0** warnings on `numNodes`/`incrementNodes` (only pre-existing lock-free TT races) |
| Built-in Classical AB `BENCH` | **Nodes `17621937`, Hash `8c1f72e5`** (bit-identical) |
| `mix9svq` AB `BENCH` (`config_ab.toml`) | **Nodes `4587838`, Hash `4447fd06`** (bit-identical) |
| MCTS 1T 200K golden (Standard + Renju, `mcts_edge_policy_mass` 0.99 & 1.0) | **4/4 byte-identical** (time/speed fields masked) |
| Disassembly (`objdump -d`, PGO+LTO) | AB `search`/`vcfsearch`/`vcfdefend`: **`lock incq` 27 → 0**; `FutilityMC` path: **0 `idivl`** (1-cycle BMI2 `sarx`) |

## 2. PGO+LTO interleaved `perf stat` results

All runs measured on the host Tiger Lake i7-1165G7 (4C/8T, AVX-512 VNNI/BMI2) using 3× interleaved A/B/A/B trials (`perf stat -e cycles:u,instructions:u,branch-misses:u`), reporting medians.

### 2.1 PERF-05 isolated (`5f9cb4a` → PERF-05)

| Workload | `cycles:u` | Δ cycles | `instructions:u` | Δ insns | `branch-misses:u` | Δ bm | Median NPS |
|---|---:|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 49.33G → 44.27G (2800 → 2512 cyc/n) | **-10.27%** | 138.95G → 122.89G | **-11.56%** | 331.4M → 313.0M | **-5.57%** | 1.503M → 1.737M (**+15.62%**) |
| `mix9svq` AB `BENCH` (4.59M) | 45.79G → 44.82G (9981 → 9770 cyc/n) | **-2.11%** | 96.91G → 92.77G | **-4.27%** | 127.3M → 123.2M | **-3.24%** | 392.0K → 412.2K (**+5.16%**) |
| `mix9svq` MCTS 1T (250K Std) | 11.93G → 11.94G (47702 → 47745 cyc/n) | +0.09% | 21.48G → 21.63G | +0.70% | 79.6M → 76.9M | **-3.37%** | — |
| `mix9svq` MCTS 4T (600K Std) | 29.37G → 28.73G (48943 → 47890 cyc/n) | **-2.15%** | 51.78G → 51.93G | +0.29% | 194.6M → 187.1M | **-3.85%** | — |

### 2.2 PERF-06 isolated (PERF-05 → PERF-05+06)

| Workload | `cycles:u` | Δ cycles | `instructions:u` | Δ insns | `branch-misses:u` | Δ bm |
|---|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 44.37G → 39.67G (2518 → 2251 cyc/n) | **-10.60%** | 122.89G → 110.73G | **-9.89%** | 313.7M → 302.8M | **-3.48%** |
| `mix9svq` AB `BENCH` (4.59M) | 51.76G → 48.48G (11283 → 10567 cyc/n) | **-6.34%** | 92.77G → 90.39G | **-2.57%** | 130.7M → 119.4M | **-8.66%** |
| `mix9svq` MCTS 1T (250K Std) | 12.08G → 10.89G (48322 → 43571 cyc/n) | **-9.83%** | 21.63G → 20.74G | **-4.11%** | 77.3M → 41.5M | **-46.33%** |
| `mix9svq` MCTS 4T (600K Std) | 42.50G → 37.99G (70840 → 63318 cyc/n) | **-10.62%** | 52.52G → 49.45G | **-5.83%** | 200.0M → 111.7M | **-44.13%** |

### 2.3 Cumulative (`5f9cb4a` → PERF-05+06)

| Workload | `cycles:u` (base → final) | Δ cycles | `instructions:u` | Δ insns | `branch-misses:u` | Δ bm |
|---|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 71.95G → 57.33G *(cool: 49.33G → 39.67G)* | **-20.32%** *(cool: -19.59%)* | 138.95G → 110.73G | **-20.31%** | 351.1M → 314.5M | **-10.43%** |
| `mix9svq` AB `BENCH` (4.59M) | 46.63G → 45.51G (10164 → 9919 cyc/n) | **-2.41%** | 96.91G → 90.39G | **-6.73%** | 128.5M → 117.3M | **-8.71%** |
| `mix9svq` MCTS 1T (250K Std) | 12.05G → 10.74G (48182 → 42960 cyc/n) | **-10.84%** | 21.48G → 20.74G | **-3.43%** | 79.6M → 40.8M | **-48.74%** |
| `mix9svq` MCTS 4T (600K Std) | 28.18G → 23.49G (46959 → 39145 cyc/n) | **-16.64%** | 50.07G → 42.92G | **-14.29%** | 188.9M → 92.8M | **-50.84%** |

### 2.4 PERF-06 slice-by-slice A/B decisions (PGO+LTO)

| Sub-experiment | Baseline → Variant | Classical AB Δ cyc | `mix9svq` AB Δ cyc | MCTS 1T Δ cyc | Decision |
|---|---|---:|---:|---:|---|
| Slices 1+2+3 Pick-1 | PERF-05 → `s123p1` | -2.35% | -1.30% | **-10.42%** (-44.8% bm) | **Kept** |
| Slice 3 Pick-2 (AVX-512 `pickBestExcluding`) | `s123p1` → `s123p2` | **-1.90%** | **-1.28%** (-3.7% bm) | — | **Kept** (>0.5% bar) |
| Slice 4a (inlined 4-way hoist in `MovePicker::operator()()`) | `s123p2` → `s4a` | **+0.94%** (+9.3M bm) | — | — | **Rejected** (register spill) |
| Slice 4b (`NO_INLINE` hoisted `generateClassicalMain` + BMI2 `_pext_u32` `pcodePair`) | `s123p2` → `s4b` | **-6.50%** (-7.29% insns, -2.79% bm) | — | — | **Kept** |
| Slice 4 all-dead `(row & 0x0F0F0F0Fu) == 0` guard | `s4b` → `s4dead` | **+1.24%** (+15.9M bm) | — | — | **Rejected** (`PCODE[0]` is L1-hot) |

### 2.5 `perf report` hotspots (`5f9cb4a` → PERF-05+06)

- **MCTS 1T (250K Std):** `std::__introsort_loop` (7.52%) + `std::sort<PolicyComparator>` (4.73%) = **12.25%** → `Search::radixSortByPolicy` **3.52%** (0% `std::sort` remaining; ~3.9× fewer sort cycles accounting for the 10.8% smaller total).
- **Classical AB `BENCH`:** `Search::radixSortByScore` **6.87% → 3.24%** (>60% fewer absolute cycles); `MovePicker::generateClassicalMain` **13.36% → 11.45%** (~31% fewer absolute cycles).

## 3. Harness & engineering takeaways for upcoming tasks (`PERF-07`, `MEM-01`, `EVAL-02..05`, `SEARCH-18`)

1. **Latent `SearchStack::moveP4` bit-identity coupling (AB):**
   - Singular extension (`search/ab/search.cpp:1811`) reuses the caller's `ss` frame (not `ss + 1`), so the parent reads `ss->moveP4` after singular extension returns.
   - Null-move pruning (Step 9) sets `ss->currentMove = Pos::PASS` without resetting `ss->moveP4`, so a later sibling at the same ply exposes the previous node's leftover `ss->moveP4` via `(ss - 2)->moveP4`.
   - Any future bit-identical AB loop optimization must respect both invariants (recorded in `docs/todo/PERF-05`).
2. **`MovePicker::operator()()` register pressure:**
   - `MovePicker::operator()()` is ~1,800 instructions across 15 stages. Inlining specialized candidate loops into it caused Clang to spill `best`/`bestScore` and emit a mispredicted `jge` instead of `cmov` (+9.3M branch misses). Keeping `generateClassicalMain()` `NO_INLINE` with local register state eliminated the spills cleanly.
3. **BMI2 `_pext_u32` on symmetric LUTs vs branchy zero-skips:**
   - Because `PatternConfig::PCODE` is permutation-invariant across the 4 directions, `_pext_u32(row, 0x0F0F0F0Fu)` / `_pext_u32(row, 0xF0F0F0F0u)` collapses 33 bit-extraction instructions into 2 `pext` instructions.
   - Conversely, branching on `(row & 0x0F0F0F0Fu) == 0` hurt by +1.24% cycles / +5.25% branch-misses because `PCODE[0][0][0][0]` stays L1-resident; apply the same skepticism to `PERF-07` Slice 2's unchanged-color `PCODE` branch and always gate on PGO `branch-misses:u` + `cycles:u`.
4. **PGO training blind spot for MCTS (`scripts/pgo_build.sh`):**
   - `pgo_build.sh` trains on AB `BENCH` (built-in + `PGO_NET_DIR/config.toml`), so MCTS-only hot functions (`radixSortByPolicy`, `applySoftmax`, MCTS `searchNode`) compile with zero profile counts. Keep this in mind when profiling `PERF-07` Slice 2–3 and `EVAL-05` `applySoftmax`.
5. **Measurement harness discipline on this laptop:**
   - Always run interleaved A/B/A/B trials, print per-trial `cycles:u` and `branch-misses:u` (thermal/background spikes can perturb individual runs), and attach `perf stat` directly to `pbrain-rapfi`.
   - For deterministic 1T MCTS goldens, set `time_to_print_mcts_rootmoves = 99999999`, `nodes_to_print_mcts_rootmoves = 100000`, and wait for the `x,y` move line on stdout before writing `END` (sending `END` immediately in a static pipe aborts `BOARD` early at ~100 nodes).

## 4. Independent re-measurement (2026-12-17, evening)

Cumulative comparison only: `build/yixin-net/search17-pbrain-rapfi` (SEARCH-17 release, before PERF-05) against `build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi` (PERF-05+06). Interleaved pairs with the order swapped on every pair, user-space counters, desktop session open. Harness, per-run counters, temperatures and engine logs are in `build/perf05-06-retest/` (local, not tracked).

### 4.1 Correctness

| Check | Result |
|---|---|
| `rapfi_tests` | 345/345 passed; `--check-asserts-live` aborts as expected |
| Classical AB `BENCH` | `17621937 / 8c1f72e5` in all 10 runs (5 per binary) |
| `mix9svq` AB `BENCH` | `4587838 / 4447fd06` in all 14 runs (7 per binary) |
| MCTS 1T final result, 250K Standard | Identical in all 12 runs (time and speed masked) |
| MCTS 1T final result, 200K Standard and Renju | Identical, 1 pair each. Intermediate root prints differ because they are triggered by time |

TSan, the `POLICY_TRAINING` build and the per-function disassembly were not repeated.

### 4.2 Performance (ratio of medians; range is over the individual pairs)

| Workload | Pairs | `cycles:u` | Δ cycles | Pair range | Δ insns | Δ branch-misses | Median NPS |
|---|---:|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` | 5 | 49.25G → 39.74G | **-19.32%** | -20.09 to -19.15% | -20.31% | -9.28% | 1.483M → 1.875M (**+26.4%**) |
| `mix9svq` AB `BENCH` | 7 | 45.97G → 43.64G | **-5.06%** | -5.74 to -2.16% | -6.73% | -9.13% | 388.9K → 407.7K (**+4.8%**) |
| `mix9svq` MCTS 1T (250K Std) | 6 | 9.58G → 8.71G | **-9.09%** | -10.33 to -8.03% | -2.99% | -44.31% | not recorded |
| `mix9svq` MCTS 4T (600K Std) | 10 | 23.12G → 20.56G | **-11.07%** | -35.04 to +4.44% | -3.14% | -47.74% | not recorded |

The MCTS position is not the one used in section 2, so absolute MCTS counts are not comparable between the two sections.

### 4.3 What changes in the conclusions

- Classical AB and MCTS 1T are confirmed.
- `mix9svq` AB: section 2 was inconsistent (-2.41% measured directly, about -8.3% when the two isolated steps are multiplied; the same PERF-05 build read 44.82G and 51.76G cycles in different sessions). The re-measured value is about **-5%**. The instruction count agrees exactly (-6.73%).
- MCTS 4T: the gain is likely but its size is uncertain. The search is not deterministic, and cycles rose for both binaries part-way through the series. The -14.29% instructions and -16.64% cycles in section 2.3 were not reproduced.
- Identity limit: the early `break` in `search()` sets `ss->moveP4` to `NONE/NONE` under `!oppo4` and leaves it alone under `oppo4`. The old loop left the last generated move there, so a node with several replies to a four, or whose last candidate is not `NONE/NONE`, can leave a different value for a later `(ss - 2)->moveP4` read after a null move. No suite above shows a difference.
- No self-play was run, so no Elo gain is claimed.
