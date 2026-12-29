# CMD-05 — Execution guide

[Task](../todo/CMD-05-input-errors.md) · [Evidence](../notes/2026-12-28-momoku-upstream-review.md)

## Reproduce before editing

`$ENGINE` and the working directory come from the setup block of the review note.

```sh
printf 'START 15\nINFO TIMEOUT_TURN abc\nABOUT\nEND\n' | timeout 2 "$ENGINE" | tail -3   # floods until the timeout
printf 'START 15\nINFO FOO BEGIN\nABOUT\nEND\n' | timeout 5 "$ENGINE"               # plays 7,7
```

Always use `timeout`. The first command never ends.

## Direct code reuse

Direct copying of code and tests from either project is allowed. These are useful starting points.

- Upstream Rapfi [`faa9c14`](https://github.com/dotb1ue/rapfi/commit/faa9c147e22cfcd8384eed634d740a981c174c1d)
  adds the `PONDER` alias. [`17e9e7d`](https://github.com/dotb1ue/rapfi/commit/17e9e7d9c1b54cfe76a285814882c81329cc60b7)
  reads clock values from a single line in `Rapfi/command/gomocup.cpp`. Its `readClockValue`
  maps invalid input to zero. CMD-05 must preserve the previous setting on rejection.
  Increment budgeting belongs to SEARCH-25.
- Momoku [`src/protocol/piskvork.cpp` at `58bb61d`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/protocol/piskvork.cpp)
  provides `trim_sv`, `parse_int`, `parse_xy` and `PiskvorkSession::handle_info`. Keep local
  coordinate conversion, pass handling and diagnostics. Momoku's `parse_xy` rejects negative
  coordinates and requires exactly one comma.

Follow the [reuse guide](../notes/2026-12-26-momoku-reuse.md#how-to-port-a-slice).
Preserve copyright, licence and warranty notices. Mark modifications and their date.
The cited Rapfi code is GPL-3.0-or-later. Keep Momoku imports GPL-3.0-only and preserve
Rapfi's existing notices. List each imported helper and its dedicated test before coding.

## Approach

1. Keep `END`, `STOP`, `YXSTOP` and CMD-01's busy-line discard ahead of normal dispatch. Bound
   arguments of single-line handlers to their physical line, including an empty `INFO`. Avoid
   skipping whitespace past a newline. Preserve the multi-line parsers' ownership of their streams.
2. Parse into initialized temporaries. Check extraction, ranges, separators and trailing input
   before applying an option, resizing memory, restarting, undoing, converting coordinates or
   starting a search. Keep `FOLDER` and path values intact. Preserve `MAX_NODE`'s two unlimited
   forms, `TIME_LEFT`'s sentinel and valid pass syntax. Make the new rejection of invalid `RULE`
   explicit since the current default branch resets the board to Freestyle.
3. Route `Tuning::TuneMap::tryReadOption` through the same bounded input. Inspect the registered
   reader before updating a tuned value. Keep one owner of each error. A final guard in `runProtocol`
   can recover a remaining failed stream, but it cannot restore consumed input or changes to state.
   Exit on EOF or a broken stream without retrying forever.
4. Scope coordinate parsing to the caller. [`parseLegalCoord`](../../command/dbcommand.cpp)
   also parses prefixes in `BOARD` and database input. Requiring every shared call to end after
   `x,y` would break valid `x,y,player` records. Keep `BOARD`, `YXBOARD`, `YXBLOCK`, `YXANALZ`,
   swap and database framing. Add the `PONDER` alias with the existing `PONDERING` semantics.
5. Handle an unknown command or a missing board without reinterpreting leftover arguments.
   Preserve the GUI's diagnostic policy. `readPathFromInput` currently uses `std::ws`, which
   can borrow the next command as a path. Give it a bounded line for single-line callers and
   preserve the intentional empty path for `RELOADCONFIG`. Validate `balance` before clearing
   its whitelist. Enumerate any affected wrapper tests before changing those functions.

   **Deviation, 2026-12-28:** only `RELOADCONFIG`, `LOADMODEL` and `EXPORTMODEL` got the bounded line.
   Yixin-Board sends the other paths on the next line, see the
   [compatibility decision](../todo/CMD-05-input-errors.md#compatibility-decision-a-path-on-the-next-line).

## Test harness

Use fresh protocol state and restore both streams. The existing `runProtocolOn` loops until
termination and hangs on the old bug. Bound calls in failing tests and wait for worker teardown.
Check malformed `YXNBEST q` and `TURN 3,` for **no search**, as well as subsequent input.
The Python driver treats `ERROR` and `UNKNOWN` as failure. Keep valid options quiet.
