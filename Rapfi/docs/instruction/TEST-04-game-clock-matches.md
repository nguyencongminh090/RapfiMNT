# TEST-04 — Execution guide

[Task](../todo/TEST-04-game-clock-matches.md) · [Evidence](../notes/2026-12-28-momoku-upstream-review.md) · [Measurement guide](../process/measurement.md)

## Direct code reuse

You may copy implementation code and tests directly from upstream Rapfi `test` or Momoku.
List each imported helper and its dedicated test in the task before coding.

- Momoku's [`scripts/momoku_tune.py`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/scripts/momoku_tune.py#L2022)
  contains `play_single_game` and `audit_match_dir`. Its
  [`tests/test_momoku_tune.py`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/tests/test_momoku_tune.py#L400)
  includes `test_clock_audit_replays_clocks_and_flags_forfeits`. Adapt the floating-point
  clocks and `go btime` commands to integer microseconds and the local Piskvork runner.
  Keep the deadline boundary and pair exclusion rules below.
- Upstream [`17e9e7d`](https://github.com/dotb1ue/rapfi/commit/17e9e7d9c1b54cfe76a285814882c81329cc60b7) documents
  how managers send increments and balances in `docs/Protocol.md`. Engine changes belong
  to SEARCH-25.

Follow the [reuse guide](../notes/2026-12-26-momoku-reuse.md#how-to-port-a-slice).
Preserve copyright, licence and warranty notices. Mark modifications and their date.
Keep Momoku imports GPL-3.0-only and retain Rapfi's GPL-3.0-or-later notices.

## Protocol

Keep old plans and command sequences byte-compatible. Keep the existing draw ruling for
no legal Black move even though the engines can evaluate it as a loss in search. Add a distinct game-clock plan and validate
exactly one positive base, fixed-turn or node limit. Increment is nonnegative and requires a game
clock. Keep every possible reported balance below the `2147483647` ms unlimited sentinel,
including credits through the draw cap. Freeze the policy and effective arguments.
Check [match_game.py](../../scripts/match_game.py) as well as the CLI.

Send `START 15`, the rule, thread, ponder and memory options. Set `TIMEOUT_MATCH` and
`TIMEOUT_TURN` to the base, then `TIME_INCREMENT` once and `MAX_NODE 0`. Use `INFO` for all
options. After the setup barrier, send `INFO TIME_LEFT` for the moving colour immediately before
every `BOARD`. Respect actual opening length and player-relative coordinates. Synchronize with
`ABOUT` after the reply to reject extra moves.

## Accounting

- Keep two integer microsecond balances. Send whole milliseconds rounded down. Begin timing
  immediately before `BOARD` and stop at the move reply. Include serialization, pipes and any
  first-search loading. `synchronize` does not preload weights. Rapfi's `startThinking` calls
  `setBoardAndEvaluator` and Momoku can load in the search request. Report first-turn costs.
  Keep setup, adjudication and the post-reply barrier outside the clock.
- Enforce both the turn cap and current balance. Use a declared deadline of
  `min(base_us, bank_us) + grace_us`. A reply at or after that boundary flags before any credit.
  Start strength runs with zero grace unless another value was declared in advance. Never inherit
  TEST-03's five seconds by accident. Charge actual time even within grace. After an accepted
  move use `bank_us - elapsed_us + increment_us`. Retain the signed result. If the next turn
  has no positive balance, flag before sending a move request. Test sub-millisecond rounding.
- A legal late answer is a flag. Preserve the attempted reply and timing separately from accepted
  moves. Give the other colour the clock result. Use a separate response watchdog longer than
  the legal deadline to distinguish a late move from an unresponsive process. A failed `START`,
  crash, illegal move, no reply or failed sync is a failure. Never award an engine win for one.
- Persist the pre-move bank, sent balance, elapsed time, credit, resulting bank and terminal
  event. Replay from the plan and opening, recomputing sides, arithmetic, deadlines, flags and
  winner. Check the existing plan and game digests. Exclude both legs of a flagged pair from
  strength. A flagged pair in the scheduled prefix stops and invalidates the run. After the
  stopping boundary, log late pairs and flags without revising the decision.
- Preserve missing-key semantics for legacy hashes and `spsa.py`. Add both clock values and the
  policy to the comparability checks in `pool_matches.py` or reject game-clock pooling.

## Momoku in three rules

Select `--rule freestyle|standard|renju`, the matching TEST-01 book, and `--nnue` or both
`--nnue-black` and `--nnue-white` for Renju. Verify that the intended networks were loaded.
Freeze the real binary and network digests as well as the wrapper. Update `momoku_report.py`
for game clocks and failed games. Its separate `nps` command assumes Standard.

Use one worker for timing validation and record load. Declare PGO differences. Report the
actual `MAX_MEMORY` budget and effective TT sizes. Do not infer FishTest's candidate range.
Use [clock_replay.py](../notes/2026-12-28-momoku-upstream-review/clock_replay.py) only to
inspect spending on fixed positions. It starts at ply five, ignores fouls in the block label
and continues after a flag, so it cannot adjudicate matches.

## Run and replay

Added 2026-12-28. The other options work as in the [TEST-02 guide](TEST-02-paired-sprt.md#run-and-replay).

```sh
python3 scripts/paired_match.py run --checker "$d/rapfi_tests" --output build/<new-dir> \
    --book build/openings/ltc_standard.json --base <old-engine> --candidate <new-engine> \
    --config build/yixin-net/config.toml --clock-ms 10000 --inc-ms 100 --workers 1 \
    --seed 1 --min-pairs 10 --max-pairs 10 --elo0 0 --elo1 5
python3 scripts/paired_match.py replay --checker "$d/rapfi_tests" --output build/<new-dir>
```

- `--clock-ms` is the base in ms and excludes `--turn-ms` and `--nodes`. `--inc-ms` defaults to 0
  and is refused without `--clock-ms`. `--grace-ms` defaults to 0 here, and to 100 in the old modes.
- `--timeout-ms` (default 60000) is the watchdog. It must be longer than base plus grace, so
  60+0.6 needs for example `--timeout-ms 120000`. A reply between the deadline and the watchdog is a
  time loss. No reply at all is a failure.
- Durations are rounded up to a whole microsecond and balances are sent rounded down to a whole
  millisecond. A balance under 1 ms is sent as `TIME_LEFT 0`.
- Plans have the schema `rapfi-game-clock-v1` and the keys `clock_ms`, `inc_ms` and `clock_policy`.
  Plans without a game clock have none of them and keep their old bytes and digests.
- Each turn in `games.jsonl` holds `bank_us`, `sent_ms`, `us`, `credit_us`, `after_us` and `reply`.
  A time loss ends the game with `end: "time_forfeit"`, the other color as `winner`, and the
  attempted reply under `forfeit`. `networks` keeps the lines in which each engine names its networks.
- The report has `mode: "game-clock"` and a `clock` section with time losses by engine and color and
  a result that charges them to the late player, for the scored prefix and for late pairs. None of
  this enters `stats`. A time loss makes the run invalid (exit 1), like a failure.

## Momoku commands

```sh
scripts/momoku_match.sh --rule renju --clock-ms 10000 --inc-ms 100 --workers 2 build/<new-dir> 100 <seed>
```

The wrapper picks `ltc_<rule>.json` and the networks of the rule, checks that Momoku names them after
`START`, writes the digests of the Momoku binary and the networks into the frozen wrapper `momoku.sh`,
checks the files again after the match, replays, and prints the report. `MOMOKU_BIN` reuses one build
in several matches. Without options it runs the TEST-03 match.

`MAX_MEMORY` 128 MiB is Rapfi's whole table. Momoku takes its own state out of it first
(`reserved_memory_mb` in `piskvork.cpp`): with one thread the table is 86 MiB in Freestyle and Standard
and 68 MiB in Renju. Momoku loads its networks at `START`, outside the clock. Rapfi loads them in its first
search, on the clock.
