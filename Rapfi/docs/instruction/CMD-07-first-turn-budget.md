# CMD-07 — Account for first-turn setup time

[Task and tests](../todo/CMD-07-first-turn-budget.md) · [Run order, controls and handoff](momoku-handoff.md)

## Reproduce the boundary

1. Read [the runner](../../scripts/match_game.py), [transport](../../scripts/piskvork.py), [protocol](../../command/gomocup.cpp), [worker](../../search/searchthread.cpp), [engine](../../search/searchengine.cpp) and [clock](../../search/timecontrol.cpp). Trace `BOARD` through `think`, `startThinking`, `setBoardAndEvaluator`, root generation and `runSearch`. Include early returns and the SEARCH-25 reinitialization in `searchMain`.
2. Count first engine replies by actual opening parity. Use a fresh process per game and the unchanged external timer from immediately before `BOARD` until the move. Separate replies over the nominal limit from referee failures. Record startup, `RULE` changes, weight-load messages, input/parse time, setup, search, output and external residual. Never move the runner's timing boundary to improve the result.

## Implement one timing change

3. Add a deterministic time source in test builds. Carry a monotonic request origin by value at the earliest safe receipt point for play. For a streamed board document the receive boundary and test a stalled sender. Avoid process-global timestamps. Check `BEGIN`, `TURN` and `BOARD` plus restart, takeback, swap, stop, ponder and timed analysis. Avoid reusing the previous search's origin.
4. Prefer keeping the original caps and comparing elapsed time from that origin. If setup is subtracted explicitly, start the residual clock once. Never do both. Example with 1,000 ms, 30 ms reserve and 80 ms setup leaves at most 890 ms of search. Preserve the reserve exactly once and the original bank for the next report. Test 0, 1, 30, 31, 210, 216 and 217 ms, unlimited sentinels and extreme signed values.
5. Check every `TimeControl::init` call including copied clocks and `planIncrement`. When setup exhausts the budget, preserve legal forced replies, terminal semantics, root restrictions and the existing interrupt contract. Never publish an unsearched score as a completed PV. Test aborts during setup and late worker callbacks.
6. If loading alone causes unavoidable overruns, evaluate preloading in a separate patch only after the rule, board size and evaluator configuration are known. `START` can precede `INFO RULE`. Check reload, failure handling, memory peak and startup watchdogs. Report total startup plus move latency.

## Validate

Use the [shared checks](momoku-handoff.md#freeze-and-validate) with SEARCH-25 switches off and on. Start with the same 100 Standard openings/legs as the historical sample where available, then fresh held-out pairs. Use a separate diagnostic run for strict misses and an unchanged paired referee for strength. Return the slowest raw traces and explain whether setup, polling or transport accounts for each overrun.
