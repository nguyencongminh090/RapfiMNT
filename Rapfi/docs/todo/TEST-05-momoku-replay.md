# TEST-05 — Replay decisions against Momoku at fixed nodes

**Status:** done · 2026-12-30 · P1

**Class:** C

**Implementation** · Claude Opus High

**Review** · Codex Medium

[Execution guide](../instruction/TEST-05-momoku-replay.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Decision and scope

Build an offline diagnostic using completed, validated paired matches. Extract replayable boards, compare RapfiMNT decisions at fixed work and distinguish clock use from tactical or candidate-selection hypotheses. Reproduce timing and spatial-coverage counts. No production engine or adjudication changes.

## Tests

[41 passing cases](../../tests/test_momoku_replay.py) · CTest 11/11

| Function | Named cases |
|---|---|
| `load_match` | `load_match_missingReport_rejectsAcceptance`, `load_match_truncatedTail_rejected`, `load_match_invalidDigest_fails`, `load_match_duplicateLeg_rejected` |
| `decision_rows` | `decision_rows_oddAndEvenBooks_preserveActor`, `decision_rows_swappedColors_keepCoordinates`, `decision_rows_finalPly_excludesFutureMoves` |
| `winning_cells` | `winning_cells_standardOverline_excluded`, `winning_cells_freestyleOverline_included`, `winning_cells_twoLinesSameCell_deduplicated`, `winning_cells_renjuWithoutChecker_rejected` |
| `classify_turn` | `classify_turn_ownWin_precedesBlock`, `classify_turn_doubleThreat_notUnique`, `classify_turn_singleCounter_block` |
| `candidate_masks` | `candidate_masks_knightAndDiagonal_correct`, `candidate_masks_clippedCorner_inBounds`, `candidate_masks_occupiedCells_excluded` |
| `replay_position` | `replay_position_sameBudget_repeatable`, `replay_position_illegalReply_fails`, `replay_position_missingPV_markedUnknown`, `replay_position_partialIteration_preservesBoth` |
| `summarize` | `summarize_unequalTurns_weightedByTime`, `summarize_drawsAndWins_retained`, `summarize_missingNodes_noImputation` |
| `divergences` | `divergences_firstDifference_stops`, `divergences_changedBook_rejected` |
| `outcome` | `outcome_candidateLoses_loss` |
| `completed_pv` | `completed_pv_partial_ignored`, `completed_pv_childMate_invertsBound` |
| `orient_score` | `orient_score_child_negates` |
| `pilot` | `pilot_unstable_stops`, `pilot_terminal_skipsSearch`, `pilot_thirdChoice_matchedChildren` |
| `validate_position` | `validate_position_finishedHistory_rejected`, `validate_position_misattributed_rejected` |
| `pilot_summary` | `pilot_summary_changedAndUnchanged_separate` |
| `main` | `main_existing_rejected`, `main_nested_rejected`, `main_valid_writesOnlyScoredRows`, `main_archive_standalone`, `main_duplicateArchive_rejected` |

## Acceptance

Provide a tested CLI, small synthetic fixtures and a dated note with exact commands, input hashes, counts, disagreements, reproducible positions and limitations. Validate retained game results before interpreting timing. Require deterministic repeatability under fixed nodes with a clean process and one thread. No Elo decisions.

## Suggested first run · 2026-12-30

Use the [clock60 pilot](../instruction/TEST-05-momoku-replay.md#standard-clock60-pilot)
to measure how often Rapfi changes its preferred move with more work.
The [50 archived positions](../notes/2026-12-30-search30-divergences.jsonl)
include 31 Rapfi decisions and 19 Momoku decisions. Check mover attribution
on 0730 and 0818. Report all 31 Rapfi positions, including unchanged outcomes.

## Result · 2026-12-30

[Measurements, fixtures and commands](../notes/2026-12-30-test05-momoku-replay.md) ·
[CLI](../../scripts/momoku_replay.py)

All four matches passed replay with matching checkers. The standalone pilot ran while the A checker was being recovered. The 50 validated positions then matched the archived inputs. Rapfi switched on 12/31 boards. All 114 repeated search pairs agreed. No engine change or strength decision. The diagnostic rejects unsupported Renju analysis.
