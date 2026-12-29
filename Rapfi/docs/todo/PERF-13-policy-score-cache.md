# PERF-13 — Reuse raw policy scores inside one search

**Status:** done 2026-12-28

**Class:** B (must be bit-identical)

**Suggested Codex effort** · Medium

[Execution guide](../instruction/PERF-13-policy-score-cache.md) · [Review note](../notes/2026-12-28-momoku-upstream-review.md)

## Result

Keep **16,384 entries across workers** for ordinary Mix9svq alpha-beta searches.
The integrated engine used **1.77% fewer cycles**, with all five pairs lower.
The 1,024-entry experiment missed the gate. Peak entry storage is 13 MiB.
Explicit MAX_MEMORY, including the paired match harness, disables the cache.
The benchmark now runs foreground analysis so future PGO training uses the cache.
[Final checks and trade-offs](#final-integration-and-independent-confirmation).

## Decision

Investigate an AB-only, per-root cache of raw Mix9svq scores. Preserve the board representation,
position keys, evaluator queue and TT budget. Any change to position identity or derived board state requires class A design and audit first.
Upstream `25c99b8` claims +1.55% on twelve AVX2 positions with 1,024 entries **across workers**.

The diagnostic simulates direct-mapped hash matches in `generateEvaluatorMain`. The original
40-position subset was unspecified. The first 40 recorded positions per rule, 300,000 nodes,
one thread, `s3`, table cleared per root, give the following reproducible estimates.

| Entries | Freestyle | Standard | Renju |
|---:|---:|---:|---:|
| 1,024 | 13.80% | 16.51% | 19.23% |
| 16,384 | 29.21% | 30.75% | 31.76% |
| 262,144 | 40.46% | 38.40% | 36.20% |

The [PERF-10 profile](../notes/2026-12-27-perf10-ab-node-cost.md) attributes about 415 of
7,700 cycles per node to policy. At 32% hits the simple estimate is 1.7% if calls cost the same.
The probe skips exact identity checks and measures neither lookup cost nor deferred accumulator
work. Only measure an enabled path that is relevant to actual use. A reproduction of the upstream
memory restriction would disable reuse in `paired_match.py`, which always sends `MAX_MEMORY`.

## Code reuse

You may copy relevant code and tests directly from upstream Rapfi `test` or Momoku, verbatim
or with local adaptations. Write and run the failing tests first. See the
[reusable sources and licence notes](../instruction/PERF-13-policy-score-cache.md#direct-code-reuse).

## Tests to write before implementation

| Function | Test cases |
|---|---|
| Cache lookup and store | `lookup_samePositionAndList_returnsStoredScores`, `lookup_collidingKeyOtherSide_misses`, `lookup_collidingKeyOtherStones_misses`, `lookup_sameLengthDifferentCandidates_misses`, `store_replacement_invalidatesOldList`, `store_maximumList_roundTripsScores`, `store_oversizeList_bypasses` |
| Allocation, eligibility and lifecycle | `allocate_manyWorkers_respectsTotalBudget`, `allocate_reservationFails_bypassesCache`, `cacheEnabled_explicitMemoryLimit_respectsBudget`, `cacheEnabled_ponderOrTraining_false`, `cacheEnabled_databaseOrSmallTable_false`, `cacheEnabled_traceOrNormalizedPolicy_false`, `cacheEnabled_mix10EvenWithSameBoard_false`, `search_newRootOrEvaluator_clearsEntries`, `search_newRuleOrSize_clearsEntries` |
| `generateEvaluatorMain` | `generateEvaluatorMain_cacheHit_sameOrderAndScores`, `generateEvaluatorMain_changedHistoryOrCountermove_rescores`, `generateEvaluatorMain_emptyList_skipsLookup`, `generateEvaluatorMain_hitThenMoveUndoAndEval_matchesUncached` |

## Completion criteria

- For copied or adapted code and tests, record the source commit, file, symbols, destination
  and changes in the task results. Preserve the applicable notices and licence terms.
- Enumerate any additional changed functions and tests before coding. Confirm `-UNDEBUG` on
  `rapfi_tests`, register new files in `TEST_DRIVER_SOURCES` and run scalar and AVX-512 paths.
  Demonstrate hits. All ten `scripts/engine_bench.py verify` cases and `tests/vcn_measure.sh`
  must match. Record bytes per worker, peak total, collision checks and fallback coverage.
- Require at least 1% fewer cycles by ratio of medians on network AB in five interleaved
  same-preset fresh PGO pairs, with all pairs faster. Report ranges, instructions and branch
  misses, plus comparison to the installed network release per [measurement](../process/measurement.md).
  Archive and close if the gain is smaller or unconfirmed. No strength claim.

## Experiment plan (2026-12-28, before code)

Class B. Test foreground network AB with default or explicit TT size and no protocol
memory cap. The shipped 32 MiB default and the recorded-position driver (16 MiB) qualify
with Mix9svq. All paired matches send MAX_MEMORY, so none qualify. Stock BENCH passes
`inPonder=true` for all ten roots. In isolated measurement copies only, run those same
untimed depth-19 roots in foreground on **both** sides. Require both reference signatures
and real hits before interpreting counters. Keep production BENCH unchanged. Compare 1,024
and 16,384 total slots separately against fresh baseline, including setup and teardown.
Archive the patch and tests if neither passes.

Additional functions and tests, supplementing the list above

| Change | Dedicated check |
|---|---|
| Measurement-only `benchmark` foreground call | `benchmark_foreground_preservesSignatures` (both BENCH goldens and root hit diagnostic) |
| `Board::horizontalRows` (read-only) | `horizontalRows_lastRow_preservesColors` |
| Protocol `getOption` and search options | `getOption_maxMemory_marksLimited` (including zero and HASH_SIZE control) |
| `MainPolicyCache::allocate`, `lookup`, `store` | allocation and collision cases above plus `lookup_differentKeySameSlot_misses` |
| `cacheEnabled` and `ABSearcher::search` | eligibility and root cases above plus `cacheEnabled_ordinaryMix9_true`, `cacheEnabled_vcn_false` |
| MAIN picker constructor and `generateEvaluatorMain` | four picker cases above plus `generateEvaluatorMain_priorTTMove_skipsDuplicate` |

Adapt Rapfi test commit `25c99b864603d2beb144cf4e8bdec9a1f0f59feb` (inspected locally),
`Rapfi/game/board.h` horizontalRows, `command/gomocup.cpp` getOption and
`search/searchcommon.h` memory flag, `search/ab/search.cpp` worker allocation and MAIN
arguments, `search/movepick.{h,cpp}` MainPolicyCache, allocate, Entry::matches and
Entry::store. Local equivalents use a worker-local lifetime, the clipped candidate snapshot,
padded coloured rows and generation-order scores on both paths. Keep GPL-3.0-or-later
notices. No Momoku source or tests imported.

The existing synthetic VQ fixture in `tests/mix9svq_acc_tests.cpp` supplies a test-only
`makeCacheEvaluator` for the pending-update and root tests. `ABSearchData::clearData`
is covered by the two root cases. A test-only hit counter also drives a diagnostic build,
excluded from timed binaries. The main picker receives storage only from AB.

## Implementation and coverage

[Cache implementation](../../search/movepick.cpp) · [Tests](../../tests/policy_cache_tests.cpp)
· [Replay](../instruction/PERF-13-policy-score-cache.md#replay-the-foreground-experiment-2026-12-28)

The implementation adapts the Rapfi commit listed above in the same paths, including the
`ABSearchData` member in `search/ab/searcher.h`. Upstream `Entry::matches` and
`Entry::store` become `MainPolicyCache::lookup` and `store`. The MAIN constructor
takes the worker's pointer. The probe moves from upstream `scoreAllMoves` to local
`generateEvaluatorMain`, after the empty-list check and before evaluator access.
No change to the heap, lazy prefix, tie rules, board layout, zobrist key, TT size or
evaluator queue. The new tests are local. The modified files retain the Rapfi notices.

- Real foreground Gomocup searches without MAX_MEMORY can qualify, including
  HASH_SIZE alone. The network configuration defaults to a 32 MiB TT, full-board
  candidates and no database. More than 256 candidates cannot be stored, including
  early full-board 20×20 positions. The benchmark uses square3_line4 instead.
  All ten foreground network roots qualify with a 16 MiB TT. Zero original ponder
  roots and zero paired-match searches qualify. Only exact Mix9svq is eligible.
- The entry compares the full key, side, all playable horizontal words starting at
  `bitKey0 + BOARD_BOUNDARY` and all 16 words of the clipped candidate set.
  Both the scalar cursor and masked AVX-512 batches emit those bits once, in
  increasing Pos order. Equality fixes both count and score order. The picker
  handles an already played TT move after scoring. A hit expands raw signed
  scores and applies the current history and countermove terms. Pending updates
  stay queued until the next evaluator read.
- Independent allocations start empty and are released at worker exit from the
  search. A new root clears worker state even after an interrupted search.
  One entry takes 832 bytes, including 512 bytes for 256 scores. Each worker
  gets the largest power of two no greater than total slots divided by workers.
  Empty shares and failed reservations bypass reuse. No prefetch. The table
  below counts entry storage, excluding allocator metadata, a 16-byte cache
  handle per worker and the pointer passed to a picker.

| Total slots | Bytes at 1 worker and peak across workers | Bytes per worker at 3 workers | Bytes per worker at 8 workers |
|---:|---:|---:|---:|
| 1,024 | 851,968 | 212,992 | 106,496 |
| 16,384 | 13,631,488 | 3,407,872 | 1,703,936 |

### Actual reuse

One-thread network BENCH, depth 19, AVX-512 VNNI test binary with diagnostic
counters. Each of the ten positions recorded hits in both runs. Both gave
`3678521 / 6c2f3346`. These are exact hits on this benchmark, distinct from
the first-40 hash simulation. No counters were compiled into the timed engines.

| Rule | Probes | Hits at 1,024 | Hits at 16,384 |
|---|---:|---:|---:|
| Freestyle | 177,637 | 32,820 (18.48%) | 52,076 (29.32%) |
| Standard | 96,731 | 18,360 (18.98%) | 27,378 (28.30%) |
| Renju | 69,319 | 17,047 (24.59%) | 26,173 (37.76%) |
| All | 343,687 | 68,227 (19.85%) | 105,627 (30.73%) |

### Verification

The first targeted test build failed on missing `MainPolicyCache` and
`Board::horizontalRows`. The change adds `tests/policy_cache_tests.cpp` to
`TEST_DRIVER_SOURCES` and calls its 26 tests from `tests/testmain.cpp`.
The full C++ suites passed 707/707 on Clang AVX-512 VNNI and 693/693 on
Clang AVX2 (scalar picker). Both compile commands end the assertion flags with
`-DNDEBUG ... -UNDEBUG`, and `--check-asserts-live` aborted as expected in both.
The engine targets kept `-DNDEBUG`. The patch applied to a new copy and reproduced
the experimental sources byte for byte with the foreground edit.

Tests forced key aliases with other colours and sides, an equal-length candidate
swap, same-index replacement, maximum and oversized lists, a failed reservation,
worker counts through 256 and out-of-range counts. They compared complete picker
sequences with and without a TT move and after history changes. Synthetic VQ
weights exercised a hit with queued moves, an undo and a sibling. The accumulator
version stayed behind at the hit, then the next value and all requested policies
matched a freshly synchronized evaluator. Root tests changed evaluator, rule and
size. Eligibility tests cover memory caps, ponder, database, small TT, training,
Mix10, VCN and normalization. Training was tested as a predicate, with a compile-time
training flag at the allocation site. No training build
or multithreaded timing was used.

### Integration plan after the five pairs

16,384 slots passed the predeclared gate. Keep the foreground benchmark call
for future PGO training. This changes the initial measurement-only plan because
the production training script otherwise never samples the accepted cache.
Protocol BENCH constructs its own options. Carry the protocol memory cap across
that boundary too. Additional test before integration for `runProtocol` and
`Command::benchmark` is `benchmark_afterMaxMemory_skipsCache` (diagnostic
protocol run, same network signature, zero probes versus ten active roots).

### Five interleaved rounds

[Raw measurements](../notes/2026-12-28-perf13-runs.csv). Core i7-1165G7,
24 W sustained limit, CPU 2, one worker, Clang 21.1.8, x64-clang-AVX512VNNI.
The baseline and each capacity used a separate fresh built-in plus network
PGO profile and LTO. The other match jobs and compiles had finished before timing.
Each round ran baseline, 1,024, 16,384 and installed, reversing on even rounds.
All five network signatures per variant were stable. The two candidates and base
also matched all ten `engine_bench.py verify` cases, including built-in
`13849671 / b3f429d2`, and all 24 `vcn_measure.sh` rows excluding elapsed time.

Counters are whole-process user-mode totals including Move Bench. Time covers
Search Bench only. Each percentage is the ratio of medians minus one followed
by the range of five individual pairs. A range containing zero means the change
is not shown. Lower is better.

| Variant | Median cycles | Median search ms | Nodes / hash |
|---|---:|---:|---|
| Fresh baseline | 29,792,390,718 | 8,293 | 3678521 / 6c2f3346 |
| 1,024 | 29,522,464,059 | 8,370 | 3678521 / 6c2f3346 |
| 16,384 | 29,145,900,532 | 8,136 | 3678521 / 6c2f3346 |
| Installed yixin-net | 34,584,744,701 | 9,847 | 4587838 / 4447fd06 |

| Comparison | Cycles | Instructions | Branch misses |
|---|---|---|---|
| 1,024 vs fresh | −0.91% [−5.49, +1.49], 3/5 lower, gain not shown | −1.53% [−1.53, −1.53] | +4.29% [+3.58, +5.43] |
| 16,384 vs fresh | −2.17% [−5.11, −0.21], 5/5 lower | −2.35% [−2.35, −2.35] | +0.15% [−0.31, +0.69], change not shown |
| Fresh vs installed | −13.86% [−15.75, −11.12] | −17.60% [−17.60, −17.60] | −20.55% [−20.90, −19.78] |
| 1,024 vs installed | −14.64% [−16.58, −12.82] | −18.86% [−18.86, −18.86] | −17.14% [−17.79, −16.22] |
| 16,384 vs installed | −15.73% [−17.78, −14.54] | −19.54% [−19.54, −19.54] | −20.43% [−21.10, −19.81] |

The installed engine searches a different tree. Its comparison includes earlier
search changes. For 16,384 vs fresh, search time changed −1.89% [−6.29, +7.23],
so a wall-time improvement is not shown. The acceptance criterion is cycles.
No strength or timed game claim.

### Final integration and independent confirmation

The first protocol test with `INFO MAX_MEMORY 67108864` still logged probes on
all ten BENCH roots. `Command::benchmark` constructs fresh search options.
`runProtocol` now passes the cap flag through the declaration in
`command/command.h` and implementation in `command/benchmark.cpp`. The standalone
benchmark defaults to uncapped. In the final test executable, the same command
produced zero probes. Without the cap all ten per-root hit and probe counts
matched the 16,384 diagnostic exactly. Both runs returned `3678521 / 6c2f3346`.
This flag controls auxiliary storage. The benchmark still uses its existing
fixed 16 MiB TT. Ordinary searches retain the TT and reserve assigned by the protocol.

After integration, both assertion-enabled suites passed again (707/707 and 693/693).
A fresh PGO build from the final sources matched the foreground reference on
all ten verification cases and all 24 VCN rows. The [confirmation runs](../notes/2026-12-28-perf13-confirm.csv)
used the same fixed baseline binary, CPU, power settings and counter scope.
The order was baseline, integrated, installed, reversed on even rounds.
All three signatures stayed as in the first session.

| Build | Median process cycles | Median search ms | Nodes / hash |
|---|---:|---:|---|
| Baseline | 29,486,915,384 | 8,139 | 3678521 / 6c2f3346 |
| Integrated | 28,965,509,756 | 7,958 | 3678521 / 6c2f3346 |
| Installed yixin-net | 34,261,008,392 | 9,754 | 4587838 / 4447fd06 |

| Five pairs | Cycles | Instructions | Branch misses |
|---|---|---|---|
| Integrated vs baseline | −1.77% [−2.20, −0.77] | −2.35% [−2.35, −2.35] | +3.39% [+2.92, +3.98] |
| Baseline vs installed | −13.93% [−14.41, −12.65] | −17.60% [−17.60, −17.60] | −20.29% [−20.59, −19.99] |
| Integrated vs installed | −15.46% [−16.18, −13.79] | −19.54% [−19.54, −19.54] | −17.59% [−17.90, −16.81] |

All five integrated runs used fewer cycles than baseline. The median ratio passes
the 1% gate. Branch misses increased in all five pairs. Search time changed
−2.22% [−3.43, +4.44], so a wall-time gain is not shown. No inference about
playing strength follows from the cycle counts.
