# SEARCH-24 — Three small upstream corrections

**Status:** done 2026-12-28. 607/607 C++ tests, CTest 6/6. One Freestyle network benchmark entry changed.

**Class:** B (part 1 changes a defence list), parts 2 and 3 are class C

**Suggested Codex effort** · Medium

[Execution guide](../instruction/SEARCH-24-small-upstream-fixes.md) · [Review note](../notes/2026-12-28-momoku-upstream-review.md)

## Decision

Verify each part independently.

1. **Freestyle four-three block** (upstream `140bc17`). `findB4InLine` in
   [movegen.cpp](../../game/movegen.cpp) scans backward first and accepts the first four point without a
   check in Freestyle. That point can belong to another five. The true block and its counter-threes are
   then missing from the defence list. 5 of 186,091 calls in real searches.
2. **Foul reply at a lost Renju root** (upstream `7dfcb38`). If Black's only block is a foul, the root
   list is empty and `SearchEngine::tryTrivialBestmove` in [searchengine.cpp](../../search/searchengine.cpp)
   plays the first empty square, even if it is that foul. Prefer a legal square.
3. **`enum Value` without a fixed type** (upstream `10cb90b`). A full window of 60,002 is outside the range
   of the enum, which is undefined. Declare `enum Value : int` in [types.h](../../core/types.h).

No Elo gain is assumed. Part 1 can change a rare Freestyle node. Part 2 changes exceptional
root replies and the fallback when all moves are blocked. Part 3 should preserve all outputs.

**Measure** the generated list, root reply and enum range directly, then compare signatures
and run paired regression for changed play.

## Code reuse

