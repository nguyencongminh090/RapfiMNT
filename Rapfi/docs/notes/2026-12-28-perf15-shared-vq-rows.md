# PERF-15 — How often two line shapes use the same Mix9SVQ row

28 December 2026 · Foreground alpha-beta · Integrated PERF-13 cache

**Keep the evaluator unchanged.** One in 2,581 off-center points on network
BENCH and one in 4,295 on the book selected the same row. Even a generous
cost model gives **0.0042%** of BENCH process cycles against the
[1% requirement](../todo/PERF-15-shared-vq-rows.md#acceptance). This closes
the experiment at the measurement step. There is no candidate, paired
speed result or playing-strength claim.

## Counts on real weights

A physical move is one worker call to `Accumulator::move` while flushing one
perspective. Passes and undos contribute no moves. Each `plan.line` entry
counts once at the lookup of the two pointers in the same codebook. The
center is excluded. Each lookup increments a pending scatter count, and
returning from `accumulatePoint` decrements it. **Zero scatters were skipped**
in every bucket. A match could avoid nine spatial updates, or 298,278
updates on BENCH and 407,727 on the book.

| Suite | Rule | Physical moves | Line points | Equal | Changed | Equal rate |
|---|---|---:|---:|---:|---:|---:|
| BENCH | Freestyle | 1,216,175 | 41,714,647 | 22,369 | 41,692,278 | 0.05362% |
| BENCH | Standard | 740,498 | 25,179,127 | 2,857 | 25,176,270 | 0.01135% |
| BENCH | Renju | 518,669 | 18,644,386 | 7,916 | 18,636,470 | 0.04246% |
| BENCH | All | 2,475,342 | 85,538,160 | 33,142 | 85,505,018 | 0.03875% |
| Book | Freestyle | 1,535,850 | 53,361,736 | 8,602 | 53,353,134 | 0.01612% |
| Book | Standard | 1,935,821 | 67,103,729 | 18,226 | 67,085,503 | 0.02716% |
| Book | Renju | 2,131,406 | 74,121,234 | 18,475 | 74,102,759 | 0.02493% |
| Book | All | 5,603,077 | 194,586,699 | 45,303 | 194,541,396 | 0.02328% |

[Root results, physical moves and policy probes](2026-12-28-perf15-roots.csv)
join to [all 1,540 buckets](2026-12-28-perf15-rows.csv) on suite and ID.
Perspective means the accumulator being updated. The white accumulator
sees flipped stone colors. Distance is the number of steps along the line.

| Partition | BENCH equal / points | Book equal / points |
|---|---:|---:|
| Black | 15,720 / 42,881,092 | 24,572 / 98,491,233 |
| White | 17,422 / 42,657,068 | 20,731 / 96,095,466 |
| Distance 1 | 53 / 19,465,835 | 88 / 44,350,075 |
| Distance 2 | 360 / 18,794,747 | 825 / 42,897,491 |
| Distance 3 | 759 / 17,598,742 | 655 / 40,235,616 |
| Distance 4 | 1,828 / 15,892,998 | 3,362 / 36,086,406 |
| Distance 5 | 30,142 / 13,785,838 | 40,373 / 31,017,111 |

Distance five accounts for 90.95% and 89.12% of matches. Even there only
0.219% and 0.130% of points match. The largest whole-root rates were
0.1325% on BENCH root 9 and 0.1849% on `stc-standard-0004-opengen-9ply`.

## What a match could save

Two cycles:u profiles per suite on the fresh PGO binary, one sample per
300,007 cycles. The [PERF-11 filter](../../scripts/perf11/worker_samples.py)
kept 189,051 BENCH and 421,825 book samples inside worker TID and monotonic
search windows. Sample count times period agreed with worker cycles within
0.002% on every run. The [four profiles](2026-12-28-perf15-profile.csv)
include worker cycles, instructions, branches and misses. The grouped PMU
reader rejects any multiplexed interval. All intervals passed.

| VQ move region | Half-open byte offsets, hex | BENCH worker | Book worker |
|---|---|---:|---:|
| Whole function | 0–bdd | 43.23% | 42.39% |
| Center mapping and setup | 109–270 | 1.35% | 1.25% |
| Line shape, lookup and prefetch | 270–368 | 8.67% | 8.43% |
| Center scatter | 533–68f | 0.30% | 0.25% |
| Off-center sum update | 6e0–730 | 3.53% | 3.26% |
| Off-center scatter including ReLU and shifts | 730–885 | 6.37% | 6.31% |
| Remaining scatter and direct channels | 885–8dd | 1.75% | 1.77% |
| Pooling and clearing | 8ef–a71 | 19.75% | 19.60% |
| Global sum | a76–b92 | 0.42% | 0.44% |

Offsets were checked in disassembly at symbol address `0x16a7d0`.
The table omits other setup and loop control. Sampling can attribute a
stall to a nearby instruction. The estimate assumes equal and changed
points cost the same on average. It credits each match with the full sum,
scatter and mixed tail, including the load and store that a 128-byte copy
still needs. It charges zero for comparing pointers and branching on
**every** point. Shape updates, prefetching, writing the new index, the
center and output pooling remain necessary. Other inputs can contribute
to the same output.

- BENCH worker share is (6,678 + 12,050 + 3,305) / 189,051 = 11.655%.
  Multiplying by 33,142 / 85,538,160 gives 0.004516% of worker cycles.
  The unsampled BENCH run counted 27,876,018,222 worker cycles. That gives
  about 1.26 million cycles, or **0.00419%** of 30,074,122,599 process cycles.
  Reaching 1% would require saving 9,074 cycles per match against an
  estimated 38 cycles of relevant work per point.
- Book worker share is (13,765 + 26,603 + 7,478) / 421,825 = 11.343%.
  Multiplying by 45,303 / 194,586,699 gives **0.00264%** of worker cycles,
  about 1.67 million at the two-run mean of 63.28 billion.

These are modeled opportunities. An extra average cost of just 0.015 cycles
per BENCH point or 0.009 per book point would consume the estimated saving.

## Identity and scope

One worker on logical CPU 2, cleared 16 MiB TT per root, `SQUARE3_LINE4`,
foreground `startThinking(*board, options, false)`, no memory cap. The
16,384-slot policy cache hit on every root, totaling 105,627 / 343,687
probes on BENCH and 343,554 / 925,237 on the book. Diagnostic and both
profile runs agreed on IDs, rule, size, moves, depth, nodes, value and best
move for all 154 roots. The ten depth-19 network roots returned
`3678521 / 6c2f3346`. The first 48 depth-16 openings per rule returned
`7866727 / bb5a3c68`. Built-in BENCH returned `13849671 / b3f429d2`.

One separate network BENCH check per binary, all four user counters at
100% coverage. Process totals include Move Bench. Search time and nodes
cover Search Bench alone. The installed release searches a different tree,
so these runs cannot measure the shortcut.

| Binary | Nodes / hash | Search ms | Cycles | Instructions | Branches | Misses |
|---|---|---:|---:|---:|---:|---:|
| Frozen worker build | 3678521 / 6c2f3346 | 8,867 | 30,074,122,599 | 49,004,782,026 | 2,570,207,272 | 68,814,853 |
| Installed yixin-net | 4587838 / 4447fd06 | 10,560 | 35,154,525,035 | 60,904,915,472 | 3,601,015,757 | 85,720,249 |

The three [diagnostic tests](../../scripts/perf15/mix9svq_acc_tests.cpp.patch)
use the existing scalar oracle and synthetic networks. The uninstrumented
copy failed the expected 40-point assertion. The instrumented AVX-512 VNNI
suite passed 710/710 with `-UNDEBUG` and a deliberately aborting sentinel.
Both reader suites passed 25/25 combined. The conditional candidate tests,
AVX2, ASan, MCTS and VCN comparisons and five alternating pairs were
unnecessary under acceptance item 1. No engine or alignment change.

## Reproduction

The local snapshot under `build/perf15/frozen` includes pending sources at
`1d9f311aef40c392970e9eedb3deffa07042919c`. Engine manifest SHA-256
`224bf6dd97dec77f460fd562f87cd194a188baa2c3fe905a50a2981e66f03096`.
A second extraction reproduced the manifest and both patched trees' modified
sources byte for byte. The [build script](../../scripts/perf15/build.sh)
adapts the PERF-11 benchmark patch only in isolated copies. Only the
diagnostic copy carries the row counters. The optimized copy uses Clang
21.1.8, x64-clang-AVX512VNNI, LTO and fresh built-in and network PGO.
Host i7-1165G7, power limits 24/51/105 W. No competing build during profiling.
Desktop processes remained active. CPU 2 was 78% idle before and 93% after.

SHA-256 prefixes for the worker and installed binaries are `b29057f1a1f6`
and `4ec8ce3050e9`. Config `1361838432f2`, classical model `8d4f518c58f9`,
Freestyle `6bc0d1b0ff8e`, Standard `84334f5db96f`, Renju Black
`7ab8c974c30d` and White `a31f318518d3`. The [position reader](../../scripts/perf11/positions.py)
checks each book digest. Combined opening list `b35190564271`.

Run from Rapfi/ with Linux perf access and a fresh directory. Recheck
the offsets in [rows.py](../../scripts/perf15/rows.py) against the new
binary before attributing samples.

```sh
export PERF15_DIR=build/perf15-repeat
python3 scripts/perf11/test_positions.py
python3 scripts/perf15/test_rows.py
scripts/perf15/build.sh
scripts/perf15/collect.sh counts
objdump -dC -Mintel "$PERF15_DIR/base/build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi" > "$PERF15_DIR/base.asm"
scripts/perf15/collect.sh profile
scripts/perf15/collect.sh process
python3 scripts/perf15/rows.py "$PERF15_DIR"
```
