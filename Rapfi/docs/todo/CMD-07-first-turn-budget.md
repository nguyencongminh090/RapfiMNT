# CMD-07 — Account for first-turn setup time

**Status:** in progress · 2026-12-29 · P0

**Class:** B

**Implementation** · Claude Opus High

**Review** · Codex High

[Execution guide](../instruction/CMD-07-first-turn-budget.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Decision and scope

The original Standard run in `build/momoku100/match` recorded 76 first replies over 1,000 ms in 100 games. Its 5,000 ms grace masked strict deadline failures. Recompute from the frozen plan and games. Separate cold network load, board setup, search, output and scheduler delay before attributing the overrun.

Use one elapsed-time origin for eligible foreground AB play. Protect the first reply while preserving legacy behavior outside the selected mode. Measure both internal budgets and end-to-end deadlines.

## Tests to write before implementation

Proposed helper names can change. Update this list before adding or renaming functions.

| Function | Named cases |
|---|---|
| `think` | `think_newPlay_capturesFreshOrigin`, `think_analysis_preservesExistingMode` |
| `startThinking` | `startThinking_delayedWorkerSetup_includesDispatchDelay`, `startThinking_ponder_doesNotReusePlayOrigin` |
| `setBoardAndEvaluator` | `setBoardAndEvaluator_firstRuleLoad_chargedOnce`, `setBoardAndEvaluator_ruleOrSizeChange_reloadsCorrectWeights`, `setBoardAndEvaluator_warmContinuation_keepsState` |
| `init` | `init_setupBelowCap_preservesResidual`, `init_setupAtOrAboveCap_noUnderflow`, `init_zeroTurn_keepsExistingSemantics` |
| `planIncrement` | `planIncrement_reinitialization_keepsOriginalOrigin`, `planIncrement_bankBelowReserve_noPhantomCredit` |
| `runSearch` | `runSearch_expiredDuringSetup_legalRootReply`, `runSearch_trivialMove_singleReply`, `runSearch_interrupted_noStalePV` |
| `first_turn_report` | `first_turn_report_oddOpening_correctSide`, `first_turn_report_lateWithinGrace_reported`, `first_turn_report_failedStartup_distinctFailure` |

## Acceptance

Require a deterministic fake-clock proof of single charging and no stale state across requests. Compare cold and warm behavior on all rules, including Renju with two networks. Record median, p95, maximum, deadline violations, setup and completed depth. Require zero strict misses in the declared confirmation sample. Report infeasible deadlines separately. Verify unchanged fixed-work behavior and clocked non-regression before enabling.

## Class B trial

Use opt-in `[search.timectl] charge_setup` for timed foreground AB play. Start at
command-token receipt (including a delayed BOARD payload), preserve caps and carry
the origin through replanning. Expect fewer strict misses. Compare first replies
by opening parity, fixed work, and paired clocks before any default change.

Additional test list before implementation:
- `readSearch_chargeSetup_defaultsOff`, `runProtocol_stalledBoard_chargesReceiveTime`,
  `begin_restart_freshOrigin`, `turn_afterTakeback_freshOrigin`,
  `getPosition_swap_noPlayOrigin`, `searchMain_expiredAfterReplan_noCompletedScore`.
- `elapsed_injectedNow_measuresFromOrigin`, `reset_nextRequest_clearsOrigin`.
- `first_turn_report_secondPlayer_usesNextPly`, `probe_coldAndWarm_recordsBothReplies`.

Diagnostic reporting tests: `timing_stamps_separateSetupAndResidual`,
`summary_nearestRank_countsStrictMisses`. Test-only `testNow` drives the elapsed
and reset cases inside the dispatch, ponder and replan fixtures. The delayed
worker fixture advances the fake clock inside the first evaluator load.

Predeclared confirmation: same 100 Standard legs per PGO binary, four workers
as in the original plan, one engine thread, 128 MiB, no grace in the diagnostic
count. Use the recorded position before Rapfi's first reply. Test
`probe_leg_oddOpening_replaysCandidatePosition` before adding concurrent replay.
Inspect a separate two-leg cold/warm diagnostic per rule and arm, then a
held-out Standard pilot (seed 707, 10+0.1). This pilot cannot establish Elo.

Extra dispatch coverage: `startThinking_lateCallback_nextRequestUsesFreshOrigin`,
`runSearch_expiredWithBlockedRoot_usesFilteredList`,
`startThinking_fixedNodes_ignoresPlayOrigin`.
Report breakdown: `summary_startupAndMissing_separatesRefereeFailure`.

## 2026-12-29 implementation and handoff

[Measurements, raw artifact locations and reproduction](../notes/2026-12-29-cmd07-first-turn.md)

Implemented opt-in `[search.timectl] charge_setup = true`. The baseline starts
its clock after worker preparation. The candidate uses the command receipt
time for timed AB play, including SEARCH-25 reinitialization. The 100 Standard
first replies went from 84 strict misses to zero with the frozen config and
from 82 to zero with the budgeted policy cache. Median depth stayed at 18.
The historical log independently yielded 76. Fixed-work comparisons matched.

Keep active and disabled by default pending a powered paired clocked
non-regression test. The small held-out pilot only exercises integration.
The frozen historical config is now named config_ab.toml. Use a fresh output
directory and keep SEARCH-25 and PERF-17 settings identical between arms.
