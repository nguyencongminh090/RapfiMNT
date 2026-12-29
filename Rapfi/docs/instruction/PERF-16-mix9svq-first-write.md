# PERF-16 — Execution guide

[Task and test list](../todo/PERF-16-mix9svq-first-write.md) · [Measurement rules](../process/measurement.md)

## 1. Establish the cost

Freeze the current working tree, including untracked engine inputs. Record
source and network digests, compiler, CPU affinity, power limits and host
load. Use the [PERF-15 setup](../notes/2026-12-28-perf15-shared-vq-rows.md#reproduction)
in fresh isolated directories. Its diagnostic counts VQ matches. For this
experiment count physical moves by board size and center, separately for
each worker root. Keep diagnostic counters out of timed binaries.

Reconstruct the 15×15 geometry check before using search frequencies.
Visit every center once. For each center, start with an empty set of
padded slots. Visit the center first, then the four directions in
[`DX` and `DY`](../../eval/mixcommon.h) order. Within each direction visit
distances −5 through +5, omitting zero and off-board input cells.
Expand each valid input into its full 3×3 footprint on the padded board.

| Check over 225 plans | Expected |
|---|---:|
| Off-center inputs | 6,520 |
| All contributions, including centers | (6,520 + 225) × 9 = 60,705 |
| Distinct padded slots, summed over plans | 22,937 |
| Distinct playable slots, summed over plans | 20,329 |
| Distinct nine-bit masks among off-center inputs | 18 |

Weight the counts by observed moves for BENCH and the book separately.
Report first writes, subsequent additions and baseline clears. Check
the emitted loads and stores in `Accumulator::move<VQMapping>`. Compare
the combined scatter and pool cost with the process cycle target. The
19.75% sample share includes lookup, convolution, ReLU, reduction and
version writes. Do not charge all of it to clearing or translate logical
bytes directly into memory traffic.

## 2. Change the scratch invariant in one isolated copy

Start with the [listed tests](../todo/PERF-16-mix9svq-first-write.md#tests-to-write-before-implementation).
Use an independent oracle that enumerates the contributors **for each output**
and finds the earliest in traversal order. Cover every square from size 1
through `MAX_BOARD_SIZE`. Check the playable union and its ordered group
ends against the baseline.

1. In [`MovePlan::MovePlan`](../../eval/mix9svqnnue.cpp), derive a nine-bit
   mask while marking the existing `touched` array. Set bit `3 * dy + dx`
   only on the first visit to that padded slot. Mark the center before
   any line cell. Its mask is always `0x1ff`. Include border slots in the
   mask calculation and exclude them from pooling.
2. Pass the mask for the same line point to `accumulatePoint`. The bit
   identifies the spatial destination. The weight index remains
   `8 - (3 * dy + dx)`. Keep the two signed high products separately
   rounded before subtraction. Initialize every SIMD batch on a first
   write and use wrapping 16-bit addition on later writes. Preserve the
   direct channels. No input may bypass its first write, even for zero.
3. Remove the clear after consuming `deltaPtr[o]` only where every next
   read is protected by a first write. Keep any fallback consistently on
   its original zero-on-consume path. Check switches between paths if
   they can share scratch. Update the invariant beside `deltaConv`.
4. Compare version indices, maps, group and global sums after each move
   and rewind. Exercise VQ and dense mappings, both perspectives and
   partial flushes. Poison scratch between updates in test builds only.
   Record `sizeof(MovePlan)`, `sizeof(OnePointChange)`, table bytes per
   board size and stack growth. Inspect dispatch, spills and any remaining
   read of old scratch on first writes.

## 3. Verify and time

Confirm `-UNDEBUG` and the assertion sentinel on `rapfi_tests`. Add new
test files to `TEST_DRIVER_SOURCES`. Run the [acceptance checks](../todo/PERF-16-mix9svq-first-write.md#acceptance).
Build baseline and candidate independently with fresh `x64-clang-AVX512VNNI`
PGO and LTO trained on both configurations. Use uninstrumented releases
for the process gate. From `Rapfi/`, set `base` and `new` to absolute paths.

```bash
export BENCH_DIR="$PWD/build/perf16/bench"
scripts/engine_bench.py verify "$base" "$new"
taskset -c 2 scripts/engine_bench.py ab "$base" "$new" perf16 mix:5 classical:5 mcts1t:5
```

For the book comparison use identical worker instrumentation on both
sides. Keep one foreground worker, a cleared 16 MiB TT per root and the
integrated policy cache. Match the ten depth-19 BENCH roots and the first
48 depth-16 openings per rule from the [position reader](../../scripts/perf11/positions.py).
Compare IDs, rule, board size, depth, moves, nodes, value and best move.
At task creation the signatures were `13849671 / b3f429d2` built-in,
`3678521 / 6c2f3346` network and `7866727 / bb5a3c68` book.

Report counter coverage, cycles, instructions, branches and misses,
ratios of medians, paired ranges and pairs lower. Collect missing counters
separately. Check the installed release separately if its tree differs.
Recheck assembly offsets before attributing samples. Use the
[PERF-14 placement check](../notes/2026-12-28-perf14-branch-misses.md#moving-only-the-pooling-loop)
if branch misses shift. A faster pooling loop can still lose time in scatter.
