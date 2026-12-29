# SEARCH-25 — Use the game clock: forced blocks and increments

**Status:** in progress, 2026-12-29. [Standard clock validation](../notes/2026-12-29-search25-standard.md)
passed. Separate strength decisions remain open. All switches default off.
The [TEST-04](TEST-04-game-clock-matches.md) runner was qualified on 2026-12-28
([results](../notes/2026-12-28-test04-game-clock-results.md)). See also the
[strength gap to Momoku](../notes/2026-12-28-momoku-strength-gap.md).

**Class:** B (time management)

**Implementation** · Claude Opus High

**Review** · Codex High

[Execution guide](../instruction/SEARCH-25-game-clock.md) · [Review note](../notes/2026-12-28-momoku-upstream-review.md)

## Decision

In four fixed Standard replays the installed configuration spent 7.0% of its time on unique
blocks at 10+0.1 and 9.4% at 14+0. The review repeat gave 5.1% and 8.7%. RapfiMNT receives
earned credits through `TIME_LEFT` but discards `TIME_INCREMENT`, so it never budgets *future*
credits. The replay measures spending, without establishing a strength gain or its cause.

Upstream's [`17e9e7d`](https://github.com/dotb1ue/rapfi/commit/17e9e7d9c1b54cfe76a285814882c81329cc60b7)
reports +32.4 Elo over `d417c10` in 768 games at 10+0.1. This author estimate covers the
increment schedule, half-ply iterations and one scored pass on unique blocks together. The FishTest
bundle adds unrelated changes. Neither supports a separate gain for any slice or for 60+0.6.

## Four slices

1. **Protocol first.** After CMD-05 track the increment, fresh reported balance and search purpose
   without changing budgeting. Both clock experiments need to distinguish ordinary play.
2. **Unique block.** On eligible game clocks, including 14+0, complete one scored root iteration
   for an actual forced block. Expect less time spent there. The zero-increment case extends
   upstream's scope. The recorded F15-only estimate +2.03 [−0.93, 4.99] is inconclusive.
3. **Increment schedule.** Trial the schedule on ordinary single-worker network AB moves with
   fresh finite credit information. Start with whole plies to isolate the effect.
4. **Half-ply iterations.** Test the interaction with slice 3 on the same eligible moves.
   Preserve real search depth internally and report completed whole plies.

## Code reuse

