# SEARCH-20 — Port four upstream alpha-beta changes

**Status:** done 2026-12-26

**Class:** B (changes alpha-beta search; `BENCH` moves on purpose)

**Source:** upstream `ab6146b`, `74e720d`, `844c07f`, `27bdc56`. The fifth, `dcf1507`, is
[SEARCH-19](SEARCH-19-four-three-futility-guard.md).

## Decision note

| Commit | What | Upstream Elo, 1 thread, NNUE, 10+0.1 (F15 / F20 / S15 / R15) |
|---|---|---|
| `ab6146b` | reverse futility returns the eval minus the margin | +5.7 / +9.6 / +2.9 / +6.5 |
| `74e720d` | non-PV stand pat without a TT value returns the midpoint to beta | +1.5 / +9.9 / +2.6 / +3.6 |
| `844c07f` | a VCF block that is a four gets its forced reply before stand pat | +1.4 / +0.8 / +6.8 / +2.5 |
| `27bdc56` | two-ply continuation history in move ordering | +6.3 / +11.4 / +1.2 / +8.6 |

Values from the FishTest site and the commit messages. At 60+0.6 `27bdc56` alone was between 0 and
+1.3 (stopped early); with `dcf1507` it was +6.2 to +10.1. The first two together at 60+0.6: F15 +0.2,
F20 +13.9, S15 +3.1, R15 +4.1.

- **Expected:** a small gain; the continuation tables cost speed and about 1.8 MiB per thread.
- **How measured here:** new `BENCH` values, speed on an idle machine, then timed self-play. Fixed
  nodes would hide the cost of the tables.

## Differences from upstream

- `ab6146b`: `!oppo4` (SEARCH-01) and `trustsFutility` (SEARCH-19) stay.
- `844c07f`: no recursion when the side that must reply is the VCN attacker at VC4 or higher. A
  forced block that is not a four is a proven loss there; upstream's rule hands the move to the
  defender, whose stand pat turns the loss into an eval.
- `27bdc56`: `generateClassicalMain` (PERF-06) scores history itself, so it reads the rows too.

## Function → test-case list

`tests/vcn_tests.cpp`:

- `vcnSearch_vc4_counterFourInsideVcf_attackerLoses` (fails without the VCN exception)
- `vcfDefend_blockGivesCounterCheck_forcedReplyResolvedAtDepthOne` (fails without the forced reply)

`tests/movesort_tests.cpp`:

- `continuationRows_afterUpdate_splitByEachOfTheLastTwoMoves`
- `orderingBonus_withContinuation_addsBothRowsWithTheHistoryWeight`
- `continuationRows_passOrMissingMove_staysZero`
- `mainHistoryClear_afterUpdate_resetsContinuationRows`
- the two PERF-06 reference tests now fill the continuation rows as well

**No dedicated test:** the returned values of `ab6146b` and `74e720d`, and in `844c07f` the scan for
an older winning point, the Renju `maxMoves` draw and a stop during a forced reply.

## Results (2026-12-26)

With CMD-03 and SEARCH-19 in the same tree:

- 418/418 tests with asserts live. A `FORCE_ASSERTION` build of these four ports ran both `BENCH`es.
- New `BENCH`: built-in `13847260 / faff749a`, network `3640842 / d0c6a886`. The 8 MCTS and VCN goldens
  are unchanged. Node counts moved up and down with each port, so they say nothing about strength.
- `vcn_measure.sh` at depth 8: every win and loss verdict is unchanged; three non-mate VC2 values move.

### Speed cost of the continuation tables

Both sides search the same tree (same `BENCH` hash): one build has no tables, the other updates and reads
them but multiplies the result by a run-time zero. Idle machine, no PGO, interleaved pairs, user cycles:

| `BENCH` | Pairs | Instructions | Cycles (range) |
|---|---|---|---|
| network | 4 | +2.35 % | +1.3 % (+1.2 to +2.3) |
| classical | 3 | +9.08 % | +5.6 % (+5.5 to +6.4) |

An earlier reading of -34 % classical NPS compared two different trees on a busy machine. It is wrong.

### Self-play, SEARCH-19 and SEARCH-20 together

Against `d4a1bc3` (CMD-03 only). Standard 15x15, 1 thread, 0.25 s per move, 256 MB, clang AVX512VNNI
without PGO, 4 games at a time, no time forfeit.

- 658 games: 302 wins, 273 losses, 83 draws, **+14.3 Elo, nominal 95 % [+2.3, +26.3]** (328 full pairs).
- **Stopped early** by the user; 1,298 games were planned and the score was read three times on the way
  (+21, +14, +16). The real uncertainty is larger than the nominal interval.
- The package looks positive; the size of the gain is not established, nor which port it comes from.
- **Not tested:** Freestyle, Renju, 20x20, longer time per move, more threads, the classical evaluator.
