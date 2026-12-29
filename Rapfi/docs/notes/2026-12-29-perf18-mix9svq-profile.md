# PERF-18 — Skipping zero inputs in the Mix9SVQ value head

29 December 2026 · i7-1165G7 · Linux x86-64 · CPU 2 · Clang 21.1.8

**Reject the sparse VNNI loop.** It saved worker cycles in all five book
pairs but only two of five network BENCH pairs. Keep the current evaluator.
The [task](../todo/PERF-18-mix9svq-profile.md) requires lower cycles
throughout both paired ranges.

## What changed

[PERF-10](2026-12-27-perf10-ab-node-cost.md) found that the mix of cheap
and expensive nodes moves with search. This run freezes foreground AB after
SEARCH-22 and the PERF-17 memory changes. With no explicit cap the PERF-13
cache is available at every root. Each comparison holds the tree fixed.

- [PERF-11](2026-12-27-perf11-mix9svq-node-cost.md) rejected paired and
  wider updates and a group-cache rewrite before policy caching. Count
  only actual star calls after group hits.
- [PERF-12](../todo/PERF-12-momoku-mix9svq.md) kept a down projection
  for non-VNNI AVX2 and rejected the ray reorder. The VNNI up projections
  still consume every packet.
- [PERF-14](2026-12-28-perf14-local.md) moved the pooling loop and reduced
  misses without reliable cycle savings. Keep cycles as the decision metric.
- The mapping, network files and convolution are unchanged since
  [PERF-15](2026-12-28-perf15-shared-vq-rows.md) found too few shared VQ
  rows and [PERF-16](2026-12-28-perf16-first-write.md) lost full searches
  despite a faster first-write microbenchmark. No accumulator layout retry.

## Two profiles per workload

The [source and input hashes](2026-12-29-perf18-digests.txt) cover a private
working-tree snapshot at `1d9f311aef40c392970e9eedb3deffa07042919c`.
The engine manifest includes uncommitted sources. Each release uses the
`x64-clang-AVX512VNNI` preset, O3, ThinLTO, FP contraction off, separately
trained on built-in and network BENCH. The worker build adds PERF-11
timestamps, counters and root output. The book is the first 48 positions
per rule in fixed Freestyle, Standard, Renju order at depth 16. BENCH has
ten depth-19 positions. No random selection or opening query.

The reader conserved 112,187 and 218,778 archived PERF-16 samples before
collection. Fresh recordings use user cycles every 300,007 events with
monotonic timestamps. Split at each startThinking / waitForIdle window,
then by worker TID and process leader. Outside includes setup, move bench,
gaps and teardown. Other threads contributed zero in-window samples.

| Suite | Outside | Caller | Worker | Accumulator | Star | Other value | Policy | Policy L2 | Selection | Unassigned |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| BENCH 1 | 6,692 | 803 | 93,808 | 43.45% | 18.65% | 2.62% | 4.06% | 2.43% | 3.97% | 24.82% |
| BENCH 2 | 6,647 | 805 | 97,442 | 43.88% | 17.92% | 2.60% | 3.93% | 2.37% | 3.93% | 25.37% |
| Book 1 | 3,008 | 865 | 214,713 | 42.88% | 20.28% | 2.74% | 3.44% | 2.26% | 4.00% | 24.40% |
| Book 2 | 2,928 | 867 | 214,475 | 42.81% | 20.35% | 2.83% | 3.52% | 2.24% | 4.01% | 24.24% |

Percentages are exclusive worker leaves. Disassembly shows the call at
0x169bd7 from Mix9SVQ evaluatePolicy to the 528×64 affine at 0x16abb0.
Only Mix9SVQ was loaded. Selection includes picker and sort symbols.
Unassigned includes the rest of search, shared helpers and unresolved
inlining. See [raw counts by rule](2026-12-29-perf18-profiles.csv).

## Work and opportunity

A separate assertion-enabled build logged one worker, 16 MiB TT and
16,384 cache entries of 832 bytes at every root. The [root data](2026-12-29-perf18-roots.csv)
separate cache-eligible candidates from cells actually computed across
all policy calls.

| Work | BENCH | Book |
|---|---:|---:|
| Cache hits / probes | 105,627 / 343,687 | 343,554 / 925,237 |
| Cached / requested candidates | 13,260,284 / 43,576,055 | 36,077,737 / 98,480,991 |
| Policy cells / calls | 32,042,192 / 562,947 | 65,110,483 / 1,224,952 |
| Physical updates | 2,475,342 | 5,603,077 |
| Value calls | 983,204 | 2,330,889 |
| Group misses / quad calls | 7,392,668 / 3,932,816 | 19,393,187 / 9,323,556 |
| Zero packets / all packets | 5.922% | 6.618% |

Multiply the zero fraction by the star leaf share of **process** cycles
for BENCH and **worker** cycles for the book. This assumes free detection
and credits even fixed packing and down-projection work proportionally.
The estimate is optimistic and does not predict a speedup.