You may copy relevant code and tests directly from upstream Rapfi `test` or Momoku, verbatim
or with local adaptations. Write and run the failing tests first. See the
[reusable sources and licence notes](../instruction/SEARCH-25-game-clock.md#direct-code-reuse).

## Tests to write before implementation

Use deterministic clocks. List separate named tests for every additional public or free function
before coding its slice. Run the failing tests first.

| Function | Test cases |
|---|---|
| `getOption` / `start` / `restart` | `getOption_incrementBeforeSetup_survivesUntilFirstSearch`, `getOption_zeroIncrement_disablesPlan`, `getOption_negativeIncrement_disablesPlan`, `getOption_malformedClock_keepsPreviousSetting`, `getOption_balanceBeforeTimeouts_preservedForPlanning`, `start_activeIncrement_cleared`, `restart_consumedBalance_notFresh`, `getOption_ruleOrOpeningChange_resetsActiveIncrement` |
| `think` / eligibility | `think_freshBalance_consumedOnce`, `think_deductedBalance_notFresh`, `think_unlimitedBalance_keepsSentinel`, `useGameClock_ordinaryMove_true`, `useGameClock_analysisOrExplicitLimits_false`, `useGameClock_nonstandardSearch_false` (each exclusion in the guide), `getPosition_boardKeepsFreshBalance`, `nbest_singlePv_stillAnalysis`, `analyzeMoves_timedWhitelist_stillAnalysis`, `searchDefend_timed_stillAnalysis`, `clearData_newRoot_clearsGameClock` |
| `ABSearcher::search` | `search_uniqueForcedBlockWithOrWithoutIncrement_oneScoredPass`, `search_uniqueForcedBlockFixedTurn_unchanged`, `search_uniqueForcedBlockVcn_unchanged`, `search_ownFiveOrTwoOpponentFives_unchanged`, `search_singleRootWithoutFive_unchanged`, `search_interruptedPass_noFabricatedCompletion`, `search_block_followingTurnFeedbackValid` |
| `TimeControl::init` / `planIncrement` | `init_afterIncrement_resetsSchedule`, `init_unlimitedOrLargeTimes_noOverflow`, `planIncrement_eachRule_matchesReference`, `planIncrement_noIncrementOrAmple_fallsBack`, `planIncrement_reserveBoundary_safe`, `planIncrement_twoAndThreePlies_capsCredits`, `planIncrement_aboveBase_capsTurn`, `planIncrement_extremeInputs_noOverflow` |
| `ABSearcher::searchMain` / `TimeControl::checkStop` | `searchMain_maxMovesBeforeFullBoard_limitsCredits`, `checkStop_missingOrMateScore_neutralFallingFactor`, `checkStop_dominantMoveAtThreshold_strictComparison`, `checkStop_softTarget_neverAboveMaximum`, `checkStop_simulatedClock_noOverdraft` |
| Fractional depth in `ABSearcher::search` | `search_halfPlySteps_passesFractionalDepthToAspiration`, `search_halfPlySteps_reportsCompletedWholeDepths`, `search_halfPlyChange_countsStableWholePlies`, `search_mateAndSingularStops_useElapsedPlies`, `search_planFallback_keepsEligibleRootCadence`, `search_ineligibleClock_wholeSteps` |

## Acceptance per slice

- For copied or adapted code and tests, record the source commit, file, symbols, destination
  and changes in the task results. Preserve the applicable notices and licence terms.
- Confirm `-UNDEBUG` on `rapfi_tests`, register new files in `TEST_DRIVER_SOURCES` and run all ten
  `scripts/engine_bench.py verify` comparisons plus `tests/vcn_measure.sh`. Require identity on
  unaffected paths, including fixed nodes, fixed turns, MCTS and VCN. Compare commands, effective
  budgets and deterministic output at fixed work. Wall-clock searches need not visit identical nodes.
  Slice 1 alone must preserve play, including when the manager refreshes the balance out of order.
- Qualify [TEST-04](TEST-04-game-clock-matches.md) before strength decisions. Freeze builds, resources,
  books, primary comparison, hypotheses, error rates and pair caps per rule and clock before play.
  Require valid replay, no time loss and no unexplained regression. An inconclusive or invalid
  test cannot justify enabling a change.
- Slice 2 must finish one scored iteration on every qualifying uninterrupted block and spend under
  1% of total replay time on the forced subset in both reference replays. Require paired
  non-regression (H1) against slice 1 at 14+0, 10+0.1 and 60+0.6 for each target rule.
  Declare the tolerable loss as H0 and parity as H1. Record the effect separately.
- Compare slice 3 to the accepted control and slice 4 to slice 3. Prespecify the primary package
  versus the accepted control, including whether slice 2 is enabled. Screen at 10+0.1 and require
  confirmation on independent 60+0.6 pairs. Require a gain boundary at both clocks for each rule
  enabled. For a gain test set H0 to parity and H1 to a positive effect. A neutral slice 3 may still enter a predeclared combined trial. A combined pass only
  supports the combination. Use an independent confirmation set if choosing between variants.

## Implementation plan and additional tests (2026-12-28, before code)

Freeze the dirty starting tree in `build/search25/s0/src`. Keep the protocol-only
control separate from opt-in switches under `[search.timectl]`. Compare the block alone
with protocol, the whole-step schedule alone with protocol, half steps with that schedule,
and the full package with the original engine. Measure spending on fixed boards and
validate integration with short paired diagnostics. No default strength change without
the acceptance results above.

Additional named tests alongside the table above, by slice

1. `begin_freshReport_marksPlay`, `turn_previousSwap_usesCurrentIntent`,
   `think_explicitDefaultDepthOrCandidate_excluded`, `balance_timed_stillAnalysis`,
   `searchVCN_timed_stillAnalysis`, `swap2board_swapDecision_stillAnalysis`,
   `restart_pendingIncrement_survives`, `searchMain_freshBalance_preservesLegacyBudget`.
   Adapt upstream getOption, restart, think, useGameClock and clearData. Exercise
   useGameClock with native vs absent/ONNX evaluator, DB, worker count, ponder and each option.
2. `readSearch_blockSwitch_defaultsOff`, `isUniqueBlock_wrongSquareOrMultipleRoots_false`,
   `isAmple_horizonBoundary_strictComparison`, `search_ampleClock_noBlockShortcut`,
   `init_lowBalance_integerCutoff`. Adapt the root cap from upstream search.
3. `readSearch_incrementSwitch_defaultsOff`, `clockBudget_extremeTimes_saturates`,
   `planIncrement_rounding_exactMillisecond`, `checkStop_stabilityAndChanges_matchReference`,
   `checkStop_mctsAfterReset_usesOptimum`, `searchMain_reportBeforeTimeouts_usesReportedBank`.
   Adapt upstream clockBudget, init, planIncrement, checkStop and searchMain.
4. `readSearch_halfPlySwitch_defaultsOff`, `aspirationSearch_halfStep_observesFraction`,
   `search_halfStepInterrupted_keepsLastCompletion`, `elapsedPlies_halfStart_truncatesDifference`.
   Adapt upstream search. Test-only iteration observations and a controlled clock keep
   boundary checks independent of host load. All tests are local.

Diagnostic harness tests before implementation in `tests/test_search25_replay.py`:
`completed_multiplePasses_keepsLastComplete`, `completed_trivialMove_noInventedDepth`,
`replay_forcedPosition_recordsBankAndMargin`. Keep the original replay input and
classification, add INFO detail and capture time at the move line.

Additional slice 3 regression test before adjustment:
`init_ordinaryNegativeReserve_preservesConfiguredOffset` protects the shared
fixed-turn and MCTS path. The increment plan alone treats negative reserve as zero.

## Implementation and provenance

Updated 2026-12-28. Class B remains open for strength acceptance. All three
`[search.timectl]` switches default to false. Protocol metadata is always collected.
The starting point is the uncommitted RapfiMNT tree on `1d9f311`, including CMD-05,
SEARCH-23 and SEARCH-24. Using HEAD alone would roll back unrelated changes.

| Stage | Local change | Source and adaptation |
|---|---|---|
| 1 | `command/gomocup.cpp` getOption, restart, think and callers, `search/searchcommon.h` SearchOptions, `search/ab/search.cpp` useGameClock, clearData, searchMain and `searcher.h` | Adapted same paths and symbols from Rapfi `17e9e7d`. Kept CMD-05 readInteger and legacy timeLeft resets. Save one report independently. Use current purpose and swap flag. Added exclusions for persistent and one-shot VCN, whitelists, timed analysis and explicit defaults. SWAP2BOARD also changes the opening. |
| 2 | `one_pass_block` in config.cpp and search/searchconfig.h, AB isUniqueBlock, searchMain and search, TimeControl::isAmple | Adapted the cap in upstream AB search. Require a binding clock and no own five, allow zero increment. Use the existing legal root generator and normal iteration completion. An aborted first pass cannot replace previous feedback. |
| 3 | `increment_plan`, search/timecontrol.cpp and .h clockBudget, init, planIncrement, IterParams, checkStop, AB searchMain and search | Adapted corresponding `17e9e7d` code. Recompute the ordinary budget from the report only on experimental paths if a later timeout overwrote it. Guard nonpositive credits and extreme conversions, keep signed legacy offsets, use nonnegative reserve for the plan. Count remaining playable plies up to MAX_MOVES. Feed cumulative leader PV nodes and total worker nodes to the stop rule. |
| 4 | `half_ply`, AB searchMain, search, elapsedPlies and test observation at aspirationSearch | Adapted the fractional loop in `17e9e7d`. Requires stage 3 eligibility, including on plan fallback. Aspiration receives Depth. Reporting truncates depth. Stability, mate and singular distances truncate after subtraction. Other workers retain pickNextDepth. |

Upstream Rapfi commit `17e9e7d9c1b54cfe76a285814882c81329cc60b7` by dhbloo,
GPL-3.0-or-later. Original Rapfi notices retained. The tests in
`tests/game_clock_tests.cpp` are new. The controlled elapsed time and aspiration
observer exist only in RAPFI_TESTS. The replay script uses the local review's
Engine and fives. Read the sibling Momoku `ec762459468a8b76e6039a806317c781e4e791c3`
src/time_management.cpp TimeManagement::init, src/search.cpp and
tests/search_tests.cpp test_clock_time_management_budget as references only.
No Momoku implementation or test was imported. Its horizon always credits T−1
moves, its integer maximum uses a percentage after truncating target, and it
blends previous and average scores. The chosen reference limits credits to
reachable turns and uses the previous best score. No matching time-management
note in SKILLS_TREE. The project guide, original protocol and source were the
design references.

### Independent check of the motivating evidence

The partial verifier checked 140 records, both network logs and all 70 complete
pairs. The games SHA-256 is `92447cd72af6d2c36576fb8ac8b8008876f6643ac75ef45c4fde90d5a03e7765`.
An independent scan maintained sets of winning cells by updating all five-cell
windows through each new stone. The first differing histories and both charged
times agreed with all 70 CSV rows. There were no immediate wins for either side
on these positions.

| Freestyle 10+0.1 | RapfiMNT | Momoku |
|---|---:|---:|
| First 15 own moves, mean seconds | 6.108 | 8.573 |
| Of which forced blocks, seconds | 0.3183 | 0.0003 |
| First differing move, mean ms | 530.65 | 1207.24 |
| Blocks, time and share | 868 / 124.160 s / 7.145% | 1075 / 0.502 s / 0.0247% |
| Minimum sent / minimum margin, ms | 1134 / 1034.6 | 140 / 41.0 |

At ply 6 with 10000 ms in the bank, the installed ordinary match share is
floor(10000/21) = 476 ms. The reference Freestyle target is 983 ms with 18
future credits, or 830 ms with those credits removed from the formula as a
counterfactual. The actual zero-increment path keeps the ordinary budget.
Changing the phase curve and iteration stop matters independently of forecasting.
Even eliminating every early block would only free 0.318 s of the 2.465 s early
gap. The stopped match (23/61/56, −83.5 Elo) is exploratory. Different search,
effective memory, network setup and build profiles remain confounded.

## Measurements on retained builds

Paths below are relative to `build/search25`. See the [execution guide](../instruction/SEARCH-25-game-clock.md#rebuild-and-regression)
for exact commands. The slices use their own AVX512VNNI Clang PGO builds trained
on built-in and network BENCH, with LTO. s5 enables all three switches in s4.
Use the matching unflipped net/config.toml for each run. The network directory
and TEST-04 originals were left intact.

### Reference replay

The unmodified review driver replays Standard games 0, 1, 3 and 13, one side
per game, from ply 5. One thread, 64 MiB, 182 decisions, 23 unique blocks per
row. The two clocks ran concurrently within each build. The host was shared
during measurement. Keep the load logs alongside the timings. Zero flags in
these runs.

| Clock | Build | Mean block ms | Share | Mean other ms | Final banks in ms |
|---|---|---:|---:|---:|---|
| 10+0.1 | s0 original | 188 | 9.0% | 276 | 2629, 2515, 2475, 2367 |
| 10+0.1 | s2 block | 2 | 0.1% | 295 | 2408, 3261, 3055, 2449 |
| 14+0 | s0 original | 123 | 5.4% | 314 | 620, 1432, 448, 765 |
| 14+0 | s2 block | 2 | 0.1% | 328 | 828, 1168, 950, 863 |

Both s2 shares pass the <1% target. An additional INFO-detail run compares
s2 with s1 on the same boards. Every one of the 46 s2 blocks had exactly one
scored pass, completed depth 2, positive node count and PV starting with the
correct reply. The reduction in mean depth over all positions includes that cap.
The paired non-regression gate remains separate.

### Low balances

With the installed match_space_min of 7, a 30 ms reserve and at least seven
empty cells, the ordinary hard maximum for a small nonnegative bank is
`max(0, floor(bank/7) - 30)`. The entire range through 216 ms has zero budget.
217 ms gives just 1 ms. The first SearchContext::checkExit poll can stop before
a single completed pass. The warmed s0 six-stone probe returned 0,0 without
a scored PV at 210 and 216 ms, then 8,7 at depth 2 at 217 ms. At +100 and
210 ms on that board the reference forecast has a target of 152 ms and a
hard maximum of 158 ms. For 31 ms the reserve leaves at most 1 ms and at
30 ms the plan falls back. No change to the zero-increment formula or to
the hard stop on a forced move. An interrupted move cannot earn a completed
iteration. Setup before timer initialization, protocol latency and up to
1024 search calls between polls can consume the remaining margin. A cap on
the engine timer cannot guarantee an external deadline.

## Standard follow-up, 2026-12-29

Scope narrowed to Standard 15×15. Compare all switches on one frozen PGO engine
with the current setup charge and budgeted cache enabled in both arms. Keep
historical builds, diagnostics and strength decisions separate. No change to
engine defaults. The Standard block must spend under 1% at both reference
clocks and show a scored pass even when the increment schedule is active.

Tests before editing the diagnostic tools

- `search25_clock_standard_checksBudgetAndCadence` exercises Standard with both
  balance orders, fixed work, whole steps and half steps. Keep the historical
  Freestyle command as the default.
- `check_blocks_completePair_reportsShare`, `check_blocks_missingOrDuplicateTurn_rejected`,
  `check_blocks_differentForcedSet_rejected`, `check_blocks_badPass_rejected`,
  `check_blocks_deadlineOrShareAtLimit_rejected`. Compare detailed replays by
  game and ply, including candidate reply, score, PV, nodes and time.
- Register the replay tests with CTest so subsequent engine changes exercise them.

For reproducible Standard book preparation after the pilots, promote the
private overlap check into an offline script. Tests before implementation

- `played_positions_bothLegsAndLate_deduplicatesByBoard`,
  `played_positions_unknownId_failsClosed`.
- `standard_books_usedOrReflected_excludedAcrossSplits`,
  `standard_books_unusedRows_preserveIdsAndOrder`.
  Use the existing TEST-01 key and TEST-02 validation. These tests use small
  local fixtures, independent of the ignored TUNE-03 and TUNE-05 archives.
- `standard_books_knownUnplayedLtc_keptOnlyForValidation`. The TUNE-05
  known list includes TEST-01 LTC inputs. They remain eligible for LTC if
  unplayed, but cannot become STC surplus.
- `check_blocks_placeholderScores_rejected`. The printer uses nonempty
  `VAL_NONE`, `VAL_INF` and `-VAL_INF` for unscored sentinel values.

### Standard results

On the common CMD-07 PGO engine the original Standard replay dropped the
block share from 7.4% to 0.1% at 10+0.1 and from 7.8% to 0.1% at 14+0.
All 46 isolated blocks and 23 package blocks passed the detailed checks.
The plan reduced the minimum observed 10+0.1 margin from 1,540 to 32.5 ms.
See the [measurements, pilot rows and power estimate](../notes/2026-12-29-search25-standard.md).

The Standard protocol probe passed all 60 cases. Final CTest passed 10/10
groups including 806/806 C++ tests, nine replay tests and five book tests.
The sentinel aborted as intended. Both ten-case comparisons were identical
and all 24 VCN rows agreed. All seven swapped pilots replayed, with no
time losses. Each was inconclusive. Keep the default switches off. The
remaining gate is independent paired acceptance on Standard. The 467 STC
and 4,434 LTC openings left after excluding pilots do not ensure adequate
power, especially for −5 vs 0. No long-running campaign was launched.

### Overwritten Freestyle probe files (2026-12-29)

A SEARCH-28 run started `tests/search25_clock.sh` without a root and overwrote 30 probe files in
`build/search25`. Four could not be restored: `play.txt` and `play_reordered.txt` in `s0` and `s1`. Do not
use the probe files there as evidence. The Standard results in `build/search25-resume.EQ6JGK` are not
affected. [Details](SEARCH-28-multithread-game-clock.md#2026-12-29-implementation-and-handoff).

## 60 s matches against Momoku, 2026-12-30

With the local clock switches on: 100 games in two runs, 60+0, no time loss. No strength comparison
between switches on and off was made. [2026-12-29/30 matches against Momoku](../notes/2026-12-30-momoku-clock60-switches.md).
