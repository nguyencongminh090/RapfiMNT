# PERF-09 — Batch main move scoring after SEARCH-20

**Status:** done 2026-12-26

**Class:** B (move ordering implementation, identical search required)

## Decision

Keep SEARCH-19 and SEARCH-20 intact. Try scoring groups of consecutive cells from the
candidate bitboard, so the two continuation reads and the signed scaling run in parallel.
Reuse the candidate mask to request network policy only at the selected cells. Preserve
the scalar path for comparison. No new board state, table layout or policy weights.

The SEARCH-20 same-tree experiment measured +5.6% classical and +1.3% network cycles
for continuation history without PGO. In a fresh profile of the SEARCH-20 PGO release
the two main generators accounted for 14.62% of classical and 4.19% of network cycles
respectively. These include the full cost of generation and scoring, not just history.
Use the PERF-06 eager picker reference and the PERF-08 packed pattern helpers.
Compare with the saved SEARCH-20 binary, in alternating pairs with the same PGO preset,
after checking the two BENCH signatures and eight MCTS/VCN cases.

## Tests in tests/movesort_tests.cpp

- MainHistory::orderingBonuses — orderingBonuses_signedContinuationsAndBothTypes_matchScalar
  (all rules, both colours, extreme bonuses and truncation around zero).
- PolicyBuffer candidate flags — setCandidateFlags_sparseAndFullBoards_matchCandidateSet
  (including empty lists and partial rows).
- Batched policy scoring — generateEvaluatorMain_biasedPolicyAndRowEdges_matchesEagerPicker
  (score bias, saturation, tied moves, sparse and full masks, boards up to 22).
- Batched classical scoring — generateClassicalMain_rowEdgesAndPassHistory_matchesEagerPicker
  (both colours, both preceding rows, pass and TT move).
- Retain the existing PERF-06 picker tests for cross terms, Renju, negative short lists,
  zero and one move, TT collisions and history disabled.
- Bitboard::row and Board::patternRows — candidateRows_everySize_matchIndividualCells.
- PolicyBuffer::scores — scores_maskedCellsWithBias_matchScalar.
- generateMainBatches and its source callbacks — both row-edge picker cases compare
  full position and score sequences with the scalar reference.

## Second experiment — defer sorting the rest of the main list

PERF-06 stops after two lazy picks for long lists and one for short lists. In the same
release profile, score radix and insertion sorts together still used 6.2% of classical
and 1.9% of network cycles. Test a longer prefix using the preceding (score, index)
as a strict bound, including the nonnegative part of the short-list insertion branch.
Always leave the input in generation order for the original sort to recover its tail.
Stop the experiment if the extra scans cost more than the skipped sorts.

- pickNextMain and MovePicker::operator() — movePicker_tiedPrefixAndNegativeTail_matchesEagerOrder
  (short and long lists, TT filters inside the prefix, signed score limits and ties,
  caller drains the entire list including the partial-sort tail).

## Measurements

Clang 21.1.8, x64-clang-AVX512VNNI, LTO and PGO trained separately on both
BENCH configurations for every build. Core 2 of an i7-1165G7 at a 24 W sustained
limit. Each entry is the percentage change in the ratio of medians and the range
across alternating pairs. The counters include the entire process. A range
crossing zero means no change was established for that counter.

### Scoring only vs SEARCH-20

| BENCH | Pairs | Cycles | Instructions | Branch misses |
|---|---:|---:|---:|---:|
| Classical | 2 | −5.90 [−6.97, −4.81] | −18.91 [−18.91, −18.91] | −5.49 [−5.55, −5.42] |
| mix9svq | 2 | −3.53 [−3.62, −3.44] | −7.36 [−7.36, −7.36] | −0.97 [−1.35, −0.60] |

The AVX-512 path handles 16 consecutive cells at a time. The second window ends
at column 21, with overlapping columns masked off. Aligned pairs of PCODE entries
keep every four-byte gather in bounds. The scalar path still handles active
classical cross tables, missing history and builds without AVX-512.

