# PERF-11 — Cost of mix9svq updates and group lookups

27 December 2026 · Single-worker network alpha-beta · Freestyle, Standard and Renju

**Keep the existing evaluator.** Pair saved cycles in all five BENCH pairs
but only two of five book pairs. Wide cost more in all five book pairs and
all five classical controls. Cache removed all nine temporary copies but
lost two BENCH pairs. No patch met the [acceptance rule](../todo/PERF-11-mix9svq-node-cost.md#acceptance).
With neither accumulator variant qualifying, there was no combined build.
The tests and replay tools remain available. These measurements address
cost at fixed search output on one machine. They say nothing about Elo.

## Worker cycles per node

Each row compares a patch to its own five runs of the frozen engine.
The change is the ratio of medians minus one. Negative means cheaper.
Brackets give the full range across the five pairs. Both sets require
five reductions out of five. See [how to read the timings](#how-to-read-the-timings).

| Patch | Set | Cycles/node | Δ % [paired range] | Pairs lower | Median position % |
|---|---|---:|---:|---:|---:|
| Pair | BENCH | 7,712.5 → 7,630.0 | −1.07 [−1.98, −0.62] | 5/5 | −2.07 |
| Pair | Book | 8,191.8 → 8,166.0 | −0.31 [−4.51, +5.10] | 2/5 | +0.42 |
| Wide | BENCH | 7,532.9 → 7,544.1 | +0.15 [−1.73, +2.30] | 3/5 | +0.18 |
| Wide | Book | 8,060.9 → 8,135.5 | +0.93 [+0.44, +1.59] | 0/5 | +0.89 |
| Cache | BENCH | 7,502.1 → 7,433.0 | −0.92 [−4.41, +0.30] | 3/5 | −0.40 |
| Cache | Book | 7,909.2 → 7,902.1 | −0.09 [−2.28, +1.28] | 4/5 | −0.51 |

Pair's BENCH improvement did not carry over to the book. The typical book
position cost 0.42% more and the total changed sign across pairs. Wide's
book regression was repeatable. A search gain for Cache was **not shown**
on either set, including the set with the lower cache hit rate.

## What the release actually does

The first two network BENCH profiles of the frozen engine retained 91,819
and 94,147 user-cycle samples. The [reader](../../scripts/perf11/worker_samples.py)
selects the worker TID inside each search interval. It counts only the
instruction at the sample IP. Offsets below are hexadecimal, relative to the
named function, with an exclusive upper bound. They apply to this particular
binary. Sampling skid makes small differences approximate.

| Leaf or region | Offsets | Samples | % worker |
|---|---|---:|---:|
| VQ move, shape lookup, prefetch and off-centre map update | 109–368, 6e0–730 | 25,413 | 13.67 |
| VQ move, convolution scatter | 533–68f, 730–885 | 11,973 | 6.44 |
| VQ move, output update and pooling by group | 8ef–a71 | 36,819 | 19.80 |
| VQ move, global reduction | a76–b87 | 759 | 0.41 |
| VQ move, remaining samples | | 5,251 | 2.82 |
| Value, nine group lookups and call sites | 88–5ba | 584 | 0.31 |
| Value, pooling and four quadrant call sites | 5ba–6bc | 129 | 0.07 |
| Value, final linear layers and return | 6bc–bc0 | 4,066 | 2.19 |
| Value, remaining samples | | 264 | 0.14 |
| Shared value starBlock leaf | whole symbol | 34,512 | 18.56 |

The VQ move symbol accounts for 43.13% of the worker samples. The value
symbol and its dedicated starBlock together account for 21.27%. The
starBlock leaf serves both groups and quadrants. Shared copies, unresolved
leaves and other work stay outside these estimates. The two move intervals
with interleaved arithmetic and address setup stay in the remainder.

One extra baseline pass collected short DWARF call chains. Of 17,133 worker
samples inside starBlock, 12,084 (70.53%) returned to the nine group sites
and 5,049 (29.47%) to the four quadrants. All immediate callers resolved to
one of those sites. This pass only separates callers. It does not contribute
to the percentages above or the timing pairs. The cache experiment targets
the input comparison and copy, which occupy a fraction of the 0.31% lookup
region. Both paths still run starBlock on every group miss.

| Count on the search worker | BENCH, depth 19 | Book, depth 16 |
|---|---:|---:|
| Physical updates | 2,510,856 | 5,738,492 |
| Outputs per update | 112.56 | 113.11 |
| Empty groups | 26.26% | 17.22% |
| Groups with one output | 0.44% | 0.30% |
| Odd group length including one | 44.75% | 50.58% |
| Value calls | 973,333 | 2,324,042 |
| Hits out of nine lookups per value | 1,447,796 (16.53%) | 1,574,297 (7.53%) |

The [diagnostic build](../../scripts/perf11/work.patch) records every physical
forward update, a histogram of all nine group lengths on each update, every
value call and every group hit. Counts include worker setup outside counted
nodes. They exclude the caller and are never collected during timed runs.

## Implementations

The baseline pool loop at `0x169670–0x1696e4` follows a single chain of
indices from the output plan to the version row and then to the convolution
map. It does one output per iteration. Two `vpmovsxwd` instructions widen
the signed differences into two running `vpaddd` sums.

* [Pair](../../scripts/perf11/pair.patch) reads both old row indices before
  overwriting either, with independent sums for alternating outputs. Only
  the first sum starts at the parent. Clang emits four vector additions
  into separate registers. The inner loop at `0x1698f0–0x1699e6` has five
  general-purpose register reloads from the stack and no vector spills.
  The compiler also emits a general loop for the zero or one leftover output.
* [Wide](../../scripts/perf11/wide.patch) pairs differences for matching
  channels using two word unpacks. Signed products by one widen to 32 bits
  before addition. Thus a pair of −32,500 deltas contributes −65,000.
  Two permutations restore channel order once per group. A single conditional
  handles a leftover output. The non-VNNI version uses multiply-add and
  separate addition. The PGO loop at `0x1699f0–0x169ac8` has two
  `vpunpck` and two `vpdpwssd` instructions. Seven integer reloads remain
  inside the loop. There are no vector spills.
* [Cache](../../scripts/perf11/cache.patch) checks the bucket before comparing
  all 64 quantized bytes as sixteen dwords. The first baseline lookup stores
  a vector to the stack at `0x166cfc`, loads it at `0x166d09` for comparison,
  then loads it again at `0x166d1e` to fill the cache on a miss. Passing the
  cached address alone still left the temporary in the diagnostic assembly.
  An explicit vector comparison removes the stack traffic at all nine sites.
  The first comparison at `0x166d01` uses the result of `vpermd` directly.
  A miss stores once at `0x166d0e` and passes the aligned slot to starBlock.
  The PGO value function shrank from 3,008 to 2,784 bytes.

Both pooling variants leave scatter, border geometry, the version index and
constant-time undo intact. The cache variant preserves the fallback, the
bucket lifetime and the single slot per group per perspective.

## How to read the timings

One session, one engine at a time, always on CPU 2. Each patch gets its
own five pairs against the same frozen binary for each workload. The
baseline runs first in pairs 1, 3 and 5. We record user cycles,
instructions and branch misses. The [worker window](../../scripts/perf10/window.h)
starts after `clear(true)` and ends when the search finishes. The same
network BENCH invocation also supplies whole-process counters, including
initialization and Move Bench. The book run counts the search worker only.
The process controls use the Standard 250k-node single-thread MCTS search
and classical BENCH.

For a worker run, divide summed counts by summed nodes. The reported change
is 100 × (median candidate / median base − 1). Brackets show the minimum
and maximum of the five individual paired percentage changes. Negative
means cheaper. A range touching or crossing zero means **not shown**.
Each position gets the median of its five paired cycle changes. Their
unweighted median shows how the typical position compares with the total.

The [paired counts](2026-12-27-perf11-runs.csv) include the raw totals
for every trial, with the rule and nodes blank for process counters.
The [position results](2026-12-27-perf11-positions.csv) contain moves,
root value, zero-based best move, work counts, all five cycle pairs,
median instruction and branch miss counts, and the paired percentage per
position. Pair numbers in both files are one-based. The
[report](../../scripts/perf11/report.py) reconciles the inputs with the
frozen order and the diagnostic results before computing any comparison.

### Individual search runs

Worker cycles per node, base / patch in each column, independent of run order.

| Patch | Set | Pair 1 | Pair 2 | Pair 3 | Pair 4 | Pair 5 |
|---|---|---:|---:|---:|---:|---:|
| Pair | BENCH | 7706.9 / 7659.4 | 7712.5 / 7578.6 | 7764.8 / 7676.7 | 7703.8 / 7630.0 | 7726.1 / 7573.4 |
| Pair | Book | 8297.2 / 8166.0 | 8191.8 / 8219.8 | 8434.7 / 8054.4 | 7836.4 / 8137.5 | 7928.9 / 8333.0 |
| Wide | BENCH | 7688.2 / 7555.5 | 7576.0 / 7544.1 | 7532.9 / 7482.5 | 7426.1 / 7528.7 | 7419.2 / 7589.6 |
| Wide | Book | 8007.2 / 8087.9 | 8106.5 / 8212.8 | 8193.8 / 8287.0 | 8007.8 / 8135.5 | 8060.9 / 8096.1 |
| Cache | BENCH | 7502.1 / 7433.0 | 7509.7 / 7469.4 | 7656.3 / 7318.5 | 7426.5 / 7438.4 | 7405.5 / 7427.9 |
| Cache | Book | 7909.2 / 7905.3 | 7889.2 / 7844.2 | 7828.0 / 7928.1 | 8062.3 / 7878.6 | 8002.9 / 7902.1 |

### Worker instructions and branch misses

Both pooling variants reduced branch misses despite retiring more
instructions. Wide reduced the instruction overhead compared with Pair,
but the extra permutations and integer reloads remained. These event
counts cannot isolate the cost of an individual instruction.

| Patch | Set | Instructions/node | Δ % [paired range] | Branch misses/node | Δ % [paired range] |
|---|---|---:|---:|---:|---:|
| Pair | BENCH | 11,953 → 12,124 | +1.43 [+1.43, +1.43] | 18.436 → 16.419 | −10.94 [−11.42, −10.79] |
| Pair | Book | 12,891 → 13,075 | +1.43 [+1.43, +1.43] | 18.556 → 15.762 | −15.05 [−16.02, −12.42] |
| Wide | BENCH | 11,953 → 11,984 | +0.26 [+0.26, +0.26] | 18.336 → 16.440 | −10.34 [−10.77, −9.85] |
| Wide | Book | 12,891 → 12,925 | +0.26 [+0.26, +0.26] | 18.491 → 15.808 | −14.51 [−14.65, −14.24] |
| Cache | BENCH | 11,953 → 11,944 | −0.07 [−0.07, −0.07] | 18.317 → 18.259 | −0.32 [−2.13, −0.12] |
| Cache | Book | 12,891 → 12,881 | −0.08 [−0.08, −0.08] | 18.295 → 18.225 | −0.38 [−0.98, +0.07] |

### Per-rule totals

Medians are taken separately for each rule. Their sum can differ from the
median of the full run. Standard on the book cost more with Wide in all
five pairs. Cache saved cycles on the four Freestyle BENCH positions in
all five pairs. Neither result extends to a win on the two complete sets.

| Patch | Set | Rule | Nodes | Billion cycles | Δ % [paired range] | Median position % |
|---|---|---:|---:|---:|---:|---:|
| Pair | BENCH | Freestyle | 1,789,089 | 13.182 → 13.079 | −0.78 [−1.89, +1.46] | −0.78 |
| Pair | BENCH | Standard | 927,194 | 8.304 → 8.083 | −2.65 [−4.27, +0.20] | −2.20 |
| Pair | BENCH | Renju | 924,559 | 6.632 → 6.485 | −2.22 [−2.96, +1.49] | −2.12 |
| Pair | Book | Freestyle | 2,095,966 | 16.814 → 16.901 | +0.52 [−6.07, +11.51] | +0.27 |
| Pair | Book | Standard | 2,632,557 | 21.929 → 21.922 | −0.03 [−4.99, +4.37] | +0.85 |
| Pair | Book | Renju | 3,093,767 | 25.247 → 25.140 | −0.42 [−4.35, +2.96] | −0.80 |
| Wide | BENCH | Freestyle | 1,789,089 | 12.817 → 12.933 | +0.90 [−1.12, +3.21] | +0.18 |
| Wide | BENCH | Standard | 927,194 | 8.170 → 7.989 | −2.22 [−5.67, +2.70] | −2.17 |
| Wide | BENCH | Renju | 924,559 | 6.370 → 6.473 | +1.62 [−0.57, +4.88] | +1.77 |
| Wide | Book | Freestyle | 2,095,966 | 16.542 → 16.657 | +0.69 [−4.16, +1.13] | +0.32 |
| Wide | Book | Standard | 2,632,557 | 21.473 → 21.793 | +1.49 [+0.69, +1.95] | +0.91 |
| Wide | Book | Renju | 3,093,767 | 24.758 → 25.277 | +2.10 [−0.24, +4.19] | +1.16 |
| Cache | BENCH | Freestyle | 1,789,089 | 12.934 → 12.658 | −2.14 [−4.32, −0.30] | −0.40 |
| Cache | BENCH | Standard | 927,194 | 8.044 → 7.991 | −0.67 [−5.66, +2.88] | −0.76 |
| Cache | BENCH | Renju | 924,559 | 6.314 → 6.354 | +0.62 [−2.97, +2.73] | +0.42 |
| Cache | Book | Freestyle | 2,095,966 | 16.258 → 16.075 | −1.13 [−1.92, +0.07] | −0.65 |
| Cache | Book | Standard | 2,632,557 | 21.177 → 21.059 | −0.56 [−1.70, +1.02] | −0.62 |
| Cache | Book | Renju | 3,093,767 | 24.645 → 24.596 | −0.20 [−2.99, +2.46] | −0.05 |

### Dependence on a single position

For each comparison the table omits the position with the largest absolute
median paired difference in total cycles. Checking every other single
omission also left just one change to the all-five decision. Dropping
Standard BENCH 7 (`b3k10g2f6`, 737,526 nodes) would put all five Cache
pairs below zero. On that position alone Cache rose 3.39% and 1.48% in
pairs four and five. All ten positions count toward the decision. No
single book position changed a conclusion.

| Patch | Set | ID | Paired Δ % at ID | Δ % without ID [range] |
|---|---|---:|---:|---:|
| Pair | BENCH | 7 | −2.20 | −1.27 [−2.06, −0.07] |
| Pair | Book | stc-renju-0005-dadian-5ply | −5.71 | −0.27 [−4.47, +5.03] |
| Wide | BENCH | 7 | −2.17 | +0.99 [−0.05, +2.07] |
| Wide | Book | stc-standard-0023-opengen-4ply | +7.68 | +0.86 [+0.48, +1.49] |
| Cache | BENCH | 7 | −1.66 | −0.99 [−4.20, −0.07] |
| Cache | Book | stc-renju-0023-opengen-8ply | +3.04 | −0.11 [−2.21, +1.25] |

### Whole-process controls

The network AB process confirms Pair's BENCH gain. None of the MCTS
cycle changes was shown. The classical control got slower with Wide and
faster with Cache. It does not execute these neural kernels. The counters
therefore support a build-level difference in these runs, without identifying
a cause. Wide also fails the control requirement.

| Patch | Process | Billion cycles | Cycles Δ % [range] | Instructions Δ % [range] | Branch misses Δ % [range] |
|---|---|---:|---:|---:|---:|
| Pair | Network AB | 30.282 → 29.914 | −1.21 [−1.97, −0.56] | +1.25 [+1.25, +1.25] | −10.41 [−10.67, −10.25] |
| Pair | MCTS 1T | 6.690 → 6.742 | +0.78 [−2.01, +2.73] | +1.26 [+1.26, +1.26] | −12.42 [−13.18, −11.43] |
| Pair | Classical AB | 25.778 → 25.728 | −0.20 [−2.48, +1.66] | +0.05 [+0.05, +0.05] | +0.02 [−0.12, +0.13] |
| Wide | Network AB | 29.632 → 29.656 | +0.08 [−1.83, +1.94] | +0.23 [+0.23, +0.23] | −9.71 [−10.40, −9.45] |
| Wide | MCTS 1T | 6.646 → 6.616 | −0.46 [−0.99, +0.43] | +0.16 [+0.16, +0.16] | −13.52 [−14.56, −13.33] |
| Wide | Classical AB | 25.048 → 25.238 | +0.76 [+0.29, +1.48] | within ±0.000002 | +0.21 [−0.03, +0.51] |
| Cache | Network AB | 29.480 → 29.222 | −0.87 [−4.66, +0.44] | −0.06 [−0.06, −0.06] | −0.12 [−1.84, +0.12] |
| Cache | MCTS 1T | 6.534 → 6.601 | +1.02 [−0.74, +1.97] | −0.05 [−0.05, −0.04] | +0.15 [−0.89, +0.42] |
| Cache | Classical AB | 25.439 → 24.854 | −2.30 [−2.89, −0.41] | within ±0.000002 | +0.03 [−0.48, +0.03] |

The timing session ran from 19:58:37 to 20:18:22 local time. No concurrent
build or second engine was running. This was a shared desktop with normal
background activity. In the 118 complete ten-second intervals, CPU 6
(the SMT sibling of CPU 2) was 89.2% idle at the median, ranging from
68.3% to 98.2%. Power limits stayed the same. The spread in baseline
cycles and the classical controls make small point estimates uncertain.
All pairs are included.

### Estimated cost per operation

Multiply median BENCH worker cycles by each leaf's share of worker
samples and divide by physical updates or value calls. The head includes
the shared starBlock. Each comparison scales the same two baseline
profiles by its own measured baseline cycles. The estimates inherit
sampling and timing noise. Pair's estimate even moves on the unchanged
head, and Cache's moves on the unchanged accumulator. Only full-search
pairs enter the decision.

| Patch | Worker samples | Move % | Cycles/update | Head % | Cycles/value |
|---|---|---:|---:|---:|---:|
| Pair base | 185,966 | 43.13 | 4,824 | 21.27 | 6,136 |
| Pair | 188,617 | 43.16 | 4,775 | 20.89 | 5,963 |
| Wide base | 185,966 | 43.13 | 4,712 | 21.27 | 5,993 |
| Wide | 187,713 | 43.09 | 4,714 | 21.17 | 5,973 |
| Cache base | 185,966 | 43.13 | 4,692 | 21.27 | 5,969 |
| Cache | 186,559 | 43.09 | 4,644 | 21.10 | 5,866 |

## Correctness checks

Each release matched the frozen engine on all ten
[`engine_bench.py verify`](../../scripts/engine_bench.py) cases. Classical
BENCH produced 13,847,260 nodes and `faff749a`, network BENCH 3,640,842
and `d0c6a886`. The six single-thread MCTS cases and both VCN cases also
matched. The 144-position run produced 7,822,290 nodes and `aab4b3de`.
The four diagnostic builds agreed for every root, physical update count,
group length histogram, value count and hit count. All 4,620 timed network
position records matched the corresponding diagnostic root and node count.
The 30 timed MCTS outputs agreed after masking time and speed. The
process events ran without multiplexing.

| Build | PGO binary SHA-256 prefix | AVX-512 VNNI | AVX-512 without VNNI | AVX2 | ASan with VNNI |
|---|---|---:|---:|---:|---:|
| Base | `4ad6979c42a1` | 515/515 | 515/515 | 501/501 | 515/515 |
| Pair | `b51bd183aa99` | 515/515 | 515/515 | 501/501 | 515/515 |
| Wide | `ccbae08d5502` | 515/515 | 515/515 | 501/501 | 515/515 |
| Cache | `ed23049e522c` | 515/515 | 515/515 | 501/501 | 515/515 |

With the release flags, preprocessing `eval/mix9svqnnue.cpp` from the
final tree and the frozen engine produced identical output (`clang++ -E -P`).
All new evaluator hooks are guarded by `RAPFI_TESTS`.

The test driver had `-UNDEBUG` and deliberately aborted on
`--check-asserts-live` for all 16 combinations. The ASan builds completed
with leak detection enabled. The [accumulator oracle](../../tests/mix9svq_acc_tests.cpp)
checks both perspectives, VQ and dense mappings, short groups, overflow,
passes, flushes, rewinds and siblings. The [value fixture](../../tests/mix9svq_value_tests.cpp)
records the actual nine miss decisions. It checks all 64 byte offsets, two
head addresses, group outputs and float bits against an uncached scalar
head. Two isolated faulty copies skipped the last comparison byte or
skipped outputs in the pooling loop. Both triggered assertions.

A [trace build](../../scripts/perf11/trace.patch) of the VNNI tests wrote
versions, shape indices, map sums, playable convolutions, global and group
sums, group outputs, W/L/D float bits and requested policy bits at oracle
checkpoints. All four 158,302,660-byte files matched byte for byte, SHA-256
`71834d271eda063043e8a06eafc9352838d80ede92f374d7677338ae75a396d8`.
The [runner tests](../../scripts/perf11/test_positions.py) passed 16/16.

## Reproduction

The starting revision was `d0bb6a0a54cf3dcff5c9e67b22e5545b2770908c` with
the working tree as found on 27 December. This includes the pending move
scoring, history, TT, command and tuning sources. The local snapshot,
status, diff including the new C++ files, and raw logs live under
`build/perf11/` as `frozen/`, `start.txt`, `start.patch` and the labelled runs.
The starting diff has SHA-256 `b76f996df0ed12bbd4c64937154cdbe89741e856981b61590fa8da03ec727053`.
The [build script](../../scripts/perf11/build.sh) checks the full engine input
manifest, SHA-256 `aa3ee603b89e155efe7948523cbc3d8b7f06d6073bc2175e6b9ac111a166c02c`.
A second extraction reproduced all four evaluator and BENCH sources byte for byte.
Reapplying the local starting diff to a fresh Git archive also reproduced
the same engine manifest. To use that path, set
`PERF11_START_PATCH=build/perf11/start.patch` in the environment before
`prepare`. The default uses the pending sources in this checkout. Both
paths check the manifest before building.

Clang 21.1.8, preset `x64-clang-AVX512VNNI`, ThinLTO, one fresh PGO profile
per build trained on the built-in and network BENCH suites. Intel i7-1165G7,
logical CPU 2, power limits 24 W sustained, 51 W short and 105 W peak.
Network SHA-256 prefixes are `1361838432f2` for config.toml, `fe29677cb7ef`
for config_mcts.toml, `8d4f518c58f9` for the classical model, `6bc0d1b0ff8e`
for Freestyle, `84334f5db96f` for Standard and `7ab8c974c30d` / `a31f318518d3`
for Renju Black / White.

The [driver patch](../../scripts/perf11/benchmark.patch) applies only to
isolated copies. Both suites use one worker, 16 MiB TT, `SQUARE3_LINE4`
and `clear(true)` before each position. Network BENCH keeps the ten original
positions. The separate book run skips Move Bench and uses the first 48
positions of each [TEST-01 STC book](../instruction/TEST-01-opening-books.md)
in file order. The [reader](../../scripts/perf11/positions.py) checks the
three file hashes. The frozen list of 144 IDs and moves has SHA-256
`b35190564271bd8469f0e22a18f0797322b6cf4d72b78f66196c347f86c06995`.
The string `a1` denotes zero-based `(0,0)`.

Run from Rapfi/ on an idle Linux host with user-mode perf events available
and a new output directory.

```sh
export PERF11_DIR=build/perf11-repeat
export NET_DIR="$PWD/build/yixin-net"
s=scripts/perf11
python3 "$s/test_positions.py"
"$s/build.sh" prepare
"$s/build.sh" release base
"$s/build.sh" work base
"$s/collect.sh" counts base
"$s/collect.sh" profile base
"$s/collect.sh" callers base
python3 "$s/worker_samples.py" "$PERF11_DIR" base
objdump -dC -Mintel "$PERF11_DIR/base.bin" > "$PERF11_DIR/base.asm"
"$s/build.sh" release pair wide cache
"$s/build.sh" work pair wide cache
"$s/build.sh" tests base pair wide cache
ISAS=AVX512VNNI TRACE=1 "$s/build.sh" tests base pair wide cache
for step in counts check profile pairs; do
    "$s/collect.sh" "$step" pair wide cache || exit 1
done
python3 "$s/report.py" "$PERF11_DIR" pair wide cache
```

The report writes `runs.csv`, `positions.csv` and a JSON summary per patch
under `PERF11_DIR`. Raw process logs and perf counts are in `bench/raw/`.
The book, diagnostic and sampling logs are in the top level of that same
output directory. The original session also logged `mpstat -P ALL 10`
on CPU 0 to `loads.log` throughout profiling and timing.
