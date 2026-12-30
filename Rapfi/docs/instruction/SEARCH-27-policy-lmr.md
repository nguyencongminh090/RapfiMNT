# SEARCH-27 — Test a dynamic cap on policy reductions

[Task and tests](../todo/SEARCH-27-policy-lmr.md) · [Run order, controls and handoff](momoku-handoff.md)

[2026-12-30 results and reproduction](../notes/2026-12-30-search27-policy-lmr.md). Both trials have been removed from production. The original policy LMR remains in use.

## G5 regression

Run this opt-in test from `Rapfi/` with the unmodified engine and full-board
Standard Mix9SVQ weights using Python 3.11 or later. It starts a fresh process
with one thread, a 256 MiB memory limit and the budgeted policy cache enabled.
It stops at depth 36 with a safety limit of 100 million nodes.

```bash
PYTHONPATH=scripts python3 tests/g5_regression.py build/yixin-net/pbrain-rapfi build/yixin-net/config.toml
```

After `h8j9f6i10`, G5 ranked 15th of 221 legal moves with 0.7233% policy.
The original baseline log switched from J8 at depth 35 to G5 at depth 36.
The test accepts G5 and its symmetry equivalent E7. It checks the final
move only. The earlier mate score came from a separate search with a warm
transposition table. The result depends on search settings. With 128 MiB
and the cache disabled, the original engine selected I7 at 100 million nodes.
That difference predates the removal of SEARCH-27.

## Restore the experiment

In a separate copy, run these commands from the repository root before
building the candidate. The [archive](../../tests/experiments/search27-policy-lmr.patch)
includes both trials, their configuration, trace tooling and tests.

```bash
git apply --check --directory=Rapfi Rapfi/tests/experiments/search27-policy-lmr.patch
git apply --directory=Rapfi Rapfi/tests/experiments/search27-policy-lmr.patch
```

The remaining instructions apply only to this experimental build.

## Choosing values in config.toml

To reproduce the score interaction
trial, edit the existing `[search]` section in the config loaded by the SEARCH-27
binary (locally `build/yixin-net/config.toml`) and restart the engine.

```toml
[search]
policy_cap_slope = 0.0
policy_interaction_weight = 0.05
```

Use finite decimal values from `0.0` through `1.0`. Each omitted key resets to
zero on reload. Two positive values cause the config load to fail.

| Goal | `policy_cap_slope` | `policy_interaction_weight` |
|---|---:|---:|
| Restore the baseline | 0.0 | 0.0 |
| Reproduce trial A, dynamic cap | 0.10 | 0.0 |
| Try a smaller interaction | 0.0 | 0.025 |
| Reproduce trial B, score interaction | 0.0 | 0.05 |
| Try a larger interaction | 0.0 | 0.075 |

These options apply to ordinary full-strength Standard 15×15 alpha-beta play
with Mix9SVQ, full-board candidates, one PV and `compact_candidates` off.
Use a time or node limit. Analysis, pondering, VCN, database searches and
restricted root moves bypass both trials. At eligible interior nodes the
move must have a policy score and qualify for late move reduction (LMR).

### Select an interaction weight

Choose a representative depth and move rank, then decide how much to
change the policy reduction for a move with a very weak or very strong score.
For example, at depth 8 and rank 5, a target of 0.10 ply gives
`weight = 0.10 / (ln(8) × ln(5)) ≈ 0.030`.

The table gives the **maximum absolute correction in plies** for each
depth and one-based move rank. The policy and child-depth clamps can
reduce the actual change to zero.

| Weight | Depth 4, rank 2 | Depth 8, rank 5 | Depth 12, rank 10 |
|---:|---:|---:|---:|
| 0.010 | 0.010 | 0.033 | 0.057 |
| 0.025 | 0.024 | 0.084 | 0.143 |
| 0.050 | 0.048 | 0.167 | 0.250 |
| 0.075 | 0.072 | 0.250 | 0.250 |
| 0.100 | 0.096 | 0.250 | 0.250 |

The [archived implementation](../../tests/experiments/search27-policy-lmr.patch) uses natural logarithms,
fractional depth in full plies and the final picker score including history.

```text
g = ln(max(1, depth)) × ln(max(1, rank))
s = adjustedScore / 320
q = clamp((0.80 − s) / 0.32, −1, 1)
delta = clamp(policy_interaction_weight × g × q, −0.25, 0.25)
policyReduction = clamp(2.64 − 1.76 × s + delta, 0, 3.07)
```

With Standard defaults, a score below 256 increases the reduction, a score
above 256 decreases it, and 256 leaves it unchanged. Once the correction
reaches ±0.25 ply, increasing the weight has no further effect on that move.

### When to try a dynamic cap

Trial A raises the upper bound to `3.07 + min(0.50, policy_cap_slope × g)`.
Only raw reductions above 3.07 can benefit from a higher bound. The largest
observed value was 2.794 across 116,317 decisions. Keep the slope at zero
unless a new model or tuning run shows clipping.

### Compare candidates

For a development sweep, compare each of `0.025`, `0.05` and `0.075` against
zero with the slope off. Hold the model, threads, clock, memory, cache and
candidate range fixed. Play both colors on each opening. Reserve fresh
openings for confirmation of at most one selected weight.

Only `0.05` was played in the [original pilot](../notes/2026-12-30-search27-policy-lmr.md#development-pilot).
It scored two wins, four draws and two losses at 1,000 ms per turn.
This sample does not establish an Elo gain or an optimal weight.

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
