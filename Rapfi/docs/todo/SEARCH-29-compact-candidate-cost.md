# SEARCH-29 — Reduce compact candidate cost and test depth 3

**Status:** open · 2026-12-29 · P2

**Class:** B for local computation and search eligibility. Persistent board state would require a separate class A design and audit.

[Execution guide](../instruction/SEARCH-29-compact-candidate-cost.md) · [SEARCH-26 results](../notes/2026-12-29-search26-adaptive-candidates.md)

## Decision and scope

SEARCH-26 removed 26.92% of policy cells in eligible lists. Worker cycles per node changed by −0.57% within one binary and +0.32% against the original release. Neither series demonstrated a speedup. Measure how much whole-search time can be recovered before changing the implementation.

1. Profile mask construction, policy evaluation and ordering at eligible nodes. Include the cost paid at ineligible nodes.
2. Reduce the cost of producing the exact same mask at the current two-ply limit. Compare local scalar and SIMD options if the profile justifies them.
3. Independently test whether extending eligibility to three remaining plies improves equal-time play. Keep the mask implementation identical between the depth arms.

Fix the geometry at **SQUARE3_LINE4**. Keep the 80-stone limit, Standard 15×15 Mix9SVQ scope, tactical exclusions, TT priority and one-way recovery. Leave SEARCH-27, other pruning settings and installed configs unchanged. Keep `compact_candidates` off by default.

## Tests to write before implementation

Update names and add cases for any new helper before coding. Reuse [SEARCH-26 tests](../../tests/compact_candidates_tests.cpp) for existing invariants.

| Function | Named cases |
|---|---|
| `compactCandidates` | `compactCandidates_fixedRadius_matchesReferenceEverySquare`, `compactCandidates_edgeOverlapAndUndo_sameBits` |
| `generateEvaluatorMain` | `generateEvaluatorMain_optimizedMask_sameOrderAndScores`, `generateEvaluatorMain_cacheHitAndMiss_sameRetainedScores` |
| `useCompactCandidates` | `useCompactCandidates_depthTwoControl_unchanged`, `useCompactCandidates_threePlyTrial_fractionalBoundaryExact`, `useCompactCandidates_depthThreeExcludedModes_false` |
| `expandCandidates` | `expandCandidates_depthThreeOutsideTT_noDuplicate` |
| `search` | `search_depthThreeDistantEscape_avoidsFalseMate`, `search_depthThreeInterruptedRecovery_noBound` |

## Decision criteria

- Aim for 2–3% fewer worker cycles at identical work. Require reproducible savings across interleaved pairs and report the effect against full candidates as well as SEARCH-26. Reject any output drift in the cost-only change.
- For depth 3, report changed decisions, tactical misses, speed and paired Elo separately. Block promotion on false mates, illegal moves, cache mismatches or unexplained tactical losses.
- Keep the default off unless an equal-time gain survives independent confirmation. A negative result with supporting measurements closes the experiment.
