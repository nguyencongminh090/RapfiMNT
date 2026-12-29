# EVAL-07 — Audit classical evaluation skips in neural AB

[Task and tests](../todo/EVAL-07-lazy-eval.md) · [Run order, controls and handoff](momoku-handoff.md)

## Audit the current decision

1. Read [eval.cpp](../../eval/eval.cpp), [AB search](../../search/ab/search.cpp) and [the prior proposal](../todo/SEARCH-18-shallow-candidate-pruning-experiment.md). Trace callers with full and null windows, TT/static-eval reuse, quiescence and missing networks. Count eligible calls separately from all nodes. Distinguish static eval reuse from the classical margin decision.
2. Freeze the rule, model, thread, fixed-node roots, seed and sampling interval. Record current and previous basic values, threat term, side, classical readout, margin, alpha, beta, exact depth, PV flag, ply, history including passes and decision. Use depth buckets 1, 2, 3, 4, 5+ and report fractional and quiescence cases explicitly. Retain the original test for inclusion at both margin boundaries.
3. Replay sampled skips with a separate evaluator and a reconstructed history. Never force an extra forward pass on the live worker. Validate reconstruction against ordinary neural calls, including Renju perspectives and undo/siblings. Report mismatches in reconstruction separately. Use the engine's scaled score and draw conversion. Guard sentinels with wider arithmetic.
4. Report skipped fraction, signed error, tails, alpha/beta class changes, direct fail-high to fail-low reversals and costs per stage. A neural value is a comparison signal. Replay disputed nodes at greater fixed work before calling one an error. Record cases that change a root move or miss a threat.

## Decide on a single experiment

Only if warranted, test one bounded margin multiplier on ordinary shallow NonPV Mix9SVQ AB with an explicit opt-in. Wider margins request more neural evaluations. Smaller margins request fewer. Choose direction before running games. Pass eligibility from a caller that knows the depth. Keep classical readouts, network weights, training, TT semantics, MCTS and VCN fixed. Include timing of extra calls and [shared controls](momoku-handoff.md#freeze-and-validate). Do not combine this with candidate or LMR changes.
