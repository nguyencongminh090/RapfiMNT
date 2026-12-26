# PERF-08 — Batch the line updates in Board::move

**Status:** done (2026-12-24)

**Class:** B. Performance only. Board representation, line encoding, rule tables,
search heuristics and move ordering stay fixed.

[Implementation constraints](../instruction/PERF-08-board-line-batches.md)

## Decision and scope

At `496ec1b` on the i7-1165G7, `perf record` attributed 47.1% of classical
BENCH cycles, 49.1% of its branch misses and 18.5% of network BENCH cycles
to the three NORMAL instantiations of `Board::move`. The empty-cell and
unchanged-pattern branches account for most of the misses inside the loop.
[PERF-07](PERF-07-board-move-unroll-and-mcts-path.md) already unrolled the
four directions and found that skipping a single colour with an extra
branch hurt MCTS.

The move picker already defers sorting through `MAIN_PICK2` and the two
remainder stages. The classical profile puts 11.15% in main move generation,
3.36% in radix sort and 2.94% in insertion sort. Network main generation
accounts for 3.21%, with another 4.52% in policy evaluation. These are
sampled shares per function. The TT, VCN pass, tactical defence and QVCF
paths retain their current order. A board change reaches all these paths
without changing which moves are searched.

Try separating the independent line lookups from the dependent cell updates.
Use masks to select work while preserving distance-major order and the
refresh of tactical cells whose line pattern did not change. Compare the
result against the scalar lookup for every rule and benchmark the full engine.
Keep the scalar implementation on unsupported targets. Preserve undo,
candidate tracking and the existing board and table formats.

## Checks planned before implementation

- `Board::move` and its line selection — compare every empty cell's four
  directional patterns, aggregate patterns, counts, classical total and last
  tactical moves with an independent scalar walk after every move. Exercise
  single-cell, edge, interior, maximal padded coordinates, nearly full and
  full boards across all three rules.
- `Board::undo` — compare the complete board snapshot before and after a
  move/undo on a crowded board with occupied cells on all four lines.
- `Board::move` — cover an unchanged tactical neighbour whose previous
  last-pattern entry pointed elsewhere. Preserve the old distance/direction
  tie break, including unchanged cells.
- If a vector index calculation is used, compare against scalar `denseKey`
  on every legal pair of half-keys with nonzero bits beyond the window.
- `patternCodeIndices` — compare both packed 16-bit PCODE indices with
  scalar nibble extraction, including overlapping low and high nibbles in
  every byte and every 128-bit shuffle lane.
- `lookupPatterns` — extend the exhaustive index comparison to the actual
  gathered bytes, including the last three indices of each rule's table.
- Run the assertion-enabled suite, an AVX2 fallback build, ASan and
  `scripts/engine_bench.py verify`. Compare release PGO+LTO builds in
  alternating order on classical, network AB and MCTS workloads.

## Additional screen for the evaluator

The same baseline profile puts 38.1% of network AB cycles in
`mix9svq::Accumulator::move`. Before extending the patch, screen two
independent options against the recorded Standard forward moves from EVAL-03.
Try fetching old convolution rows earlier, and pooling adjacent signed deltas
with two VNNI word dot products (even/odd channels) to reduce per-row widening.
Keep separate rounding, int16 wrap before ReLU, int32 group sums and every
intermediate ply. Check `Accumulator::move` against the scalar oracle for
channel order, overflow, long jumps and sibling undo, plus real-network
search identity, before retaining any change.

## Implementation

The index formula in `game/pattern.h` makes a vector lookup possible without
a second set of rule tables. For v visible cells the base offset is
`(3^v - 1) / 2 = 1 + 3 + ... + 3^(v-1)`. Add one to each visible digit
instead. In the existing two-bit encoding, wall, white, black and empty then
contribute 0, 3, 2 and 1. An XOR of the low bit into the high bit makes this
conversion in parallel. The low and high half-windows share a dword and a
word dot product accumulates their contributions with opposite powers of
three. The largest signed coefficient is `81 × 364 = 29484`. AVX-512 without
VNNI uses multiply-add and a separate addition.

Each vector holds four consecutive offsets in all four directions. Freestyle
uses two vectors and skips the centre between them. Standard and Renju use
three vectors. The occupied centre fails the empty-cell test, and a mask
disables the final four lanes. Gathering the last three bytes of a pattern
table uses the last in-bounds dword plus a shift. The board's wall padding
makes a four-byte read at any playable Pattern4 byte safe.

