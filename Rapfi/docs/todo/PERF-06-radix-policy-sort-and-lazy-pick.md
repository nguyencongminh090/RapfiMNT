# PERF-06 — Move ordering & sorting: MCTS float radix sort, 2-pass `radixSortByScore`, `mix9svq` lazy Pick-1/Pick-2 & `generateClassicalMain`

**Status:** done (2026-12-17)
**Class:** B (move ordering & sorting). Pure algorithmic/implementation speedup; **must remain 100% bit-identical** on built-in `BENCH` (`17621937 / 8c1f72e5`), `mix9svq` `BENCH` (`4587838 / 4447fd06`), and MCTS golden outputs.

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md).

## Decision note (what / expected / how measured)

- **What:**
  1. **IEEE-754 float radix sort for `PolicyComparator` (`search/movesort.h`, `search/movepick.cpp`):** `std::sort(..., PolicyComparator)` currently accounts for **9.5%–10.5% of total MCTS runtime** (both 1T and 4T) because PERF-01/02 only accelerated `ScoreComparator`. Map finite IEEE-754 `float` via the exact order-preserving bijection `floatFlip(u) = u ^ (-(int32_t)(u >> 31) | 0x80000000u)` (normalizing `-0.0f` to `+0.0f`; fallback to `std::sort` if any `std::isnan`). Run a 2-pass 8-bit LSD radix sort on the inverted top 16 bits (`(~ordered) >> 16` = sign + exponent + top 7 mantissa bits), followed by a linear-scan insertion-sort fixup using `PolicyComparator` for the rare intra-bucket collisions (typically 0–3 pairs out of 200 moves). Also handle the `n <= InsertionSortLimit` branch cleanly (either direct float radix when `limit == 0` and all policies ≥ 0, or keep exact partial-sort semantics for `score >= limit` — verify `SEARCH-11` contract!).
  2. **2-pass stable `radixSortByScore` (`search/movepick.cpp:98-147`):** Currently runs 4 passes (`hist[4][256]`), spending 2 passes sorting `pos`. Candidate lists from `generate<ALL>` and `generateClassicalMain()` ALREADY arrive in strictly ascending `pos` order, and LSD radix sort is stable! Track `bool posSorted = true` (`posSorted &= (curPos > prevPos)`) while scanning; when `posSorted` holds (95%+ of calls), fill only `hist[2][256]` and run **2 passes on `score` only** (often 1 pass if high byte matches). Fall back to 4 passes only when `pos` is unsorted (e.g. `DEFEND_FOUR + VCF`).
  3. **Lazy Pick-1 (`MAIN_REMAINDER`) for `mix9svq` `MAIN_MOVES` + Lazy Pick-2 before full sort (`search/movepick.cpp:628-658`):** With an evaluator (`mix9svq` AB), `MAIN_MOVES` currently calls `scoreAndSortMoves()` and runs `radixSortByScore` on all ~200 moves before trying Move #1 (**3.69% of `mix9svq` AB**), even though Move #1 cuts off ~65% of the time. Track `best` during `scoreAllMoves<POLICY>` (when `!useNormalizedPolicy && !vcnAttackOrder`), deliver `best` first, and defer full sort to `MAIN_REMAINDER` — matching the classical path. Additionally benchmark a lazy Pick-2 (AVX-512 linear max scan excluding Move #1) before sorting `MAIN_REMAINDER`, which avoids full sorting whenever Move #2 cuts off or `lmpLimit == 3`.
  4. **`generateClassicalMain` micro-optimizations (`search/movepick.cpp:501-526`, `eval/classicalpolicy.h`, `12.68%` of Classical AB):** Hoist `policyCrossActive_` and `historyScoring.mainHistory != nullptr` outside `FOR_EVERY_CAND_POS` via two specialized inner loops; read `pattern4x2[pos]` once per candidate instead of 3×; benchmark fast-path skipping `PCODE` lookup when `(row & 0x0F0F0F0F) == 0` or `(row & 0xF0F0F0F0) == 0`.
- **Expected:** **~8–10% faster MCTS**, **~4–6% faster Classical AB**, **~2.5–3.5% faster `mix9svq` AB**, all 100% bit-identical.
- **How measured:** `rapfi_tests` (`movesort_tests.cpp`), interleaved PGO+LTO `perf stat` on built-in `BENCH`, `mix9svq` `BENCH`, and MCTS 1T/4T fixed-node benchmarks.

## Scope

- `search/movesort.h` — declare `radixSortByPolicy` (and optional `pickBestMoveSIMD` if Pick-2 benchmarks positive)
- `search/movepick.cpp` — implement `radixSortByPolicy`, 2-pass `posSorted` fast path in `radixSortByScore`, evaluator lazy `MAIN_REMAINDER` path, and `generateClassicalMain` loop hoisting
- `tests/movesort_tests.cpp` — exhaustive fuzz & edge-case tests against `std::sort` / reference picker

