# Instructions

Index of execution guidance (approach, pitfalls, boundaries) for `TODO.md` items. Each line links
to a detail file under `docs/instruction/`. Read the matching entry here before starting any
`TODO.md` task — see [CLAUDE.md](CLAUDE.md). A missing entry is fine; not every task has one.

## Active

## Done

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