You may copy relevant code and tests directly from upstream Rapfi `test` or Momoku, verbatim
or with local adaptations. Write and run the failing tests first. See the
[reusable sources and licence notes](../instruction/SEARCH-24-small-upstream-fixes.md#direct-code-reuse).

## Tests to write before implementation

| Function | Test cases |
|---|---|
| Shared Freestyle helpers | `freestylePatternAfterAttack_edge_matchesPlayedBoard`, `freestyleFourCompletionOffset_bothRays_selectsRealFive`, `freestyleFourCompletionOffset_onlyOneRay_selectsIt`, `freestyleFourThreeHasCounterFour_twoCandidates_usesActualBlock` |
| `findB4InLine` through `generate<DEFEND_B4F3>` | `generateDefendB4F3_freestyleFourBehindAttack_listsTrueBlock`, `generateDefendB4F3_freestyleMirroredLine_listsTrueBlock`, `generateDefendB4F3_standardOverlineBehind_unchanged`, `generateDefendB4F3_renjuFoulFour_unchanged` |
| `tryTrivialBestmove` | `tryTrivialBestmove_renjuOnlyBlockIsFoul_playsLegalSquare`, `tryTrivialBestmove_everySquareIsFoul_playsFirstEmpty`, `tryTrivialBestmove_legalSquaresBlocked_playsLegalSquare` |
| `generateRootMoves` | `generateRootMoves_allBlockedRenjuBlack_skipsFouls`, `generateRootMoves_internalWhitelist_preservesOrder`, `generateRootMoves_provisionalFoulLegal_keepsIt`, `analyzeMoves_realFoul_rejectsIt` |
| `Value` and `operator-` | `value_fullWindow_represents60002`, `value_negativeWindow_representsMinus60002`, enum sanitizer and `static_assert` on the underlying type |

## Completion criteria

- For copied or adapted code and tests, record the source commit, file, symbols, destination
  and changes in the task results. Preserve the applicable notices and licence terms.
- Confirm `-UNDEBUG` on `rapfi_tests`, register new files in `TEST_DRIVER_SOURCES`, and run the
  named tests. List and test any additional changed function before implementation. Verify the
  full defence set in the guide, including `4,11`. Check that the Renju
  reply is legal and unblocked when possible, the mate score is unchanged and the enum sanitizer
  accepts both full windows.
- For each part run all ten `scripts/engine_bench.py verify` cases, plus `tests/vcn_measure.sh`
  for shared move generation and root changes. Expect identity for parts 2 and 3 in normal suites.
  Trace any part 1 difference to Freestyle. Record changed signatures and run predeclared paired
  regression on affected rules if search output changes. Check the exceptional Renju root directly.

## Verification plan (2026-12-28, before implementation)

Use the upstream Rapfi helpers and the matching tests listed above. Exercise the private
trivial path through a normal engine search. Also test
`tryTrivialBestmove_firstLegalBlocked_prefersUnblocked` and
`generateRootMoves_renjuWhite_keepsBlackFoul`. Check the packed TT and dump with the existing
legacy reader/writer tests and compare database record bytes before and after part 3.
Use separate AVX512VNNI test builds or snapshots for each step, with assertions on the test
target. Compare each step to its predecessor.

Run a paired regression for both affected rules even if the ordinary signatures match.
Use the TEST-01 STC books, seed 42, 12 pairs per rule, one thread, 128 MiB, mix9svq,
2,000 nodes per turn, draw at 225 plies, H0 = 0 and H1 = +10 Elo, alpha and beta 0.05,
minimum and cap 12. Compare part 1 to the original for Freestyle and part 2 to part 1
for Renju. Replay all games. This fixed-node check makes no strength claim.

## Results (2026-12-28)

### Source and scope

All three changes came from upstream Rapfi `test` by dhbloo, in the same paths under
`Rapfi/`. The files retain the Rapfi GPL-3.0-or-later copyright and warranty notices and
carry the local modification date. The tests are local, using the guide's positions and
the existing SEARCH-21 false-positive shape. No Momoku source or test was imported.

| Source | File and symbols | Local changes |
|---|---|---|
| [140bc17](https://github.com/dotb1ue/rapfi/commit/140bc17dc88f7e455318f061b3cd3fe792bfaba7) | `game/wincheck.h` — `freestylePatternAfterAttack`, `freestyleFourCompletionOffset`, `freestyleFourThreeHasCounterFour`. `game/movegen.cpp` — `findB4InLine` | Copied the shared resolver and its callers. Corrected the comment on the remaining Standard and Renju scan. |
| [7dfcb38](https://github.com/dotb1ue/rapfi/commit/7dfcb38dc7609c43891bf747f5b9b2e3a48dd658) | `search/searchengine.cpp` — `generateRootMoves`, `SearchEngine::tryTrivialBestmove` | Adapted the two fallback paths around the existing whitelist return. Kept the empty-board and no-empty-square cases. |
| [10cb90b](https://github.com/dotb1ue/rapfi/commit/10cb90bbd2902ae28b748c04fe5a74c980d05022) | `core/types.h` — `Value` | Copied the fixed `int` declaration. No operator or score constant changed. |

### Focused checks

- The original generator failed the exact-list assertion with
  `2,7 3,8 1,9 4,9 2,10 3,11 6,14`. It now returns
  `1,9 2,10 3,11 4,11 3,12 1,14 6,14`. The mirrored case, Standard overline
  and Renju forbidden four passed before and after. The quick-win check finds the
  counter-four at the actual block.
- With raw coordinates and one thread, the supplied Renju `BOARD` changed from
  `0,0` to `6,0`. Both reported `-M0` at depth zero and zero nodes.
  `YXBOARD` plus `YXSHOWFORBID` printed `FORBID 0000.` on both builds.
  The old engine also failed the blocked first legal move, all legal moves blocked
  and forbidden root candidate tests. The new fallback tries an unblocked legal move,
  then the first legal one, then the first empty square. White and legal provisional
  fouls survive. The internal whitelist keeps the input order. `analyzeMoves` rejects
  the real foul before handing off the list.
- Before part 3, Clang 21 diagnosed invalid enum loads for both `60002` and `-60002`.
  Both [sanitized runs](../instruction/SEARCH-24-small-upstream-fixes.md#repeat-the-enum-check)
  now exit successfully.

### Search measurements

Used snapshots of the working tree in `build/search24/` with the Clang
`x64-clang-AVX512VNNI` test preset, `BUILD_TESTS=ON`, LTO and PGO off.
The original includes the local changes present before SEARCH-24. No release was installed.
Each comparison uses the previous step as the control.

The built-in benchmark stayed at `13847260 / faff749a`. The network benchmark changed
from `3640842 / d0c6a886` to `3666497 / 54ea0af6` in part 1. To isolate the cause,
I logged each benchmark entry's node count and root evaluation, then relinked the
same diagnostic build with just the original `game/movegen.cpp` object. That restored
the old signature. Only entry 4 (Freestyle, 20×20, depth 19,
`f5e3b7h5g3g4i6e4h4d4f2i5f4f6e5d6d7e7f8`) differed. It went from 856,290 nodes
and −28 to 881,945 and −59. This accounts for all 25,655 additional nodes.
All three Standard and three Renju entries matched.

The paired runs used two workers and the plan above. The candidate scored 10 wins,
4 draws and 10 losses in Freestyle and 12 wins, 0 draws and 12 losses in Renju.
The move sequences matched across colors in every pair. All 48 games replayed
with the original checker. No exclusions or failures. Both runs were inconclusive
at the cap. These runs cover neither timed play nor multithreaded search.

### Packed scores

Part 2 and part 3 independently stored and reloaded −30,000, −137, 0, 142 and
30,000 in a 1 KiB TT and in raw YXDB V2 records. The VER 001 dump (126 bytes)
and database (118 bytes) each compared byte-for-byte equal across builds.
The legacy reader and writer checks in [hashtable_tests.cpp](../../tests/hashtable_tests.cpp)
also cover the 12-byte entries, 64-byte buckets and signed 16-bit value and evaluation.
`Database::DBValue` remains signed 16-bit. The wider intermediate window is never a
stored score.

### Final checks

Both new files are registered in `TEST_DRIVER_SOURCES`. The test compile commands
ended the assertion flags with `-DNDEBUG -UNDEBUG`. The deliberate
`--check-asserts-live` failure exited 134. All 19 named cases passed in the final
607/607 C++ run. CTest passed 6/6.

| Change versus previous step | `engine_bench.py verify` | `vcn_measure.sh` at depth 10, excluding elapsed time |
|---|---|---|
| Freestyle completion | 9/10 identical, network change traced above | 24/24 identical |
| Renju root fallback | 10/10 identical | 24/24 identical |
| Fixed `Value` type | 10/10 identical | 24/24 identical |