## Function → test-case list (write before code)

`Search::radixSortByPolicy(ScoredMove *, size_t)`:
- `radixSortByPolicy_randomPositiveSoftmaxPolicies_matchesStdSortByteIdentical` — randomized `n ∈ [0, MAX_MOVES]` with `[0, 1]` floats, distinct and duplicate policies, sorted & shuffled `pos`.
- `radixSortByPolicy_negativeSubnormalSignedZeroAndEqualKeys_matchesStdSort` — negative floats, `-0.0f` vs `+0.0f`, subnormals, `FLT_MAX`/`-FLT_MAX`, exact ties broken by ascending `pos`.
- `radixSortByPolicy_nanInput_fallsBackSafelyWithoutCrash` — NaN present falls back to `std::sort` (or matches reference).
- `radixSortByPolicy_preservesScoreFieldBits` — verify `m.score` bytes travel intact with each `ScoredMove`.

`Search::radixSortByScore(ScoredMove *, size_t)` (2-pass `posSorted` optimization):
- `radixSortByScore_ascendingPosList_matchesFourPassAndStdSortByteIdentical` — `n ∈ [0, MAX_MOVES]` with strictly ascending `pos`, duplicate scores, min/max `Score`.
- `radixSortByScore_unsortedAndDuplicatePosList_fallsBackToFourPassAndMatchesReference` — shuffled `pos` and concatenated `DEFEND + VCF` lists with duplicate `pos` / differing union bits.

`MovePicker` (evaluator lazy `MAIN_REMAINDER` & Pick-2, `generateClassicalMain` hoisting):
- `movePicker_evaluatorMainLazyRemainder_emitsExactSameSequenceAsEagerSort` — synthetic/real evaluator policy scores, with and without TT move, Renju forbidden points on top moves, `n <= InsertionSortLimit` with all negative scores (`bestScore < 0` edge case!), `n == 0` and `n == 1`.
- `generateClassicalMain_withAndWithoutPolicyCrossAndHistory_matchesReferencePicker` — test all 4 combinations of `(policyCrossActive ∈ {0,1}) × (mainHistory ∈ {null, non-null})`, plus counter-move tie cases and all-dead cells.

## Verification

1. `rapfi_tests` (asserts live) passes all new + existing `movesort_tests`.
2. Built-in `BENCH` (`17621937 / 8c1f72e5`) and `mix9svq` `BENCH` (`4587838 / 4447fd06`) bit-identical.
3. MCTS 1T golden run (fixed 200K nodes, Standard + Renju, cut on & off) bit-identical with time masked.
4. PGO+LTO `perf stat` + `perf report` confirm `std::sort<PolicyComparator>` drops from ~9.5% to ~1% in MCTS and `radixSortByScore` halves in AB.

## Slice experiments & decisions (PGO+LTO, 3× interleaved)

1. **Slice 1 + 2 + 3 Pick-1** (`radixSortByPolicy`, 2-pass `posSorted` `radixSortByScore`, fused `generateEvaluatorMain` lazy `MAIN_REMAINDER`) vs PERF-05:
   - MCTS 1T (250K Std): **-10.42% cycles/node**, **-44.77% branch-misses**.
   - Classical AB `BENCH`: **-2.35% cycles/node**; `mix9svq` AB `BENCH`: **-1.30% cycles/node**, **-3.64% branch-misses**.
2. **Slice 3 Pick-2** (`MAIN_PICK2` + `MAIN_REMAINDER_2`, AVX-512 16-move `pickBestExcluding` + scalar fallback for `n > InsertionSortLimit`) vs Pick-1:
   - Classical AB `BENCH`: **-1.90% cycles/node** (`2461 → 2415`), -1.36% insns, -0.84% branch-misses.
   - `mix9svq` AB `BENCH`: **-1.28% cycles/node**, -0.36% insns, -3.70% branch-misses.
   - **Decision: kept** (exceeds 0.5% threshold on both AB workloads).
3. **Slice 4 (`generateClassicalMain` + `Board::pcodePair`):**
   - Initial inlined 4-way loop hoisting (`s4a`): **+0.94% cycles**, **+2.99% (+9.3M) branch-misses** vs Pick-2 (`objdump` showed Clang spilling `best`/`bestScore` to stack and turning `cmov` into a branch inside the 1,800-insn `MovePicker::operator()()`).
   - Marking `generateClassicalMain()` `NO_INLINE` (keeping `best`/`bestScore`/`out` in registers, hoisting `policyCrossActive_` and `mainHistory`, single `pattern4Pair` byte load) + BMI2 `_pext_u32` in `Board::pcodePair` (replacing 33 shift/mask instructions with 2 `pext`, exploiting `PCODE` direction symmetry): **-6.50% cycles/node** (`2414 → 2257`), **-7.29% instructions** (-8.7B insns), **-2.79% branch-misses**, **+7.11% NPS** vs Pick-2. **Decision: kept.**
   - All-dead `(row & 0x0F0F0F0Fu) == 0` / `(row & 0xF0F0F0F0u) == 0` fast-path branch (`s4dead`): **+1.24% cycles**, **+5.25% (+15.9M) branch-misses** vs `s4b`. **Decision: rejected** (`PCODE[0][0][0][0]` is already L1-hot, so extra branches hurt).

