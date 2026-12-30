# SEARCH-29 — Reduce compact candidate cost and test depth 3

**Status:** done · 2026-12-30 · P2

[Results and raw measurements](../notes/2026-12-30-search29-compact-candidates.md). Mask construction
took 0.0104% of worker cycles so C was skipped. D preserved 24/24
fixed-work decisions. Six triples showed no reliable speedup. At
250 ms D scored 2/5/1 against B and 0/6/2 against A. Both pilots were
inconclusive. Keep two plies and the default off. The private D patch
passed 904/904 C++ cases, 13/13 CTest and 10/10 identity checks with
each switch setting. All 24 VCN results matched apart from time.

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

## Experiment plan (2026-12-30, before implementation)

Use the existing every-square oracle, scalar/SIMD order and cache tests for
the unchanged stencil. Add the overlapping-edge undo case. Keep D and its
tests in a private patch. Pass a three-ply limit at the picker and exercise
the real NonPV call at 3. Test the default two-ply helper separately.
Skip C if eliminating the entire mask cannot save 2% on the worker suite.
Measure B and D with the original geometry in that case.

| Additional function | Checks |
|---|---|
| `summarize` | `summarize_upperBand_excludesTwoIncludesThree`, `summarize_invalidDepth_rejected`, `summarize_emptyBand_rejected` |
| `trial` | `trial_elapsed_positiveAndDigestStable` on repeated worker runs |
| Diagnostic counters | `profile_worker_nonzeroCyclesAndLists`, `profile_off_noMasks` against a pinned full and compact replay |

### Predeclared paired pilots

Four concurrent cold B probes at 250 ms on the first four five-stone
development histories completed depth 10–15 in 173–191 ms. Recheck D
before play. Use 250 ms/turn, 60 ms reserve, charge setup, 5 s grace,
4 workers, 1 thread each, 128 MiB, budgeted cache and parallel clock
off. Use Standard STC with reversed colors. Test D against B first
(seed 29030, IDs 0246/0413/1713/1996), then separately against A
(seed 29031, IDs 1612/1423/1106/0508). Use min = max = 4 pairs per
comparison, H0 0 vs H1 +5 Elo, alpha = beta = 0.05. Audit every game
and replay each first differing prefix at 30k nodes. Stop on a safety
failure. At paired fraction SD 0.25, a 0.0072 score shift would need
roughly 13,000 pairs for a one-sided test with 95% power. These pilots
have about 6% power by normal approximation and cannot justify promotion.

### Loss audit check

For each decisive pilot game, identify the losing side's last move after
the opening with no immediate win or opposing five-cell completion.
Verify one record per decisive game (explicitly flag no such move) and
compare the two releases on that prefix at 30k nodes. Keep separate
counts for actual immediate wins and unique blocks throughout the games.
