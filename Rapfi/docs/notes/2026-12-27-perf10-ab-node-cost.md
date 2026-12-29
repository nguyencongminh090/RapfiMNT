# PERF-10 — Why fewer network nodes cost more each

**27 December 2026 · Alpha-beta BENCH · Freestyle, Standard and Renju**

The newer search tree contains a smaller share of cheap nodes. In the direct A/C
comparison, **437 of the 572 extra process cycles per network node remained
on the search worker**. The run visited 20.64% fewer nodes and used 15.86%
fewer worker cycles in total. The full suite's median search time fell from
10.731 to 9.106 seconds.

The clearest example is Renju position 9 (R9). Its share of network nodes fell
from 30.57% to 10.40%. Per 1,000 nodes on R9, A recorded 179 transposition
table (TT) cutoffs and 35 value head calls. C recorded 116 TT cutoffs and
97 value head calls. Removing R9 as a sensitivity check reverses the
aggregate result in every pair,
from +6.03% worker cycles/node on all ten to −7.25% on the other nine
[−7.58, −2.58]. Keep all ten in the benchmark.

**A** precedes SEARCH-19. **B** includes SEARCH-19 and SEARCH-20. **C**
adds PERF-09 to B. A/B measures the combined search changes. B/C isolates
the implementation at identical output. A/C directly measures the
remaining gap. The classical control ran 5.64% fewer worker cycles/node
from A to C.

## Where the cycles went

In the direct network A/C runs, the process gap was +7.41% [+6.19, +12.25].
Including the caller and worker between the BENCH timer boundaries gives
+449 cycles/node (+6.16% [+4.97, +11.45]). Keeping just the worker gives
+437 [+354, +803 cycles/node across pairs]. By differences of medians,
about 12 cycles of the gap were on the caller inside the timer and 123
outside the interval. The 76% worker share applies only to this run.

Each row below uses **five sequential pairs with alternating order**.
Changes are ratios of medians in percent, with the minimum and maximum
paired changes in brackets. Each comparison has its own baseline.
¹ means **change not shown** because the paired range includes zero.
Desktop activity, especially browser CPU use in the first block, varied
during collection. No builds ran during the paired or sampling passes.
All pairs are retained. Use the spreads when interpreting small changes.

## Timing

| Comparison | Process cycles/node | Full interval cycles/node | Worker cycles/node | Worker change, % |
| --- | ---: | ---: | ---: | ---: |
| Network A → B | 7,486 → 8,576 | 7,057 → 8,058 | 7,017 → 8,005 | +14.09 [+4.01, +20.52] |
| Network B → C | 8,701 → 8,370 | 8,125 → 7,818 | 8,070 → 7,765 | -3.78 [-6.38, +2.16]¹ |
| Network A → C | 7,716 → 8,288 | 7,289 → 7,738 | 7,247 → 7,684 | +6.03 [+4.85, +11.34] |
| Classical A → B | 1,949 → 2,075 | 1,833 → 1,925 | 1,832 → 1,925 | +5.04 [-6.02, +9.03]¹ |
| Classical B → C | 1,975 → 1,856 | 1,822 → 1,720 | 1,821 → 1,720 | -5.57 [-10.11, -3.43] |
| Classical A → C | 1,906 → 1,835 | 1,788 → 1,687 | 1,788 → 1,687 | -5.64 [-8.85, -4.46] |

| Comparison | Worker Gcycles | Change, % | Search time (ms) | Change, % |
| --- | ---: | ---: | ---: | ---: |
| Network A → B | 32.19 → 29.15 | -9.46 [-17.46, -4.36] | 9,727 → 9,003 | -7.44 [-27.81, +2.83]¹ |
| Network B → C | 29.38 → 28.27 | -3.78 [-6.38, +2.16]¹ | 9,505 → 9,358 | -1.55 [-10.06, +14.45]¹ |
| Network A → C | 33.25 → 27.98 | -15.86 [-16.79, -11.64] | 10,731 → 9,106 | -15.14 [-16.43, -3.67] |
| Classical A → B | 32.29 → 26.65 | -17.46 [-26.15, -14.32] | 9,972 → 8,801 | -11.74 [-25.05, -7.93] |
| Classical B → C | 25.22 → 23.81 | -5.57 [-10.11, -3.43] | 6,963 → 7,270 | +4.41 [-11.41, +4.41]¹ |
| Classical A → C | 31.50 → 23.36 | -25.85 [-28.38, -24.93] | 9,624 → 7,261 | -24.55 [-29.86, -22.75] |

