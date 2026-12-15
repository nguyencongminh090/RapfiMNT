# SEARCH-17 — AB: order-dependent best thread selection with losing threads

**Status:** done 2026-12-15. Tests 330/330, bench unchanged, self-play shows no loss of strength
(+1 Elo [-28, +31], 248 games). The open question in the decision note is not answered.

**Class:** B (changes the move and value chosen by a multi-threaded alpha-beta search).

**Source:** upstream PR dhbloo/rapfi#43 by mglyn (commit 65c2995), plus a tie-break change found in
review.

## Problem

`ABSearcher::pickBestThread` treated losing mates like winning ones (`std::abs`), so a losing thread
could replace a non-losing one, depending on the thread order. Losing and sentinel values also
entered the vote minimum, which hid the value differences between the other threads, and votes were
compared before their totals were complete.

## Decision note

- **What:** a win is preferred (shortest mate), then a vote among the non-losing threads only, then
  the longest resistance. The selection moved to the pure function `pickBestResult`
  (`search/ab/bestthread.h`) so that it can be tested.
- **Deviation from the PR:** threads that agree on the move always tie in votes. The PR broke that
  tie by value first, so a shallow thread with the highest value supplied the reported value, also
  with ordinary scores. That value drives `Opening::decideAction`. Here the depth comes first.
- **Expected:** no change with one thread. With several threads, never a losing move while another
  thread has a non-losing one.
- **Open question:** one shallow non-losing thread overrules several deeper threads that report a
  loss. If the loss is real, this can give up the longest resistance. Only self-play can tell.
- **How measured:** bench (one thread, must not move), then self-play with 4 or more threads against
  the previous `main`.

## Function → test-case list

`pickBestResult` (`tests/bestthread_tests.cpp`; every case except the fallback checks all orders):

- `pickBestResult_mixedLoss_neverPicksLosingThread`
- `pickBestResult_losingThread_doesNotDistortVotes`
- `pickBestResult_sameMove_picksDeepestNotHighestValue` (failed with the tie-break of the PR)
- `pickBestResult_sameMoveAndDepth_picksHighestValue`
- `pickBestResult_anyWin_picksShortestMate`
- `pickBestResult_winAndLoss_picksWin`
- `pickBestResult_allLosing_picksLongestResistance`
- `pickBestResult_invalidResults_areIgnored`
- `pickBestResult_noValidResult_fallsBackToMainThread`
- `pickBestResult_lossBoundary_countsAsLoss`
- `pickBestResult_winBoundary_countsAsWin`

## Results (2026-12-15)

- gcc, Release, AVX512+VNNI: 330/330 tests with asserts live (11 new).
- Bench unchanged: Nodes `17621937`, Hash `8c1f72e5`.
- Smoke run with 5 threads (3 searches of 1 s): a best move each time.

### Self-play against `main` 91d9a57

Standard 15x15, 4 threads, 0.5 s per move, 256 MB, clang AVX512VNNI without PGO, each opening played
with both colours. The new engine was a build with extra code that logged the old and the new
selection; that code is not in the repository. No time forfeits.

| Run | Openings | W-L-D (new) | Elo (95%) |
|---|---|---|---|
| 1, stopped at 157 of 400 games (user) | `op_std_main.txt`, from the start | 39-39-79 | 0 [-33, +33] |
| 2, 248 games | first 31 openings of that file, 4 rounds | 75-74-99 | +1 [-28, +31] |

- Run 2 repeated the openings that scored 14-19-29 in run 1. The four rounds gave 19-13-30,
  21-20-21, 16-17-29 and 19-24-19, so that score was within the noise of 62 games.
- The move differed from the old selection in 50 of 26640 selections. In 46 of them both moves had
  the same value; 4 were positions with both losing and non-losing threads.
- Four cases are too few to answer the open question. It needs a test on positions close to a loss.
- Freestyle, Renju, other thread counts and longer time controls were not tested.
- Local scripts and logs: `build/oppo4-ab/s17_run.sh`, `s17_sel.py`, `logs/s17_*` (not in git).
