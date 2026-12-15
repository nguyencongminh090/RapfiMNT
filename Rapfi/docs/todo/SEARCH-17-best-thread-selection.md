# SEARCH-17 — AB: order-dependent best thread selection with losing threads

**Status:** in progress (2026-12-15). Code and unit tests done on branch `fix/pick-best-thread`;
multi-threaded self-play not measured yet.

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
- Self-play: not run.
