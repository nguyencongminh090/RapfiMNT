# SEARCH-28 — Use the game clock in multi-threaded alpha-beta search

**Status:** in progress · 2026-12-29 · P1 · after SEARCH-25, before SEARCH-26. Implemented and enabled in `build/yixin-net` at 60 ms by user request. The [eight-thread reserve sweep](../notes/2026-12-29-search28-multithread-clock.md#eight-thread-reserve-sweep)
supports this local trial. Source defaults remain off and 30 ms. Paired acceptance is pending.

**Class:** B (time management and Lazy SMP)

**Implementation** · Claude Opus Max

**Review** · Codex XHigh

[Execution guide](../instruction/SEARCH-28-multithread-game-clock.md) · [SEARCH-25](SEARCH-25-game-clock.md) · [Standard measurements](../notes/2026-12-29-search25-standard.md)

## Decision and scope

Enable the three SEARCH-25 experiments in ordinary multi-threaded Standard
15×15 NNUE alpha-beta play. Today `useGameClock` requires exactly one worker.
An eight-thread Yixin session therefore ignores all three clock switches
even when they are set in the loaded config.

The one-thread Standard replay reduced forced-block spending to 0.1% at
10+0.1 and 14+0. The increment plan also reduced the smallest observed
10+0.1 margin to 32.5 ms. The seven pilot pairs were inconclusive. Test
whether the saving survives worker setup and shutdown, and whether earlier
spending improves play without time losses. Keep SEARCH-25 strength
acceptance separate. This task can start from its frozen implementation.

Proposed rollout control under `[search.timectl]` is `multi_thread_clock`,
default false. It permits existing switches on eligible multi-thread roots.
It enables none by itself. Preserve one-thread behavior with either setting,
including SEARCH-25's existing rule coverage. Do not edit installed configs,
change thread counts, retune clock constants or change MCTS, VCN or CMD-07.

| Eligible multi-thread root | Expected behavior with the rollout control on |
|---|---|
| Unique block, binding clock, `one_pass_block` | One scored main-thread iteration across the entire pool, including 14+0. No helper search or vote. |
| Positive increment, `increment_plan` | One plan, one elapsed clock and one stop decision for all workers. |
| Positive increment, `increment_plan` and `half_ply` | Main advances by half plies, helpers retain whole-ply Lazy SMP scheduling. Preserve cadence on allocation fallback. |
| No positive increment or `half_ply` alone | Ordinary budget and whole steps. The block switch remains independent. |
| Missing/stale balance, excluded mode, other rule or board size | Existing multi-thread behavior. |

## Tests to write before implementation

Extend [game_clock_tests.cpp](../../tests/game_clock_tests.cpp) with a controlled
clock, deterministic evaluator and synchronized worker observations. Names
below are proposed. Update the list for any new or changed helper before code.

| Function | Named cases |
|---|---|
| `readSearch` | `readSearch_multiThreadClockAbsent_defaultsOff`, `readSearch_multiThreadClockAlone_noSliceEnabled` |
| `useGameClock` | `useGameClock_oneWorker_unchanged`, `useGameClock_standardWorkersOptIn_eligible`, `useGameClock_otherRuleOrSize_legacy`, `useGameClock_multiWorkerExcludedOptions_false` |
| `ABSearchData::clearData` | `clearData_afterBlockOrResize_noClockStateLeaks` |
| `ABSearcher::searchMain` | `searchMain_forcedBlockOnlyMainScores_noHelperVote`, `searchMain_ampleOrDoubleThreat_normalDispatch`, `searchMain_reorderedBalance_preservesOriginAndBudget`, `searchMain_expiredDuringSetup_noWorkerSearch` |
| `ABSearcher::search` | `search_interruptedBlock_noCompletionOrFeedback`, `search_halfPlyMain_wholePlyHelpers`, `search_planFallback_keepsMainCadence`, `search_nextTurnAfterBlock_allWorkersResume` |
| `preparePvNodeCounters` / `pvNodesSearched` | `preparePvNodeCounters_briefClock_assignsStableIds`, `preparePvNodeCounters_partialFailure_clearsAllRows`, `pvNodesSearched_differentRootOrders_sumsSameMove` |
| `TimeControl::checkStop` inputs | `checkStop_poolDominanceExactly88Percent_noBonus`, `checkStop_changedLeader_usesNewMoveAcrossWorkers`, `checkStop_missingCounters_noMixedTotals`, `checkStop_detailToggle_sameSyntheticDecision` |
| `pickNextDepth` / `pickBestThread` | `pickNextDepth_twoAndEightWorkers_preservesStaggering`, `pickBestThread_partialHalfStep_noInventedDepth`, `pickBestThread_idleHelper_cannotOverrideBlock` |
| `SearchEngine::stopAfterIteration` / `runSearch` | `stopAfterIteration_multiWorker_drainsHelpers`, `runSearch_stopDuringPublication_noContinuationOrSecondReply`, `runSearch_resizeRestartAndPonder_noStaleState` |

### Tests added for new helpers (written before their code)

| Function | Named cases |
|---|---|
| `TimeControl::isPlanned` (new) | `isPlanned_planFallbackOrInit_reportsActiveRule` |
| `ABSearcher::leaderShare` (new) | `leaderShare_zeroOrInconsistentSample_notDominant`, `leaderShare_legacyPoolWithRows_mainOnly`, `leaderShare_oneWorker_mainOnly` |
| `preparePvNodeCounters` | `preparePvNodeCounters_blockOrLegacyBrief_noRows` |
| `ABSearcher::searchMain` | `searchMain_workerWithoutNativeEvaluator_legacy`, `searchMain_poolBlockEnd_nextRootResyncs`, `searchMain_oneWorkerBlockEnd_nextRootContinues` |
| Test clock | `elapsed_copiedClock_sharesInjectedNow` |
| `search25_replay.replay` | `test_replay_defaultThreads_sendsOne`, `test_replay_threadCount_sentAndRecorded`, `test_replay_automaticThreads_omitsCommand`, `test_replay_wrongPoolSize_rejected`, `test_replay_row_recordsPeakMemory`, `test_replay_row_recordsCpuWait` |
| `search25_replay.replay`, memory and balance options | `test_replay_memoryOption_replacesRuleDefault`, `test_replay_fixedBank_reportedEveryTurn` |
| `search25_replay.trace` (new) | `test_trace_diagnosticEngine_decodesStamps`, `test_trace_ordinaryEngine_empty` |
| `clock_replay.main` | `test_clockReplay_threadOption_sentAndReported` |

## Design decisions before code (2026-12-29)

1. **Eligibility.** `useGameClock` keeps every SEARCH-25 check. One worker passes as before. A
   larger pool also needs `multi_thread_clock`, Standard and board size 15. The board size arrives
   through `ClockContext` and defaults to 0, so a caller that omits it stays on the legacy path.
   Every worker must hold a native evaluator, not only the main one.
2. **Pool block.** The main thread calls `search` itself. Helpers stay idle and no vote runs. Then
   the pool calls `stopAfterIteration`, whether the pass ended at its depth cap or at the soft
   limit. Without that call the cap exit would arm root continuation and the soft exit would not,
   so the next root's setup would depend on timing. Every other timed pool root already resyncs.
3. **Stop inputs.** One flag on the main worker, `poolNodeShare`, marks an active plan in a pool on
   a root that is not a one-pass block. It requests the per-worker rows, also in brief mode, and
   selects the pool-wide ratio. `leaderShare` returns leader and total from the same source.
4. **Half steps.** Only the main thread's flag is set. Helpers keep `pickNextDepth`.
5. **Expected effect.** Blocks fall below 1% of replay time at every thread count, planned roots get
   the one-thread budgets, one-thread output does not change. **Measured by** the identity checks,
   the [clock probe](../../tests/search25_clock.sh) and the Standard replays at 1, 2, 4 and 8
   threads. Strength stays open until the paired decision.

## Acceptance

- Prove activation and exclusions at 1, 2, 4 and 8 total search threads.
  Exercise explicit `INFO THREAD_NUM` and automatic selection, recording
  the actual pool size. Require unchanged fixed-work one-thread results,
  the ten regression comparisons and all 24 VCN rows.
- At each target thread count, verify one scored pass and the correct PV
  for every eligible uninterrupted block. Require less than 1% of elapsed
  replay time on blocks at both reference clocks. Report setup, search,
  worker drain and external margin separately. Never count an interrupted
  pass as a completion.
- Require legal single replies, clean worker shutdown and no new race,
  deadlock, stale vote, time loss or unexplained regression. Check brief
  and detailed output. Report CPU and memory overhead of pool accounting.
- Follow the [paired decision plan](../instruction/SEARCH-28-multithread-game-clock.md#paired-decision).
  Record per-thread results and unresolved conditions. Keep the rollout
  control off for missing, invalid or inconclusive strength evidence.

## 2026-12-29 implementation and handoff

[Measurements, hashes, prepared matches and commands](../notes/2026-12-29-search28-multithread-clock.md)

`multi_thread_clock` under `[search.timectl]` defaults to false and enables nothing by itself. With
it on, a Standard 15×15 pool can use the three SEARCH-25 switches. One worker takes the same path as
before for every rule and size.

| Acceptance | State |
|---|---|
| Activation and exclusions at 1, 2, 4 and 8 threads, automatic selection, real pool size | passed |
| One-thread fixed work, ten comparisons, 24 VCN rows | identical, also with the switch on |
| One scored pass and correct PV per block, under 1% of the time at both clocks | passed, at most 0.19% |
| Single legal replies, clean shutdown, no race, brief and detailed output | passed, 492/492 replies per stress run |
| No time loss | none in 8,554 replayed decisions. **One in 5,066 low-balance turns** with the plan and eight threads, none in 4,984 each with 1, 2 and 4 |
| Paired decision | not played, commands and plans are ready |

The late turn blocks the plan and the half steps at eight threads. No clock constant was changed to
hide it. The block switch and pools of 2 and 4 threads showed no loss.

**The recorded cause was incomplete.** The one-worker rule is not the only reason why Yixin ignores the
switches. The GUIs send commands that exclude the clock with any number of threads
([fix log](../fix-log.md), [measured](../notes/2026-12-29-search28-multithread-clock.md#what-the-guis-send)).

**Tests that passed before the code.** Ten of the 37 C++ tests describe behavior that had to stay or test
the hooks: `checkStop_missingCounters_noMixedTotals`, `elapsed_copiedClock_sharesInjectedNow`,
`leaderShare_legacyPoolWithRows_mainOnly`, `leaderShare_oneWorker_mainOnly`,
`pickNextDepth_twoAndEightWorkers_preservesStaggering`, `searchMain_oneWorkerBlockEnd_nextRootContinues`,
`stopAfterIteration_multiWorker_drainsHelpers`, `useGameClock_multiWorkerExcludedOptions_false`,
`useGameClock_oneWorker_unchanged` and `useGameClock_otherRuleOrSize_legacy`. The other 27 failed first.

**Differences from the guide**

- The drivers were changed in place with tests, not in private copies.
- A pool ends every one-pass block through `stopAfterIteration`, also at the depth cap (decision 2).
- The split into setup, search and drain comes from a separate build without PGO. The margins
  come from the unpatched PGO engine.
- 64 MiB leaves no hash table from four threads on. The replays were repeated with 1,024 MiB.
- Repeated turns with 137 ms were added to the low balances of the guide.
- No pilot was played. The pair counts use the SEARCH-25 variances.

**Mistake.** `tests/search25_clock.sh` was started once without arguments. Its default root is
`build/search25`, so it overwrote 30 files of the unfinished Freestyle probe of 2026-12-28. The old
content of `s0/play.txt`, `s0/play_reordered.txt`, `s1/play.txt` and `s1/play_reordered.txt` is lost.
The other 26 now equal the copies in `build/search25/preview.ncff` or the text derived from
`config.toml`, but nothing proves that the old files did. The 40 files that did not exist before were
moved to `build/search28/accident-search25`. The Standard results of SEARCH-25 are in
`build/search25-resume.EQ6JGK`, which was not touched. Always pass a root to this script.

**Open, in this order**

1. The reserve for a pool that fills every CPU. Measure a larger `turn_time_reserved`, or limit the
   plan to fewer threads. Only then switch the plan on with eight threads.
2. Whether the GUIs should reach the clock. RapfiGui would have to send `time_left` and leave out
   `max_depth`. The installed engine is also older than the switches.
3. Memory and opening split for the matches, then the `all10` row, then `all60`.
4. The pool share passes the 88% threshold much less often than the main thread alone. This only costs
   some saved time. Retuning it needs its own test.

### Check by the dispatching session and handoff (2026-12-29, 14:20)

A second session checked the implementer's work. It is not the Codex review named above, which is still
to do.

- **Rerun:** `engine_bench.py verify build/search28/base/engine build/search28/cand/engine` reported all
  ten identical. `build/search28/cand/check/rapfi_tests` passed 843/843. Both used the switch off or the
  tests' own configs.
- **Read, not rerun:** the engine diff against `build/search28/s0/src` (no defect found), the `verify` log
  with the switch on, the VCN rows (only the time column differs), the CTest log and the late turn in
  `logs/62-sched.txt`. The ThreadSanitizer result is the implementer's.
- **State:** nothing is committed or installed, no match was played and no process is left running. The
  engine sources in the working tree equal the candidate build. Diff against `build/search28/s0/src` to
  separate this task from the uncommitted CMD-07 and SEARCH-25 work. Keep `build/search28`: it holds the
  only baseline snapshot, the raw logs and the match plans.

**Proposals at handoff**

1. Measure `turn_time_reserved` at 60, 100 and 150 ms with eight threads, in private configs only. Use
   the 137 ms runs from the [note](../notes/2026-12-29-search28-multithread-clock.md#reproduce). Collect at
   least as many turns as the 5,066 that showed one late reply. A reserve near 137 ms or above leaves
   no planned budget at that balance, so also report how many replies have no finished pass. If turns are
   still late, limit the plan to four threads.
2. Make `tests/search25_clock.sh` refuse to run without a root. Its default is still `build/search25`.


### 2026-12-29 reserve measurement

Proposal 1 was measured with private configs. At 137 ms left, 60 and 100 ms each
completed a pass on 5,162/5,162 warm turns without a timeout. The minimum margins
were 28.4 and 67.2 ms. At 150 ms, 5,133 turns had no pass. At 100 ms, 57 of 116
separate first requests had no pass, compared with zero at 60 ms.

Use 60 ms for the next private eight-thread trial. The previous match configs still
use 30 ms. Select memory and openings before freezing new plans with equal reserves.
No engine, installed config or match plan changed. Proposal 2 remains open.


### 2026-12-29 local activation

After the reserve measurement the user requested activation. Installed the frozen
candidate in `build/yixin-net` and enabled the pool switch with 60 ms reserved.
[Verification and rollback](../notes/2026-12-29-search28-multithread-clock.md).
The GUI command sequences still exclude the clock. Match plans remain unchanged.
