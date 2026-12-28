# Instructions

Index of execution guidance (approach, pitfalls, boundaries) for `TODO.md` items. Each line links
to a detail file under `docs/instruction/`. Read the matching entry here before starting any
`TODO.md` task — see [CLAUDE.md](CLAUDE.md). A missing entry is fine; not every task has one.

## Active

No open items.

## Done

- [TEST-04 — Play matches on a game clock, and Momoku in all three rules](docs/instruction/TEST-04-game-clock-matches.md) — done 2026-12-28 with two limits: Freestyle only (Standard and Renju not run), and stopped by the user at 70 of 100 pairs. Runner qualified: 30 pairs at 10+0.1 without a time loss or failure. RapfiMNT against Momoku 23/61/56, −83.5 Elo [−129.2, −40.4], no nominal coverage. [Results](docs/notes/2026-12-28-test04-game-clock-results.md).
- [TEST-03 — Play RapfiMNT against the Momoku engine](docs/instruction/TEST-03-momoku-match.md) — done 2026-12-27. `scripts/momoku_match.sh` and `scripts/momoku_report.py`.
- [TEST-02 — Run replayable color-paired matches and SPRT](docs/instruction/TEST-02-paired-sprt.md) — done 2026-12-26. 6/6 real games replayed across all three rules. 52 Python and 436 C++ tests passed, 10/10 search checks matched.
- [TEST-01 — Import and validate Momoku opening books](docs/instruction/TEST-01-opening-books.md) — done 2026-12-26. All 15,360 positions passed, 19 Python and 436 C++ tests passed, 10/10 search comparisons identical.
- [PERF-08 — Batch board line updates](docs/instruction/PERF-08-board-line-batches.md) — done 2026-12-24. AVX-512 PGO cycles vs `496ec1b` fell 12.67% on classical AB, 2.83% on mix9svq AB and 4.27% on Standard MCTS 1T (5 pairs each). All 10 search checks matched, 403/403 AVX-512 and 393/393 AVX2 tests passed.
- [SEARCH-18 — Candidate search & shallow `mix9svq` policy/eval pruning experiments](docs/instruction/SEARCH-18-shallow-candidate-pruning-experiment.md) — closed 2026-12-24 (user), not pursued: no diagnostics or experiments run, no code change.
- [EVAL-03 — `mix9svq` versioned accumulator with fused convolution and pooling](docs/instruction/EVAL-03-mix9svq-inplace-accumulator-overlay.md) — done 2026-12-24. Kept constant-time undo and dropped the journal and leaf overlay. AVX-512 PGO cycles vs `b94de52` fell 12.92% on network AB and 12.15% on Standard MCTS 1T (5 pairs each). 10/10 search checks matched, 398/398 AVX-512 and 390/390 AVX2 tests passed.
- [EVAL-04 — `mix9svq` value head: AVX-512 fused `starBlock`, multi-slot `group` & `quad` cache, and channel-sorted NNZ skipping](docs/instruction/EVAL-04-mix9svq-starblock-avx512-and-caching.md) — done 2026-12-22 (see todo results; only the fused kernel kept, the spill, sparsity and quad-cache premises did not hold)
- [EVAL-05 — `mix9svq` policy head: register-resident 4-cell batched `evaluatePolicy`, NNZ `policy_l2` & `mapConv`, and AVX-512 `applySoftmax`](docs/instruction/EVAL-05-mix9svq-policy-batch-nnz-softmax.md) — done 2026-12-22 (see todo results; slice 2 rejected, the `reduceadd` premise did not hold)
- [EVAL-02 — `mix9svq` VQMapping hot-row codebook reordering, prefetch tuning & 10-bit compact evaluation](docs/instruction/EVAL-02-mix9svq-vq-codebook-locality.md) — done 2026-12-17 (see todo results; shared `getBorderEncoding`, hot-only in-place cycle `reorderVQCodebook` +1–2 ms load time, AVX-512 `convWeights[0..8]` ZMM hoist + `RESTRICT`, early center/`changeTable[0..2]` + `PrefetchLead = 3` kept; Slice 3 10-bit split-packed rejected at +4.27..+4.89% cycles; 365/365 live-assert & ASan tests, 8/8 MCTS goldens & `BENCH` bit-identical; `mix9svq` AB -3.01% cyc / -43.1% LLCm / +4.35% NPS, MCTS 1T -2.87..-3.82%, MCTS 4T -2.16%)
- [MEM-01 — Linux explicit huge pages (`MAP_HUGETLB` for TT & 18 MiB `VQMapping`) and cache-line alignment hygiene](docs/instruction/MEM-01-linux-hugetlb-and-alignment.md) — done 2026-12-17 (see todo results; `>= 1 MiB` `MAP_HUGETLB` + immortal Meyer's singleton registry + `hugetlbLiveCount` fast-path + THP fallback, unified `MemAlloc::CacheLineSize`, `alignas` + asserts on `TTBucket` & `SearchThread`; 360/360 live-assert & ASan tests, Clang PGO+LTO & GCC LTO clean exit, `BENCH` bit-identical)
- [PERF-07 — `Board::move` 4-direction unroll, MCTS `EVALUATOR_ONLY` & unchanged-color `PCODE` skip, and zero-materialize MCTS hash probe](docs/instruction/PERF-07-board-move-unroll-and-mcts-path.md) — done 2026-12-17 (see todo results; `i`-outer `#pragma unroll 4` + `EVALUATOR_ONLY` + branchless pre-store BMI2 `2× _pext_u32` + `mctsChildNodeKey` with side-flip XOR kept; `dir`-outer and unchanged-color `PCODE` skip branch rejected)
- [PERF-06 — Move ordering & sorting: MCTS float radix sort, 2-pass `radixSortByScore`, `mix9svq` lazy Pick-1/Pick-2 & `generateClassicalMain`](docs/instruction/PERF-06-radix-policy-sort-and-lazy-pick.md) — done 2026-12-17 (see todo results; Pick-2 and `NO_INLINE`+BMI2 `pcodePair` kept, all-dead branch rejected)
- [PERF-05 — AB hot-path micro-bottlenecks: LMP `idivl` & early `break`, single-writer `numNodes`, QVCF 0/1-move skip](docs/instruction/PERF-05-ab-hotpath-lmp-atomic-qvcf.md) — done 2026-12-17 (see todo results; `!oppo4` `ss->moveP4` clear + `skipMove` `continue` kept for exact bit-identity)
- [VCN-04 — VCN reports a near-certain attacker win while the defender still has a defence](docs/instruction/VCN-04-false-positive-win.md) — done 2026-11-11 (option G; see todo results; stage 2 solver present, default budget 0; item 7 accepted by the user as measured)
- [CMD-02 — Swap2 "put two" nested search runs outside `thinking` and `protocolMutex`](docs/instruction/CMD-02-swap2-puttwo-nested-search.md) — closed 2026-11-09 (user): branch unreachable, no code change
- [CMD-01 — Engine stalls without sending a best move under a pipe harness](docs/instruction/CMD-01-engine-stall-no-bestmove.md) — done 2026-11-09 (see todo results; reduced scope approved by the user)
- [PERF-04 — MCTS retained slab pool after recycle](docs/instruction/PERF-04-mcts-slab-pool-trim.md) — done 2026-11-09 (see todo results)
- [PERF-03 — MCTS node table footprint](docs/instruction/PERF-03-mcts-node-table-footprint.md) — done 2026-11-09 (see todo results)
- [SEARCH-13 — MCTS singular-root stop blocks VCN proofs at a forced root](docs/instruction/SEARCH-13-mcts-vcn-singular-root-stop.md) — done 2026-11-09 (see todo results, SEARCH-15)
- [SEARCH-15 — MCTS does not prove P4 VC3 / VC2 at a forced root](docs/instruction/SEARCH-15-mcts-vcn-forced-root-unproven.md) — done 2026-11-09 (see todo findings)
- [SEARCH-14 — MCTS prints no result line in BRIEF message mode](docs/instruction/SEARCH-14-mcts-brief-mode-result-line.md) — done 2026-11-09 (see todo results)
- [SEARCH-12 — MCTS root with a five or flex four aborts in assert builds](docs/instruction/SEARCH-12-mcts-forced-root-policy-assert.md) — done 2026-11-09 (see todo results)
- [VCN-03 — VCN search mode under the MCTS searcher](docs/instruction/VCN-03-mcts-vcn.md) — slices 2–5 done 2026-11-09; slice 5: guard removed, PASS in PV like AB, Part C zero wrong answers (AB 27/27 proven, MCTS 23/27), default pass prior kept
- [SEARCH-10 — MCTS: add the cut moves back when every kept reply is lost](docs/instruction/SEARCH-10-mcts-readd-cut-moves.md) — done 2026-11-09 (see todo results)
- [SEARCH-09 — MCTS mate bound unsound under the policy-mass edge cut](docs/instruction/SEARCH-09-mcts-bound-under-edge-cut.md) — done 2026-11-09 (see todo results)
- [SEARCH-08 — MCTS 64-bit visit counters without growing `Edge`](docs/instruction/SEARCH-08-mcts-64bit-visits.md) — done 2026-11-08 (see todo results)
- [PERF-02 — Branch misses in the short-list (insertion) branch of `fastPartialSort`](docs/instruction/PERF-02-insertion-branch-sort.md)
- [PERF-01 — Branch-miss reduction in move-list ordering](docs/instruction/PERF-01-movepick-branch-miss.md)
- [BUILD-01 — Profile-guided optimization (PGO) build](docs/instruction/BUILD-01-pgo-build.md)
- [VCN-02 — VCN tree search: attack-oriented search quality and real-world correctness](docs/instruction/VCN-02-attack-search-quality.md)
- [VCN — Victory by Continuous N-level attack search mode (VC2..VC4; VC5 internal)](docs/instruction/VCN-search-mode.md)
- [EVAL-01 — VNNI signed-input affine via +128 input-bias trick](docs/instruction/EVAL-01-vnni-i8i8-input-bias.md)
- [YXANALZ — user-supplied root candidates](docs/instruction/YXANALZ-user-root-candidates.md)
