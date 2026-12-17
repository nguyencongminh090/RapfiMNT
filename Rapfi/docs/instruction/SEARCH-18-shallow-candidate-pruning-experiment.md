# SEARCH-18 — execution guidance

Task: `docs/todo/SEARCH-18-shallow-candidate-pruning-experiment.md`.

## Approach (recommended order)

1. **Wait until `EVAL-05` and `PERF-06` land first!** Right now `evaluatePolicy` + `PolicyComparator` sort are artificially slow; once `EVAL-05` makes `evaluatePolicy` 3–5× faster and `PERF-06` makes sorting 10× faster, the optimal speed-vs-recall balance of candidate pruning shifts substantially. Re-profile before running Experiments A–C!
2. **Measure BEFORE changing search behaviour ("Measure, don't opine"):**
   - Experiment A diagnostic: on 50–100 real positions (opening, midgame, endgame across Freestyle/Standard/Renju), run `mix9svq::evaluatePolicy` on `full_board` and measure how often a move in the top-K (`K = 3, 5, 9`) policy moves lies outside `square3_line4` or `square4`! If recall is <99%, don't blindly narrow to `square3_line4` — test `square4` instead!
   - Experiment B diagnostic: on MCTS 100K-node runs (like `SEARCH-11` did), measure what fraction of `mcts_edge_policy_mass = 0.99` falls outside `square4` at non-root nodes.
   - Experiment C diagnostic: instrument `eval/eval.cpp:250` on `mix9svq` AB `BENCH` to count classical-skip vs NNUE-eval by depth (`d = 1, 2, 3, 4, 5+`).
3. **Keep every experiment opt-in until SPRT H1 passes:**
   - Built-in classical `BENCH` (`17621937 / 8c1f72e5`) MUST remain unchanged (built-in config has no evaluator!).
   - Run paired self-play (swapped colors, diverse openings) with PGO+LTO binaries at realistic time controls (e.g., 1 s/move and 4 threads) on Standard AND Renju AND Freestyle.
   - Check `VCN` acceptance positions (`tests/vcn_measure.sh`) and `SEARCH-09`/`SEARCH-10` mate-soundness checks (never create false mates in MCTS or AB!).

## Pitfalls

- **False mates when narrowing candidates:** If every move in a narrower candidate set (`square3_line4`) is a losing move (`bestValue <= VALUE_MATED_IN_MAX_PLY`), the engine MUST NOT conclude the position is mated without checking full-board moves (just like `SEARCH-09`/`SEARCH-10` in MCTS and `bestValue > VALUE_MATED_IN_MAX_PLY` in AB)! Only allow shallow candidate narrowing when `!oppo4`, OR fall back to full board if all narrowed moves return losing mate scores!
- **Board `candidatesBB` when `candRange == FULL_BOARD`:** When `default_candidate_range = "full_board"`, `Board::candStencil` is empty and `candidatesBB` equals `onBoardBB`. To know which cells are within `square3_line4` / `square4` of existing stones, either maintain a lightweight secondary local-candidate bitboard (only if cheap!) OR compute it on the fly from `onBoardBB ^ emptyBB` (occupied stones bitboard — only ~10–30 set bits on 15×15, so stamping a stencil over 15 occupied bits takes ~30 cycles!). Prefer on-the-fly stamping from `occupiedBB` at shallow `MovePicker` entry so `Board::move` pays **ZERO** extra cost!
- **MCTS mate soundness (`SEARCH-09` / `SEARCH-10`):** If Experiment B restricts MCTS non-root candidates, `EdgeArray::edgesCut()` MUST be set to true whenever any empty legal move was omitted, so `Node::updateStats()` never proves a false loss and `widenNode()` restores the full board!

## Do not touch

- `RootNode`, `PvNode`, `DEFENDFIVE`, `DEFENDFOUR`, `DEFENDB4F3`, `QVCF`, `YXANALZ`, `VCN` attacker/defender paths.
- `eval/mix10nnue.*`.
- Default config values until SPRT H1 is recorded in the todo doc.

## Definition of done

1. Diagnostic recall/hit-rate measurements recorded in `docs/todo/SEARCH-18-shallow-candidate-pruning-experiment.md`.
2. Unit tests pass with asserts live (`--check-asserts-live`).
3. Paired SPRT self-play results (Freestyle, Standard, Renju) recorded; close with no default change if SPRT fails or is neutral, or record new `mix9svq` `BENCH` Nodes/Hash if promoted to default.
