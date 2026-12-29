# SEARCH-27 — Test a dynamic cap on policy reductions

**Status:** open · 2026-12-28 · P1

**Class:** B

**Implementation** · Claude Opus Max

**Review** · Codex XHigh

[Execution guide](../instruction/SEARCH-27-policy-lmr.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Decision and scope

[TUNE-04](TUNE-04-momoku-standard-match.md) tested four constants and found +1.6 Elo [−2.9, +6.2]. Isolate a depth- and move-dependent cap on the policy component. RapfiMNT already has a two-dimensional base reduction. First measure clipping with current constants. Leave the base reduction, pruning thresholds and history untouched.

## Tests to write before implementation

Proposed helper names can change. Update this list before adding or renaming functions.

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
