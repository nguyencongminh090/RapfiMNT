# PERF-14 — Execution guide

[Task](../todo/PERF-14-branch-misses.md) · [Measurement rules](../process/measurement.md) · [PERF-10 profiling method](PERF-10-ab-node-cost.md#measure-and-attribute)

## Replay the completed measurements

Run the [original sessions](../notes/2026-12-28-perf14-branch-misses.md#data-and-commands)
first to obtain `final` and the relinked `pad03`. The 222 runs with the shim
and 16 plain `perf stat` runs have separate CSV files.

For the [26 follow-up runs](../notes/2026-12-28-perf14-local.md#reproduction),
use a separate absolute `PERF14_DIR` and copies of those two binaries. The
follow-up reuses the collector's `padNN` naming convention. Running `pad.py`
there could replace a diagnostic copy with a whole-program relink.
Verify the actual compare and jump offsets in each copy before attributing
samples. Compare the four split-NOP variants within the `boundary` session.
Use the five unsampled `paired` rounds for the cycle decision.

## Establish the cause

1. Freeze the current integrated PERF-13 sources, including uncommitted changes.
   Record source and binary digests, compiler, weights, config, affinity, power
   limits and host load. Use one worker and foreground network BENCH at depth 19.
   Check the [PERF-13 diagnostic](PERF-13-policy-score-cache.md#replay-the-foreground-experiment-2026-12-28)
   first. The original ten roots gave 105,627 hits in 343,687 probes.
2. Compare cache enabled and bypassed in **one binary**. Use separate processes
   with `BENCH` and `INFO MAX_MEMORY 67108864` followed by `BENCH`. Verify
   zero probes on the capped diagnostic. Both runs use BENCH's 16 MiB TT.
   The protocol command also resizes the TT before BENCH and changes the size
   restored afterwards. Restrict causal comparisons to the search interval.
   Keep diagnostic counters out of timed builds.
3. Count `cycles:u`, `instructions:u`, `branches:u` and `branch-misses:u`
   over matching intervals. Record counter coverage. Report absolute misses,
   misses per thousand instructions and misses divided by retired branches.
   Keep the worker TID separate from the caller and Move Bench. Adapt the
   [PERF-10 window](../../scripts/perf10/window.h) to the current tree.
   The existing `engine_bench.py ab` totals cover the process and omit branches.
4. Sample branch misses and cycles separately on both paths. Compare absolute
   estimated event counts by function and instruction, including unattributed
   samples. Check disassembly and branch records where supported. A sampled
   instruction can be displaced from the branch that missed. Inspect inlined
   callers, candidate packing, lazy ordering and later accumulator reads.
5. If available, rerun the experimental and integrated binaries interleaved
   in the same session. Check whether a difference survives a fresh profile
   and whether it persists with reuse bypassed. Record missing artifacts.
   Avoid inferring a layout effect solely from the two historical percentages.

## Evaluate one change at a time

Choose a site only when the profile shows a repeatable cycle cost. Write down
the proposed change, expected effect and dedicated tests first. Preserve the
complete coloured-row and candidate checks even if they appear expensive.

Use isolated builds with fresh `x64-clang-AVX512VNNI` PGO and LTO trained on
both configurations. Use the integrated cache-enabled engine as `base` and
the candidate as `new`. Run from `Rapfi/` on an idle host.

```bash
export BENCH_DIR="$PWD/build/perf14/bench"
scripts/engine_bench.py verify "$base" "$new"
taskset -c 2 scripts/engine_bench.py ab "$base" "$new" perf14 mix:5 classical:5
```

Match built-in `13849671 / b3f429d2`, network `3678521 / 6c2f3346` and the
MCTS goldens for this snapshot. Compare `tests/vcn_measure.sh` outputs excluding
elapsed time. Confirm `-UNDEBUG` on `rapfi_tests` and add new C++ test files to
`TEST_DRIVER_SOURCES`. Compare capped network runs separately. Report the
installed network release separately if its tree differs. Archive the raw
paired measurements and report medians, pair ranges and how many pairs improved.
Apply the [decision rule](../todo/PERF-14-branch-misses.md#completion-criteria).