| Whole process | Gcycles | Cycles, % | Instructions, % | Branch misses, % |
| --- | ---: | ---: | ---: | ---: |
| Network A → B | 34.34 → 31.23 | -9.08 [-16.35, -4.85] | -10.45 [-10.45, -10.45] | -10.30 [-12.21, -8.09] |
| Network B → C | 31.68 → 30.47 | -3.81 [-6.03, +2.17]¹ | -9.01 [-9.01, -9.01] | -7.25 [-7.97, -5.40] |
| Network A → C | 35.40 → 30.18 | -14.76 [-15.73, -10.92] | -18.52 [-18.52, -18.52] | -17.59 [-17.80, -16.55] |
| Classical A → B | 34.35 → 28.73 | -16.37 [-26.31, -13.30] | -17.27 [-17.27, -17.27] | -22.86 [-23.31, -22.52] |
| Classical B → C | 27.35 → 25.70 | -6.05 [-9.52, -4.88] | -22.95 [-22.95, -22.95] | -9.62 [-10.42, -9.25] |
| Classical A → C | 33.58 → 25.41 | -24.33 [-26.85, -23.19] | -36.26 [-36.26, -36.26] | -30.84 [-31.10, -30.73] |

| Worker per node | Instructions | Branches | Branch misses | Instructions, % | Branch misses, % |
| --- | ---: | ---: | ---: | ---: | ---: |
| Network A → B | 11,922 → 13,283 | 705.0 → 749.6 | 17.04 → 19.26 | +11.42 [+11.42, +11.42] | +13.07 [+10.48, +15.88] |
| Network B → C | 13,283 → 11,926 | 749.6 → 607.4 | 19.33 → 17.92 | -10.22 [-10.22, -10.22] | -7.28 [-8.31, -5.35] |
| Network A → C | 11,922 → 11,926 | 705.0 → 607.4 | 17.20 → 17.84 | +0.03 [+0.03, +0.03] | +3.72 [+3.55, +4.88] |
| Classical A → B | 4,099 → 4,244 | 303.6 → 298.0 | 11.33 → 11.11 | +3.55 [+3.55, +3.55] | -1.91 [-2.58, -1.53] |
| Classical B → C | 4,244 → 3,171 | 298.0 → 242.3 | 11.01 → 9.95 | -25.28 [-25.28, -25.28] | -9.63 [-10.46, -9.41] |
| Classical A → C | 4,099 → 3,171 | 303.6 → 242.3 | 11.30 → 9.93 | -22.63 [-22.63, -22.63] | -12.10 [-12.44, -11.97] |

## Which positions changed the average?

The table uses the run at the median total worker cycle count for each side
of A/C. Each row gives the cost per node on that position and the change in
its total worker cycles. F, S and R denote Freestyle, Standard and Renju.
The [position data](2026-12-27-perf10-positions.csv) cover all three comparisons.
Each side has its own ten rows. The file gives raw work counts inside nodes,
the zero-based root move, worker counters, caller cycles and the median
miss counts from the two cache passes. Blank work fields mark absent features.

