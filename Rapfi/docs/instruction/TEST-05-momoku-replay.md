# TEST-05 — Replay decisions against Momoku at fixed nodes

[Task and tests](../todo/TEST-05-momoku-replay.md) · [Run order, controls and handoff](momoku-handoff.md)

[Completed measurements and commands](../notes/2026-12-30-test05-momoku-replay.md#reproduction) · [All 31 decisions](../notes/2026-12-30-test05-momoku-replay.md#all-31-rapfi-decisions)

## Build a read-only extractor

1. Add `scripts/momoku_replay.py` and `tests/test_momoku_replay.py`. Suggested interface is `--match DIR --output NEW_DIR` with an optional fixed-node engine/config pair. Keep extraction usable without an engine. Reject an existing output or a destination inside the source. Use [paired_match.py](../../scripts/paired_match.py) replay on finalized, frozen artifacts with the matching checker. Exclude live files and partial runs from the acceptance set. Preserve failed or incomplete inputs separately.
2. Read `plan.json`, `book.json`, `games.jsonl` and `report.json`. Verify the opening prefix by ID, leg, plan digest, result and legal sequence. Ignore `late.jsonl` for scoring. In an ordinary completed game cross-check book length against `len(moves) - len(turns)`. Determine the mover from the absolute pre-move ply. Candidate color is per game. Confirm the reply equals the next move. Use zero-based coordinates and `coord_conversion_mode = "none"`.
3. Emit pair, leg, rule, opening, ply, side, history, played move, result, elapsed microseconds, first-turn marker, bank/credit when supplied, unique-block status and mask membership. Derive both sides' winning cells before the move. Standard requires exact five in a direction. Freestyle accepts longer runs. Use the rule-aware checker for Renju, or label that analysis unsupported. One unique block means no own winning cell and one distinct opposing winning cell with a legal reply there. Sum elapsed times before dividing.

## Establish diagnostic controls

4. For `build/momoku100/match` check the historical 20/55/25, 7,672 RapfiMNT replies and 76 over 1 s. Rebuild the union of radius-2 squares plus distance-3 line endpoints and radius-3 squares plus distance-4 line endpoints around all prior stones. Remove occupied cells. Historical RapfiMNT misses were 1 and 0 respectively. Report the actual missed position. This measures played root moves only.
5. For `build/gap01/e2-space21` check the 33/58/49 Freestyle result. Earlier estimates were 799 RapfiMNT blocks versus 987 Momoku blocks and 7.29% versus 0.05% of total elapsed time. Investigate discrepancies by input hashes and first differing row. These are historical checks, never hard-coded expected values for new runs.

## Replay without hindsight

6. Pair losses with wins and draws from the same opening families. Pick a deterministic sample and nearest common prefixes before looking at evaluation. Restart with a clean TT, same rule, weight, thread, memory and fixed node cap for each arm. Wait for the legal move before sending END. Record actual reported nodes if available. Re-run identical inputs twice. Use one RapfiMNT build to compare played and alternative moves from identical boards, with matched child budgets and side-to-move sign conversion. Preserve mate distance and bound type. Never subtract unrelated engines' raw scores.
7. Report unstable choices, first differing ply, deeper checks, tactical cases and unresolved positions separately. A different best move alone establishes no blunder. Keep games used to choose changes outside the confirmation book. Supply a small pre-move fixture per finding with both budgets, IDs and reproduction command.

## Standard clock60 pilot

[Evidence and examples](../notes/2026-12-30-momoku-clock60-switches.md#next-task) ·
[Positions](../notes/2026-12-30-search30-divergences.jsonl) ·
[Scores and balances](../notes/2026-12-30-search30-momoku.csv)

1. Reproduce the 50 rows from `build/momoku50-1229/match` and
   `build/momoku50-search30/match` where available. Match complete book
   histories by opening ID and Rapfi color. Stop at the first different
   move. Check the mover by parity, including odd book lengths. The
   archived positions also support standalone replay if full logs are
   unavailable. Label that mode separately because it cannot verify the
   original match or recover later decisions.
2. Use all 31 Rapfi-first positions, including the 19 with unchanged results.
   Keep the 19 Momoku-first rows as mover checks. Use one PGO binary,
   config A, Standard 15×15, the recorded Mix9SVQ network, 128 MiB,
   one thread, no pondering, no time limit and a clean process per search.
   Start with 200,000 and 1,000,000 nodes per root, twice each. Record
   actual nodes, completed depth, best move, PV, score and bounds.
   With node limits the opening clock is inactive. This measures choice
   stability as work increases.
3. For changed root choices, compare both logged moves and any distinct
   deeper choice at the same child budget. Use 1,000,000 nodes per child
   and repeat unresolved cases at 6,000,000. Handle terminal moves before
   child search. Follow step 6 above for score orientation and bounds.
4. Publish the counts by budget and outcome, reproducible tactical examples
   and unresolved cases. Investigate nonrepeatable inputs first. If the
   evidence points to late moves receiving too little depth, use those boards
   for [SEARCH-27 reduction diagnostics](SEARCH-27-policy-lmr.md#establish-units-and-reachability).
   Root disagreement alone cannot identify an LMR defect.
