# EVAL-07 — Audit classical evaluation skips in neural AB

**Status:** open · 2026-12-28 · P2

**Class:** B

**Implementation** · Claude Opus High

**Review** · Codex High

[Execution guide](../instruction/EVAL-07-lazy-eval.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Decision and scope

Measure how often the classical score skips neural evaluation and whether the two values land on different sides of the search window. Evaluate the cost and risk of a single margin adjustment only if the diagnostic supports it. Preserve the existing evaluator and board updates.

## Tests to write before implementation

Proposed helper names can change. Update this list before adding or renaming functions.

| Function | Named cases |
|---|---|
| `classicalEvalMargin` | `classicalEvalMargin_configReload_matchesFormula`, `classicalEvalMargin_bounds_validIndices` |
| `evaluate` | `evaluate_lowerEquality_callsNetwork`, `evaluate_upperEquality_callsNetwork`, `evaluate_outsideMargin_returnsClassical`, `evaluate_missingNet_legacy` |
| `classifyWindow` | `classifyWindow_belowAlpha_failLow`, `classifyWindow_equalsBeta_failHigh`, `classifyWindow_nullWindow_noInterior`, `classifyWindow_mateSentinel_noOverflow` |
| `sampleLazyEval` | `sampleLazyEval_fixedSeed_repeatable`, `sampleLazyEval_passAndUndo_reconstructHistory`, `sampleLazyEval_diagnosticOff_identicalSearch` |
| `adjustedMargin` | `adjustedMargin_disabled_legacy`, `adjustedMargin_ineligibleDepth_legacy`, `adjustedMargin_fractionalBoundary_exact` |

## Acceptance

Deliver a deterministic diagnostic, a per-rule report and disputed positions. Require exact baseline output and counts with instrumentation observing the original search. A margin variant needs matched fixed-work diagnostics, no unresolved tactical regression, and independent equal-time strength confirmation. An evidence-based decision to leave margins unchanged closes the audit.
