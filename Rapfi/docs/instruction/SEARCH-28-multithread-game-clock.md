# SEARCH-28 — Multi-threaded game clock execution guide

[Task and tests](../todo/SEARCH-28-multithread-game-clock.md) · [SEARCH-25 guide](SEARCH-25-game-clock.md) · [Shared checks](momoku-handoff.md#freeze-and-validate)

## Establish the baseline

1. Freeze the actual working tree, configs, weights, compiler, PGO executable
   and checker. Record the executable path used by Yixin. A config with
   SEARCH-25 keys can be paired with an older executable that ignores them.
   Verify the loaded config, rule, effective thread count and clock commands.
   Keep the installed engine and config untouched.
2. Reproduce the [Standard probe](SEARCH-25-game-clock.md#reproduce-the-standard-checks)
   at one thread. Parameterize the probe and both replay drivers in private
   copies or tested harness changes. They currently send `THREAD_NUM 1`.
   Change the protocol command as well as recording the requested count.
   Confirm the existing eight-thread exclusion before changing eligibility.
3. With the six-stone Standard fixture in [search25_clock.sh](../../tests/search25_clock.sh),
   use a fresh 10,000 ms balance, +100 ms and equal turn and match limits.
   Expect 476/1,398 ms ordinary and 888/3,552 ms planned. A balance of 800 ms
   sent before both timeouts gives 188/630 ms when planned. These are budget
   values, independent of node rate or worker count. Run the failing tests
   from the task first. Register new C++ files in `TEST_DRIVER_SOURCES`.

## Own the clock on the main thread

Trace [think](../../command/gomocup.cpp), [startThinking and runSearch](../../search/searchengine.cpp),
[worker setup](../../search/searchthread.cpp), [searchMain and search](../../search/ab/search.cpp)
and [TimeControl](../../search/timecontrol.cpp). The pool size includes the main
thread. Root copies and worker clearing finish before `searchMain`. The
`ABSearchData` flags belong to individual workers. Simply removing
`context.workers == 1` leaves the other workers with their cleared flags.

- Preserve the [SEARCH-25 eligibility checks](SEARCH-25-game-clock.md#slice-1--protocol-and-eligibility).
  Pass board size explicitly if needed. Gate the multi-thread extension on
  the proposed flag, Standard 15×15 and an actual pool larger than one.
  Check the whole pool is usable for native NNUE. Preserve fresh report
  consumption, all analysis and root restrictions, and the ordinary path
  when no slice applies.
- The main thread computes one budget before dispatch. Preserve CMD-07's
  `ctx.playOrigin` when reconstructing a reported balance. Charge setup once
  when configured. Keep the wall-clock limit independent of worker count.
  Never credit future increments to the current deadline. Retain the final
  expiry check and filtered legal fallback.
- Keep the main thread as the clock writer and owner of `checkExit`'s
  polling counter, soft stops, PV publication and next-move feedback.
  Publish immutable decisions before launching helpers. No worker should
  reset the clock, deduct the bank or race the main thread's polling state.

## Isolate the three changes

**1. One scored block.** Use `isUniqueBlock` and the binding-clock test.
After ordinary setup, run the capped main search directly on this path.
Skip the helper search launch and `pickBestThread` for that root. Keep TT
generation, depth initialization, output, hard stops and finalization intact.
A helper that only copied the board has no result to vote with.
`runOnAllThreads` waits for helpers, so capping only the main loop can
leave the reply waiting for full-depth helpers. Count search entries separately
from setup tasks. Check own five, two opposing fives, a single quiet root,
an interrupted first pass and the next ordinary turn.

**2. Plan and stop inputs.** Keep whole steps first. The current stop rule
uses main-thread leader nodes and main-thread total nodes. For a pool-wide
share, reuse stable `RootMove::nodeId` and the atomic per-worker rows in
[ABSearchData](../../search/ab/searcher.h). Their allocation currently depends
on `INFO_DETAIL`. Request them for the active multi-thread plan even in
brief mode. Avoid new allocations on unaffected paths. Never read a helper's
live sorted root vector. Count the main leader's move across all workers,
even if they prefer different leaders. Sample leader nodes before
[total nodes](../../search/searchthread.h). The reads are not a simultaneous
snapshot. Guard zero or inconsistent samples. On allocation failure clear
partial rows and use a consistent main-only numerator and denominator.
Keep the existing atomic exchange of best-move changes once per worker per
main iteration. Test 88/100 and 89/100 at depth six with four stable plies.

**3. Half steps.** Start with fractional aspiration depth on the main
thread only. Retain helper `pickNextDepth` and its integer completed-depth
observations. Check two threads separately because depth skipping starts
at three. Preserve half steps on a positive-credit plan fallback and the
one-pass cap when switches combine. Subtract fractional depths before
truncating stability and mate distances. Test the sequence 2, 2.5, 3
at aspiration and 2, 2, 3 at publication. Review [voting](../../search/ab/bestthread.h)
and [its tests](../../tests/bestthread_tests.cpp) after worker drain.
Check that reported depth, score and PV come from a valid result.

## Stress and measurement

Use fake elapsed time and barriers for deterministic interleavings. Force
external stop during the first pass, a helper behind the main thread at a
soft stop, and stop while the result is being published. Today
`stopAfterIteration` takes the interrupted path for pools larger than one.
Preserve this conservative continuation behavior. Exercise 8 → 1 → 4
resizing between searches, restart, rule changes, ponder cancellation and
a subsequent fixed-node search. Check one reply per foreground request and
that no previous helper can write the next root. Run a race detector where
supported and record any tooling limitations.

Run the [shared regression procedure](momoku-handoff.md#freeze-and-validate)
with asserts live and matching PGO binaries. Use one thread for exact
identity. Parallel node counts and PVs vary with scheduling. Compare
deterministic fixtures, legality, budgets, deadlines and actual worker
participation at 2, 4 and 8 threads. Verify both brief and detailed modes
without requiring identical timed trees.

Repeat the same Standard boards, games 0, 1, 3 and 13, one side from ply
five, 64 MiB, 182 decisions and 23 blocks per reference clock. Record the
unmodified control and each isolated switch combination. Include the
package. Log time from BOARD send to reply, setup, first and last completed
iterations, stop request, last helper idle, nodes, per-move share, memory
and minimum margin. Inspect low banks around 30/31 and 216/217 ms. Match
`charge_setup`, PERF-17 settings, memory and thread count within every
comparison. Measure available TT and cache slots at each count. A 64 MiB
replay and a 128 MiB match can have very different effective TT sizes.

## Paired decision

Use [TEST-04](TEST-04-game-clock-matches.md) with [fresh Standard pairs](SEARCH-25-game-clock.md#prepare-fresh-standard-pairs).
Start with eight threads as the Yixin target. Use 2 and 4 as separate
strata and 1 as the SEARCH-25 reference. Never pool results across counts.
Run one match worker on the eight-logical-CPU reference host. Check load
before play. Set `--threads` to the engine pool size and `--workers 1` for
the referee. Each pair swaps colors. Use 128 MiB per engine, no ponder,
zero grace, 225 plies and a 120,000 ms watchdog.

Freeze the runnable manifests, hypotheses, opening IDs, seeds, minimum
pairs and a feasible cap from paired variance before acceptance play.
Within a thread count use the same build and existing switches in both
arms, changing only the rollout control for the primary comparison.

| Question | Candidate vs control | Clocks | Proposed logistic Elo H0 / H1 |
|---|---|---|---|
| Block non-regression | Block only vs legacy parallel search | 14+0, 10+0.1, 60+0.6 | −5 / 0 |
| Schedule | Plan only vs legacy parallel search | 10+0.1, 60+0.6 | 0 / +20 |
| Half steps | Plan + half vs plan only | 10+0.1, 60+0.6 | 0 / +20 |
| Primary package | All three vs legacy parallel search | 10+0.1, 60+0.6 | 0 / +20 |

Use α = β = .05 per prespecified test. Screen gains at 10+0.1 before
independent LTC confirmation. Keep pilots out of acceptance, account for
multiple selection attempts and never extend an inconclusive cap post hoc.
Replay every row. Report W/D/L, pentanomial, Elo interval, LLR, time losses,
exclusions and decision. A package pass supports only that combination.
Record the tested thread counts and rollback setting in the task results.
