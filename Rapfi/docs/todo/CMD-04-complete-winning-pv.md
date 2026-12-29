# CMD-04 — Complete short winning lines in final AB output

**Status:** done 2026-12-26

**Class:** C (final search display only)

**Suggested Codex effort** · High

[Execution guide](../instruction/CMD-04-complete-winning-pv.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Scope

When the final alpha-beta output shows a forced win but its principal
variation (PV) ends early, try to display a verified continuation. Port the
replay loop and forced-reply cases of `complete_pv_from_tt` from
[Momoku PR 97](https://github.com/mglyn/momoku/pull/97). Adapt `probe_readonly`
if TT hints are needed. Apply the port only to the final printed copy.

The [Renju example](../instruction/CMD-04-complete-winning-pv.md) returned
`I5` in both engines. Rapfi reported `+M9` and printed five moves. Momoku
showed a legal nine-move win. The task concerns how much of a winning line
a user can inspect. It does not establish a unique continuation.

## Tests to write before implementation

| Function or proposed helper | Test cases |
|---|---|
| `completeWinningPv` | `completeWinningPv_renjuP109_replaysWhiteWin`, `completeWinningPv_alreadyTerminal_keepsPrefix`, `completeWinningPv_missingOrAmbiguousReply_stopsSafely` |
| Legality and bounds | `completeWinningPv_forbiddenOrOccupiedMove_rejectsTail`, `completeWinningPv_passOrWrongSide_stops`, `completeWinningPv_mateLimit_capsLength` |
| `SearchPrinter::printSearchEnds` | `printSearchEnds_bestWorker_usesSelectedRoot`, `printSearchEnds_stalePreviousPv_keepsCurrentMove`, `printSearchEnds_nonWinningScore_keepsOriginalLine` |
| Read-only lookup if needed | `peek_matchingEntry_leavesGenerationUnchanged`, `peek_emptyZeroTag_returnsMiss`, `peek_validHit_matchesProbePayload` |
| Tactical evidence | `completeWinningPv_uniqueLegalBlock_finishesWin`, `completeWinningPv_quietOrStaleHint_stops`, `completeWinningPv_singleThreat_blocksWithoutTable`, `completeWinningPv_wrongSideHasFive_doesNotAppendLoss`, `completeWinningPv_engineLimit_capsLongLine`, `completeWinningPv_nonExactHint_rejectsBranch` |
| Output guards | `printSearchEnds_specialModes_keepOriginalLine`, `printSearchEnds_matchingPreviousPv_replaysLine` |
| Protocol | `tests/winning_pv.py` checks the P1-09 move and score and a unique legal Renju block in BRIEF with one and four workers. |

## Completion criteria

- A deterministic fixture with a verified tail prints a legal line ending
  in a win for the expected side. When evidence runs out, preserve the
  verified prefix. Avoid claiming that every legal continuation is forced.
- Check final output with one and multiple workers. Preserve the search
  result, root PV storage, TT contents, board state, scores and node counts.
  Leave MCTS, VCN, balance searches and intermediate reporting unchanged.
- Run live-assert tests, all ten identity comparisons and a protocol test
  checking the actual `Bestline` text and returned move.

## Results on 2026-12-26

Only the final AB `Bestline` path in `SearchPrinter::printSearchEnds`
uses the new helper. It runs after worker selection and the database
override. A longer previous iteration must start with the selected move.
The helper replays a copy on a board with no worker or evaluator, up to
the reported distance, remaining spaces and AB's 256-ply limit. It skips
`+M*`, non-winning scores, VCN and balance searches. The output modes and
conditions for emitting a line are unchanged.

### Source and limits

The port uses Momoku `ec762459468a8b76e6039a806317c781e4e791c3`.

| Source | Rapfi destination and changes |
|---|---|
| `src/search.cpp`, `complete_pv_from_tt` | `search/ab/winningpv.cpp`, `completeWinningPv` replays the prefix, completes immediate wins and legal blocks, and checks the last flex-four sequence on the board. |
| `src/tt.cpp`, `TranspositionTable::probe_readonly` | `search/hashtable.cpp`, `HashTable::peek` shares the occupied-tag check and snapshot decoding with `probe`. Only `probe` refreshes generation. |
| `tests/search_tests.cpp`, `test_pv_completion_across_forced_moves_and_tt` and P1-09 | `tests/winningpv_tests.cpp` adapts the tactical, worker, generation and replay cases. `tests/winning_pv.py` drives Rapfi over pipes. |

When multiple legal moves fit, only an exact TT mate with the right sign
and distance can select a branch. The move must also fit the current
threat. A defence against a flex four always requires this evidence. The
helper stops without guessing when the evidence runs out. It omits
Momoku's speculative fallbacks and deeper threat shortcuts.

### Position and regression checks

- Before the change, the selected-worker assertion failed and the protocol
  returned `4,7` with just `Bestline E8` on `c5d8c6f8c7g8c9o1c10`.
  With 1 and 4 threads it now prints `E8 H8 C8` at `+M3`, still returning
  `4,7`. Black cannot block C8 because that would form an overline.
  Both one-thread runs used 22 nodes.
- At depth 12 with mix9svq, BRIEF and unconverted coordinates, P1-09
  returned `8,4` at `+M9` with 1 and 4 workers. Both one-thread searches
  used 4,935 nodes. With a cold table the line stopped safely at
  `I5 I10 I9 H9 H11`. White then has three flex-four points. The
  controlled test gave exact hints for J5, G7 and F8 and verified a
  White five on K3, including legality of each move and identical table
  dumps before and after replay. This is one verified line.
- Clang `x64-clang-AVX512VNNI` check builds, LTO and PGO off, compared
  against the same working tree before CMD-04. All 497 C++ tests passed
  with `-UNDEBUG` and the false-assert sentinel exited 134. Five
  consecutive C++ runs passed after waiting for worker initialization
  in the printer fixture. All three CTest suites passed, including 54
  Python tests.
- `engine_bench.py verify` reported `identical` on all ten cases.
  Built-in BENCH stayed at `13847260 / faff749a` and network BENCH
  at `3640842 / d0c6a886`. All 24 depth-10 `vcn_measure.sh` rows
  matched on evaluation, depth, nodes and returned move.

### Final print cost

One worker on CPU 2, BRIEF, empty TT, output discarded through a stream
buffer. Compared the original and updated `searchoutput.cpp` linked
against the same optimized engine objects. Each of five alternating
pairs timed 20,000 calls to `printSearchEnds` with a steady clock after
1,000 warmups per position. Times exclude search and terminal I/O.

| Ambiguous Renju position | Old median (µs) | New median (µs) | Median added per call (µs), paired range |
|---|---:|---:|---:|
| P1-09, five-ply prefix | 0.35 | 4.82 | 4.47 [4.38, 4.78] |
| `d8o1e8o3f8o5`, G8 with two legal blocks | 0.27 | 4.01 | 3.71 [3.42, 3.96] |
