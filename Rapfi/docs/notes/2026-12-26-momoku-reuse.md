# Reusing Momoku in RapfiMNT

The eight tasks below use [mglyn/momoku at `ec762459`](https://github.com/mglyn/momoku/tree/ec762459468a8b76e6039a806317c781e4e791c3).
The full checkout is a sibling of this repository. From the Git root use
`../momoku`. From the engine directory `Rapfi/` use `../../momoku`.

```sh
cd "$(git rev-parse --show-toplevel)"
rev=ec762459468a8b76e6039a806317c781e4e791c3
git -C ../momoku rev-parse HEAD
git -C ../momoku show "${rev}:src/tt.cpp"
```

Use `git show` with the recorded revision to inspect a file even if the
checkout advances. Paths in the Momoku column are relative to that checkout.
Keep edits in Rapfi. The checkout supplies source and optional book inputs.
Rapfi builds, installed engines and unit tests should work without it.

## What to bring over

| Task | Momoku source | Rapfi integration |
|---|---|---|
| [TT-01](../instruction/TT-01-empty-entry.md) | `src/tt.cpp` occupancy and same-key checks | Retain `depth8` and the existing store policy. |
| [TEST-01](../instruction/TEST-01-opening-books.md) | `bench/openings/`, `scripts/momoku_tune.py`, `scripts/openings/build_books.py` | Read the books in place. Adapt validation and the Rapfi process driver. |
| [TEST-02](../instruction/TEST-02-paired-sprt.md) | `scripts/momoku_tune.py` and its Python tests | Copy the statistics and adapt pair scheduling and replay to the TEST-01 driver. |
| [SEARCH-21](../instruction/SEARCH-21-tt-threat-history.md) | `src/search.cpp` and `tests/search_tests.cpp` | Map the two history decisions to Rapfi plies and threat types. |
| [TT-02](../instruction/TT-02-atomic-entries.md) | `src/tt.cpp` atomic loads and stores | Keep Rapfi’s packed fields, bucket allocation and legacy dump contract. |
| [CMD-04](../instruction/CMD-04-complete-winning-pv.md) | `src/search.cpp` PV replay and `src/tt.cpp` read-only lookup | Extend a display copy after worker selection. |
| [EVAL-06](../instruction/EVAL-06-mix9svq-quad-batch.md) | `src/nnue/backends/backend_avx512.cpp` | If profiling supports it, port just the four-quadrant kernel. |
| [TUNE-01](../instruction/TUNE-01-spsa.md) | `cmd_spsa` in `scripts/momoku_tune.py` | Use the TEST-02 runner and local parameter definitions. |

## How to port a slice

1. Identify the smallest useful function and its tests. Record the source
   commit, path, symbols and Rapfi destination in the task results. Mark
   whether code was copied, adapted or used only as a behavioral reference.
2. Reproduce the relevant upstream behavior with a focused local test, then
   adapt the code to Rapfi. Check agreement on shared inputs and test each
   deliberate difference listed in the execution guide. Keep small fixtures
   with the tests. Use the external books for full validation.
3. Preserve original copyright, license and warranty notices on copied
   material, including tests. Mark modifications and their date. Momoku’s
   [source](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L1-L18)
   specifies `GPL-3.0-only`. Keep that restriction on imported code and
   preserve Rapfi’s own notices. For releases follow the
   [GPLv3 distribution terms](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/LICENSE)
   and provide the matching source and build scripts with binary downloads.
   Check the provenance and terms of third-party data separately before
   redistributing books or weights.
4. Record the local tests and [measurements](../process/measurement.md).
   Keep the baseline, port and any experimental policy changes separable
   so a difference can be traced to one change.