## Results (2026-12-17)

- **Unit tests:** 8 new tests in `tests/movesort_tests.cpp` (plus `pcodePair` vs `pcode<BLACK/WHITE>` verification); `345/345` passing, `rapfi_tests --check-asserts-live` aborts as required.
- **`POLICY_TRAINING` compile:** `-DENABLE_POLICY_TRAINING=ON` compiles cleanly.
- **Regression:**
  - Built-in `BENCH`: **Nodes `17621937`, Hash `8c1f72e5`** (bit-identical).
  - `mix9svq` AB `BENCH`: **Nodes `4587838`, Hash `4447fd06`** (bit-identical).
  - MCTS 1T 200K golden (Standard + Renju, `mcts_edge_policy_mass` 0.99 & 1.0): all 4 byte-identical (time/speed masked).
- **PGO+LTO interleaved `perf stat` (3× interleaved, PERF-05 → PERF-05+06, isolating PERF-06):**

| Workload | `cycles:u` (PERF-05 → +PERF-06) | Δ cycles | `instructions:u` | Δ insns | `branch-misses:u` | Δ bm |
|---|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 44.37G → 39.67G (2518 → 2251 cyc/n) | **-10.60%** | 122.89G → 110.73G | **-9.89%** | 313.7M → 302.8M | **-3.48%** |
| `mix9svq` AB `BENCH` (4.59M) | 51.76G → 48.48G (11283 → 10567 cyc/n) | **-6.34%** | 92.77G → 90.39G | **-2.57%** | 130.7M → 119.4M | **-8.66%** |
| `mix9svq` MCTS 1T (250K Std) | 12.08G → 10.89G (48322 → 43571 cyc/n) | **-9.83%** | 21.63G → 20.74G | **-4.11%** | 77.3M → 41.5M | **-46.33%** |
| `mix9svq` MCTS 4T (600K Std) | 42.50G → 37.99G (70840 → 63318 cyc/n) | **-10.62%** | 52.52G → 49.45G | **-5.83%** | 200.0M → 111.7M | **-44.13%** |

- **Cumulative PGO+LTO interleaved `perf stat` (3× interleaved, baseline `5f9cb4a` → PERF-05+06):**

| Workload | `cycles:u` (base → final) | Δ cycles | `instructions:u` | Δ insns | `branch-misses:u` | Δ bm |
|---|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 71.95G → 57.33G (cool: 49.33G → 39.67G) | **-20.32%** (cool: **-19.59%**) | 138.95G → 110.73G | **-20.31%** | 351.1M → 314.5M | **-10.43%** |
| `mix9svq` AB `BENCH` (4.59M) | 46.63G → 45.51G (10164 → 9919 cyc/n) | **-2.41%** | 96.91G → 90.39G | **-6.73%** | 128.5M → 117.3M | **-8.71%** |
| `mix9svq` MCTS 1T (250K Std) | 12.05G → 10.74G (48182 → 42960 cyc/n) | **-10.84%** | 21.48G → 20.74G | **-3.43%** | 79.6M → 40.8M | **-48.74%** |
| `mix9svq` MCTS 4T (600K Std) | 28.18G → 23.49G (46959 → 39145 cyc/n) | **-16.64%** | 50.07G → 42.92G | **-14.29%** | 188.9M → 92.8M | **-50.84%** |

- **`perf report` verification (baseline → PERF-05+06):**
  - MCTS 1T (250K Std): `std::sort<PolicyComparator>` + `std::__introsort_loop` **12.25%** → `Search::radixSortByPolicy` **3.52%** (~3.9× fewer sort cycles on the smaller total; 0% `std::sort` remaining; note `pgo_build.sh` trains on AB only so `radixSortByPolicy` isn't PGO-profiled yet).
  - Classical AB `BENCH`: `Search::radixSortByScore` **6.87% → 3.24%** (>60% fewer absolute cycles); `MovePicker::generateClassicalMain` **13.36% → 11.45%** (~31% fewer absolute cycles).

Re-measured 2026-12-17 against the pre-PERF-05 release (PERF-05+06 cumulative): Classical AB -19.3% cycles, `mix9svq` AB -5.1%, MCTS 1T -9.1%, MCTS 4T about -11% (noisy). See [the results note, section 4](../notes/2026-12-17-perf05-perf06-results.md).
