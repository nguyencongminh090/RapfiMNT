# PERF-15 — Execution guide

[Task and test cases](../todo/PERF-15-shared-vq-rows.md) · [Measurement rules](../process/measurement.md)

**Completed 2026-12-28 at step 1.** [Measurements and replay commands](../notes/2026-12-28-perf15-shared-vq-rows.md)
cover the diagnostic and worker builds. The estimated opportunity fell
well below the speed gate. Steps 2 and 3 apply only to a future candidate.

## 1. Measure how often the shortcut applies

Freeze the working tree including untracked engine inputs. Record compiler,
CPU, affinity, power limits, configuration and weight digests. Use one worker,
foreground alpha-beta, a cleared 16 MiB TT per root and the default PERF-13
policy cache. Keep training and timing free of diagnostic counters.

Use the [PERF-11 position reader](../../scripts/perf11/positions.py) for the
ten depth-19 BENCH roots and 48 depth-16 openings per rule. Reuse the
[worker measurement method](../notes/2026-12-27-perf11-mix9svq-node-cost.md#reproduction)
in isolated copies. Its historical build script checks an older source
manifest and its benchmark patch assumes the old ponder call. Preserve
the current `startThinking(*board, options, false)` on both sides. Verify
cache eligibility and real hits before timing.

In a separate diagnostic build, count physical moves and off-center
`plan.line` points on the search worker. At the existing `oldFeat` and
`newFeat` lookup, count exact pointer matches within the same mapping.
Report totals per root, rule, perspective and distance from the center.
Record equal rows, changed rows and actual skipped scatters separately.
The baseline should skip zero. Every candidate skip must be an equal row.

Profile mapping, scatter and pooling separately on the current optimized
binary. Report the fraction of eligible points and the work that remains
even on a hit. Each hit avoids nine spatial scatter updates, while shape
lookup, the new sum row and output pooling remain. Use the profile and
counts to estimate potential savings against the [speed gate](../todo/PERF-15-shared-vq-rows.md#acceptance).
State the assumptions. A hit fraction alone cannot predict cycle savings.

## 2. Test one candidate if justified

Write the [listed tests](../todo/PERF-15-shared-vq-rows.md#tests-to-write-before-implementation)
first. Show a failing skip-count assertion on the unchanged implementation.
Force a shared-row transition followed by two different next-row mappings
for the stale and updated shapes. Compare shapes, all 64 sum channels,
convolution rows, group and global sums, value and requested policy scores
against the oracle or a fresh replay. Include edges, siblings, passes,
both perspectives and the dense fallback.

In the off-center arm of [`Accumulator::move`](../../eval/mix9svqnnue.cpp),
specialize the check for `VQMapping`. When `c.oldFeat == c.newFeat`, copy
`mapSumPtr[c.oldMapIdx]` to `mapSumPtr[c.newMapIdx]` and continue before
`accumulatePoint`. The earlier loop must still write the new index table
and shape. Leave accumulated deltas intact. Never skip the output pass or
clear an overlapping neighbor's contribution. Verify skipped counts equal
eligible counts, then inspect optimized assembly for spills and copy cost.

## 3. Verify identity and measure cycles

Confirm `-UNDEBUG` on `rapfi_tests` and register any new test files in
`TEST_DRIVER_SOURCES`. Run the suites in the task and compare
[`vcn_measure.sh`](../../tests/vcn_measure.sh) outputs excluding elapsed time.
Build each release independently with fresh `x64-clang-AVX512VNNI` PGO
and LTO trained on both built-in and network BENCH.

From `Rapfi/`, set `base` and `new` to the absolute release binary paths.

```bash
export BENCH_DIR="$PWD/build/perf15/bench"
scripts/engine_bench.py verify "$base" "$new"
taskset -c 2 scripts/engine_bench.py ab "$base" "$new" perf15 mix:5 classical:5 mcts1t:5
```

At task creation the built-in and network signatures are `13849671 / b3f429d2`
and `3678521 / 6c2f3346`. Check the frozen baseline first. For the book,
run five alternating pairs with the same worker instrumentation on each
side. Match root IDs, rule, moves, depth, nodes, value and best move before
comparing totals. Report cycles, instructions, branches and misses with
counter coverage. Collect branch totals separately if the runner omits them.
Check the installed release separately and record any tree difference.
Use [PERF-14's layout check](../notes/2026-12-28-perf14-branch-misses.md#moving-the-code-reproduces-it)
to investigate surprising miss counts. Decide on the release and book
cycles using the [predeclared criteria](../todo/PERF-15-shared-vq-rows.md#acceptance).