| A → C | Network nodes | Cycles/node | Δ Gcycles | Classical nodes | Cycles/node | Δ Gcycles |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| F1 | 230,578 → 103,273 | 9,446 → 9,224 | -1.23 | 677,870 → 618,114 | 1,649 → 1,556 | -0.16 |
| F2 | 216,742 → 218,878 | 9,004 → 8,568 | -0.08 | 571,468 → 587,377 | 1,562 → 1,435 | -0.05 |
| F3 | 217,031 → 610,648 | 7,411 → 7,044 | +2.69 | 986,340 → 581,473 | 1,663 → 1,571 | -0.73 |
| F4 | 883,212 → 856,290 | 7,828 → 6,994 | -0.92 | 852,297 → 1,499,829 | 1,396 → 1,378 | +0.88 |
| S5 | 308,973 → 139,212 | 8,260 → 8,426 | -1.38 | 3,339,971 → 2,488,710 | 1,850 → 1,699 | -1.95 |
| S6 | 58,327 → 50,456 | 8,145 → 7,879 | -0.08 | 3,730,641 → 2,870,017 | 1,864 → 1,793 | -1.81 |
| S7 | 624,197 → 737,526 | 9,330 → 9,152 | +0.93 | 1,610,177 → 1,392,162 | 1,790 → 1,798 | -0.38 |
| R8 | 307,649 → 243,226 | 9,749 → 8,783 | -0.86 | 2,054,026 → 208,267 | 1,902 → 1,804 | -3.53 |
| R9 | 1,402,538 → 378,568 | 4,252 → 5,430 | -3.91 | 1,827,106 → 2,142,381 | 1,718 → 1,733 | +0.57 |
| R10 | 338,591 → 302,765 | 8,223 → 7,746 | -0.44 | 1,972,041 → 1,458,930 | 1,827 → 1,789 | -0.99 |

Network Renju saved 5.21 billion cycles, including 3.91 billion on R9.
Standard saved 0.53 billion. Freestyle added 0.47 billion, with F3 alone
adding 2.69 billion. Classical savings were concentrated in Standard
(4.14 billion) and Renju (3.95 billion), particularly R8.

For each position, multiply the change in its fraction of all nodes by
its mean cycles/node, then sum. This **change in position mix** contributed
+572 worker cycles/node on network [+532, +634 across pairs]. Multiplying
the change in local cost by the mean fraction instead gives the
**within-position change** of −135 [−196, +168], a saving not shown.
The two sum to +437. On classical the split was −36 and −65.
The similarity between the +572 mix effect and the +572 whole-process
gap is coincidental. The former explains part of the worker difference,
while the latter includes overhead.

The same split explains the frequency of expensive evaluations. Network
value calls rose by 46.29 per 1,000 nodes. The position mix contributed
38.93 and local rates 7.36. Physical accumulator moves rose by 80.90,
split 63.24 and 17.66. The total numbers still fell, from 1,014,130 to
973,323 value heads and 2,792,691 to 2,510,772 physical moves. TT probes
per node barely changed, but 28.91 fewer TT early returns per 1,000 left
more work to do. The extra counter-checks and vetoes are much less frequent.
These events overlap, and a single pruning decision can change many descendants.

## Which operations account for the gap?

The two largest increases came from **more accumulator moves and value
calls per node**. At the mean observed unit costs these add 394 and 280
cycles/node respectively. The average observed cost per accumulator move
changed little. The average value call was cheaper. The main generator
and sort routines offset about 261 cycles/node together. Of the +437
worker cycles/node, the named groups account for **+356** (+696 from
rates, −341 from unit costs, rounded separately). **+81 remain
unassigned**. This is a second view of the same gap as the position split.

The tables use exclusive sampled cycles/node except for the per-call column.
Rate and unit columns split A/C. The last two columns are direct deltas
from the separate A/B and B/C pairs. They need not sum to A/C.
For each group, multiply the worker median by its fraction of worker leaf
samples. Divide that estimate by calls/node to estimate cycles/call.
The rate effect is the change in calls/node times the mean unit cost. The
unit effect is the change in unit cost times the mean call rate. Unit cost
includes changes in the mix of inputs, list lengths, compiler decisions and
machine load.

| Comparison | Frequency effect | Unit cost effect | Residual | Worker Δ cycles/node |
|---|---:|---:|---:|---:|
| Network A → B | +721.8 | +142.7 | +124.0 | +988.5 |
| Network B → C | −24.2 | −277.1 | −4.0 | −305.3 |
| Network A → C | +696.5 | −341.0 | +81.2 | +436.8 |
| Classical A → B | −19.2 | +33.4 | +78.0 | +92.3 |
| Classical B → C | −13.2 | −69.5 | −18.8 | −101.5 |
| Classical A → C | −27.7 | −101.0 | +27.9 | −100.8 |

### Network