| Suite | Estimated savings, runs 1 and 2 | Median absolute A/A change | A/A range |
|---|---:|---:|---:|
| BENCH | 1.023%, 0.986% | 0.324% | −0.324% to +1.700% |
| Book | 1.342%, 1.347% | 0.486% | −0.628% to +2.268% |

Both cleared the median screen. The [five alternating A/A pairs](2026-12-29-perf18-pairs.csv)
also show why a single favorable pair would be insufficient. BENCH uses
the original process with perf stat to avoid nesting PMU groups. The book
sums worker groups and rejects multiplexing.

## Candidate and acceptance

The [experimental patch](../../scripts/perf18/sparse.patch) makes a VNNI
mask of nonzero dwords and visits the active packets in order for both
up tiles. The PGO release contains one `vptestmd` and two `tzcnt` loops.
The [test patch](../../scripts/perf18/sparse-tests.patch) counts visits
only in test builds. It first failed on the dense loop. Zero packets
contribute exactly zero to both sums, including at i32 wrap boundaries.
The existing packing, down projection and state ownership remain intact.

[Five fresh alternating pairs per workload](2026-12-29-perf18-gates.csv)
compare A (current) to B (candidate). Positive means higher cost. Each
cell gives the change in medians and the minimum and maximum within-pair
changes, all in percent. The book uses worker counters. Other rows use
whole-process counters. All reported perf groups had 100% coverage.

| Workload | Cycles | Instructions | Branches | Branch misses | Lower cycles |
|---|---:|---:|---:|---:|---:|
| Network BENCH | +0.085 [−0.283, +0.678] | +0.119 [+0.119, +0.119] | −0.504 [−0.504, −0.504] | +6.085 [+5.847, +6.267] | 2/5 |
| Book | −0.545 [−1.532, −0.088] | +0.077 [+0.077, +0.077] | −0.736 [−0.736, −0.736] | +13.234 [+13.130, +16.275] | 5/5 |
| Classical BENCH | +0.147 [−1.216, +0.815] | −0.160 [−0.160, −0.160] | −0.214 [−0.214, −0.214] | +0.345 [+0.297, +0.468] | 2/5 |
| Standard MCTS 1T | −0.546 [−1.049, +0.735] | +0.276 [+0.275, +0.276] | −0.059 [−0.060, −0.059] | +2.277 [+1.927, +2.758] | 4/5 |

The fixed workloads show fewer branches and more retired instructions on
both network searches. The same build also changed the instruction count
on classical search, which never uses this kernel. Whole-program PGO and
placement can affect those numbers. The cycle result cannot isolate the
cost of mask traversal.

The [PERF-14 placement control](2026-12-29-perf18-placement.csv) moved
only the 118-byte accumulator pooling loop nine bytes earlier in each
binary, from 0x16ab10 and 0x16a920. The padding moves behind the loop.
Both shifted pairs kept the BENCH signature. The cycle changes were
−1.02% and +0.02%, and the median branch-miss difference grew to +10.84%.
The shifted comparison also crosses zero. It cannot rescue the failed
primary gate or establish the cause of the extra misses.

## Validation and replay

- 15 PERF-18, 16 PERF-11 and 20 PERF-10 Python tests passed. The gate
  reader also reproduced the four archived PERF-16 cycle results.
- The diagnostic assertion initially failed on candidate counts. All
  785 diagnostic tests passed after counting. The candidate passed
  788 VNNI, 774 AVX2 and 788 ASan tests. All four builds used
  `-UNDEBUG` and aborted on the sentinel. Both CTest runs passed 7/7.
  The first AVX2 fixture faulted on an unaligned load. It now gives
  the existing grouped AVX2 check aligned input and exercises the
  unaligned packet load only on VNNI. Candidate CTest used the matching
  candidate PGO executable for protocol tests.
- Both comparisons against the unmodified release passed 10/10 identity
  cases and all 24 depth-8 VCN rows excluding time. BENCH signatures
  were `13849671 / b3f429d2` classical and `3678521 / 6c2f3346` network.
  The book returned `7866727 / bb5a3c68`. All 154 roots agreed on nodes,
  value and first move. All timed MCTS outputs matched after masking time.
  No playing-strength or other hardware claim.

From Rapfi/ on an idle host with the same local networks and opening books,
choose a fresh directory. The red step expects an assertion failure.
Run the experiment steps only to reproduce this candidate. The reused
PERF-16 driver writes its original labels under a separate gates directory.

```bash
set -e
export PERF18_DIR="$PWD/build/perf18-replay" CPU=2
s=scripts/perf18
python3 "$s/test_analysis.py"
python3 scripts/perf10/test_analysis.py
python3 scripts/perf11/test_positions.py
for t in prepare worker base tests; do "$s/build.sh" "$t"; done
for t in counts verify profile pairs; do "$s/collect.sh" "$t"; done
python3 "$s/report.py" "$PERF18_DIR"
for t in red prepare test avx2 asan candidate other verify time; do
    "$s/experiment.sh" "$t"
done
python3 "$s/gates.py" "$PERF18_DIR"
# Only for byte-identical releases after checking the disassembly
"$s/placement.sh"
```
