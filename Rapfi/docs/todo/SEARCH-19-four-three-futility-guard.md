# SEARCH-19 — Guard reverse futility against an opponent four-three

**Status:** done 2026-12-26

**Class:** B (changes alpha-beta pruning; `BENCH` moves on purpose)

**Source:** upstream `dcf1507`.

## Decision note

- **What:** Step 8 (reverse futility) does not cut when the opponent has a `C_BLOCK4_FLEX3` cell.
  The `!oppo4` guard of SEARCH-01 and the consecutive-B4 guard stay.
- **Expected:** fewer wrong static cutoffs in front of a forcing reply, for more nodes per depth.
- **Upstream measurement** (FishTest, 1 thread, NNUE, 10+0.1): F15 +2.1, F20 +11.6, S15 +9.6,
  R15 +3.7. Upstream measured it on top of its continuation history, which this repo does not have.
- **How measured here:** new `BENCH` values, then self-play against `73df962`.

## Function → test-case list (`tests/razor_tests.cpp`)

- `trustsFutility_noThreats_returnsTrue`
- `trustsFutility_opponentFourThree_returnsFalse`
- `trustsFutility_selfConsecutiveBlockFour_returnsFalse`
- `trustsFutility_singleBlockFour_returnsTrue`
- `trustsFutility_boardWithOpponentFourThree_returnsFalse` (real board, both colours)

## Results (2026-12-26)

- 412/412 tests with asserts live.
- `BENCH` with this change alone (SEARCH-20 moves it again): built-in `18322302 / b7d2fd11` (nodes +4.0 %), network `4315214 / cb266249` (nodes -5.9 %).
  The same on clang SSE, AVX2, AVX512 and AVX512+VNNI. The 8 MCTS and VCN goldens are unchanged.

### Self-play, this change alone

Against the same tree without it, both with CMD-03. Standard 15x15, 1 thread, 50,000 nodes per move,
256 MB, clang AVX512VNNI without PGO, 600 openings with both colours, 4 games at a time.

- 528 wins, 542 losses, 130 draws: **-4.1 Elo, 95 % [-13.3, +5.2]** from the pair scores.
- No gain shown. Upstream's +9.6 for Standard is outside this interval, but upstream had continuation
  history in the tree and played 10+0.1.
- **Not tested here:** Freestyle and Renju (skipped by the user), more threads, longer searches.