| Exclusive leaf group | Cost A → C | Per call A → C | Rate | Unit | Total ± sampling | A → B | B → C |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Accumulator | 2956.1 → 3369.0 | 4856.1 → 4885.2 | +394.0 | +18.9 | +412.9 ± 22.4 | +459.9 | +55.5 |
| Value | 1376.4 → 1567.7 | 6226.8 → 5864.1 | +279.8 | -88.6 | +191.3 ± 18.1 | +252.4 | -13.8 |
| Main generator | 255.3 → 89.1 | 2951.4 → 952.3 | +13.8 | -180.0 | -166.2 ± 6.7 | +116.1 | -276.2 |
| Sort | 144.7 → 50.2 | 939.8 → 378.0 | -13.9 | -80.6 | -94.5 ± 5.0 | +24.7 | -115.3 |
| Policy | 393.1 → 415.0 | 2339.6 → 2284.2 | +31.6 | -9.7 | +21.9 ± 10.3 | +38.1 | -2.8 |
| Board move | 825.6 → 819.9 | 935.4 → 939.5 | -9.4 | +3.7 | -5.7 ± 14.2 | -25.6 | +48.5 |
| Board undo | 124.8 → 119.2 | 141.4 → 136.6 | -1.4 | -4.2 | -5.6 ± 5.7 | -3.8 | +2.5 |
| TT store | 41.9 → 43.4 | 64.8 → 64.2 | +1.9 | -0.4 | +1.5 ± 3.4 | +2.7 | +0.3 |
| Residual |  |  |  |  | +81.2 | +124.0 | -4.0 |

### Classical control

| Exclusive leaf group | Cost A → C | Per call A → C | Rate | Unit | Total ± sampling | A → B | B → C |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Sort | 133.8 → 32.4 | 784.6 → 232.2 | -15.8 | -85.6 | -101.4 ± 2.3 | -11.5 | -85.9 |
| Main generator | 237.9 → 222.5 | 2444.4 → 2512.4 | -21.7 | +6.3 | -15.3 ± 3.8 | +65.8 | -66.1 |
| Board undo | 109.3 → 103.9 | 127.0 → 118.9 | +1.5 | -7.0 | -5.5 ± 2.7 | -4.7 | +4.3 |
| Board move | 724.4 → 721.1 | 841.6 → 825.7 | +10.4 | -13.7 | -3.3 ± 5.6 | -34.7 | +65.4 |
| TT store | 46.4 → 43.2 | 65.6 → 64.2 | -2.2 | -1.0 | -3.2 ± 1.8 | -0.6 | -0.4 |
| Residual |  |  |  |  | +27.9 | +78.0 | -18.8 |

The main generator is the specialized classical or network function per
main list, including any inlined scoring. Sort counts dispatches across
stages and assigns only samples in the radix and insertion routines.
Delaying the sort removes many long lists, so the remaining sorts are
cheaper on average. On the identical B/C tree the network main generator
and sorts together account for an estimated −391 cycles/node. Other costs
and noise offset part of that difference. The worker cycle gain was not
shown across pairs. On classical, the same two groups account for −152,
with −102 measured overall.

Board moves and undos include passes. The value group includes
`Accumulator::evaluateValue` and its dedicated `starBlock` leaf. Policy
includes `Accumulator::evaluatePolicy`. The accumulator row isolates
`Accumulator::move`. Shared SIMD helpers, memory copies, unresolved leaves
and code inlined into search remain in the residual. Classical has no
network calls, so no network unit cost is estimated.

History symbols accounted for 0.33%, 0.49% and 0.56% of network samples
on A, B and C (classical 1.20%, 1.95%, 2.04%). These symbols include
different combinations of updates and row selection. The reads inside
scoring cannot be isolated. TT probe symbols fell from 1.052% to 0.158%
to 0.002% on network despite similar probe counts. Disassembly shows 29,
19 and 18 direct calls to `HashTable::probe` in the main and VCF search
specializations. The hot paths differ in inlining. Keep both history and
TT probe symbols in the residual. TT stores have a separate row.
To inspect the call sites, use `objdump -dC build/perf10/C.clean` and
look for calls to `Search::HashTable::probe` in `search` and `vcfsearch`
in the anonymous namespace. Repeat for A and B.