### Adding lazy picks vs scoring only

| BENCH | Pairs | Cycles | Instructions | Branch misses |
|---|---:|---:|---:|---:|
| Classical | 3 | −3.21 [−5.67, −1.00] | −4.99 [−4.99, −4.99] | −5.09 [−5.10, −4.80] |
| mix9svq | 3 | not shown −0.54 [−0.65, +1.02] | −1.78 [−1.78, −1.78] | −3.31 [−3.31, −1.32] |

Keep the longer lazy prefix for the consistent classical gain. Lists with at least
16 moves use up to eight picks on AVX-512 and two elsewhere. Earlier picks have
strictly greater signed keys (score, inverted index), even when a filter consumes
them. The first negative score on short lists lets the original ordering take over.

### Optional trace build

With BUILD_TESTS and ENABLE_POLICY_TRAINING both enabled, the test target inherited
the policy trace calls in the picker but failed to link the PolicyTraceSession methods.
Include tuning/policytrace.cpp in that test configuration and rerun the AVX-512
non-VNNI suite with AddressSanitizer. The release target already includes it.

## Verification

- Clang AVX-512 VNNI 425/425 and AVX2 411/411. The deliberate
  `--check-asserts-live` probe aborted on both builds. AVX-512 without VNNI
  passed 425/425 with `-UNDEBUG`, policy training and AddressSanitizer
  (leak detection enabled).
- `scripts/engine_bench.py verify` reported identical in all ten cases.
  Classical `13847260 / faff749a`, mix9svq `3640842 / d0c6a886`, all six
  single-thread MCTS cases and both VCN cases matched the SEARCH-20 PGO build.
- `tests/vcn_measure.sh` at depth 8 matched for all 24 position/level pairs
  after removing elapsed time. No self-play or strength estimate.

## Release comparison with SEARCH-20 (`b4b774b`)

Both changes together, measured directly against the saved baseline.

| BENCH | Pairs | Cycles | Instructions | Branch misses |
|---|---:|---:|---:|---:|
| Classical | 5 | −8.49 [−9.18, −6.47] | −22.95 [−22.95, −22.95] | −9.70 [−11.40, −9.59] |
| mix9svq | 5 | −4.26 [−4.99, −3.66] | −9.01 [−9.01, −9.01] | −3.45 [−4.60, −0.39] |

Search-only median NPS rose from 1,864,699 to 2,073,253 on classical (+11.18%,
pair range −5.56 to +15.42%) and from 436,918 to 443,680 on mix9svq (+1.55%,
−3.82 to +7.10%). Neither NPS gain was consistent across pairs. CPU cycles
fell in every pair at identical node counts and hashes. Speed on other
architectures, multiple threads and MCTS was not measured.

### Reproduction

Run from Rapfi with the saved SEARCH-20 binary outside the PGO directories.

```sh
base=build/yixin-net/search20-pbrain-rapfi
PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI
new=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
scripts/engine_bench.py verify "$base" "$new"
taskset -c 2 scripts/engine_bench.py ab "$base" "$new" perf09 classical:5 mix:5
```

### Separate check against the installed network engine

Three pairs with `build/yixin-net/pbrain-rapfi` as base (`installed mix:3`) used
different search trees. The installed binary returned the pre-SEARCH-19 signature
`4587838 / 4447fd06`. The new one returned `3640842 / d0c6a886`. Median search time
fell from 9,600 to 8,102 ms (−15.60% [−19.15, −10.15]), while median NPS remained
lower at 449,375 vs 477,899 (−5.97% [−11.68, −1.85]). The complete BENCH process
used 14.15% fewer cycles [−15.09, −13.35], 18.52% fewer instructions
[−18.52, −18.52] and 20.37% fewer branch misses [−21.14, −19.94].
These differences include the search changes. Only the same-tree comparison
above isolates PERF-09.
