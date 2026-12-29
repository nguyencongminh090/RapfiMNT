# PERF-12 — Test Momoku’s Mix9SVQ optimizations

**Status:** done 2026-12-27

**Class:** B. Bit-exact evaluator optimizations.

[Execution guide](../instruction/PERF-12-momoku-mix9svq.md)

## Decision

Keep the [shifted down projection](../../eval/mix9svqnnue.cpp#L869)
for non-Windows AVX2 builds without VNNI. It saved cycles in all five
network AB pairs and all five Standard MCTS pairs. Retain the existing
ray order. See [timings](#timing-method) and [tests](../../tests/mix9svq_value_tests.cpp#L230).

## Candidates

The [PERF-11 worker profile](../notes/2026-12-27-perf11-mix9svq-node-cost.md)
places 43.13% of network AB samples in the accumulator and 18.56% in
`starBlock` on AVX-512 VNNI. Test two independent Momoku methods.

1. Change the precomputed input order in `MovePlan` to visit all four
   directions at each signed distance. Consecutive 3×3 scatters should
   overlap less often. Preserve the clipped set of inputs and the existing
   output order, group sums, versions and constant-time undo.
2. On non-VNNI AVX2, try Momoku's shift by 64 in the signed down
   projection. A single unsigned dot product handles the common range.
   Correct exceptional packets exactly. This could reduce multiplications
   compared with splitting each signed byte into a low part and a sign bit.

## Comparison with Momoku

The reference is [Momoku at ec762459](https://github.com/mglyn/momoku/tree/ec762459468a8b76e6039a806317c781e4e791c3).
Both experiments adapt algorithms to Rapfi's existing layout. Neither
imports source files, changes the network format or depends on Momoku at runtime.

| Momoku method | Rapfi decision |
|---|---|
| Interleave the four rays in [`Accumulator::move`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/nnue/nnue_accumulator.cpp#L138-L172) | Try the same order once at plan construction. Rapfi already coalesces the center update and groups the convolution outputs. |
| Shift signed bytes and correct exceptional packets in [the AVX2 backend](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/nnue/backends/backend_avx2.cpp#L605-L699) | Try the 64-byte down projection on AVX2 without VNNI outside Windows. Keep the existing Windows specialization and VNNI dispatch. |
| Batch four value quadrants | [EVAL-06](EVAL-06-mix9svq-quad-batch.md) already tried this. The faster isolated kernel gave mixed search timings. |
| Skip classical value updates during neural search | [Rapfi's AB evaluator](../../eval/eval.cpp) still uses both current and previous classical values to decide whether to call the network. [PERF-07](PERF-07-board-move-unroll-and-mcts-path.md) already skips this work for MCTS. |
| Stop picking moves at the move-count limit and answer a forced five directly | [PERF-05](PERF-05-ab-hotpath-lmp-atomic-qvcf.md) and [`vcfdefend`](../../search/ab/search.cpp) already cover these cases. |

### Overlap check

For each of the 225 possible centers on a 15×15 board, clip all rays to
the board and omit the center. Two consecutive input cells share a
convolution output if both absolute coordinate differences are at most
two. There are 6,295 adjacent pairs within plans. The original order gives
5,707 overlapping pairs, the interleaved order 2,669. These reproduce
[Momoku's counts](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/docs/NNUE.md#L130).
The count describes geometry. It does not measure pipeline stalls.

### Exact AVX2 arithmetic

For a signed byte `x`, feed `(x + 64) & 127` into the unsigned dot product.
Subtract `64 * sum(weights)` from each row's original bias at load time.
For `x` in [−64, 63] this suffices. For `x ≥ 64` restore `128 * weight`,
and for `x < −64` subtract it. Rapfi's adaptation records a bit per
exceptional byte, visits each affected four-byte packet once and derives
the signs from the original bytes. Sixteen packets of two contributions
per lane give a worst-case magnitude of 4,096 before scaling. This fits
in int16. The final multiply-add produces int32 before activation.

## Tests specified before implementation

| Function | Cases |
|---|---|
| `MovePlan::MovePlan` and the test view of the rays | Check the order against Momoku at the center, corners and edges. Check clipping and unique coverage for every square and supported size, including a 1×1 board. |
| `Accumulator::move` | Compare both perspectives to the existing independent oracle on overlapping rays, including wraparound, a multi-ply flush, undo and a sibling. Recheck dense and VQ mappings, values and policies. |
| `preprocessStarBlock`, `MixWeightLoader::preprocess` and `foldInputShift` | Check down bias against raw row sums, including negative and positive weights. Exercise shifted biases crossing both int32 limits with a representable final result. Keep VNNI and fallback expectations separate. |
| `starBlock`, `starBlockImpl` and signed down projection | Force −128, −65, −64, −1, 0, 63, 64 and 127. Exercise clean, single exceptional packet at every offset, mixed signs and all exceptional packets. Compare every output to the unfused scalar reference with extreme weights. |

## Acceptance

Require live assertions, sanitizer coverage, identical fixed-work search
results and no change to weight or board formats. Compare fresh PGO builds
in alternating order for five pairs of network AB and Standard MCTS on
the affected target. Record a classical control. Keep a change only with
a repeatable cycle reduction on at least one network workload and no
repeatable material regression elsewhere. If the gain is uncertain, keep
the experiment reproducible outside the shipping path.

## Verification

The baseline is the working tree at `d0bb6a0` with its pending engine
changes. The SHA-256 of the sorted engine input manifest was
`12738a084220fba9b23a4b6da581999c060f3fa40228c6b11b1e3826b166419f`.
The local copy, logs and per-run event counts are in `build/perf12/`.

| Independent patch | AVX-512 VNNI | AVX2 | AVX2 with ASan and leak detection |
|---|---:|---:|---:|
| Interleaved rays | 516/516 | 502/502 | 502/502 |
| Shifted down projection | 520/520 | 506/506 | 506/506 |

All six test targets used `-UNDEBUG` and aborted as expected with
`--check-asserts-live`. With the original traversal the plan test failed.
With the original AVX2 loader the bias test failed. Disabling the
correction in a separate build passed the in-range case and failed the
single exceptional byte case. The tests center the outputs away from
saturation so an incorrect adjustment remains visible.

All three release comparisons matched all ten `engine_bench.py verify`
cases. Built-in BENCH returned 13,847,260 nodes and `faff749a`, network
BENCH 3,640,842 and `d0c6a886`. All six MCTS and two VCN cases matched.
The VNNI `starBlock` disassembly was identical before and after factoring
the bias calculation. The AVX2 release contains the separate correction
routine and a conditional call from `starBlock`.

The two baselines and three candidates also agreed on the selected move
and Black-perspective score for all 144 [PERF-11 openings](../../scripts/perf11/positions.py).
This check used a 4,096-node limit per opening with one thread, 16 MiB
and one process per rule. No playing-strength comparison was needed
because all search results agreed.

| Build | AVX-512 VNNI SHA-256 prefix | AVX2 SHA-256 prefix |
|---|---|---|
| Baseline | `3c9d02c37878` | `64bc94d642a6` |
| Interleaved rays | `b7619fe0ded8` | Unit tests only |
| Shifted down projection | `bb0459a3fcd1` | `969061a5cbbc` |

### Timing method

Clang 21.1.8 with ThinLTO and fresh PGO training on the built-in and
network configs. Intel i7-1165G7, logical CPU 2, power limits 24/51/105 W.
Five pairs per workload, alternating which binary ran first. One engine
at a time, no concurrent build. MCTS used Standard, 250,000 nodes, one
thread, edge mass 0.99 and an explicit 256 MiB memory limit. The AB
counts cover the whole process including startup and Move Bench.
All 60 trials ran without counter multiplexing. Every timed AB signature
matched and all timed MCTS outputs agreed within each comparison after
masking timing and speed. This was a shared desktop. The median idle
fraction of logical CPU 6, the sibling of CPU 2, was 94.39% for the ray
comparison and 93.97% for the projection comparison.

Changes are percentages from the ratio of medians. Brackets show the
minimum and maximum paired percentage changes. A range containing
zero means the change was not shown.

### Interleaved rays on AVX-512 VNNI

| Workload | Billion cycles | Cycles % [range] | Instructions % [range] | Branch misses % [range] |
|---|---:|---:|---:|---:|
| Network AB | 29.111 → 28.974 | −0.47 [−2.37, +0.07] | +0.0008 [+0.0007, +0.0008] | −0.37 [−0.94, +0.23] |
| Standard MCTS | 6.558 → 6.587 | +0.44 [−2.90, +1.95] | +0.0011 [+0.0011, +0.0012] | +0.39 [−0.88, +0.84] |
| Classical AB | 24.908 → 24.813 | −0.38 [−0.89, +0.85] | within ±0.0001 | +0.12 [−0.08, +0.29] |

All three workloads used fewer cycles in three of five pairs. A speedup
was not shown. Keep the original traversal. The [replay patch](../../tests/experiments/perf12-rays.patch)
includes the test hook, exhaustive order test and loop change.

### Shifted down projection on AVX2

The network training profile recorded 11,205,533 calls to `starBlock`.
Only 1,546,156 called `correctShiftedDown`, leaving 86.20% on the fast
path. The correction loop entered 1,546,156 times and repeated 2,012,055
times. It handled 3,558,211 of 179,288,528 four-byte packets (1.98%).
These are execution counts from the instrumented build. The timings use
the separately compiled profile-guided release.

| Workload | Billion cycles | Cycles % [range] | Instructions % [range] | Branch misses % [range] |
|---|---:|---:|---:|---:|
| Network AB | 44.379 → 42.523 | −4.18 [−4.90, −2.61] | −5.14 [−5.14, −5.14] | +1.09 [+0.68, +1.51] |
| Standard MCTS | 9.353 → 9.084 | −2.88 [−4.95, −1.67] | −4.21 [−4.21, −4.21] | +1.60 [+0.29, +2.01] |
| Classical AB | 35.201 → 35.164 | −0.11 [−1.48, +0.20] | within ±0.0001 | −0.44 [−0.52, −0.33] |

The AVX2 release retired fewer instructions on both network workloads,
with a small increase in branch misses. The classical control showed no
repeatable cycle change. These estimates apply to this CPU, compiler and
single-thread workloads. Windows, other CPUs, multithreaded speed and
playing strength were not measured.