The ± figures are approximate sampling half-widths for the A/C delta.
For each side with worker cycles/node C, leaf fraction p and N worker
samples, use variance C²p(1−p)/N, sum the two variances and multiply
their square root by 1.96. This independent-sample approximation omits
skid, correlation and run-to-run timing variation. With the two passes
kept separate, the network A/C accumulator deltas were +417 and +409,
value +211 and +173, generator −168 and −165, sorts −95 and −94.
Small differences, particularly per-call changes, are descriptive.

## Hardware counters and limits

The worker retired almost the same number of instructions per network node
on A and C (+0.03%). C executed 13.83% fewer branches and missed 3.72%
more per node. On classical C retired 22.63% fewer instructions per node
and missed 12.10% fewer branches. The extra network work therefore has
a different instruction mix. The B/C reduction in instructions on both
paths is consistent with the batched scorer and fewer sorts.

Separate cache and sampling passes ran A B C, then C B A. The table gives
the two **retired load miss counts per worker node** in collection order
for each build. The samples column sums both passes.

| Workload | Worker samples | L1 | L2 | L3 / LLC |
|---|---:|---:|---:|---:|
| Network A | 220,535 | 687.38 / 687.79 | 12.57 / 12.05 | 0.86 / 1.16 |
| Network B | 200,649 | 798.52 / 795.77 | 15.73 / 13.13 | 1.58 / 1.36 |
| Network C | 197,437 | 795.90 / 801.72 | 13.95 / 16.54 | 1.31 / 2.00 |
| Classical A | 211,369 | 22.98 / 22.34 | 0.103 / 0.073 | 0.017 / 0.016 |
| Classical B | 167,782 | 24.20 / 24.46 | 0.125 / 0.138 | 0.028 / 0.029 |
| Classical C | 154,912 | 22.05 / 22.99 | 0.109 / 0.178 | 0.025 / 0.035 |

Network A/C misses rose at all three levels in both passes. B and C
show no consistent L2 change. Classical L1 misses are close even with
continuation history present in C. The counters cannot assign a miss to
the history tables or tell how many cycles it cost. The evidence supports
a follow-up on representativeness. Repeat on a larger fixed position set
with paired per-position results before drawing a general NPS conclusion
from this suite. No pruning, weight, history or playing-strength change
follows from these runs.

The primary event groups used `cycles:u`, `instructions:u`,
`branch-misses:u` and `branches:u`. The second group used `cycles:u` and
Tiger Lake `mem_load_retired.l1_miss:u`, `mem_load_retired.l2_miss:u`,
`mem_load_retired.l3_miss:u` (event 0xd1, masks 0x08, 0x10, 0x20).
The runner rejected unequal enabled/running times. All process events
reported 100% running. Back-to-back caller reads across 600 position
windows had a median cost of 227 user cycles and a maximum of 1,078.
The worker remained idle between those reads. We also tested idle and busy
worker groups separately. Worker samples retained by TID and monotonic
time, multiplied by the 300,007-cycle period, agreed with the corresponding
worker counters within 0.01% on every pass.

## Work per 1,000 counted nodes

Each entry divides summed events by summed nodes. B and C agreed exactly
on every work count for every position except the main sort. Dashes mean
the feature was absent. A defence entry need not play a block. The
counter-check row counts actual recursive defences and overlaps the
defence row. A veto requires the old consecutive-four test and margin
both to permit cutting.

