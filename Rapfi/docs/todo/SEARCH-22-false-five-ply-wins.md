# SEARCH-22 — Correct five-ply wins and preserve proven threats

**Status:** done 2026-12-29. Narrow guard plus the double-three fallback. Both review findings in the comparison tool are fixed.

**Class:** B (search correctness, existing pattern tables)

**Implementation** · Claude Opus Max

**Review** · Codex High

[Execution guide](../instruction/SEARCH-22-false-five-ply-wins.md) · [Review and diagnostics](../notes/2026-12-28-momoku-upstream-review.md#false-five-ply-wins-search-22)

## Decision

[`quickWinCheck`](../../game/wincheck.h) can return `mate_in(ply + 5)` when the defender has a
counter-four. A counter-four invalidates this shortcut. The position may still be won another way.

1. Include `B_FLEX4` in the four-three guard (`1dea50d`). A double four can be the only kind of four.
   The double-three branch already counts it.
2. For White in Renju, flag a provisional Black `FORBID` only when a direction is at least `B4`.
   Check the actual forced reply after a four-three as in `ff0a541`. Its blanket guard lost 5,493 of
   294,893 local claims in recorded searches. All 2,628 distinct losses were wins for White.
3. The narrow filter preserved those wins but missed the [four forbidden corners](../instruction/SEARCH-22-false-five-ply-wins.md#additional-renju-cases).
   For an otherwise winning double three where only masked fours prevent the shortcut, evaluate legal
   counter-fours **after** the attack. Validate this extra step separately. Keep the search fallback
   if there is no proof. Completeness of all possible mates in five is outside this shortcut.

Expect rare tree changes in all three rules. Measure correctness with a bounded independent solver,
then check regression, strength and Renju cost. No Elo gain is assumed.

## Code reuse

You may copy relevant code and tests directly from upstream Rapfi `test` or Momoku, verbatim
or with local adaptations. Write and run the failing tests first. See the
[reusable sources and licence notes](../instruction/SEARCH-22-false-five-ply-wins.md#direct-code-reuse).

## Tests to write before implementation

Use independent boards and separate cases per rule. Verify the triggering counts and reply pattern.
Write the failing cases first. List any additional helper and its named test before coding.

| Function | Test cases |
|---|---|
| `quickWinCheck` | `quickWinCheck_fourThreeBlockIsOnlyDoubleFour_noWin` (Freestyle and Standard), `quickWinCheck_renjuDoubleThreeBlackFourBehindFoul_noWin` (two positions), `quickWinCheck_renjuFoulPointsWithoutFour_stillWin`, `quickWinCheck_renjuForcedBlockFalseDoubleThree_stillWin`, `quickWinCheck_renjuForcedBlockLegalFourBehindFoul_noWin`, `quickWinCheck_fourForbiddenCorners_keepsWhiteWin` |
| `quickWinCheck` gates | `quickWinCheck_vcfOnly_sameCounterFourGuard`, `quickWinCheck_vcfOnlyDoubleThree_noClaim`, `quickWinCheck_renjuBetaAboveMate_skipsProof`, `quickWinCheck_betaEqualsMate_encodesNonzeroPly` |
| `mayHaveCounterFour` / `foulPointWithFour` | `mayHaveCounterFour_onlyFlexFour_true`, `mayHaveCounterFour_singleFour_true`, `foulPointWithFour_noFoulPoint_false`, `foulPointWithFour_doubleThreeOnly_false`, `foulPointWithFour_overlineOnly_false`, `foulPointWithFour_doubleFour_true`, `foulPointWithFour_maskedB4OrB4S_true`, `foulPointWithFour_sameLineOL_checksOtherCells` |
| Proposed double-three fallback | `hasLegalCounterFour_allRepliesFouls_false`, `hasLegalCounterFour_attackUnmasksFour_true`, `hasLegalCounterFour_afterProbe_restoresBoard` |
| Test oracle | `mate5_lastEmptyWithoutFive_draw`, `mate5_noLegalBlackReply_matchesDeclaredTerminalRule`, `mate5_renjuBlackOverline_noFive`, `mate5_defenceMakesFour_refutesClaim`, `mate5_passInHistory_keepsSide`, `quickWinCheck_seededPositions_everyFivePlyClaimIsProven` (all rules, edges and sizes 5, 15, 20, 22) |

## Completion criteria

- For copied or adapted code and tests, record the source commit, file, symbols, destination
  and changes in the task results. Preserve the applicable notices and licence terms.
- Run `rapfi_tests` with `-UNDEBUG` confirmed and register new test files in `TEST_DRIVER_SOURCES`.
  The six [fixtures](../notes/2026-12-28-momoku-upstream-review/positions.txt) give zero for the
  first four and `mate_in(5)` for the last two. Pass both extra Renju cases in the guide.
- Compare against the frozen base **and** narrow reference on recorded and deterministic generated
  positions. Keep the 2,628 proven wins. Solve every new, lost or disputed claim and a fixed sample of
  shared claims. Report counts and all omissions. Any false win or unexplained difference blocks acceptance.
- Run all ten `scripts/engine_bench.py verify` cases and `tests/vcn_measure.sh`. Trace each change to a
  corrected position, record new signatures and update moved baselines. Run paired, clocked regression
  on affected rules when output changes, with hypotheses and cap declared before play.
- Measure Renju on matching fresh PGO builds per [measurement](../process/measurement.md).
  Compare the narrow filter and extra fallback separately. Report cycles, instructions, branch misses,
  node counts and pair ranges. Require Renju cost per search node within measurement noise.
  If the additional proof has a repeatable cost, report it separately and revisit the design.

## Verification plan (2026-12-28, before implementation)

One helper is added to the table above, `foulHidesFour`. It reads one cell and is shared by the scan,
the forced block and the fallback. The oracle is the class `Mate5` in `tests/mate5.h`.

| Function | Additional test cases |
|---|---|
| `foulHidesFour` | `foulHidesFour_fourDirection_true`, `foulHidesFour_threesOnly_false`, `foulHidesFour_ordinaryFour_false` |
| `mayHaveCounterFour` | `mayHaveCounterFour_noFour_false` |
| `hasLegalCounterFour` | `hasLegalCounterFour_maskedFourStaysLegal_true` |
| `quickWinCheck` | `quickWinCheck_renjuForcedBlockOnlyFourBehindFoul_noWin`, `quickWinCheck_renjuForcedBlockRealFoulWithFour_stillWin`, `quickWinCheck_renjuFourThreeFoulFourElsewhere_stillWin`, `quickWinCheck_renjuOnlySecondDoubleThreeSafe_stillWin`, `quickWinCheck_renjuBlackFakeFourThree_noWin` (unchanged path) |
| `Mate5` | `mate5_smallEndgames_matchPlainEnumeration`, `mate5_winsAfter_judgesOnlyTheGivenAttack`, `mate5_counterFours_listsOnlyLegalFours` |

Terminal rules of the oracle, applied before any reply is considered: a full board without a five is a
draw. Black without a legal Renju move is also a draw, as the match referee scores it, so it never
counts as a White win. AB step 19 can score the second case as a loss.

Solve every distinct five-ply claim that any variant makes, not a sample, in these inputs:

- the 480 recorded positions at 120,000 nodes, searched once per variant (base, narrow, narrow with
  fallback), candidates `SQUARE3_LINE4` and `FULL_BOARD`
- the 2,628 lost wins, regenerated from the pre-SEARCH-23 sources
- seeded random games, all rules, sizes 5, 15, 20 and 22, fixed game counts
- seeded mutations of the fixtures that keep the double-three fallback reachable. Recorded and random
  positions hardly reach it. Require a nonzero count for each outcome: every masked four illegal, a
  masked four that stays legal, an ordinary four unmasked by the attack, and only a later attack safe

A lost base claim is explained only if the independent stones show a legal counter-four after every
claimed attack.

### Strength and cost plan (2026-12-28, before the first game)

Base against narrow with fallback changed nothing in the ten benchmark cases, the 24 VCN rows and the
160 Freestyle and 160 Standard searches. In Renju 3 of 160 searches changed. So only Renju is played.

One paired SPRT between fresh PGO builds of the frozen base and the candidate: `stc_renju.json`, seed 22,
colors reversed, mix9svq, one thread, 128 MiB, 100 ms per turn plus 250 ms grace, draw after 225 plies,
three workers. Logistic Elo, H0 −20, H1 0, α = β = 0.05, at least 32 and at most 1,000 pairs. The change
claims no gain, so the test asks for a loss below 20 Elo. With the pair variance of the SEARCH-23 Renju
run, a true zero needs about 660 pairs. Only the upper boundary passes. The cap without a boundary
is inconclusive, and a failed pair invalidates the run.

Cost uses the PERF-11 worker window on 144 STC Renju openings at depth 16, with the network and with the
built-in evaluator. Each round runs base twice, narrow and narrow with fallback, all from separate PGO
builds. The two base runs give the noise. Report base to narrow and narrow to fallback separately.

**Addition at 21:48, before any layout was measured.** Eight rounds left cycles within the noise, but with
the network narrow has 5.5% more branch misses than base (pairs +4.9% to +5.8%, base against itself −0.5% to
+0.3%) at 0.04% more instructions. PERF-14 saw up to 4.6% from the address of the same code. So each of the
three builds is also relinked at three other addresses with `scripts/perf14/pad.py` (N = 1 to 3), and all
twelve run in four rounds. Prediction if placement is the cause: the misses of one build change by a similar
amount from layout to layout, and the means over the four layouts of base and narrow differ by less than
the layouts of one build do. Otherwise the extra misses belong to the new code and need a fix.

**Second addition at 21:58, before the first game.** With 1,000 pairs a true zero leaves the test undecided in
22% of runs, with 2,000 pairs in 4% (Brownian approximation, the same pair variance). The cap is now 2,000
pairs. The book has 2,048 openings. Nothing else in the plan changes.

**Third addition at 23:13, before the first game of a second run.** The first run is invalid. In pair 102 the
candidate's first turn took 350.24 ms, 0.24 ms over the limit, with the LLR at 0.64 (see Strength below). The plan had
missed the rule to budget for loading both Renju networks on the first move. One such turn in about 408
means some six failures in 660 pairs. So one second run in a new directory uses seed 23 and 5,000 ms
grace, like TUNE-02, TUNE-05 and TEST-03. Binaries, book, clock, workers, hypotheses, error rates and the
limits of 32 and 2,000 pairs stay. The runs are not pooled. Every turn over 350 ms is reported per engine, first
turns and later ones apart, so the longer grace hides nothing. Only the upper boundary with a clean replay
passes. The lower boundary, the cap or another failed pair leaves the task active. There is no third run.

## Results (2026-12-28)

### Change and provenance

[`game/wincheck.h`](../../game/wincheck.h) is the only engine file changed. Pattern tables, callers, VCN
rules, the `vcfOnly` behaviour, the Renju `beta` gate and Black's fake four-three check are as before.

- `mayHaveCounterFour` counts the defender's double fours too. Both shortcuts use it.
- `foulPointWithFour` finds a Black four behind a foul mark. The four-three shortcut then plays its attacks
  out, the double-three shortcut goes to the fallback.
- After a four-three, a forced block with a foul mark refutes only if it makes a four and is legal.
- `hasLegalCounterFour` is the fallback. It plays a double three and looks for a legal Black four again.

| Source | File and symbols | Destination and changes |
|---|---|---|
| Upstream Rapfi `test`, [`1dea50d`](https://github.com/dotb1ue/rapfi/commit/1dea50d1ab8e7e8ea18e9f08850b0e6a33bc40b6) | `Rapfi/game/wincheck.h`, `quickWinCheck`: `B_FLEX4` in the counter-four count | `mayHaveCounterFour` in the same file. A free function, without the foul guard |
| Upstream Rapfi `test`, [`ff0a541`](https://github.com/dotb1ue/rapfi/commit/ff0a5417ab96d45d69e429811cbd309843c44cf4) | Same function: provisional fouls count as fours, the forced block needs a four direction | `foulHidesFour`, used by the scan, the block and the fallback. The guard on every foul mark is not used, it loses proven wins |
| [Review probe](../notes/2026-12-28-momoku-upstream-review/win_check_probe.patch), local | `forbidPointWithFour` | `foulPointWithFour`, returns early without a foul mark |
| Local | `hasLegalCounterFour`, both test files, `scripts/search22/` | New. Fixtures from the review and the guide. No Momoku code |

The two upstream commits were read from the copy in the review probe. `wincheck.h` keeps its Rapfi notice
under GPL-3.0-or-later and carries the change date. `scripts/search22/base.patch` turns it back into the
version before the task, `narrow.patch` removes only the fallback.

### Tests

[`tests/wincheck_tests.cpp`](../../tests/wincheck_tests.cpp) has 48 tests with the names above, run per rule
where that applies, and [`tests/mate5.h`](../../tests/mate5.h) holds the oracle. They were written before the
change. Against the unmodified engine the file does not compile, because the four helpers are missing. With
stubs for them, each test in its own process:

| Engine | Passed | `quickWinCheck` tests that fail |
|---|---:|---|
| Before the task | 27 or 30 of 48, by stub value | Fixtures 1 to 4 and 6, the block whose only four is behind a foul, the same guard with `vcfOnly`, seeded positions in all three rules |
| Narrow guard | 43 | `fourForbiddenCorners_keepsWhiteWin`, `renjuOnlySecondDoubleThreeSafe_stillWin`, `betaEqualsMate_encodesNonzeroPly`. Two more test the missing fallback |
| Final | 48 | none |

Fixture 5 and both extra Renju cases pass before the task, as the guide expects. 42 of 42 deliberately broken
variants of the change and of the oracle fail at least one test. `scripts/search22/variants.py` repeats all of
this. The oracle agreed with a plain enumeration of all moves on 7,200 seeded endgames: 4,813 not won, 1,650
won in three plies, 737 won in five.

### Comparison with the oracle

[The note](../notes/2026-12-28-search22-five-ply-wins.md#comparison) has the table per rule and input. Every
distinct claim was solved, none was left out by a cap or a time limit.

- **No false win.** Every claim of the final version is proven in every run.
- **No proven win lost.** All 2,628 wins that upstream's guard loses are kept, 63 of them after a pass. Nothing
  was dropped in 480 recorded searches, 144 openings at depth 16, 36,000 seeded games, attack searches at levels
  4, 3 and 2, or MCTS.
- **Dropped claims are explained.** The 20,000 seeded mutations per changed path dropped 23,585 claims. In each,
  every claimed attack leaves the defender a legal four on the oracle's own stones.
- **The fallback matters only in built positions.** It kept 10,130 mutated wins that narrow loses. In the
  recorded searches and games the two never differ.

### Search output

| Check | Result |
|---|---|
| `rapfi_tests` | 755/755, 48 of them new. The compile command ends in `-DNDEBUG … -UNDEBUG`, `--check-asserts-live` exits 134 |
| Shared tree at 23:13, which has PERF-17 too | `rapfi_tests` 781/781 with AVX-512 VNNI and 767/767 with AVX2, `ctest` 7/7, `verify` ten of ten against base |
| `ctest` | 7/7 |
| `scripts/engine_bench.py verify` | Ten of ten identical in plain builds, and in PGO builds for both narrow and final |
| Baselines | Stay `13849671 / b3f429d2` and `3678521 / 6c2f3346` |
| `tests/vcn_measure.sh` | 24 of 24 rows identical without the time column |
| 160 recorded positions per rule, 120,000 nodes | Freestyle and Standard identical. Renju changes 3 of 160 trees with `SQUARE3_LINE4` and 5 of 160 with `FULL_BOARD`. Two values change in each set, one PV with `FULL_BOARD`, no best move |
| 144 STC Renju openings, depth 16 | 3 trees change with the network, 6 with the built-in evaluator. One best move changes, in opening 88 with the built-in evaluator |
| Attack searches, levels 4, 3 and 2, 160 positions per rule | Renju changes 1 of 160 trees at level 3 and 1 at level 2, by 2 and 20 nodes. Same values, PVs and moves |
| MCTS, 5,000 nodes, 160 positions per rule | Identical, also at attack level 4 with 3,000 nodes |
| `YXANALZ` and `YXNBEST 4`, 24 openings per rule, both evaluators | 287 of 288 outputs identical. One Renju `YXNBEST` changes its best move |
| Four threads, 100 ms per turn, 16 games per rule against base | 48 games, 5,834 legal replies, no failure, clean replay. A check of stability, not of strength |

The [note](../notes/2026-12-28-search22-five-ply-wins.md#changed-searches) lists all 20 changed Renju searches. Each
contains a proven win that base misses: a White four-three whose forced block is a legal false double three
without a four, the case of fixture 6. No changed search is without one.

### Cost

Six fresh PGO builds with the network training, two per version: the plain engine for matches and identity, and
one with the PERF-11 worker window for the cost. Depth 16 on 144 STC Renju openings, changes per search node, mean
of four code layouts, four rounds:

| Comparison | Evaluator | Cycles | Instructions | Branch misses |
|---|---|---:|---:|---:|
| Base → narrow | network | +0.33% [−0.60, +1.81] | +0.04% | −0.29% [−0.62, +0.46] |
| | built-in | 0.00% [−1.01, +1.01] | +0.15% | −0.26% [−0.31, −0.20] |
| Narrow → final | network | −0.26% [−1.70, +0.82] | 0.00% | +0.68% [−0.31, +1.04] |
| | built-in | −0.07% [−0.12, +0.43] | +0.03% | +0.62% [+0.59, +0.90] |
| Base → final | network | +0.04% [−0.19, +0.32] | +0.04% | +0.39% [+0.12, +0.47] |
| | built-in | −0.02% [−1.06, +0.84] | +0.18% | +0.35% [+0.28, +0.66] |

**No cost in cycles is shown.** Single pairs of base against itself differ by up to 2.5%. The rise in instructions is
small but repeats exactly.

**The fallback on its own, narrow → final.** With the built-in evaluator the range of the branch misses lies above
zero. The four layouts of that one build differ by 1.8%, so +0.62% is no evidence of a cost. The fallback never
ran in these searches, so this is the price of having the code, not of using it.

The prediction for the layouts held. The first run showed 5.5% more network misses for narrow. Every build has
that difference between its own layouts, and the low one always has `Accumulator::move` at the same offset.
[Tables](../notes/2026-12-28-search22-five-ply-wins.md#cost).

### Strength

**First run: invalid.** Renju as planned with seed 22, from 22:42 to 22:52. In pair 102 the candidate's first turn took
350.24 ms against a limit of 350 ms, so the pair failed and the run stopped. The 101 finished pairs: 81 wins, 41
draws, 80 losses, pentanomial 11/15/50/12/13, LLR 0.64 of ±2.94. They count for nothing.

The slow turn was the first one, which also loads both Renju networks. In the other games both engines take
about 150 ms for it, at most 248 ms (base) and 280 ms (candidate). Repeated 150 times with each engine, three
at a time, this very turn took 134 ms in the median for both, at most 192 ms (base) and 223 ms (candidate).
So the cause of the one slow turn is not known. The grace of 250 ms was too small for a first move, which
[`measurement.md`](../process/measurement.md) section 4 warns about.

**Second run: H1 accepted.** It ran as declared in the third addition, from 23:31 to 23:57. The upper boundary was
crossed at pair 292:

| Pairs | W/D/L | Pentanomial | Elo, 95% interval | LLR (bounds ±2.94) | Decision |
|---:|---|---|---|---:|---|
| 292 | 255/96/233 | 39/37/131/33/52 | +13.1 ± 24.3 | 3.00 | H1 (0 Elo), not H0 (−20 Elo) |

This is no evidence of a gain, the interval contains zero. The test stopped by its own result, so the interval has
no nominal coverage. No pair failed, and the replay gives the same
result. Slow turns, with the two pairs that were still running at the stop:

| Engine | First turns over 350 ms | Longest | Later turns over 350 ms | Longest |
|---|---:|---:|---:|---:|
| Base | 13 of 588 | 638.6 ms | 0 of 24,584 | 84.7 ms |
| Final | 10 of 588 | 474.1 ms | 0 of 24,600 | 86.6 ms |

Slow first turns hit both engines, so the failed pair of the first run was no sign against the change. The load
averaged 3.3 with three workers, and no build ran beside the match.

### Limits and open points

- **The fallback has no natural use so far.** None of the 80,653,323 Renju win checks in the searches above needed
  it. A 20,000-node search from the four-corner position is the same with narrow and final. Its evidence is about
  correctness: the four corners, the unit tests and 10,130 mutated wins that narrow loses. Its running cost and its
  strength are not measured. It stays because the criteria ask for the four-corner win.
- **Tested tree.** The results are for the tree before the task plus this change. PERF-17 entered the shared tree
  at 21:48. The tests, the identity cases and the comparison with the oracle were run again with it and gave the
  same results. So did `vcn_measure.sh`, 24 of 24 rows. Cost and match were not repeated.
- **Not run:** MCTS with an attack search at level 3 on the recorded positions. It had not finished one rule after
  five minutes and was stopped. The golden `vc3-std` covers it for Standard.
- **Not run:** a match at a longer clock, with several threads for strength, or without a network. Freestyle and
  Standard were not played, because none of their searches changed.
- **Renju legality** in the oracle comes from `Board`, as the task allows.
- **Not complete by design.** The check can still miss other mates in five.

## Review follow-up (2026-12-29)

Class C. Only the comparison tool changes. Separate search records by board size and fail a mutation
run if any path reaches the attempt limit before its requested count. Engine hashes stay unchanged.

| Function | Regression cases in `scripts/search22/test_compare.py` |
|---|---|
| `record` | `test_record_sameStonesDifferentSizes_countsBoth`, `test_record_identicalBoards_countsOnce` |
| `mutate`, `main` | `test_mutate_missingPath_fails`, `test_mutate_allPathsComplete_succeeds` |

Two of four tests failed before the fix. The combined 15×15 and 20×20 search counted 36 positions
instead of 71, and the incomplete run exited 0. All four passed after rebuilding. The 480 recorded
searches at 1,000 nodes with the built-in evaluator, fallback and SQUARE3_LINE4 produced byte-identical
`results.txt` files before and after. All three mutation paths reached 100 positions each. The oracle
confirmed all 2,628 retained wins, including 63 histories with a pass.
