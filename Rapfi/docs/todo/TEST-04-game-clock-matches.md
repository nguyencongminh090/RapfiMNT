# TEST-04 — Play matches on a game clock, and Momoku in all three rules

**Status:** done 2026-12-28 with two limits. The runner is qualified. The Momoku comparison covers Freestyle only (Standard and Renju not run) and the user stopped it at 70 of 100 pairs. [Results](../notes/2026-12-28-test04-game-clock-results.md)

**Class:** C (test tools)

**Suggested Codex effort** · High

[Execution guide](../instruction/TEST-04-game-clock-matches.md) · [Review note](../notes/2026-12-28-momoku-upstream-review.md)

## Decision

Add `--clock-ms` and `--inc-ms` to [paired_match.py](../../scripts/paired_match.py) for base
plus increment. Keep fixed turns, fixed nodes, SPSA callers and replay of existing plans intact.
A game clock is needed for SEARCH-25. Matching FishTest's nominal clock alone does not match
its baseline, books, hardware, rule, time accounting or stopping policy.

Record every balance and time loss. [Measurement section 4](../process/measurement.md#4-strength-self-play)
and [TEST-02](../instruction/TEST-02-paired-sprt.md#protocol-and-schedule) exclude forfeited pairs
from strength statistics. Keep that rule and existing invalidation semantics. Report a separate
clock result charging an actual flag to the late player. No mixed-policy SPRT. A policy change
for official results would need to be documented separately.

## Code reuse

You may copy relevant code and tests directly from upstream Rapfi `test` or Momoku, verbatim
or with local adaptations. Write and run the failing tests first. See the
[reusable sources and licence notes](../instruction/TEST-04-game-clock-matches.md#direct-code-reuse).

## Tests to write before implementation

Use a fake monotonic clock and scripted replies. Before each slice enumerate any additional
functions and tests. Use normal Python with assertions enabled and confirm `-UNDEBUG` on the referee.

| Function | Test cases |
|---|---|
| `main` / `run_match` | `test_main_clockModes_mutuallyExclusive`, `test_runMatch_gameClock_freezesBothLimitsAndGrace` |
| `validate_plan` | `test_validatePlan_incrementWithoutClock_rejects`, `test_validatePlan_negativeOrOverflow_rejects`, `test_validatePlan_earnedCreditsReachSentinel_rejects`, `test_validatePlan_oldPlanWithoutClock_accepts`, `test_validatePlan_mixedPolicy_rejects` |
| `deadline_us` / balance update | `test_deadlineUs_aboveBase_capsAtTurnLimit`, `test_deadlineUs_subMillisecond_noFreeTime`, `test_updateBalance_flagBeforeIncrement_noRescue`, `test_updateBalance_withinGrace_chargesActualTime` |
| `play_game` | `test_playGame_clock_sendsBalanceBeforeEachMove`, `test_playGame_oppositeColors_separateBanks`, `test_playGame_firstReply_includesLazyLoad`, `test_playGame_exactDeadline_flags`, `test_playGame_zeroIncrement_stillSendsClock`, `test_playGame_turnCapBelowBalance_flagsBeforeCredit`, `test_playGame_missingReply_infrastructureFailure`, `test_playGame_oldModes_unchanged` |
| `verify_game` / `replay_match` | `test_verifyGame_clockBalances_recomputed`, `test_verifyGame_alteredDurationOrBalance_rejects`, `test_verifyGame_falseFlagOrMoveAfterFlag_rejects`, `test_replayMatch_legacyPlan_preservesDigest` |
| `score_pair` / `Match.advance` / `Match.report` | `test_scorePair_flag_excludesBothLegs`, `test_advance_flagInPrefix_invalidatesRun`, `test_advance_lateFlag_keepsEarlierDecision`, `test_report_timeLossesByEngineAndColor_separateFromFailures`, `test_report_lateGames_outsideScoredPrefix` |
| `pool` / `momoku_report.match` / `momoku_match.sh` | `test_pool_differentGameClocks_rejects`, `test_match_gameClock_reportsBalanceAndFlags`, `test_momokuMatch_eachRule_selectsMatchingBookAndWeights` |

### Additional functions and tests

Listed on 2026-12-28 before any code. Tests live in `tests/test_paired_match.py` unless noted.

| Slice | Function | Test cases |
|---|---|---|
| Plan | `validate_plan` | `test_validatePlan_clockWithTurnOrNodes_rejects`, `test_validatePlan_nonIntegerClock_rejects`, `test_validatePlan_watchdogWithinDeadline_rejects` (60+0.6 with the default 60000 ms) |
| Plan | `main` / `run_match` | `test_runMatch_graceDefault_zeroOnlyForGameClock`, `test_main_incrementWithFixedTurn_rejects` |
| Accounting | `elapsed_us` (new) | `test_elapsedUs_fraction_roundsUp` |
| Accounting | `update_balance` (new, adapted from Momoku `play_single_game`) | `test_updateBalance_exactDeadline_late`, `test_updateBalance_lateWithinTurnCap_noCredit`, `test_updateBalance_noBalance_flagsWithoutTurn`, `test_updateBalance_repeatedTurns_matchesMomokuClock` |
| Accounting | `loaded_networks` (new) | `test_loadedNetworks_bothEngines_keepsLoadLinesOnly` |
| Play | `play_game` | `test_playGame_clock_commandOrder`, `test_playGame_noBalance_flagsBeforeRequest`, `test_playGame_subMillisecondBalance_sendsZero`, `test_playGame_lateIllegalMove_isFailure`, `test_playGame_lateExtraMove_isFailure`, `test_playGame_lateFive_isFlag`, `test_playGame_clock_recordsNetworks`, `test_playGame_startFailure_isNotFlag` |
| Plan | `validate_clock` (new) | through `validate_plan`, and `test_deadlineUs_oldPlans_unchanged` |
| Play | `play_game` | `test_playGame_lateReply_keptApartFromMoves` |
| Replay | `verify_flag` (new) | `test_verifyGame_unknownForfeitEvent_rejects`, `test_replayMatch_lateFlag_agrees`, `test_playOpeningPair_realEngineGameClock_replays` |
| Momoku report, wrapper | `check_networks`, `spent` (new), `momoku_match.sh` | `test_checkNetworks_engineWithoutTurn_isSkipped`, `test_momokuMatch_prebuiltBinary_skipsBuild`, `test_momokuMatch_badOptions_refusesBeforeWork` |
| Play | `run_match`, side symmetry | `test_runMatch_sameScriptBothSides_mirrorsLegs` (added after the side check below was asked for) |
| Replay | `verify_game` | `test_verifyGame_lateMoveClaimedAsFailure_rejects`, `test_verifyGame_failureAfterEmptyBank_rejects`, `test_verifyGame_flagOnFinishedGame_rejects`, `test_replayMatch_flaggedRun_agrees` (adapted from Momoku `test_clock_audit_replays_clocks_and_flags_forfeits`) |
| Report | `Match.report` | `test_report_clockResult_chargesFlagToLatePlayer`, `test_report_legacyModes_sameKeys` |
| Pool | `pool` in `tests/test_spsa_tools.py` | `test_pool_mixedClockPolicy_rejects`, `test_pool_sameGameClock_sumsPairs` |
| Momoku report | `match`, `check_networks` (new) in the new `tests/test_momoku_tools.py` | `test_match_fixedTurn_unchangedText`, `test_match_failedOrFlaggedPair_notCountedAsDraw`, `test_checkNetworks_missingLoad_rejects` |
| Wrapper | `momoku_match.sh` in `tests/test_momoku_tools.py` | `test_momokuMatch_default_keepsTest03Arguments`, `test_momokuMatch_gameClock_zeroGraceByDefault`, `test_momokuMatch_noNetworkMessage_refuses`, `test_momokuMatch_invalidRun_stillReplaysAndReports` |

Imported Momoku helpers (local checkout `ec762459`), each with its dedicated test:

| Source symbol | Destination | Dedicated test |
|---|---|---|
| clock branch of `play_single_game` | `match_game.update_balance`, `match_game.play_game` | `test_updateBalance_repeatedTurns_matchesMomokuClock` |
| clock replay in `audit_match_dir` | `match_game.verify_game` | `test_replayMatch_flaggedRun_agrees` |
| test `test_clock_audit_replays_clocks_and_flags_forfeits` | `test_replayMatch_flaggedRun_agrees` | itself |
| test `test_clock_forfeit_invalidates_even_without_output` | `test_playGame_noBalance_flagsBeforeRequest`, `test_advance_flagInPrefix_invalidatesRun` | themselves |

## Completion criteria

- For copied or adapted code and tests, record the source commit, file, symbols, destination
  and changes in the task results. Preserve the applicable notices and licence terms.
- Run match, replay, SPSA, pooling and wrapper tests. Replay TEST-03 unchanged. Keep engine code
  untouched. Check the unchanged engine with `scripts/engine_bench.py verify` per project process.
- Run ten same-binary pairs per rule at 10+0.1, replay all balances exactly and require zero flags
  and failures. Smoke-test zero increment, 60+0.6 and a deliberate late reply. Require replay
  agreement even on an invalid run. Use deterministic tests for the flag boundary.
- Freeze a real three-rule Momoku comparison at 10+0.1 before play. Record rule, builds, weights,
  book split, seed, resource limits, hypotheses and cap or fixed pair count. Report pairs, timing,
  losses, exclusions and intervals separately. The ±40 Elo from TEST-03 is specific to its sample.
  This comparison is separate from qualification of the runner for SEARCH-25.

## Results (2026-12-28)

Tables, digests, commands and limits are in the [results note](../notes/2026-12-28-test04-game-clock-results.md).

- `paired_match.py` plays on a game clock with `--clock-ms` and `--inc-ms`
  ([commands](../instruction/TEST-04-game-clock-matches.md#run-and-replay)). `update_balance` in
  `match_game.py` is the only place that decides on time, for play and for replay.
- The new tests failed before the code for the missing options and functions. All suites pass now, and the TEST-03
  replay is byte-identical.
- Runner qualified: 30 same-binary pairs at 10+0.1 without a time loss or failure, all replays identical.
- RapfiMNT against Momoku, Freestyle, 10+0.1: 23/61/56 in 70 pairs, −83.5 Elo, 95% −129.2 to −40.4 without
  nominal coverage, no SPRT verdict.
- For SEARCH-25: with about 210 ms or less left RapfiMNT plays its first root move without searching.

## Reused code

All from the local Momoku checkout at `ec762459` (GPL-3.0-only). Commit `58bb61d` of the guide is not in that clone.

| Source file and symbols | Destination | Changes |
|---|---|---|
| `scripts/momoku_tune.py`: clock branch of `play_single_game` | `scripts/match_game.py`: `update_balance`, `play_game` | Integer microseconds rounded up, Piskvork commands, turn cap and grace, late at exactly zero (Momoku flags only below zero), late reply still checked for legality |
| `scripts/momoku_tune.py`: clock replay in `audit_match_dir` | `scripts/match_game.py`: `verify_game`, `verify_flag` | Exact comparison instead of a tolerance |
| `tests/test_momoku_tune.py`: `test_clock_audit_replays_clocks_and_flags_forfeits` | `tests/test_paired_match.py`: `test_replayMatch_flaggedRun_agrees` | Same three cases on scripted engines and a fake clock |
| `tests/test_match_integrity.py`: `test_clock_forfeit_invalidates_even_without_output` | `tests/test_paired_match.py`: `test_playGame_noBalance_flagsBeforeRequest`, `test_advance_flagInPrefix_invalidatesRun` | Same behavior on the local records |

Nothing was copied from upstream Rapfi. The notices in both files carry the source and the date.

## Side-bias check (declared 2026-12-28 11:00, before its first game)

The valid same-binary runs so far are four smoke pairs and the thirty qualification pairs. Of their 34
pairs 12 went to `base`, 1 to `candidate` and 21 were level (11 to 1 when first noticed, with the
Renju run unfinished). A two-sided sign test on the unlevel pairs gives p = 0.003, but the
test was chosen after looking at the results. Both sides have the same binary, config, networks and
mean time per move. The Momoku comparison waits for two checks:

1. **Logic.** Same binary, 20,000 fixed nodes, 1 thread, 1 worker, `stc_<rule>`, seed 2605, 3 pairs per
   rule. The search is deterministic there, so both legs of a pair must have identical moves.
   Any difference is a runner fault.
2. **Timing.** Same binary, `stc_renju` (the rule with the most unlevel pairs), seed 2605, 3+0.03, zero grace,
   1 thread, 2 workers, 128 MiB, draw ply 225, 100 fixed pairs. Primary test: two-sided sign test on
   the unlevel pairs, threshold 0.05. The old pairs are not pooled into it. If a flag or failure
   invalidates the run, that is reported, and a run on a longer clock is declared anew.

If the timing run also favors one side, the Momoku comparison does not start until the cause is found.

**Result, 2026-12-28.** No side bias shown.

- Logic: 9 of 9 pairs have identical legs (`build/test04/sides-nodes-<rule>`).
- Timing: 55 unlevel pairs, 26 for `base` and 29 for `candidate`, 45 level, p = 0.79. W/D/L 67/68/65,
  zero flags and failures, replay identical (`build/test04/aa-renju`, plan `11a9ad0f...`, games `21a61cd2...`).
- The 12 to 1 split did not repeat in an independent run of three times the size, so it is taken as
  chance. The check covers Renju at 3+0.03 only.

## Momoku comparison · frozen protocol (2026-12-28 11:17, before its first game)

| Item | Value |
|---|---|
| Matches | Freestyle, then Standard, then Renju, one after another. Each rule is reported alone |
| Length | 100 color-swapped pairs per rule, fixed, no early stop |
| Clock | 10+0.1, 1 thread, zero grace, watchdog 70 s, draw ply 225 |
| Resources | 2 workers, `MAX_MEMORY` 128 MiB per engine, pondering off, shared desktop (i7-1165G7, 24 W limit) |
| Books | `ltc_<rule>` (1,024 openings each), seed 20261228. SHA-256 `56e2b8c3...` / `221ed263...` / `f44523ca...` |
| Candidate | RapfiMNT, working tree of 2026-12-28 on `d0bb6a0`, Clang 21.1.8, AVX-512 VNNI, LTO and PGO. SHA-256 `2afab789...` |
| Base | Momoku `ec762459`, Clang 21.1.8, AVX-512 VNNI, IPO, no PGO. SHA-256 `5ec72aa4...`, the TEST-03 binary |
| Networks | The same mix9svq files for both engines. SHA-256 `6bc0d1b0...` Freestyle, `84334f5d...` Standard, `7ab8c974...` and `a31f3185...` Renju |
| Referee | `build/test04/bin/rapfi_tests`, SHA-256 `36affc11...`, asserts on |
| Primary result | Elo of RapfiMNT with its 95% interval per rule. H0: 0 Elo. H1: +10 Elo. alpha = beta = 0.05. The SPRT verdict at 100 pairs is secondary |
| Validity | One time loss or failure makes that rule invalid. It is reported as invalid and not repeated with another seed or grace. The next rule still runs |

Known differences between the engines:

- RapfiMNT has PGO and Momoku has not.
- Table size: 128 MiB for RapfiMNT. Momoku takes its own state out of `MAX_MEMORY`, which leaves 86 MiB in
  Freestyle and Standard and 68 MiB in Renju (computed from `reserved_memory_mb`).
- RapfiMNT loads its networks on the clock in its first search. Momoku loads them at `START`, off the clock.
- Momoku uses `TIME_INCREMENT`. RapfiMNT ignores it (SEARCH-25).

An uncounted pilot (2 pairs per rule, `stc_<rule>`, seed 7) had no time loss or failure. In Renju Momoku's
smallest margin to its deadline was 42 ms, so a stall of the desktop can cost it a game and invalidate the
rule. Zero grace was kept all the same. Command: `build/test04/compare.sh`.

### Amendment, 2026-12-28 11:19: Freestyle only

The user cut the comparison to Freestyle for time, while the Freestyle match was running and before
any interim result of it was reported. The Freestyle protocol is unchanged. Standard and Renju against Momoku
are **not run**. The 2-pair pilots do not replace them. `compare.sh` was not touched: the directories
`momoku-standard` and `momoku-renju` were created with a note, and `momoku_match.sh` refuses an existing
directory, so nothing starts there. To run them later, with the frozen settings:

```sh
export RAPFI=$PWD/build/test04/bin/rapfi-pgo CHECKER=$PWD/build/test04/bin/rapfi_tests \
    MOMOKU_BIN=$PWD/build/test04/bin/momoku
for r in standard renju; do
    scripts/momoku_match.sh --rule $r --clock-ms 10000 --inc-ms 100 --grace-ms 0 --workers 2 \
        build/test04/momoku-$r-later 100 20261228
done
```

### Second amendment, 2026-12-28 11:54: stopped early

The user stopped the Freestyle match at 11:51:10, after interim results had been shown every five minutes. The
last one shown was 64 pairs, 20/55/53, about −92 Elo [−141, −46]. The fixed length of 100 pairs was not reached, so the
interval does not have its nominal coverage and no SPRT verdict is given. No time loss or failure caused the stop.
70 pairs were complete, and all of them pass `verify_game`. The run is neither invalid nor complete.
