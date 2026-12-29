# PERF-18 — Profile the remaining Mix9SVQ cost

[Task and tests](../todo/PERF-18-mix9svq-profile.md) · [Run order, controls and handoff](momoku-handoff.md)

[Completed measurements and replay](../notes/2026-12-29-perf18-mix9svq-profile.md) · Rejected on network BENCH.

## Choose the target from fresh data

1. Read [PERF-10](../notes/2026-12-27-perf10-ab-node-cost.md), [PERF-11](../notes/2026-12-27-perf11-mix9svq-node-cost.md), [PERF-12](../todo/PERF-12-momoku-mix9svq.md), [PERF-14](../notes/2026-12-28-perf14-local.md), [PERF-15](../notes/2026-12-28-perf15-shared-vq-rows.md) and [PERF-16](../notes/2026-12-28-perf16-first-write.md). Record what changed since each relevant negative result. Avoid re-running rejected layouts without a new mechanism.
2. Profile matching private PGO builds on network BENCH and the frozen book subset across rules. Separate setup, caller, worker, accumulator, value head, policy head and move selection by timestamps and thread. Report unassigned samples, cache state and candidate counts. Use perf counters from an idle machine. Compare the observed hot fraction with the maximum plausible saving and the paired measurement spread.
3. If the expected end-to-end improvement is below the noise, stop with the data. Otherwise identify one target in [mix9svqnnue.cpp](../../eval/mix9svqnnue.cpp). Record input bounds, alignment, supported ISA, rounding, overflow, ownership and exact test cases first. Storage, indexing or derived-state changes trigger class A review.

## Confirm the result

4. Compare with a scalar oracle on clipped boards, sparse masks, unaligned tails, extreme signed bytes and deferred move/undo sequences. Exercise available AVX2 and AVX-512 VNNI builds plus sanitizers. Record unsupported hardware. Test both network perspectives and fallback dispatch.
5. Run [shared checks](momoku-handoff.md#freeze-and-validate), interleaved PGO pairs on both network workloads, classical and MCTS controls. Predeclare at least five pairs per workload. Report cycles, instructions, branch misses and the full paired range. Investigate marginal deltas with the PERF-14 layout control. Keep a kernel only with exact outputs and lower cycles throughout both primary paired ranges without repeatable control regressions. A microbenchmark alone cannot establish a search speedup.