Two masks serve different consumers. The undo journal takes only changed
cells. The update list also takes unchanged tactical cells, in order, so
that `lastPattern4` retains its tie break. Swapping two nibbles per word
and shuffling bytes separates the colour indices for all 16 cells. The
short list then uses scalar PCODE and EVALS loads. Undo uses the journal's
existing target as a byte offset, including on the fallback path.

The first AVX-512 prototype filtered cells but still extracted both colours
per cell. The next version also transposed the indices and wrote the restore
list directly. Vectorizing the dependent PCODE and EVALS gathers as well
increased classical BENCH cycles in the development build (44.9G against
35.7G for the mixed approach) despite reducing instructions (75.9G against
82.7G). These were single-run screens without PGO. The release comparison
below determines the decision.

## Evaluator screen results

A local replay of 281,152 Standard MCTS forward events from EVAL-03, three
passes per process, ran the baseline and six variants in forward and reverse
order. The figures describe just this test-object replay, with two runs per
variant. VNNI pooling saved 3.82% of instructions but cycles ranged from
−0.43% to +1.24%. Adding two-way unrolling cut branch misses by 47.33% but
cycles ranged from −2.02% to +1.29%. Unrolling alone cost 2.57–2.74% more
cycles. Prefetching all convolution rows cost 3.21–6.49% more cycles.
Prefetching twelve rows ahead or one group ahead gave mixed results. No
variant showed a repeatable cycle saving. The evaluator stays unchanged.

## Follow-up on cold MCTS code

The first release disassembly showed a per-cell call to the publish lambda
and three calls to `lookupPatterns` in Standard `EVALUATOR_ONLY`. PGO trains
on AB only. The two functions together used 1.6% of sampled Standard MCTS
cycles at 256 MiB, including their computations. Test explicit inlining
against that release on the same MCTS searches with fresh profiles. Reuse
the window and board tests above, the existing evaluator-only parity test
and the full search comparison for any version retained.

The second build inlines both helpers. Standard `EVALUATOR_ONLY` grew from
2,507 to 2,783 bytes, with all four call sites removed. Standard `NORMAL`
stayed at 4,515 bytes, down from 4,844 in `496ec1b`. The direct comparison
below uses the first batch implementation as its reference. All 13 MCTS
output pairs agreed after masking timing. Values are percent changes from
the ratio of medians, with the range of paired changes in brackets.

| 1T at 250,000 nodes | Pairs | `cycles:u` (%) | `instructions:u` (%) | `branch-misses:u` (%) |
|---|---:|---:|---:|---:|
| Standard | 7 | −0.80 [−1.34, −0.10] | −0.90 [−0.90, −0.90] | not shown +0.77 [−0.03, +1.10] |
| Freestyle | 3 | −0.86 [−1.11, −0.10] | −1.49 [−1.49, −1.49] | +1.25 [+0.96, +1.31] |
| Renju | 3 | not shown −0.55 [−1.10, +0.04] | −0.97 [−0.97, −0.97] | not shown +0.43 [−0.25, +1.43] |

Keep the inline hints. Every Standard and Freestyle pair used fewer cycles,
even with the small rise in Freestyle branch misses. The Renju cycle change
was inconclusive. The end-to-end comparison below starts from `496ec1b`.

## Correctness checks

- The scalar and vector indices and Pattern2x bytes agreed for all 279,633
  legal windows (14,641 Freestyle, 132,496 Standard, 132,496 Renju).
  The PCODE test also checked 4,096 seeded rows. Full games on boards of
  size 1, 5, 15 and 22 agreed with a fresh scalar scan at every ply.
- Clang 21.1.8 with live assertions passed 403/403 tests on AVX-512 VNNI,
  403/403 on AVX-512 without VNNI, 403/403 under AddressSanitizer and
  393/393 on AVX2 without BMI2. The assertion sentinel failed as expected
  on each build. GCC 15.2 compiled `game/board.cpp` on both AVX-512
  configurations and AVX2 with BMI2.
- `scripts/engine_bench.py verify` matched all ten release cases. Built-in
  BENCH retained `17621937 / 8c1f72e5` and mix9svq retained
  `4587838 / 4447fd06`. The six one-thread MCTS cases cover both edge
  policy masses across all rules. The other two cases cover Standard VC3
  and VC2. All 24 rows of `tests/vcn_measure.sh` matched except for timing.
- A second check sent `INFO MAX_MEMORY 268435456` immediately after
  `START 15`. One-thread MCTS at policy mass 0.99 matched for all three
  rules at this larger graph budget too.

