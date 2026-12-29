# SEARCH-22 — Execution guide

[Task](../todo/SEARCH-22-false-five-ply-wins.md) · [Evidence](../notes/2026-12-28-momoku-upstream-review.md) · [Measurement guide](../process/measurement.md)

## Direct code reuse

You may copy implementation code and tests directly from upstream Rapfi `test` or Momoku.
List each imported helper and its dedicated test in the task before coding.

- In upstream `Rapfi/game/wincheck.h`, [`1dea50d`](https://github.com/dotb1ue/rapfi/commit/1dea50d1ab8e7e8ea18e9f08850b0e6a33bc40b6)
  includes `B_FLEX4` in the counter-four check and [`ff0a541`](https://github.com/dotb1ue/rapfi/commit/ff0a5417ab96d45d69e429811cbd309843c44cf4)
  checks the actual forced reply. Preserve the local `vcfOnly` and `beta` gates. The upstream
  blanket `FORBID` check loses proven wins. The narrow filter alone fails the
  [four-corner case](#additional-renju-cases). Validate the extra legality check separately.
- Momoku's `test_renju_patterns_and_forbidden_moves` in
  [`tests/position_tests.cpp`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/tests/position_tests.cpp#L1619)
  includes a geometric run counter and legal histories. Keep the five-ply oracle independent of
  the shortcut and verify terminal draws separately.

Follow the [reuse guide](../notes/2026-12-26-momoku-reuse.md#how-to-port-a-slice).
Preserve copyright, licence and warranty notices. Mark modifications and their date.
Keep Momoku imports GPL-3.0-only and retain Rapfi's GPL-3.0-or-later notices.

## Freeze a reference before editing

Run the [setup](../notes/2026-12-28-momoku-upstream-review.md#setup) on a copy of the base. Run
`b/probe check "$E"/positions.txt 20000` both normally and with `NARROW=1`. Read the static results
separately from root search. The diagnostic's `useNew` switch also changes move generation and null
moves. Preserve the base results before comparing a rebuilt candidate. The patch is tied to the
original sources. Reusing the old binary after editing the engine tests nothing about the new code.

Fixture 6 has two winning first moves. Test the claimed four-three at `9,8` specifically.
After it, Black's `7,8` is a legal false double three with no four direction. The solver can
also win at `9,7`. Verify the threat and result independently of move ordering. The existing
`quickWinCheck_fourThreeBlockIsOpponentFlexFour_noWin` also has single fours and passes on
the base. Use the supplied fixtures to isolate the double-four bug.

## Additional Renju cases

These are extra inputs to `NARROW=1 b/probe check extra.txt 0`. Both histories are legal, White to move.

```text
2 15 2,1 1,0 3,1 5,0 4,1 0,1 1,2 0,5 1,3 6,1 1,4 6,5 5,2 1,6 5,3 5,6 5,4 10,11 2,5 12,11 3,5 11,10 4,5 11,12 14,14
2 15 7,2 7,3 8,7 7,5 9,7 7,6 10,7 6,4 6,6 8,4 9,9 0,0 8,9 0,4 5,6 12,13 5,7 13,11 5,8 12,1 8,6 2,14 9,5
```

1. **Four forbidden corners.** Base `29995`, narrow `0`, solver wins at `11,11`. The only four-making
   Black points are `1,1`, `1,5`, `5,1` and `5,5`. Each makes a double four, still illegal after the
   distant attack. Require `mate_in(5)`. This is a retention test the proposed narrow guard fails.
2. **Forced legal counter-four.** Both checks give `0` and the solver finds no win. After `7,4` the
   only block `7,7` is `FORBID` with a `B4` direction, but `checkForbiddenPoint` returns false.
   Require no static win, also with `vcfOnly`. This tests the reply path even on the base.

## Approach to validate

1. Share the test for `B_FLEX4`, `C_BLOCK4_FLEX3`, `D_BLOCK4_PLUS` and `E_BLOCK4` between the two
   shortcuts in [wincheck.h](../../game/wincheck.h). When only Renju Black provisional fouls remain,
   skip scanning if `p4Count(BLACK, FORBID)` is zero. Otherwise inspect all empties, including those
   outside the candidate range. A `FORBID` point with some direction `>= B4` warrants investigation.
   The [line argument](../notes/2026-12-28-momoku-upstream-review.md#false-five-ply-wins-search-22)
   covers same-line double fours encoded as `OL`.
2. After playing a four-three, test the actual forced block. For a `FORBID` reply require both a
   four direction and a legal Black move. A legal false double three alone does not refute the proof.
3. For White's non-VCF double three, isolate the case with masked fours and no ordinary counter.
   Try the attack on a scoped board. Check Black's post-move counts and any remaining masked four
   for legality. One attack with no legal counter suffices. A White stone may break a double four
   or an apparent double three, so discarding all current fouls before playing White is unsafe.
   This fallback is a review proposal. Its cost and search effect have not been measured.
4. Preserve `vcfOnly`, the Renju `beta` gate and Black's fake four-three check. Pass a low enough
   `beta` explicitly in tests. Leave the pattern tables, callers and VCN rules unchanged.

## Oracle and differential checks

Use separate stones, exact-five rules and complete legal replies. Only Renju foul legality may come
from `Board`. Verify terminal draws before taking a universal quantifier over replies. Specify how
no legal Black move is adjudicated for each test. The match referee scores a draw there.
Ordinary AB step 19 can score a loss. Keep this case separate from full-board draws and
check the oracle against direct enumeration on small endgames. Keep generated positions nonterminal.
The [diagnostic](../notes/2026-12-28-momoku-upstream-review.md#for-the-reviewer) has a last-cell
bug and caps records. Use fixed case counts for regression. A timed `gen` run is exploratory.
Check `pass` tokens when replaying search histories, and count both dropped and added claims.