| Event | Network A | Network B/C | Classical A | Classical B/C |
|---|---:|---:|---:|---:|
| Main entries | 714.40 | 698.04 | 640.27 | 647.82 |
| VCF attack entries | 195.78 | 205.30 | 241.73 | 232.92 |
| VCF defence entries | 89.81 | 96.67 | 118.00 | 119.26 |
| TT probes | 876.02 | 876.40 | 851.44 | 835.07 |
| TT hits | 419.05 | 377.29 | 323.36 | 346.52 |
| TT early returns | 99.10 | 70.19 | 72.70 | 91.75 |
| TT store calls | 646.84 | 676.17 | 707.78 | 673.50 |
| Main forced blocks played | 130.75 | 109.50 | 127.10 | 129.95 |
| VCF blocks played in attack | 3.68 | 0 | 3.93 | 0 |
| VCF blocks played in defence | 86.27 | 96.65 | 114.26 | 119.17 |
| Recursive counter-checks | — | 4.21 | — | 4.99 |
| Reverse futility cuts | 160.03 | 184.88 | 98.59 | 84.42 |
| Four-three vetoes | — | 6.41 | — | 3.50 |
| Stand-pat cuts | 45.29 | 44.71 | 27.95 | 28.44 |
| Board moves, also undos | 882.70 | 872.69 | 860.78 | 873.28 |
| Classical evaluation without a network | 0 | 0 | 331.72 | 299.12 |
| Margin skips with a network | 77.01 | 61.05 | 0 | 0 |
| Value calls | 221.05 | 267.33 | 0 | 0 |
| Policy calls | 168.03 | 181.68 | 0 | 0 |
| Policy cells | 11,815.45 | 12,278.73 | 0 | 0 |
| Black accumulator moves | 315.20 | 345.10 | 0 | 0 |
| White accumulator moves | 293.51 | 344.51 | 0 | 0 |
| History-scored candidates | 11,815.58 | 12,278.77 | 12,859.90 | 11,762.09 |
| Reads per continuation row | — | 12,278.77 | — | 11,762.09 |
| Main history updates | 120.22 | 133.29 | 131.27 | 135.22 |
| Reply writes | — | 133.26 | — | 135.17 |
| Follow-up writes | — | 133.27 | — | 135.22 |

Each history-scored candidate uses both preceding rows in B/C. The two rows each
supply one logical read per candidate after masking. Updates skip missing moves and passes.
The policy count uses the actual length returned by `listPolicyCells`.
The accumulator counts each forward move applied from the cache, excluding
undos and empty flushes.

### Move ordering

Lists, accepted generated picks and direct TT picks are per 1,000 nodes.
Scores/list and the share reaching the full sorting routine use the stage's
list count. The count includes empty generated lists. A TT-only return
does no generation. The QVCF picker skips scoring singletons, and the
forced-five picker never scores. Full sort means a call to `fastPartialSort`,
which can leave a negative tail untouched.

| Path and stage | Lists | Scores/list | Picks | TT picks | Full sort |
|---|---:|---:|---:|---:|---:|
| Network A main | 86.52 | 131.31 | 820.47 | 32.27 | 47.54% |
| Network B main | 93.59 | 126.23 | 663.98 | 30.88 | 49.58% |
| Network C main | 93.59 | 126.23 | 663.98 | 30.88 | 11.89% |
| Network A → B/C five | 92.35 → 84.53 | 0 | 92.06 → 84.50 | 42.37 → 25.00 | 0% |
| Network A → B/C four | 74.13 → 74.93 | 5.31 → 4.79 | 186.52 → 155.21 | 16.31 → 19.94 | 100% |
| Network A → B/C four-three | 7.39 → 13.17 | 8.37 → 8.08 | 21.74 → 29.82 | 1.81 → 4.34 | 100% |
| Network A → B/C QVCF | 121.40 → 132.81 | 0.65 → 0.62 | 85.10 → 91.18 | 0.53 → 0.19 | 25.82 → 25.38% |
| Classical A main | 97.31 | 127.89 | 465.45 | 25.19 | 39.40% |
| Classical B main | 88.57 | 128.02 | 425.00 | 28.69 | 37.82% |
| Classical C main | 88.57 | 128.02 | 425.00 | 28.69 | 6.49% |
| Classical A → B/C five | 103.85 → 100.46 | 0 | 103.73 → 100.37 | 27.31 → 29.58 | 0% |
| Classical A → B/C four | 81.70 → 80.81 | 4.46 → 4.37 | 164.01 → 172.32 | 14.49 → 14.53 | 100% |
| Classical A → B/C four-three | 6.91 → 9.34 | 7.36 → 7.54 | 18.16 → 21.23 | 1.41 → 2.45 | 100% |
| Classical A → B/C QVCF | 176.78 → 169.46 | 0.61 → 0.64 | 113.31 → 113.06 | 0.11 → 0.17 | 24.62 → 25.63% |

