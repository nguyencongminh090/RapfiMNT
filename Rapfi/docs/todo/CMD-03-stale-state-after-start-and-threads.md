# CMD-03 — State kept across a board-size change and a thread-count change

**Status:** done 2026-12-26

**Class:** C (protocol plumbing). The default single-session `BENCH` must not move.

**Source:** review on 2026-12-26. Bug 1 is also fixed upstream in `e847ce0`.

## Problems

1. **`START` with another size keeps the search caches.** The position key does not contain the board
   size, so the TT and the MCTS graph return data of the old board. MCTS at 20, then `START 15` with
   the same stones, crashes (SIGSEGV). Alpha-beta at depth 10 returned -198 instead of -345.
2. **`INFO thread_num` keeps the old LMR table.** The table depends on the thread count, but only
   `ABSearcher::clear` built it, and `setNumThreads` does not call `clear`. A client that sends
   `START` first and `INFO thread_num 1` second searches with one thread and the table of the
   default thread count.

## Fix

1. `start()` clears all search memory when the size changes. The same size and `RESTART` keep it.
2. `ABSearcher::searchMain` builds the table from the pool that is about to search. This also covers
   a searcher that was replaced or never cleared. `clear` no longer builds it.

## Function → test-case list (`tests/gomocup_tests.cpp`)

- `start_boardSizeChanged_clearsTranspositionTable`
- `start_sameBoardSize_keepsTranspositionTable`
- `restart_keepsTranspositionTable`
- `searchMain_threadCountChangedAfterStart_rebuildsReductionTable`

Plus the binary reproduction: MCTS at 20 then 15, and `START` / `INFO thread_num 1` order.

## Results (2026-12-26)

- 407/407 tests with asserts live. Before the fix, the size-change test and the thread-count test
  failed at the expected assertion; the two "keeps" cases passed.
- `engine_bench.py verify` against `73df962`, without SEARCH-19: identical on all 10 cases.
- Binary reproduction, 1 thread, Freestyle, network config: MCTS 20 → 15 no longer crashes, and
  alpha-beta gives the same move and values for every order of `START` and `INFO thread_num`.
- **Side effect on old data:** a harness that sent `START` before `INFO thread_num 1` searched with the
  LMR table of the default thread count. Both sides of such a match had the same table. The Elo effect
  was not measured.
