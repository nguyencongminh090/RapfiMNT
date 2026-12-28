# TEST-02 — Execution guide

[Task](../todo/TEST-02-paired-sprt.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Extract statistics and pair handling

- Copy [`_pentanomial_max_ll`, `SprtStats` and `compute_pentanomial_sprt`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L966-L1098)
  with the Elo helpers. Port the [gain, loss and equal-score tests](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/test_momoku_tune.py#L95-L138).
  Compare the numeric LLR and bounds with the pinned implementation.
  Momoku calls a lower crossing `H0_REJECTED` even though its LLR is
  log likelihood under H1 minus log likelihood under H0. Report the lower
  crossing as favoring H0 and the upper as favoring H1. Test both signs.
- Adapt [`play_opening_pair`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L2218-L2269),
  the [ordered match loop](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L3610-L3673)
  and [integrity tests](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/test_match_integrity.py).
  Replace `UciEngine` with the [TEST-01 driver](TEST-01-opening-books.md).
  Use the same pair interface for the fixed-size batches in TUNE-01.

## Protocol and schedule

Rapfi’s `ucilike` setting controls printed output. Drive the engine through Piskvork.

- Freeze a seeded schedule of pair IDs, opening IDs, colors, rule, engine
  binaries, config and network digests, clock, thread count, adjudication
  and failure policy. Start with one thread per engine and isolated configs.
- Send `START 15` and the appropriate `INFO` settings. For `BOARD`, player
  `1` is the engine about to move. Remap ownership when changing engines.
  Send `DONE`, wait for a legal `x,y` and finish the game before `END`.
- Write append-only JSONL with the full move sequence, clocks, results,
  failure reasons and schedule IDs. Verify legality and results by replay.
  Keep raw diagnostics for failures. Never score a lone leg or a forfeit
  as a completed strength pair. Report failures by engine and color.

## Scoring and stopping

1. Predeclare the Elo model, H0, H1, α, β, minimum and maximum pairs,
   and handling of empty bins. Check numeric results against an independent
   reference, including extreme results and the first few pairs.
2. From the candidate’s perspective, group completed pairs as LL, LD,
   WL/DD, WD and WW for totals 0, ½, 1, 1½ and 2. Keep game counts too.
3. Consume resolved pairs in scheduled order. Buffer later completions
   behind missing earlier ones. Apply the declared failure policy and log
   every exclusion. At the first eligible boundary crossing, freeze the
   decision. Record later games separately. At the cap without a crossing,
   report inconclusive.
4. Recompute the [stopping point](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L4073-L4100)
   from logs without trusting saved verdicts. Use real clocks for strength,
   fixed nodes for diagnostics and separate reports by rule and book family.

## Run and replay

From `Rapfi/`, use Python 3.11+ (standard library, including `tomllib`) and
a native test build. The CTest fixtures need no external book or weights.

```sh
d=build/x64-clang-AVX512VNNI-tests
cmake --build "$d" --target rapfi rapfi_tests
ctest --test-dir "$d" --output-on-failure
```

For a real match, [import a TEST-01 schedule](TEST-01-opening-books.md#reproduce-the-import).
The following smoke test uses the same engine on both sides, one STC pair
per rule and the local mix9svq config. Each output directory must be new.

```sh
set -e
for family in freestyle standard renju; do
    python3 scripts/opening_books.py --source ../../momoku/bench/openings \
        --checker "$d/rapfi_tests" --family "$family" --split stc
    out="build/test02/grace250-$family"
    python3 scripts/paired_match.py run --output "$out" \
        --book "build/openings/stc_$family.json" --checker "$d/rapfi_tests" \
        --base "$d/pbrain-rapfi" --candidate "$d/pbrain-rapfi" \
        --config build/yixin-net/config.toml --seed 42 --workers 1 \
        --turn-ms 100 --grace-ms 250 --memory-mb 128 --draw-ply 225 \
        --elo0 0 --elo1 10 --alpha .05 --beta .05 --min-pairs 1 --max-pairs 1
    python3 scripts/paired_match.py replay --output "$out" --checker "$d/rapfi_tests"
done
```

For a strength test, supply the two builds and declare the test before play.
For example, with a 2,048-opening STC file, use `--turn-ms 500 --grace-ms 50
--elo0 0 --elo1 5 --alpha .05 --beta .05 --min-pairs 32 --max-pairs 2048`
after checking the clock budget on separate fixtures. Keep LTC for independent
validation and UHO in its own reports. For diagnostics replace `--turn-ms`
with `--nodes 10000`. A diagnostic decision carries no strength claim.

- `--config` applies to both players unless `--candidate-config` is supplied.
  Each config needs `message_mode` and `coord_conversion_mode` under `[general]`.
  Keep the database disabled and model files under the config directory with
  relative paths. The runner copies the engines, configs and weights into
  temporary directories, sets brief output and raw coordinates, starts fresh
  processes per leg and disables pondering. `--threads` sets search threads
  per player (default 1, range 1–256). `--workers` sets concurrent pairs.
  Replay accepts the original one-thread plans.
- The clock covers sending BOARD through receiving the move, measured in
  microseconds. The engine receives `TIMEOUT_TURN` in ms with no match limit.
  The hard wall deadline adds `--grace-ms` (default 100) on every turn,
  including the first, which can load networks. `--timeout-ms` (default
  60000) limits START, ABOUT and fixed-node replies. ABOUT separates replies
  and catches extra moves outside the clock. `--memory-mb` defaults to 128 MiB.
- `--clock-ms B --inc-ms I` plays on a game clock instead (TEST-04). There `--grace-ms`
  defaults to 0 and a late move is a time loss, not a failure. See the
  [TEST-04 commands](TEST-04-game-clock-matches.md#run-and-replay).
- The checker applies Rapfi's rule-specific five and forbidden-point tests.
  A win takes precedence on the draw ply. A full board, no legal Black move
  or reaching `--draw-ply` (default 225, including opening stones) draws.
  No evaluation-based adjudication. The opening must end before the cap.
- Pair numbers start at 1. Order is ascending SHA-256 of the compact JSON
  array `[seed,id]` plus newline, without replacement. The candidate plays
  Black first on odd pairs, White first on even pairs. The reusable
  `match_game.play_opening_pair` returns both legs without applying an SPRT.
- The logistic score is `1/(1+10^(-Elo/400))`. H0 and H1 use `--elo0` and
  `--elo1` with H0 below H1. Before any pair the LLR is zero. Thereafter add
  0.1 to each bin for likelihood only. Compare log L(H1) minus log L(H0)
  with `log(beta/(1-alpha))` (at or below favors H0) and
  `log((1-beta)/alpha)` (at or above favors H1). The first eligible check
  is at `--min-pairs` (default 1). A crossing at the cap counts. Otherwise
  return `INCONCLUSIVE`. The nominal Elo error and LOS are descriptive only.

### Evidence and failures

Before launch, `book.json` and `plan.json` bind the input, schedule, settings
and SHA-256 digests. Preserve the exact checker executable for replay.
Archive the original engine inputs separately to repeat play. Keep the
evidence local under `build/` because it includes the selected book.

The runner appends two game records per resolved pair to `games.jsonl`.
Each record includes the opening moves, subsequent moves and replies,
elapsed times, result and any failure diagnostics. At most `workers - 1`
additional pairs finish in `late.jsonl`. A failed leg excludes both games
and halts scheduling. A late failure also sets `valid=false` while preserving
the frozen prefix. Worker exceptions leave `errors.jsonl` and no final report.

Replay needs only the run directory and the checker. It regenerates the
schedule, groups both logs by pair ID and candidate color, rejudges every
game, checks the clocks and recomputes the first stop before reading
`report.json`. It checks the digest of the records in scheduled order, so
line reordering within a log is harmless. Digests detect changed evidence
against the saved report. They do not authenticate the author of a run.

Exit 0 means structurally valid, including inconclusive or diagnostic runs.
Exit 1 means recorded game failures. Exit 2 indicates an input, execution
or evidence error. Use only a valid, independently replayed clock run for
a strength decision.

### Reproduce the three terminal decisions

This POSIX fixture runs the CLI and replays each match using scripted
Piskvork processes. It uses 1,000 nodes, draw ply 12, H0 = −200, H1 = +200,
α = β = 0.05, bounds ±2.944439, minimum 1 and maximum 4 pairs.

```sh
PYTHONPATH=scripts RAPFI_TESTS="$d/rapfi_tests" RAPFI_ENGINE="$d/pbrain-rapfi" \
    python3 tests/test_paired_match.py Evidence.test_main_scriptedGames_reproducesAllDecisions
```

| Scheduled outcomes | Stop | LLR | Decision |
|---|---:|---:|---|
| WW every pair | 3 | +3.759853 | H1 |
| LL every pair | 3 | −3.759853 | H0 |
| DD every pair | 4 | 0.000000 | INCONCLUSIVE |
