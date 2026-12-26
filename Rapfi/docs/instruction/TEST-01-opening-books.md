# TEST-01 — Execution guide

[Task](../todo/TEST-01-opening-books.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Extract the reusable helpers

- Start with [`load_match_openings_from_data`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L3051-L3093)
  and [`d4_canonical_key`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L502-L525).
  Keep the colored-board transform. Add size and rule to the lookup
  key and confirm legality with Rapfi. Adapt the [book fixtures](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/test_momoku_tune.py#L155-L207)
  to check the same IDs and canonical positions.
- Extract the [`Rapfi` driver](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/openings/build_books.py#L131-L211)
  into a small shared Python module in `Rapfi/scripts/`. Keep the board
  owner mapping, process I/O and error handling. Let TEST-02 set its own
  clocks, memory and reset policy. Keep the builder’s node-only settings
  and missing-score fallback out of the shared driver.

## Input inventory

Use a local checkout of the [books](https://github.com/mglyn/momoku/tree/ec762459468a8b76e6039a806317c781e4e791c3/bench/openings)
and compare the [builder’s evaluation parser](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/openings/build_books.py#L200-L211).
Check `momoku-opening-book-v2`, board size, rule and coordinate system.
Each pair below has 2,048 screening and 1,024 validation records. Compare
`count` with the length of `openings`. Preserve IDs within their source file.

| Family | `INFO RULE` | STC file | LTC file |
|---|---|---|---|
| Freestyle | 0 | `stc_tune_256.json` | `ltc_validate_256.json` |
| Standard | 1 | `stc_standard_256.json` | `ltc_standard_256.json` |
| Renju | 4 | `stc_renju_256.json` | `ltc_renju_256.json` |
| UHO Freestyle | 0 | `stc_uho_freestyle.json` | `ltc_uho_freestyle.json` |
| UHO Renju | 4 | `stc_uho_renju.json` | `ltc_uho_renju.json` |

## Validate the conversion

1. Read zero-based `x,y` moves in sequence. Check turn order, bounds,
   repeated cells, moves after game end and Renju forbidden moves with
   Rapfi’s rule logic. Preserve the source sequence for replay.
2. For duplicate detection, canonicalize colored occupancy and side to move
   across the eight rotations and reflections of the square. Include rule
   and size. Compare across families and splits within each rule. Reordering
   stones of the same color must not bypass this check.
3. Use private config copies with `coord_conversion_mode = "none"` and
   `message_mode = "brief"` for external score checks. Test both colors.
   An unrecognized `ev` field in `ucilike` output previously became a
   spurious extreme score in the external checker. Treat an unreadable
   score as an error. Handle explicit mate separately from numeric scores.
4. Publish counts and digests with the import command. Make the requested
   split explicit in every schedule. For the held-out books, limit preflight
   to format, legality and overlap checks. Select no openings by LTC score.

## Reproduce the import

Run from `Rapfi/` with Python 3.10+ and a native build configured with
`BUILD_TESTS=ON`. The CTest fixtures use a temporary classical config and
require neither Momoku nor network weights.

```sh
d=build/x64-clang-AVX512VNNI-tests
cmake --build "$d" --target rapfi rapfi_tests
ctest --test-dir "$d" -R opening_books --output-on-failure
python3 scripts/opening_books.py --source ../../momoku/bench/openings \
    --checker "$d/rapfi_tests" --family freestyle --split stc
```

Each invocation compares all ten files with the pinned Git blobs, replays
every opening and writes `build/openings/manifest.json` plus the selected
`build/openings/<split>_<family>.json` in source order. The CLI exits nonzero
on rejections. A mismatched source or invalid book header aborts the import.
See the [recorded counts and SHA-256 values](../todo/TEST-01-opening-books.md#results).

Choose `freestyle`, `standard`, `renju`, `uho_freestyle` or `uho_renju`.
Use only the selected `stc` schedule for screening and tuning. Reserve
`ltc` for validation. No source evaluations are exported. Each schedule
entry includes the original file and ID, family, split, rule and ordered
zero-based integer coordinate pairs. Use the file and ID together as identity.

For match tools, use `with Rapfi(exe, config, rule) as engine` from
`scripts/piskvork.py`. Supply paths as `Path` objects. The config directory
serves as the working directory for relative network paths. Set clocks,
threads, memory and resets via `engine.send`. Call `engine.search(moves, timeout)`
with a timeout in seconds for the move and raw replies. Validate the move
before playing it. For scored samples call `parse_score(lines, len(moves))`.
A missing or unreadable evaluation raises `ValueError`. A mate has a winner
sign (+1 for Black) and a distance in plies when known.
