# EVAL-06 — Batch four mix9svq value quadrants

**Status:** done 2026-12-26 · prototype rejected

**Class:** B (bit-exact evaluator optimization)

**Suggested Codex effort** · XHigh

[Execution guide](../instruction/EVAL-06-mix9svq-quad-batch.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Decision

Keep the four existing calls. Batching reduced isolated kernel cycles by
7.63%. Both network workloads had pairs with higher and lower cycle counts.
The [prototype, regression tests and comparison driver](../../tests/experiments/eval06-quad.patch)
are archived together for replay. The shipping evaluator is unchanged.

## Original proposal

Use [PERF-10](PERF-10-ab-node-cost.md) to decide whether the value head
warrants another optimization. If it does, measure the share of its cost
in the four unconditional `value_quad` calls and test one AVX-512 batch
of four quadrants within a single position. Shared weights may reduce
repeated loads or expose more independent work. Multiply throughput may
already limit the kernel.

If the profile warrants a prototype, adapt the `starBlock4` implementation
from [Momoku PR 143](https://github.com/mglyn/momoku/pull/143) to Rapfi’s existing
`StarBlockWeight` and SIMD helpers. Limit the port to the `value_quad` call site.
[EVAL-04](EVAL-04-mix9svq-starblock-avx512-and-caching.md) already tested
quad caching, sparsity and fusion. Keep the current group cache, network
format and fallback implementations.

## Tests to write before implementation

| Function or proposed helper | Test cases |
|---|---|
| `starBlockQuad` | `starBlockQuad_distinctInputs_preservesLaneOrder`, `starBlockQuad_seededWeights_matchesFourScalarCalls`, `starBlockQuad_extremeBiasAndSigns_matchesScalar`, `starBlockQuad_preprocessedWeights_matchesFourExistingCalls` |
| `Accumulator::evaluateValue` | `evaluateValue_oneChangedGroup_matchesUnbatchedHead`, `evaluateValue_bucketChangeAndUndo_matchesFreshEvaluation` |
| Dispatch | `evaluateValue_withoutAvx512_usesExistingPath`, `evaluateValue_vnniAndNonVnni_agreeBitwise` |

## Completion criteria

- Document the measured opportunity. Close with the profile if the
  potential savings are too small to justify a prototype.
- If prototyped, require bitwise parity for every lane and final value,
  live-assert tests on optimized and fallback builds and all ten identity
  checks against the same starting revision.
- Report paired whole-engine cycles for network AB, MCTS and a classical
  control. Retain the batch only with a repeatable benefit and no material
  regression. Document a negative or uncertain result and keep the old path.

## Experiment

PERF-10 is still open. Its C build (PERF-09) spent about 5% of process
cycles in the quadrant calls. A 10% kernel improvement could save about
0.5% overall, enough to try a prototype. The acceptance rule set before
the experiment required fewer cycles in all five pairs on at least one
network workload and no material regression elsewhere. The classical
control checks for variation outside the network code.

### Opportunity

Two runs per row on the i7-1165G7, CPU 2. Clang 21.1.8,
`x64-clang-AVX512VNNI` with PGO and LTO. C is the saved PERF-09
binary (`e70229441740`). The new baseline is the working tree at
`d0bb6a0` including the pending changes through CMD-04, built separately
(`cf64f8181ff0`). Both network BENCH runs on each binary gave
`3640842 / d0c6a886`.

| Build and workload | Head / process | Quadrants / head | Quadrants / process | Quadrant samples / process samples |
|---|---:|---:|---:|---:|
| C, network AB | 19.44%, 19.32% | 26.33%, 25.26% | 5.12%, 4.88% | 3422/66853, 3292/67431 |
| Baseline, network AB | 19.78%, 19.75% | 26.40%, 26.19% | 5.22%, 5.17% | 3442/65933, 3373/65207 |
| Baseline, Standard MCTS 1T | 14.04%, 13.70% | 24.23%, 23.34% | 3.40%, 3.20% | 504/14818, 476/14885 |

We used `taskset -c 2 perf record -e cycles:u -c 450017 --user-callchains
--call-graph dwarf,512` with the harness's `mix` and `mcts1t` inputs.
In `perf script -F tid,ip,sym,symoff`, we counted leaf samples in
`mix9svq::Accumulator::evaluateValue` and `mix9svq::starBlock` for the
head. We counted only the latter with immediate caller offsets `+0x682`,
`+0x695`, `+0x6a8` or `+0x6bb` for quadrants. In both binaries,
`objdump -dC` confirmed these were the last four of thirteen calls. Up to two
samples per run lacked a resolved caller. All head samples were on the
worker. Restricting the denominator to that thread gave 5.66% and 5.58%
for baseline AB. This is an estimate from samples. The process includes
Move Bench and startup, and the worker can also do setup. PERF-10's
separate search interval and historical decomposition remain open.

### Prototype and correctness

We adapted `starBlock4` and `accumTile4U7` from Momoku
`ec762459468a8b76e6039a806317c781e4e791c3`,
`src/nnue/backends/backend_avx512.cpp`, into `starBlockQuad` in
`eval/mix9svqnnue.cpp`. Only the four pooled inputs change path. Each
64-row tile shares four weight vectors across sixteen accumulators per
input packet. The kernel pairs the two up projections per tile to shorten
the lifetime of the first result. Rapfi already permutes the up rows and biases.
The batch restores byte order after packing the two halves of the pair
products and after the down projection. VNNI flips the sign bit once per vector to
use the folded bias. Plain AVX-512 uses Rapfi's signed dot product.
AVX2 disassembly showed four calls to the existing kernel, the last a
tail jump. The nine cached groups, policy, loader and network files are
unchanged.

Momoku's `tests/nnue_simd_tests.cpp::verifyEval` inspired the bitwise
score comparison. The new cases in `tests/mix9svq_value_tests.cpp`
first failed to link without the two new functions. The scalar oracle
then passed against four original calls. It checks all 256 output bytes,
including single active lanes at columns 0, 31, 32 and 63, saturation,
negative pair products and seeded inputs. A second scalar oracle computes
the pooled head and all three final scores from the raw weights and
accumulator sums. A move at (0,0) on a 21×21 fixture changes just the
top-left group. Each head has a single bucket. Switching heads tests
the bucket key with unchanged inputs. Undo also matches a fresh accumulator.

| Test build | C++ tests passed | Deliberately false assert |
|---|---:|---:|
| AVX-512 VNNI | 503/503 | exit 134 |
| AVX-512 without VNNI | 503/503 | exit 134 |
| AVX2 | 489/489 | exit 134 |

All three used `-UNDEBUG`. The two dispatch checks run across builds.
The standalone trace compares each lane with its original call, then
writes 65,536 quadrant bytes and 480 floats from 32 seeded fixtures.
The 67,456 bytes matched across all three builds and the original
unbatched head (SHA-256 prefix `9d39d6c61a35`).

### Code generation and isolated cost

The first PGO binary (`5f32f5777186`) passed all ten comparisons. Clang
inlined the batch and delayed packing, with 40 ZMM stores to the stack
between the up projections and packing. We marked only the AVX-512 batch
`NO_INLINE`, repeated training with fresh profiles and rebuilt the release
in a new directory. This reduced intermediate stack stores to 22, in
addition to the four packed vectors for the down projection. The standalone
loop had only those four. In the final release the five loops each run 16
times, with four weight loads and 16 `vpdpbusd` per iteration. That leaves
1,280 vector dot-product instructions per position, as in four calls.
Four `vpermq` and four `vpermd` restore the two byte orders. Clang also
inlined the remaining group calls differently. The combined sizes of the value routine and its
star block symbol grew from 4,548 to 15,245 bytes (`nm -SC`).

The standalone Clang `-O3` loop ran 1,048,576 groups of four seeded
inputs per process, one shared preprocessed weight block, seven alternating
pairs. Each run had the same checksum. Median cycles per four outputs
fell from 1,479.79 to 1,366.93, **−7.63% [−8.80, −6.68]**. Instructions
fell 0.243% [−0.243, −0.243] and branch misses fell 58.09%
[−68.53, −11.55] from 0.108 to 0.045 per group. Even if the isolated
improvement transferred fully at the measured AB share, it would save
about 0.4% of process cycles.

### Whole engine

Baseline `cf64f8181ff0` and final candidate `715f5b6aa21e` are SHA-256
prefixes. Both trained on built-in and network BENCH. The candidate
matched all **10/10** checks in `engine_bench.py verify`, including
`13847260 / faff749a` classical, `3640842 / d0c6a886` network and all
eight MCTS/VCN cases. The default 32 MiB MCTS profile included graph
reclamation. Standard at 0.99 also matched with an explicit 256 MiB budget.
We used this budget for all timed 250K-node searches.

Each entry gives 100 × (candidate median / baseline median − 1) followed
by the range of paired changes. Five pairs per workload on CPU 2, alternating
order, 24 W sustained power limit. All events count user space over the
entire process. A range spanning zero shows no repeatable change.

| Workload | Median cycles, billions (base → batch) | Cycles % | Instructions % | Branch misses % |
|---|---:|---:|---:|---:|
| Network AB | 29.309 → 29.180 | −0.44 [−0.49, +0.62] | +0.48 [+0.48, +0.48] | −0.32 [−0.37, −0.07] |
| Standard MCTS 1T | 6.508 → 6.506 | −0.03 [−0.35, +0.92] | +0.33 [+0.33, +0.33] | +0.08 [−0.55, +0.66] |
| Classical AB | 25.313 → 25.325 | +0.05 [−1.46, +1.98] | −0.15 [−0.15, −0.15] | +0.37 [+0.05, +0.54] |

All 20 timed AB signatures matched their baselines. All ten timed MCTS
outputs matched after masking time and speed, reached 250K, returned
`7,6` and showed no graph reclamation.

**A whole-engine gain was not shown.** The batch used fewer cycles in
three of five network AB pairs and two of five MCTS pairs. Both executed
more instructions in every pair. The classical control also moved despite
never using the kernel. The data do not isolate the cost of spills or
inlining. Keep the existing evaluator on this evidence. Other CPUs and
multithreaded scaling were outside the comparison.

The [reproduction guide](../instruction/EVAL-06-mix9svq-quad-batch.md#reproduce-the-experiment)
uses the archived patch (SHA-256 prefix `24526f182856`). Reapplying it to
a copy of the starting sources reproduced all three experimental files
byte for byte. Local logs are under `build/eval06/`, including
`profile.stats`, `sep-verify.log`, `sep-kpairs/` and `bench/quad.json`.