PERF-09 avoided 128,411 main sort calls on network and 384,170 on classical.
It scored the same 43,011,000 and 157,004,255 main candidates as B,
respectively.

## Reproduction and checks

The [runner](../../scripts/perf10/build.sh) starts from two Git archives. A is
`d4a1bc3bab1179d9e226b57eb04b25a0053c57b7`. B is
`b4b774b8d44fdf160fb16fba555916950b61876f`. C adds the selected PERF-09
diff to B, SHA-256
`0971dc97581cccb5c665d5ca697e5a217300cdd8cc9c7d9530b073a5917040a4`.
The script checks the digest before patching. It excludes the later TT,
SEARCH-21, command and tuning changes in the checkout. The older installed
executable shares A's signatures. Its source remains unconfirmed. The
[earlier 504 cycles/node](2026-12-26-perf09-node-cost.md) belong to a
different session.

| Build | Classical nodes / hash | mix9svq nodes / hash | Timing binary SHA-256 prefix |
|---|---|---|---|
| A | 17,621,937 / `8c1f72e5` | 4,587,838 / `4447fd06` | `08e2a6baae7d` |
| B | 13,847,260 / `faff749a` | 3,640,842 / `d0c6a886` | `edd4ee020059` |
| C | 13,847,260 / `faff749a` | 3,640,842 / `d0c6a886` | `59d43251c56b` |

Clang 21.1.8 on an i7-1165G7, logical CPU 2, sustained limit 24 W.
Each timing build used `x64-clang-AVX512VNNI`, ThinLTO and its own PGO
training on both BENCH configurations. Network directory SHA-256 prefixes
were `1361838432f2` for config.toml, `8d4f518c58f9` for the classical model,
`6bc0d1b0ff8e` for Freestyle, `84334f5db96f` for Standard and
`7ab8c974c30d` / `a31f318518d3` for Renju Black / White.
One worker, all ten BENCH positions in order, depth 19, 16 MiB TT,
`SQUARE3_LINE4`, `clear(true)` before each position. No clocked games.

From Rapfi/ on Linux with user-mode perf events available, use a fresh
output directory. If the checkout has moved on, set `PERF09_REF` to a
revision containing the original eight PERF-09 files. Inspect the PMU
encodings before porting to another CPU.

```sh
export PERF10_DIR=build/perf10
export NET_DIR="$PWD/build/yixin-net"
for step in prepare clean work tests; do
    scripts/perf10/build.sh "$step" || exit 1
done
for step in check counts pairs profile; do
    scripts/perf10/collect.sh "$step" || exit 1
done
scripts/perf10/report.py "$PERF10_DIR"
```

The [measurement driver](../../scripts/perf10/benchmark.patch) changes only
the archived BENCH harness for timing. It reads four grouped user events
per thread across the original timer boundaries. The worker already
exists, so we obtain its TID on that thread and open a separate group for
it. The full interval includes the caller's evaluator creation, weight
loading when required, board synchronization and root generation inside
`startThinking`. The worker column excludes these. Both omit startup,
Move Bench, board setup before the timer, clearing, printing and teardown.
The process column includes all of them and the measurement driver itself.

The [work patch](../../scripts/perf10/work.patch) and the small revision-specific
patches only run in separate non-PGO builds. Each worker entry increments
exactly one of main, attack and defence, including a same-ply call. Counters
reset while idle and print after the wait. On each suite the caller generated
10 root lists with 1,002 moves and made and undid one move. Outside counted
nodes the worker ran 10 classical evaluations or 10 network value calls with
24 Black and 60 White accumulator updates. These are separate from the node
tables. Worker sample denominators include that worker work.

The analysis rejects a changed signature, node sum, root value or zero-based
root coordinate. All 60 diagnostic positions reconciled with the 600 paired
and 120 profiling position records. See `report.json` for all pairwise
rate and unit estimates, per-position changes and leave-one-out checks. All ten B/C
identity cases passed, including both AB signatures, six MCTS cases and
two VCN cases. All 24 depth-8 VCN rows agreed after removing time.
The C diagnostic target passed 433/433 tests with `-UNDEBUG` and the deliberate
assertion probe aborted. Three PMU checks and 20 Python tests passed.
A second clean extraction reproduced all six source trees byte for byte.
