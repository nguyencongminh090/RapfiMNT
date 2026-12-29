# SEARCH-24 — Execution guide

[Task](../todo/SEARCH-24-small-upstream-fixes.md) · [Evidence](../notes/2026-12-28-momoku-upstream-review.md)

All coordinates need `coord_conversion_mode = "none"`. The installed config flips the Y axis. The setup
block of the review note makes a private config.

## Direct code reuse

You may copy implementation code and tests directly from upstream Rapfi `test` or Momoku.
List each imported helper and its dedicated test in the task before coding.

Keep the three changes independently testable even when copying the upstream patches.

1. [`140bc17`](https://github.com/dotb1ue/rapfi/commit/140bc17dc88f7e455318f061b3cd3fe792bfaba7) shares the Freestyle
   completion helpers between `Rapfi/game/wincheck.h` and `Rapfi/game/movegen.cpp`.
2. [`7dfcb38`](https://github.com/dotb1ue/rapfi/commit/7dfcb38dc7609c43891bf747f5b9b2e3a48dd658) changes `generateRootMoves`
   and `tryTrivialBestmove` in `Rapfi/search/searchengine.cpp`. Preserve local whitelist handling.
   Momoku's `test_renju_search_tactics` in [`tests/search_tests.cpp`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/tests/search_tests.cpp#L3401)
   also supplies legal-move and overline examples.
3. [`10cb90b`](https://github.com/dotb1ue/rapfi/commit/10cb90bbd2902ae28b748c04fe5a74c980d05022) fixes the underlying
   type of `Value` in `Rapfi/core/types.h`.

Follow the [reuse guide](../notes/2026-12-26-momoku-reuse.md#how-to-port-a-slice).
Preserve copyright, licence and warranty notices. Mark modifications and their date.
Keep Momoku imports GPL-3.0-only and retain Rapfi's GPL-3.0-or-later notices.

## Part 1: Freestyle four-three block

A line example has attacker stones at −5, −2, −1 and +2 from the four-three square `c`.
Today the function returns `c−3`. The five is completed at `c+1`.

Save this position as `b4.txt`. Black is to move and White has a four-three at `3,11`.

```text
0 15 6,2 5,0 5,3 1,4 1,3 5,2 1,0 4,4 3,4 6,5 4,6 3,6 5,7 7,4 5,6 5,5 4,5 2,3 8,5 6,7 6,6 8,4 7,6 8,6 7,9 6,8 5,9 2,4 2,2 6,9 4,8 6,10 6,11 3,9 5,10 5,8 7,10 4,7 2,5 7,12 10,4 9,8 5,12 4,13 10,5 4,0 6,3 10,6 9,4 9,5 11,7 11,6 12,6 9,7 7,2 8,3 11,4 7,8 8,8 8,1 10,3 11,2 12,4 13,4 10,1 10,2 9,6 12,5 10,7 13,2 12,2 3,10 2,11 10,8 7,5 4,2 4,1 13,3 13,1 9,1 8,2 13,6 13,5 6,0 3,0 11,8 10,10 12,8 13,8 9,9 9,10 11,10 10,9 2,9 11,9 5,13 4,10 3,13 2,13 4,12
```

`b/probe b4 b4.txt 20000` gives the following defence lists.

| Version | Moves |
|---|---|
| Local | `2,7 3,8 1,9 4,9 2,10 3,11 6,14` |
| With fix | `1,9 2,10 3,11 4,11 3,12 1,14 6,14` |

`freestyleFourThreeHasCounterFour` in [wincheck.h](../../game/wincheck.h) already answers this correctly
with its local lambdas `completionOffset` and `afterAttack`. If both rays qualify, it tests the
backward candidate after the attack. Extract `freestylePatternAfterAttack` and
`freestyleFourCompletionOffset` as in upstream. Use the same resolver in both paths. Keep
Standard and Renju unchanged. Correct the scan comment. The completion is unique, but the
first four point behind the attack need not be it.

## Part 2: lost Renju root

```text
START 15
INFO RULE 4
INFO TIMEOUT_TURN 500
BOARD
0,1,1
1,0,2
0,2,1
2,0,2
0,3,1
3,0,2
1,1,1
4,0,2
2,2,1
12,12,2
3,3,1
13,1,2
5,0,1
9,13,2
DONE
```

Save it as `lost.txt` in the setup directory. Send it to `$ENGINE`, wait for the move line, then
send `END`. A fixed sleep can abort a cold search. The engine answers `0,0`. Repeat with
`YXBOARD` in place of `BOARD` and send `YXSHOWFORBID` after `DONE` and before `END`.
It prints `FORBID 0000.`, so that square is a foul. The upstream example returns `6,0`.

- In `tryTrivialBestmove` prefer an unblocked legal square, then any legal square, then the
  first empty square. Keep the mate score and the return value.
- In the all-blocked branch of `generateRootMoves` skip fouls for Black in Renju.
- Keep the early return for a prevalidated `rootMovesWhitelist`. The protocol's `analyzeMoves`
  must still reject real Black fouls before building that list. Test both entry points.

## Part 3: `Value`

Declare `enum Value : int`. Clang can already pick `int` for the unfixed enum, so
`std::underlying_type_t<Value>` alone does not catch the original bug. Read
`VALUE_INFINITE - (-VALUE_INFINITE)` and its negative from runtime inputs in an enum-sanitized
test (`-fsanitize=enum -fno-sanitize-recover=enum`). The old build diagnoses an invalid load.
Verify the packed TT, database and dump formats independently of the in-memory enum.

### Repeat the enum check

From `Rapfi/`, compile just the two tests with Clang. Run each in its own process so a
failure on the positive window cannot hide the negative case.

```sh
mkdir -p build/search24
clang++ -std=c++17 -O1 -UNDEBUG -fsanitize=enum -fno-sanitize-recover=enum \
    -x c++ - -o build/search24/window <<'CPP'
#include "tests/value_tests.cpp"
int testsPassed, testsRun;
int main(int argc, char **) {
    if (argc == 1) value_fullWindow_represents60002();
    else value_negativeWindow_representsMinus60002();
}
CPP
build/search24/window
build/search24/window negative
```