## Release measurements

The reference is the PGO+LTO build of `496ec1b`. The candidate uses the
same Clang 21.1.8 preset and a fresh profile from both BENCH configurations.
The last row compares against the installed 2026-12-14 binary. That row
includes earlier engine changes as well.

On the i7-1165G7 at a 24 W sustained limit, `perf stat` measured alternating
pairs with the order swapped each time. Each cell gives the percentage change
from the ratio of medians followed by the range across pairs. Negative means
less work. A range crossing zero is marked “not shown”. AB measurements
include the complete BENCH process. MCTS used policy mass 0.99 and 250,000
nodes on one thread or 600,000 nodes on four threads.

| Workload | Pairs | `cycles:u` (%) | `instructions:u` (%) | `branch-misses:u` (%) |
|---|---:|---:|---:|---:|
| Classical AB | 5 | −12.67 [−13.93, −11.56] | −19.49 [−19.49, −19.49] | −34.73 [−35.24, −34.66] |
| mix9svq AB | 5 | −2.83 [−4.43, −0.63] | −9.94 [−9.94, −9.94] | −22.90 [−23.14, −22.72] |
| Standard MCTS 1T | 5 | −4.27 [−4.76, −4.02] | −6.49 [−6.49, −6.49] | −31.13 [−34.48, −30.48] |
| Renju MCTS 1T | 3 | −3.97 [−4.24, −3.70] | −7.27 [−7.27, −7.27] | −31.77 [−32.47, −31.56] |
| Freestyle MCTS 1T | 3 | not shown −2.98 [−5.47, +1.49] | −5.55 [−5.55, −5.55] | −20.01 [−21.08, −19.98] |
| Standard MCTS 1T, 256 MiB | 3 | −4.52 [−4.88, −4.08] | −6.95 [−6.95, −6.95] | −33.82 [−34.06, −33.44] |
| Renju MCTS 1T, 256 MiB | 3 | −4.58 [−4.80, −3.58] | −7.57 [−7.57, −7.57] | −34.08 [−34.14, −33.95] |
| Freestyle MCTS 1T, 256 MiB | 5 | −3.49 [−4.86, −0.18] | −6.10 [−6.10, −6.10] | −23.01 [−23.28, −16.16] |
| Standard MCTS 4T | 3 | −2.47 [−3.30, −0.51] | −7.19 [−8.07, −5.32] | −28.39 [−29.10, −27.49] |
| mix9svq AB vs installed | 3 | −25.60 [−25.85, −24.97] | −37.15 [−37.15, −37.15] | −34.05 [−34.19, −33.89] |

The default 32 MiB graph budget caused two reclaims on each Standard
one-thread run. At 256 MiB there were none. All 22 one-thread MCTS
timing pairs matched after masking time and speed. The four-thread search
is nondeterministic. Use the one-thread results for the decision.

Keep the AVX-512 path. Both AB configurations and all three MCTS rules
at 256 MiB used fewer cycles in every pair. Freestyle at 32 MiB remains
inconclusive. The fallback keeps its scalar lookup and shares the simpler
undo. No candidate pruning, ordering or evaluator changes are included.

### Where cycles remain

A separate `perf record -e cycles:u -F 5101` sample of the final release
placed 41.80% of classical cycles in the three NORMAL `Board::move`
instantiations and 5.99% in their undo functions. Main move generation used
12.51%, radix sort 3.69% and insertion sort 3.06%. With mix9svq, the
accumulator move used 37.37%, `starBlock` 15.65%, NORMAL board moves 15.11%,
policy evaluation 5.13% and main move generation 3.20%. These shares
describe each individual profile. Only the paired measurements above
estimate the effect of the patch.

### Reproduction

From `Rapfi/`, set `base` to the saved `496ec1b` executable outside the PGO
directories. Use the same network files on both sides.

```sh
PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI
new=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
scripts/engine_bench.py verify "$base" "$new"
taskset -c 2 scripts/engine_bench.py ab "$base" "$new" perf08 \
    classical:5 mix:5 mcts1t:5 mcts1t_ren:3 mcts1t_free:3
taskset -c 0-3 scripts/engine_bench.py ab "$base" "$new" perf08mt mcts4t:3
taskset -c 2 scripts/engine_bench.py ab build/yixin-net/pbrain-rapfi "$new" vsinstalled mix:3
```

For the 256 MiB check, repeat `mcts1t:3` and `mcts1t_free:5 mcts1t_ren:3`
with the extra command described above. Timing on other processors and
playing strength were not measured.
