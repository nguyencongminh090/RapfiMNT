# PERF-11 — Execution guide

[Task and acceptance rule](../todo/PERF-11-mix9svq-node-cost.md) · [Measurement guide](../process/measurement.md) · [PERF-10 runner](../notes/2026-12-27-perf10-ab-node-cost.md#reproduction-and-checks)

The [27 December 2026 measurements](../notes/2026-12-27-perf11-mix9svq-node-cost.md)
include the three isolated patches, the frozen engine inputs, all timing
pairs, per-position results and the [replay commands](../notes/2026-12-27-perf11-mix9svq-node-cost.md#reproduction).

## Freeze the comparison

Use the engine as it stands when PERF-11 starts. Record the commit and any
source diff, compiler, network hashes, CPU affinity and power limits. Build
in separate directories. PERF-10's A/B/C sources answer a historical question.
Do not reuse those binaries or assume their sample shares still apply.

Inspect the optimized `Accumulator::move<VQMapping>` and `evaluateValue`
assembly alongside worker cycle samples. Separate mapping and scatter from
pooling, and group lookup from `starBlock`, quadrant and final linear work.
Leave ambiguous samples unassigned. Count group lengths, cache hits, physical
moves and value calls in a separate diagnostic build. Confirm that counts
and roots agree between baseline and candidate before interpreting timings.

## 1. Interleave convolution outputs

Start at the loop over `plan.outputs` in
[`Accumulator::move`](../../eval/mix9svqnnue.cpp). Inspect unrolling and
register use first. If the indirect loads serialize, fetch both old row
indices before updating either output. Try two independent sums with the
parent contribution included exactly once. Check for spills and extra
branches on short groups.

- Pair only within `[start, plan.end[g])`. Handle zero, one and odd counts.
  Keep `firstRow + i` and the version index for every output. Never read
  across a group boundary, including at the board edge.
- Keep the two rounded high products separate in the scatter. Wrap the
  convolution add at 16 bits before ReLU, then widen each signed difference
  before adding it to a group sum. Clear each consumed playable delta once.
  Padded border cells never enter the pool.
- Compare the version, shapes, maps, group and global sums to the independent
  oracle after a move, a multi-move flush and a rewind to an intermediate
  ply. Exercise corner, edge and center moves, siblings and a pass. Keep
  [EVAL-03's exact geometry and undo](../todo/EVAL-03-mix9svq-inplace-accumulator-overlay.md#geometry-correction-before-final-verification).

## 2. Reduce group lookup work

Trace `evaluateGroup` inside `Accumulator::evaluateValue`. Check the emitted
code for the local input, `memcmp` and `memcpy` on hits and misses. Try
holding the exact result of `simd::crelu<FeatureDim, 32, true>` in a vector
through the comparison. On a miss store once to `groupInput[y][x]` and use
that aligned input for the existing `starBlock`.

- A hit needs the same head bucket and all 64 quantized bytes equal. Avoid
  reading the previous input on first use. The production head has one bucket.
  Test a different weight address with a fixture. Keep both perspectives
  independent and set `cachedGroupBucket` only after all nine groups.
- Compare every group output and final win/loss/draw float bit pattern
  with an uncached reference. Exercise negative and saturated sums,
  quantization boundaries, identical quantized inputs from distinct sums,
  and one differing byte at every offset. Preserve pooling order and the
  fallback code.
- [EVAL-04](../todo/EVAL-04-mix9svq-starblock-avx512-and-caching.md)
  measured low returns from additional cache slots and sparsity.
  [EVAL-06](../todo/EVAL-06-mix9svq-quad-batch.md) sped up four quadrant
  calls in isolation without a repeatable engine win. Leave those paths alone.

## Verify and measure

1. Start with failing tests from the task list. Run `rapfi_tests` on AVX-512
   VNNI and AVX2 and an ASan build. Confirm `-UNDEBUG` and an intentional
   abort with `--check-asserts-live`. Exercise AVX-512 without VNNI when it
   shares the changed code.
2. Train each release separately using the same network directory and
   `PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI`.
   Run the following from `Rapfi/` with `base` and `new` pointing to the
   two release binaries. Use a distinct label for each experiment.

   ```sh
   scripts/engine_bench.py verify "$base" "$new"
   scripts/engine_bench.py ab "$base" "$new" "$label" mix:5 mcts1t:5 classical:5
   ```

   Expect identical classical `13847260 / faff749a`, network
   `3640842 / d0c6a886`, six MCTS and two VCN cases. Investigate baseline
   drift before timing. Keep whole-process counters separate from worker
   results.
3. Adapt the [BENCH instrumentation](../../scripts/perf10/benchmark.patch)
   and [worker counters](../../scripts/perf10/window.h) in isolated copies.
   Train on the normal BENCH suite. Keep the ten depth-19 positions intact.
   Add a separate search-only run at depth 16 using the first 48 entries
   in file order from each of the [TEST-01 books](TEST-01-opening-books.md)
   under `build/openings/`. These are 15×15 positions with zero-based moves.

   | File | SHA-256 prefix at planning time |
   |---|---|
   | `stc_freestyle.json` | `d553fe4590af` |
   | `stc_standard.json` | `887c334ab866` |
   | `stc_renju.json` | `292a90beba05` |

   Freeze the IDs and moves before timing. Use one worker, 16 MiB TT,
   the BENCH candidate range and `clear(true)` before each position.
   Check the rule, moves, depth, node count, root value and best move on
   both sides. Reject missing, duplicated or changed records. PERF-10's
   report assumes its own ten positions and revisions. Keep its historical
   checks intact.
4. Run at least five alternating pairs per suite in one idle session.
   Report worker cycles divided by total nodes within each run, the ratio
   of medians, the paired range, instructions and branch misses. Show
   per-rule totals and the median paired change across individual positions
   alongside the aggregate. Report any result dominated by one position.
   Compare estimated cycles per physical move and per value call as supporting
   evidence. Apply the [acceptance rule](../todo/PERF-11-mix9svq-node-cost.md#acceptance)
   to the full searches. A range containing zero establishes neither a win
   nor a regression. Save raw runs under `build/perf11/` and link the dated
   result from both task files.
