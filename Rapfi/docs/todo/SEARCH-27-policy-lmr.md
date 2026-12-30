# SEARCH-27 — Test a dynamic cap on policy reductions

**Status:** done 2026-12-30 · experiment closed, defaults unchanged

**Class:** B

**Implementation** · Codex

**Review** · Independent review required before promotion.

[Execution guide](../instruction/SEARCH-27-policy-lmr.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Outcome

[Results, commands and hashes](../notes/2026-12-30-search27-policy-lmr.md). Reject A on this workload.
None of 116,317 policy reductions reached the cap. B changed 84,580 child depths,
retained all seven forced blocks and scored 2/4/2 in four paired Standard openings.
The pilot was inconclusive. No candidate qualified for LTC confirmation.
Both trials and their tests are [archived](../../tests/experiments/search27-policy-lmr.patch). Any promotion requires powered testing and review.

Regular and tuning builds passed 897 and 906 C++ tests respectively with live
assertions. All 12 CTest checks, ten benchmark comparisons and 24 VCN rows passed.
The real move-loop assertions use a private test patch. The development pilot
used four concurrent one-thread pairs instead of a long sequential match.

## Decision and scope

[TUNE-04](TUNE-04-momoku-standard-match.md) tested four constants and found +1.6 Elo [−2.9, +6.2]. Isolate a depth- and move-dependent cap on the policy component. RapfiMNT already has a two-dimensional base reduction. First measure clipping with current constants. Leave the base reduction, pruning thresholds and history untouched.

## Tests in the archived experiment

| Function | Named cases |
|---|---|
| `readSearch` | `readSearch_missingSlope_off`, `readSearch_invalidSlope_rejected` |
| `policyCap` | `policyCap_zeroSlope_legacy`, `policyCap_firstMove_noGrowth`, `policyCap_fractionalDepth_monotone`, `policyCap_extremeInputs_finiteBounded` |
| `policyInteraction` | `policyInteraction_zeroWeight_identity`, `policyInteraction_centerScore_zero`, `policyInteraction_lowAndHighScore_oppositeSigns`, `policyInteraction_shallowEarlyMove_zero`, `policyInteraction_extremeInputs_bounded` |
| `policyReduction` | `policyReduction_unclipped_identity`, `policyReduction_clipped_usesDynamicLimit`, `policyReduction_negative_clampedToZero`, `policyReduction_tunedAndDefault_sameUnits` |
| `computeLmrReduction` | `computeLmrReduction_noPolicy_legacy`, `computeLmrReduction_ttOrPass_legacy`, `computeLmrReduction_historyAdjustedScore_used`, `computeLmrReduction_unchangedBase_countedOnce` |
| `search` | `search_firstRootMoves_noReduction`, `search_reducedFailHigh_researched`, `search_extensionLimit_preserved`, `search_disabled_legacyPV` |

## Acceptance

Stage A tests the cap only. Stage B tests a score-dependent interaction with depth and move rank against the original baseline, even if the cap has no effect. Keep separate controls and record a decision for each stage.

Require exact legacy output on excluded paths and zero-slope controls. Record clips, effective child-depth changes, re-search rates and tactical regressions by depth and move rank. Reject an inert change. Require paired gain at equal time and confirmation with the proposed production configuration. Preserve the original defaults if inconclusive.

## Trial plan (2026-12-30)

Use the SEARCH-26 full-board control and TEST-05 roots. Count upper clips and surviving
depth changes first. Test signed interaction independently against baseline and stop for
lost forced replies or proven wins. No change to installed settings. Reuse compactSearch's
ordinary-play eligibility independently of candidate selection.

| Additional function | Cases |
|---|---|
| policyGrowth | policyGrowth_fractionalPlies_numericReference |
| policyRaw | policyRaw_negativeScore_unclipped |
| readSearch | readSearch_combinedTrials_rejected |
| trace summary | empty trace rejected, grouped clipping and surviving changes checked against raw rows |
| policyTraceFile (diagnostic build only) | PV and NonPV rows share a complete 15-column stream, unset path produces no file |
| replay driver | fixed-work control equals SEARCH-26, trace absence fails, all unique forced replies checked |
| excluded path replay | search_disabled_legacyPV across Freestyle, Renju, analysis, whitelist, VC2 and local candidates |

### Frozen Stage B development pilot

One candidate, 0.05 weight, 0.80 center, 0.32 width and 0.25 ply limit. Baseline and
candidate use the same PGO executable. Standard STC seed 27030, pairs 1–4
(1235, 1145, 1170, 1279), 4 workers × 1 thread, 128 MiB TT, cache off,
1,000 ms/turn, 60 ms reserve, 5,000 ms harness grace. Fixed four complete pairs,
0/+5 Elo, alpha and beta 0.05. No promotion on inconclusive results.
With SEARCH-26's 200 ms pilot pair-score SD of about 0.25, +5 Elo shifts expected
score by only 0.0072. A one-sided fixed test at 95% power would take roughly
13,000 independent pairs under that variance. This pilot checks paired play,
time losses and tactical safety only. Reserve LTC for a supported candidate.
