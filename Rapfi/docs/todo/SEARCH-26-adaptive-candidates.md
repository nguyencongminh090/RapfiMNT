# SEARCH-26 — Test narrower candidates at shallow AB nodes

**Status:** done 2026-12-29 · experiment closed, default off

**Class:** B

**Implementation** · Codex

**Review** · No independent review. Required before promotion.

[Execution guide](../instruction/SEARCH-26-adaptive-candidates.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Outcome

[Results, input hashes and commands](../notes/2026-12-29-search26-adaptive-candidates.md).
Keep `[search] compact_candidates` off. The full singular verification
subtree was excluded after the first survey. The final sample retained
232,162 of 317,680 cells with zero observed top-9 or cutoff misses. The
distant escape test failed without widening and passed with it. With
`-UNDEBUG` the sentinel aborted (134), 876/876 C++ tests and 10/10 CTest
checks passed. Both BENCH hashes and all 24 VCN results matched.

Median worker cycles/node changed by −0.57% within the same binary and
+0.32% against the original. Neither series shows a reliable gain.
The separate 100 ms and 200 ms Standard pilots were inconclusive.
No powered trial or held-out LTC confirmation followed. Reconsider the
default only after an independent review and a confirmed equal-time gain.

Deviations from the proposed handoff and guide

- Codex implemented and tested the experiment in one session. The same
  local mask feeds the existing scalar and SIMD scorers. No new SIMD
  kernel or separate scalar performance variant was needed.
- TEST-05 remained open. Use the validated historical replay described
  below. The sole-escape fixture uses controlled child TT values because
  the natural sample contained no proven sole escape.
- Track emission by fully draining the compact stage and filtering its
  TT duplicate. On recovery recompute the subset after undo and enumerate
  the complement once. Eligibility excludes every other skip or filter.

## Decision and scope

New AB-only follow-up to the closed [SEARCH-18](SEARCH-18-shallow-candidate-pruning-experiment.md). Keep that historical decision intact. Measure whether reducing quiet policy work saves enough time to offset missed moves. Keep the board representation, root, PV, tactical generators, MCTS and default configuration unchanged. Start with Standard 15×15 Mix9SVQ and shallow NonPV nodes. Broader scope needs separate evidence.

## Tests to write before implementation

Proposed helper names can change. Update this list before adding or renaming functions.

| Function | Named cases |
|---|---|
| `readSearch` | `readSearch_missingFlag_legacy`, `readSearch_invalidRange_rejected` |
| `useCompactCandidates` | `useCompactCandidates_rootPvOrDeep_false`, `useCompactCandidates_tacticalOrSpecial_false`, `useCompactCandidates_standardShallow_true`, `useCompactCandidates_fractionalBoundary_exact` |
| `compactCandidates` | `compactCandidates_cornerAndEdge_clipped`, `compactCandidates_radiusAndRay_matchOracle`, `compactCandidates_bothSidesThreats_kept`, `compactCandidates_configuredSubset_neverExpanded` |
| `generateEvaluatorMain` | `generateEvaluatorMain_sameMask_scalarEqualsSimd`, `generateEvaluatorMain_compactAndFull_distinctCacheKeys`, `generateEvaluatorMain_negativeTail_orderPreserved` |
| `pickNextMove` | `pickNextMove_outsideTT_onceAndFirst`, `pickNextMove_skippedTT_notReintroduced` |
| `expandCandidates` | `expandCandidates_noneLegal_restoresOriginal`, `expandCandidates_allLosing_searchesOmittedOnce`, `expandCandidates_quietCutoff_noExpansion`, `expandCandidates_interrupted_noPublication` |
| `search` | `search_farOnlyDefence_escapesFalseMate`, `search_singularAndDatabase_legacy`, `search_renjuForbiddenFallback_legacy`, `search_vcnPass_unchanged` |

## Acceptance

Require unchanged output with the flag off and in excluded paths. Demonstrate coverage and fallback on constructed distant defences. Report omitted top-1/3/5/9 moves, alpha raises, cutoffs, sole escapes, candidate counts, mask construction time, cycles per node and Elo. Any false mate, illegal move, corrupted cache hit or unexplained tactical loss blocks promotion. Require an equal-time paired gain and independent confirmation per enabled rule.

## Decision plan, 2026-12-29

Use full-board Standard 15×15 Mix9SVQ as the control. Observe both radii on
unchanged searches before filtering. Freeze pairs 1–6, first recorded leg,
plies 5, 24, and the last available unique block after ply 24, plus ply 180
of each completed 225-ply draw in those pairs (both legs). Use 30,000 nodes
per root, 1 thread, 128 MiB and a fresh process. TEST-05 is open, so use
its historical momoku100 input after paired replay. Exclude these openings
from strength testing. Expect fewer policy cells, with little opportunity
in dense positions. Measure local mask cost and fixed-work recall first.
Only prototype a single boolean opt-in at depth (0, 2] if the cost allows it.

Guard both colors' K_BLOCK3, I_BLOCK3_PLUS, H_FLEX3, G_FLEX3_PLUS, F_FLEX3_2X,
E_BLOCK4, D_BLOCK4_PLUS, C_BLOCK4_FLEX3, B_FLEX4 and A_FIVE. J_FLEX2_2X,
L_FLEX2 and NONE are quiet. FORBID belongs to excluded Renju. A three or
stronger needs two existing stones in a five-cell segment through the move.
At least one is at line distance ≤3, so even the smaller stencil covers
them. Verify against actual patterns. Leave dedicated defence stages intact.

Additional test cases before implementation

| Function | Named cases |
|---|---|
| `Board::fullBoardCandidates` | `fullBoardCandidates_explicitRange_matchesConstruction` |
| `compactSearch` | `compactSearch_restrictedModes_disabled`, `compactSearch_wrongEvaluator_disabled`, `compactSearch_normalPlay_enabled` |
| `compactCandidates` | `compactCandidates_undoAndSibling_matchesOracle` |
| `MovePicker::operator()` | `operatorCall_defenceOrNormalized_legacy`, `operatorCall_emptyShortAndMaximum_exactScores` |
| `readSearch` | `readSearch_enabledThenOmitted_resets` |
| Diagnostic collector | compare with a clean engine at every frozen root, assert full mask, tactical inclusion and search counts, check rank misses and TT exceptions against replayed lists |

## Frozen candidate after the full-search probe

No top-9 misses for radius 3, three raw and two adjusted for radius 2.
Use only SQUARE3_LINE4, depth (0, 2], through stone 80. Above 80 the
sample removed zero cells. Below or at 80 the 1,934 generated lists
shrank from 333,967 to 241,802 cells. Do not pay to construct a mask in
the dense tail. Test the boundary in
`useCompactCandidates_afterEightyStones_false`. Add a test-only
`searchCompactNode` entry to exercise real NonPV search with synthetic
child TT scores in `search_farOnlyDefence_escapesFalseMate`,
`search_allLosing_exhaustsLegalMoves` and
`expandCandidates_interrupted_noPublication`. Test diagnostic `roots`,
`replay`, `contains` and `summarize` against the frozen control, empty
endgame omissions and the observed rank totals. Keep the observer as an
isolated patch. No change to installed settings.

## Pilot plan before play

Use the same separately trained candidate release on both sides. Fixed
work first, then a bounded integration pilot on Standard STC at 100 ms per
turn, 60 ms reserve, 5 s enforcement grace, 1 thread each, two workers,
128 MiB, budgeted cache off, setup charged and parallel clock off. Seed
26029, first 16 scheduled color pairs, min = max = 16, H0 0, H1 +5,
alpha and beta .05. This is a smoke test. A 5 Elo shift is only about
0.0072 points/game. Even with pair score SD 0.2 (fraction of two points),
a fixed one-sided 5% test at 95% power needs about 8,400 pairs. No
promotion from this cap. Measure worker cycles on the depth-16 opening
and middlegame roots, using five interleaved pairs and the same binary.
Test the counter driver against the worker TID, per-position protocol
totals and deterministic repeat runs.

## Separate cold-start check

The 100 ms plan frequently returned (0,0) on the first BOARD with
40 ms available after reserve. Do not pool it with the following pilot.
Freeze eight fresh STC pairs at 200 ms, seed 26030, min = max = 8, other
settings and hypotheses unchanged. Check the first replies, all wins and
blocks, and both arms at 30k nodes on the first divergent prefix per pair.

## 60 s matches against Momoku, 2026-12-30

`compact_candidates` was on, with both SEARCH-21 switches, in one 50-game Standard run: 8/25/17
against 10/28/12 without them, no failure. The gap is not shown. It stays off.
[2026-12-29/30 matches against Momoku](../notes/2026-12-30-momoku-clock60-switches.md).
