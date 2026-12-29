# TT-01 — Reject empty transposition table hits

**Status:** done 2026-12-26

**Class:** B (search correctness, existing TT encoding)

**Suggested Codex effort** · Medium

[Execution guide](../instruction/TT-01-empty-entry.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Decision

A cleared entry in [HashTable](../../search/hashtable.cpp) has a decoded key
of zero. A probe with zero low 32 bits accepts that entry, refreshes its age
and returns depth `-20`, evaluation `0` and `Pos::PASS`. A first store with
`Pos::NONE` can also inherit that pass. [AB search](../../search/ab/search.cpp)
accepts zero as a real static evaluation. The review reproduced a false hit
on a legal position. Its effect on move selection is unknown.

Port the occupancy predicate from Momoku’s [probe](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L282-L326)
and [same-key store check](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L172-L194).
Use Rapfi’s `depth8 != 0` as in `hashUsage()`. Adapt the upstream cold
probe and write test to cover both the real position and a synthetic key.
Keep the key, depth encoding, replacement score and dump format unchanged.

## Tests to write before implementation

| Function | Test cases |
|---|---|
| `HashTable::probe` | `probe_clearedZeroTag_returnsMiss`, `probe_emptySlot_doesNotRefreshGeneration`, `probe_occupiedZeroTag_refreshesGeneration`, `probe_storedZeroTag_returnsPayload` |
| `HashTable::store` | `store_firstZeroTagNone_keepsNone`, `store_zeroTagAfterGenerationWrap_usesReplacementScore`, `store_matchingOccupiedTag_retainsBestMove`, `store_shallowUpdate_preservesDeepEntry`, `store_shallowNonExactUpdate_keepsExistingMove` |
| `HashTable::clear` | `clear_storedZeroTag_restoresMiss` |
| Position regression | `probe_freestyleH7G5J7K5L9D6_coldTableMisses` |

## Completion criteria

- Demonstrate the failing probe and first store on the baseline. After the
  fix, a cold probe, a probe after storing and a probe after clearing give
  **miss → hit → miss** for zero and ordinary tags.
- Round-trip a real pass, no move, a board move, zero evaluation and valid
  negative depths. Keep protection against pass moves in history and ordering.
- Replay the Freestyle position in the [execution guide](../instruction/TT-01-empty-entry.md).
  Run the tests with assertions live and all ten search comparisons. Trace
  any changed result to a corrected hit before recording a new baseline.

## Results · 2026-12-26

Used Momoku `ec762459468a8b76e6039a806317c781e4e791c3` as a behavioral
reference. Adapted the occupancy and tag checks from `src/tt.cpp`
(`TTEntrySnapshot::occupied`, `TTEntry::save`, `TranspositionTable::probe`)
to `TTEntry::matches` in [hashtable.cpp](../../search/hashtable.cpp).
The [tests](../../tests/hashtable_tests.cpp) adapt the cold probe and write
sequence from `tests/search_tests.cpp::test_transposition_table_probe_and_cluster`.
Rapfi still rejects the entire shallow non-exact update, including its move.

- The built-in Freestyle replay reproduced key `0xe80a046600000000`.
  Before the change, TRACESEARCH reported depth −20, eval 0 and Pass
  after YXHASHCLEAR. The fresh evaluation was +164. The fixed trace
  reported `No TTEntry found.` The first-store NONE test failed on the
  original implementation and passed with the guard.
- The AVX-512 VNNI test binary tripped the assertion sentinel as expected
  and passed 436/436 tests, including 11 TT-01 cases. The tests cover both
  generation refresh and replacement scoring across generation wrap.
- All 24 depth-10 rows from `tests/vcn_measure.sh` matched on evaluation,
  depth, nodes and best move.
- `scripts/engine_bench.py verify` reported identical results for all ten
  cases on matching AVX-512 VNNI builds. Classical BENCH stayed at
  `13847260 / faff749a` and network BENCH at `3640842 / d0c6a886`.
  No baseline changed. Playing strength and concurrent TT access were
  outside this check.
