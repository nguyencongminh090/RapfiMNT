# SEARCH-27 — Test a dynamic cap on policy reductions

[Task and tests](../todo/SEARCH-27-policy-lmr.md) · [Run order, controls and handoff](momoku-handoff.md)

## Establish units and reachability

1. Follow [reduction and policyReduction](../../search/ab/parameter.h), [computeLmrReduction and the move loop](../../search/ab/search.cpp), [curMoveScore](../../search/movepick.h) and Momoku `src/search.cpp::compute_lmr_reduction`. Write a small independent numeric reference in the test. Rapfi uses full plies. Momoku's depth argument is in half-plies and its output includes quantization. Do not double the Rapfi depth or add Momoku's complete reduction.
2. Log eligible decisions by rule, PV, depth, rank, score, base reduction, unclamped policy term, current cap, remaining adjustments, final child depth and re-search. Count caps reached and changes surviving the final child-depth clamp. Check the actual score range, including history bonuses. Standard's 2.64 bias is below its 3.07 cap. If no relevant values clip, a cap-only trial cannot help. Record that outcome without spending a match budget.

## Isolate the experiment

3. First trial changes only the upper bound. A proposed starting model in Rapfi units is `g = log(max(1, depth)) * log(max(1, moveCount))` and `cap = legacyCap + min(maxExtra, slope * g)`. Freeze a finite nonnegative slope and maximum extra reduction from the diagnostic before play. Document the exact coefficients. Reuse existing tables only if their scale and fractional behavior are equivalent. Validate before integer conversion and bypass all new arithmetic on the default path.
4. Keep `bias - scale * scaledMoveScore`, current AB_TUNING overrides and `0.1 / PolicyBuffer::ScoreScale` applied once to the final adjusted picker score. Keep the regular `reduction` LUT contribution unchanged. Do not add `g` to both terms. Keep the cap experiment independently attributable.
5. Start on ordinary Standard neural AB interior moves where `applyLmr` and `hasPolicyScore()` hold. Preserve all TT, pass, forced defence, singular, VCN, root, DB, training, classical and fallback behavior. Retain the local child clamp, alpha comparison, `lmrExtension`, extension budget, PV search and TT depth format. Test depth 1.5, 2, 2.5 and high depth, ranks 1, 2, 3 and the last legal rank.
6. Validate both regular and tuning builds. Compare a frozen full-board baseline with the same candidate path, clock, TT and cache. Replay the largest changed reductions and lost tactical decisions before paired games. Include the cost of logarithms in time measurements. Use [shared acceptance](momoku-handoff.md#decide-whether-to-keep-a-change).

## Test the policy interaction separately

Restore the original cap and baseline. Use the diagnostic to estimate overlap with the base LUT. Stage B asks whether late moves with weak policy should lose more depth than late moves with strong policy. In the eligible subset only, a proposed model adds a bounded correction to the unclamped policy term. Let `s` be the same adjusted, scaled score as in step 4. Use `q = clamp((center - s) / width, -1, 1)` with positive finite width and `delta = clamp(weight * g * q, -limit, limit)`. Apply the original policy clamp after adding delta. Preserve the exact baseline path when the weight is zero. This is a local hypothesis inspired by Momoku.

Choose the center, width, weight and limit from development data only. Check the sign and realized depth change by score quantile, depth and rank. Verify there is no hidden uniform second depth reduction. Reject a flat or fully clipped result before play. Compare each viable variant independently, choose at most one on the development set and repeat step 6 on untouched confirmation openings. Do not promote a combined A+B patch from separate trials.
