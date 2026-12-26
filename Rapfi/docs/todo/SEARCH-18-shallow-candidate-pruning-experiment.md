# SEARCH-18 — Candidate search & shallow `mix9svq` policy/eval pruning experiments

**Status:** closed 2026-12-24 (user), not pursued. Recorded 2026-12-17. No diagnostics or experiments run, no code change; the expected gains below were never measured.
**Class:** B (search / candidate-generation behaviour — **expected to change node count and `BENCH` hash**; MUST be validated by paired SPRT self-play at equal time across Freestyle, Standard, and Renju before enabling by default!).

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md) (§4.1, §7).

## Decision note (what / expected / how measured)

- **What:**
  Currently `build/yixin-net/config.toml` sets `default_candidate_range = "full_board"`, forcing `mix9svq` AB and MCTS to generate, evaluate policy on, score, and sort ALL ~190–210 empty cells at every internal node:
  1. **Experiment A — Shallow NonPV candidate-range narrowing in AB (`search/ab/search.cpp`, `search/movepick.cpp`):** At `!PvNode && depth <= D` (where AB already passes `useSmallPolicy = true` for `depth <= 4` — currently ignored by `mix9svq`!), `futilityMoveCount` prunes everything after 2–9 moves. Restricting quiet `MAIN_MOVES` candidate generation at shallow NonPV nodes (`depth <= D`, sweeping `D ∈ {2, 3, 4}`) to a narrower locality stencil (e.g. `square3_line4` or `square4` = ~60–90 cells instead of ~200 `full_board` cells, while still including all `p4 >= H_FLEX3` tactical cells!) cuts `evaluatePolicy` cell count, `scoreAllMoves`, and move sorting by **55%–70%** at shallow depths without touching PV/root/tactical nodes.
  2. **Experiment B — MCTS non-root distant-cell policy gating (`search/mcts/search.cpp`):** Since `mcts_edge_policy_mass = 0.99` (SEARCH-05) keeps only ~10–25 high-prior moves at non-root nodes, measure what fraction of `0.99` policy mass ever falls outside `square4` (distance > 4 from all stones) at non-root nodes, and A/B test `square4` vs `full_board` candidate evaluation in MCTS non-root expansion (keeping root at `full_board`!).
  3. **Experiment C — Depth-scaled `classicalEvalMargin` in `eval/eval.cpp:250` for `mix9svq` AB:** Measure the actual NNUE call rate vs classical lazy-eval skip rate across depths `1..12` in `mix9svq` AB `BENCH` and real games. Test whether slightly tighter lazy-eval margins at `depth <= 2` NonPV nodes improve Elo at equal time via higher NPS without tactical blunders (especially checking Renju & Standard).
- **Expected:** Significant NPS boost (+15–30% on shallow `mix9svq` AB / MCTS) translating to **net positive Elo at equal wall-clock time** (measured by SPRT), with zero regression on tactical/VCN test suites.
- **How measured:**
  1. First run diagnostic measurements (policy-mass recall of `square3_line4` / `square4` vs `full_board`, and `classicalEvalMargin` hit rate by depth) — record numbers in this doc BEFORE changing defaults.
  2. Guard each experiment behind a config / search option (default OFF initially) so built-in `BENCH` stays untouched while testing.
  3. Run paired SPRT self-play (Freestyle, Standard, Renju; fixed time per move, e.g. 0.5 s–2 s, 1T & 4T) + tactical/VCN regression suite (`tests/vcn_measure.sh`) against baseline. Promote to default ONLY on positive SPRT H1!

## Scope

- `game/board.h` / `game/movegen.cpp` — optional narrower candidate bitboard mask for shallow quiet generation (or secondary local stencil bitboard when `candRange == FULL_BOARD`)
- `search/movepick.h`, `search/movepick.cpp` — wire shallow candidate restriction flag (only when `!Root && !PvNode && !vcnAttackOrder && !useNormalizedPolicy`)
- `search/ab/search.cpp`, `eval/eval.cpp` — diagnostic counters (in scratch/branch) + opt-in experiment flags
- `tests/` — unit tests verifying candidate mask soundness (never drops `A_FIVE`, `B_FLEX4`, `C_BLOCK4_FLEX3`, or defence moves; never affects `RootNode` / `PvNode` / `YXANALZ` / `VCN`)

## Function → test-case list (write before code)

Shallow candidate mask / `MovePicker` gating:
- `shallowCandidateFilter_whenDisabled_producesExactFullBoardMoveList` — default OFF produces byte-identical move list and `BENCH` hash.
- `shallowCandidateFilter_tacticalPosition_neverDropsFourOrThreeThreatsOutsideSquare3` — construct position with a distant threat outside `square3`; assert all defence stages (`DEFENDFIVE`, `DEFENDFOUR`, `DEFENDB4F3`, `QVCF`) and tactical threats are preserved.
- `shallowCandidateFilter_rootPvAndVcnNodes_alwaysUseFullCandidateRange` — assert `RootNode`, `PvNode`, `YXANALZ`, and VCN nodes are completely unaffected.

## Verification

1. Do **NOT** implement before `PERF-05..07` and `EVAL-02..05` are completed (measure candidate pruning on top of the already-optimized `mix9svq` policy head so the true speed/accuracy trade-off isn't distorted by old bottlenecks!).
2. Diagnostic recall & hit-rate report recorded in this doc BEFORE self-play.
3. Paired SPRT self-play on Freestyle, Standard, and Renju (equal time control, PGO+LTO binaries) + VCN test suite; ship ONLY if SPRT passes without tactical regression, and record the new `mix9svq` `BENCH` Nodes/Hash if enabled by default.
4. All unit tests pass with asserts live (`--check-asserts-live`).
