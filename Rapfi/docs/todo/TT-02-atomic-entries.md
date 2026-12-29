# TT-02 — Make shared TT entry access race-free

**Status:** done 2026-12-26

**Class:** A (shared TT storage and serialized representation)

**Suggested Codex effort** · XHigh

[Execution guide](../instruction/TT-02-atomic-entries.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Requirements

Eliminate data races on shared transposition table entries during parallel
search. After the design audit, adapt `TTEntry::load` and `TTEntry::store`
from [Momoku’s atomic word implementation](https://github.com/mglyn/momoku/pull/68)
to a Rapfi snapshot in `search/hashtable.cpp`. Preserve
[TT-01](TT-01-empty-entry.md), the five-entry 64-byte bucket, the existing
key and move encoding, and compatibility with `RAPFI HASH DUMP VER 001`.

TT-01 copied entries while other threads could store or refresh them.
A stack copy alone leaves concurrent accesses to the shared words
unsynchronized. Three atomic words remove those races while still
allowing a mixed snapshot.

## Test plan

| Function or proposed helper | Test cases |
|---|---|
| `readSnapshot` / `writeSnapshot` | `readSnapshot_changedPayload_rejectsMismatchedTag`, `writeSnapshot_packedFields_roundTripsExtremes` |
| `HashTable::probe` / `store` | `probe_zeroTagEmpty_misses`, `probe_oldGeneration_refreshesMatchingEntry`, `store_noneMove_preservesOccupiedMove` |
| `HashTable::hashUsage` / `incGeneration` | `hashUsage_currentGeneration_countsOccupiedOnly`, `incGeneration_crosses63_keepsEightBitAge`, `incGeneration_wrap_preservesLookup` |
| `HashTable::clear` / `resize` | `clear_parallelRanges_emptiesEveryBucket`, `resize_newStorage_keepsAlignmentAndCapacity` |
| `HashTable::dump` / `load` | `dump_newTable_readableByLegacyReader`, `load_legacyDump_restoresFields`, `load_truncatedDump_preservesLiveTable` |
| Shared access | `probe_competingWriters_survivesBucketContention` |
| Loader and allocation | `load_missingFooter_preservesLiveTable`, `load_extraPayload_preservesLiveTable`, `load_invalidCount_preservesLiveTable` |
| Position identity | `probe_vcnAndSkipKeys_separatesSameBoard` |
| Paired match driver, plan and protocol | `test_runMatch_threads_freezesAndSendsToBothEngines`, `test_validatePlan_invalidThreads_rejects` |

See the [class A audit](../design/TT-02-atomic-entries.md) for the storage design.
The paired driver defaults to one thread per engine.

### Predeclared self-play conditions

Run a diagnostic match for each STC family (Freestyle, Standard, Renju),
seed 42, four pairs per rule, 4 threads per player, one worker, 128 MiB,
3,000 nodes per turn, draw at 225, H0 0 / H1 +10, α = β = .05,
minimum and cap four pairs. Stop and invalidate on any failed pair.

## Completion criteria

- Before code, complete the class A design and derived-state audit described
  in the [guide](../instruction/TT-02-atomic-entries.md). Document the
  consistency guarantees and any remaining collision risks.
- Verify old/new dumps both ways, live-assert tests, sanitizer runs, all ten
  one-thread search checks and targeted zero-tag, VCN and replacement cases.
- Run contended AB and MCTS/VCF workloads under ThreadSanitizer. Require
  zero reports on shared TT accesses. Record unrelated findings separately.
- Compare single-thread cost and parallel throughput with TT-01 alone.
  Include a multi-thread self-play comparison and document the tradeoff.

## Results · 2026-12-26

Adapted `TTEntry::load/store` from Momoku
`ec762459468a8b76e6039a806317c781e4e791c3`, `src/tt.cpp`, into
[`TTEntry::readSnapshot/writeSnapshot`](../../search/hashtable.cpp).
Adapted the generation boundary scenarios from
`tests/search_tests.cpp::test_search_params_metadata_and_rule_isolation`
to [Rapfi's 8-bit age](../../tests/hashtable_tests.cpp). Kept Rapfi's
depth byte, move offset, five-slot replacement and unconditional refresh.
The [design](../design/TT-02-atomic-entries.md) covers mixed reads,
lost updates and the temporary memory cost of transactional load.

### Correctness

- Before the port, TSan reported races in probe, store, refresh and
  generation access. A complete LZ4 frame advertising two buckets and
  containing just one failed the live-table preservation test.
- Clang 21.1.8, x64 AVX512VNNI, `-DBUILD_TESTS=ON -DENABLE_LTO=OFF`.
  The `-UNDEBUG` assertion sentinel aborted with exit 134. CTest passed
  3/3 targets, 477/477 C++ tests including 26 TT tests, and 54 Python tests.
  Three planned cases reuse TT-01's `probe_clearedZeroTag_returnsMiss`,
  `probe_occupiedZeroTag_refreshesGeneration` and
  `store_matchingOccupiedTag_retainsBestMove`. Compile-only checks also
  passed for the TT translation unit with GCC 15 and Emscripten with and
  without pthreads. The layout and lock-free assertions apply on every build.
- Replayed Freestyle `h7g5j7k5l9d6` with TRACEBOARD and TRACESEARCH.
  The board showed six stones and key `e80a046600000000`. After clear,
  static eval was +164 and the probe missed. Generation 63 → 64 retained
  the correct replacement order. At 255 → 0 the high-depth record hit
  twice and became current. AB skip and VC2/VC3 keys remained distinct.
- All ten 1T `engine_bench.py verify` checks matched. Classical BENCH
  `13847260 / faff749a`, network `3640842 / d0c6a886`, six MCTS cases
  and both VCN goldens. All 24 depth-10 `tests/vcn_measure.sh` rows
  matched on eval, depth, nodes and move.
- Independent VER 001 reader and writer fixtures cover native field offsets,
  nonzero padding, altered XOR payload, incomplete buckets, missing frame
  footer, extra payload and invalid counts. Failed loads kept the old dump
  byte-for-byte. Each PGO binary also dumped an occupied 256 KiB table
  after 50,000 nodes. The other version loaded and re-dumped it with all
  144,164 compressed bytes identical in both directions.

### Sanitizers

Configured the same test preset with C++ Release flags
`-O1 -gline-tables-only -DNDEBUG -fno-omit-frame-pointer` plus
`-fsanitize=thread` or `-fsanitize=address,undefined` separately.

- TSan passed 477/477 with zero warnings, including the four-thread
  hot-bucket test and MCTS graph reclamation. The [protocol stress
  run](../../tests/tt_parallel.py) also had zero reports. AB and MCTS/VCF
  each returned six legal Standard moves with four threads, alternating
  fixed-node and stopped searches, resizing and clearing between runs.
  VCTHREAD 0, 1 and 2 exercised ordinary search, VC3 and VC2.
- ASan and LeakSanitizer found no memory errors or leaks in 477 tests.
  The sandbox blocked LeakSanitizer's exit check, so the full binary
  was rerun on the host. All 26 TT tests also passed in isolation with
  UBSan set to halt at the first error.
- **Separate UBSan findings.** The full suite on both TT-01 (462 tests)
  and TT-02 reported the same six source locations. The AB reduction
  passes deltas outside the `Value` enum range (`search/ab/search.cpp:1223`,
  `search/ab/parameter.h:282` at two columns). The move sorter and test
  oracle compute `begin + 1` on an empty range with a null pointer
  (`search/movesort.h:78`, `tests/movesort_tests.cpp:72`).
  `SimpleVCF::vcfEntry` forms an out-of-range stack pointer at
  `search/mcts/search.cpp:87`. No UBSan diagnostic involved TT storage.
  Those paths remain unchanged.

### Parallel self-play

The [paired runner](../../scripts/paired_match.py) now records `--threads`
in the existing plan field and sends the chosen count to both players.
The predeclared mix9svq run replayed 12/12 pairs, with zero exclusions or
illegal moves. Candidate wins/draws/losses were 5/0/3 in Freestyle,
2/0/6 in Standard and 4/0/4 in Renju. All three results were inconclusive.
These 24 fixed-node games check legality and replay. They do not establish
a strength change or cover timed play.

### Cost against TT-01

Both x64-clang-AVX512VNNI binaries used fresh PGO profiles trained with
built-in and network BENCH, plus LTO. The control was the working tree
before TT-02. Only `search/hashtable.cpp` and `.h` differed among engine
sources. Both SEARCH-21 options stayed off. See the
[reproduction commands](../instruction/TT-02-atomic-entries.md#reproduce-the-tt-02-checks).

Intel i7-1165G7, 24 W sustained limit. Five interleaved pairs per 1T workload
with alternating order. Percentages compare candidate and control medians.
Brackets give the minimum and maximum paired changes. A direction is
**not shown** where that interval includes zero. The 1T counters cover
the whole process including Move Bench.

| 1T BENCH | Cycles:u | Instructions:u | Branch misses:u |
|---|---|---|---|
| Classical | +1.45% [−1.72, +2.40] | +0.31% [+0.31, +0.31] | −0.28% [−0.79, −0.20] |
| mix9svq | +1.01% [−1.91, +1.99] | +0.09% [+0.09, +0.09] | −0.01% [−1.25, +0.69] |

Median process cycles increased from 24.855 to 25.215 billion on
classical and from 29.539 to 29.837 billion on network. Both builds
searched identical trees in all pairs. The small instruction increase
repeated on both workloads. A cycle penalty was not shown.

The 4T Standard trials used three opening stones, 256 MiB, a fresh process
per trial and the engine's reported search NPS. Requested budgets were
800,000 nodes for AB and 250,000 for MCTS. The wide spread in the first
run prompted a separate ten-pair repeat under the same settings.

| 4T workload | Pairs | Control NPS | TT-02 NPS | Change [pair range] |
|---|---:|---:|---:|---|
| mix9svq AB | 5 | 1,042,000 | 943,000 | −9.50% [−43.14, +9.60] |
| MCTS/VCF | 5 | 113,000 | 106,000 | −6.19% [−26.39, +10.62] |
| mix9svq AB | 10 | 1,100,000 | 1,080,000 | −1.82% [−13.35, +30.02] |
| MCTS/VCF | 10 | 346,000 | 334,500 | −3.32% [−11.76, +6.29] |

All 60 moves were legal. Both four-thread medians were lower in each run,
but all pair ranges crossed zero. The large change in absolute MCTS rates
between runs is another reason to keep them separate. A repeatable
throughput penalty was not shown. Keep the race fix with the measured
instruction cost. The TT still permits mixed snapshots and lost stores.
