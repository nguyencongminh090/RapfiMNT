# RapfiMNT against Momoku on a 60 s clock, with and without the experiments · 2026-12-29/30

**Keep the defaults unchanged.** Three 50-game Standard matches used the same
25 openings with colors reversed. A scored 48%, B 41% and C 46%. None
established a strength difference from Momoku. C moved spending earlier
and ran four games concurrently. A and B ran one at a time.

| Run | Change from A | W/D/L | Score | Games in parallel |
|---|---|---:|---:|---:|
| A | Local baseline | 10/28/12 | 48% | 1 |
| B | Compact candidates and both history switches | 8/25/17 | 41% | 1 |
| C | SEARCH-30 opening clock alone | 5/36/9 | 46% | 4 |

[Next task](#next-task) · [SEARCH-30 match](#c--search-30-against-momoku-2026-12-30) · [First differing moves](2026-12-30-search30-divergences.jsonl)

## Runs A and B

Tasks: [SEARCH-21](../todo/SEARCH-21-tt-threat-history.md),
[SEARCH-25](../todo/SEARCH-25-game-clock.md),
[SEARCH-26](../todo/SEARCH-26-adaptive-candidates.md). Runner:
[TEST-04](../todo/TEST-04-game-clock-matches.md), `scripts/momoku_match.sh`.

### Setup

- RapfiMNT: PGO `x64-clang-AVX512VNNI` of HEAD `1d9f311` plus the uncommitted tree of 2026-12-29
  19:2x, SHA-256 `998047a7266b7d2466d285f2ae96c439c893f792f35434b8edf0632791b1e501`. Before the
  match: `BENCH` `13849671 / b3f429d2` and `3678521 / 6c2f3346`, goldens ran, CTest 10/10.
- Momoku `ec762459468a8b76e6039a806317c781e4e791c3`, binary from `build/momoku100-60s`.
- Standard 15x15, `ltc_standard` book, 25 color pairs, seed 100, 60+0, grace 0, 1 thread,
  128 MB, 1 game at a time, draw at ply 225. The same openings in both matches.
- The machine ran no other build, benchmark or match.

```sh
NET_DIR=<config dir> RAPFI=<binary> MOMOKU_BIN=build/momoku100-60s/momoku.bin \
    scripts/momoku_match.sh --rule standard --clock-ms 60000 <new-dir> 25 100
```

| Run | Config | Config SHA-256 | Output |
|---|---|---|---|
| A, local config | `build/yixin-net/config.toml` | `d7ae8dc7e6c88dce93c87c151db1ec8030c8c94f28e2bab6a303f1ce0aa7325e` | `build/momoku50-1229` |
| B, all switches | `build/momoku50-exp-net/config.toml` | `9f3906d083cff7d977497869d9052f95766d42f62b73da80ce84b83fa7e465f2` | `build/momoku50-exp` |

Both runs had `budgeted_policy_cache`, `charge_setup`, `one_pass_block`, `increment_plan`,
`half_ply`, `multi_thread_clock` and `turn_time_reserved = 60`. B added `compact_candidates`,
`tt_attack_history` and `strong_cutoff_bonus`; the network `BENCH` hash moved from `6c2f3346` to
`ad045fb4`. With 1 thread `multi_thread_clock` does nothing, and without an increment `half_ply`
does nothing. SPSA parameter sets (`AB_TUNING`) were not included.

### Results

| RapfiMNT | A, local config | B, all switches |
|---|---|---|
| Wins / draws / losses | 10 / 28 / 12 | 8 / 25 / 17 |
| As Black | 3 / 16 / 6 | 4 / 13 / 8 |
| As White | 7 / 12 / 6 | 4 / 12 / 9 |
| Score | 48% | 41% |
| Elo against Momoku, 95% | -13.9 ± 54.7 | -63.2 ± 69.6 |
| Pentanomial | 1, 6, 12, 6, 0 | 3, 8, 10, 3, 1 |
| SPRT 0 against +10 | inconclusive | inconclusive |
| Time losses, failures, excluded pairs | 0 | 0 |
| Replay | identical | identical |
| Mean / max move time | 662 / 8196 ms | 701 / 8515 ms |
| Lowest balance sent | 1477 ms | 1041 ms |

`games.jsonl` SHA-256: A `d2b4729e1d97f51092411c542f6cb52f07ad42ea7df7745abad8a6a3984a66dd`,
B `e700cfbd3e669776290dac15fec63a5d4458ca8053cee1c15f0327085a00f6e7`.

Game by game, 49 games matched on the first four moves and RapfiMNT's color: B did better in 8,
worse in 15 and the same in 26. A sign test gives p of about 0.21. The test ignores that games come
in pairs, and clocked games are not reproducible.

### Decision and limits

- No default changes. `compact_candidates`, `tt_attack_history` and `strong_cutoff_bonus` stay off.
- Three switches changed together, so no effect can be assigned to one of them.
- 50 games resolve only large differences. Both runs are against Momoku, not A against B directly.
- `compact_candidates` with `budgeted_policy_cache` played 50 games without a failure. That is not a
  correctness check.
- One thread, Standard, no increment. Nothing here measures SEARCH-28.
- A repeat of A with seed 101 was stopped by the user after 2 games and is not counted.
- `build/` is not tracked. Cleaning it removes the full game logs. The paired summaries and A/C positions below are tracked separately.

A useful next step is a direct RapfiMNT match, switch on against off, one switch at a time, with a
few hundred games each.

## Follow-up · Match by complete opening and color

The two local logs matched the SHA-256 values above. All **50** games match on
`opening_id`, RapfiMNT color and every book move. The four-move key included
the first engine reply for a three-ply book. The [paired rows](2026-12-30-clock60-pairs.csv)
preserve the scores and clock samples even if the build directory is cleaned.

B improved in 9 games, tied in 26 and declined in 15. Black lost half a point
in aggregate and White lost three points. Summing both colors before comparing
leaves 6 better openings, 8 tied and 11 worse.

| B minus A in points per opening | −1 | −0.5 | 0 | +0.5 | +1.5 |
|---|---:|---:|---:|---:|---:|
| Openings | 4 | 7 | 8 | 5 | 1 |

Under exchangeability of A and B within each opening, 33.23% of the 131,072
ways to flip the signs of the 17 nonzero differences give an absolute total
of at least 3.5 points. This is an exploratory two-sided test. The matches
ran in separate blocks, so machine conditions could also differ.

### Where the search time went

Each sample uses the balance immediately after each engine's own nth reply,
counted from the actual end of the book. All games reached 20 replies per side.
The gap is the median of within-game differences in seconds.

| Replies per side | A minus Momoku | Games with A ahead on time | B minus Momoku | Games with B ahead on time |
|---|---:|---:|---:|---:|
| 5 | 5.47 | 42/50 | 3.71 | 41/50 |
| 10 | 6.71 | 39/50 | 3.35 | 36/50 |
| 20 | 5.62 | 40/50 | 5.38 | 35/50 |

RapfiMNT spent less early in both runs. The difference narrowed in B even
as its score fell. In A, RapfiMNT's median balance after ten replies was
31.74 s in losses and 36.45 s in wins. Difficult positions may themselves
consume more time. Spending earlier is a hypothesis to test independently,
and preserving time for later tactical decisions may be valuable.

[SEARCH-30](../todo/SEARCH-30-opening-clock.md) isolates the opening budget
with all three B switches off. No installed config or default changed.

## C · SEARCH-30 against Momoku, 2026-12-30

**23/50 points (46%), 5 wins, 36 draws, 9 losses.** The opening clock shifted
time earlier. This run provides no evidence of a strength gain.

Run C used A's exact config with only `opening_clock = true` added under
`[search.timectl]`. The [SEARCH-30 pilot](../todo/SEARCH-30-opening-clock.md)
PGO build and rebuilt checker were used. Momoku, model digests, book, seed,
25 opening pairs, time settings, memory and threads per engine matched A.
Four games ran concurrently on four physical cores, versus one in A.
Elapsed time was 26 min 55 s. The last pair ran alone for part of the match.

| RapfiMNT | A | C |
|---|---:|---:|
| Black W/D/L | 3/16/6 | 2/20/3 |
| White W/D/L | 7/12/6 | 3/16/6 |
| Score | 48% | 46% |
| Elo vs Momoku, 95% | −13.9 ± 54.7 | −27.9 ± 42.1 |
| Lowest balance sent, ms | 1477 | 1230 |
| Mean / max move, ms | 662 / 8196 | 616 / 8291 |

All 50 games loaded the Standard model on both sides. No time losses,
failures, late games or excluded pairs. Replay reproduced the report.
Pentanomial [0, 7, 15, 3, 0]. SPRT 0 vs +10 inconclusive.

[All 50 matched rows](2026-12-30-search30-momoku.csv) agree on complete
book moves and color. After 5, 10 and 20 replies, RapfiMNT had a median
4.26, 4.23 and 2.93 seconds less on its clock in C than in A, respectively
(within-game differences). The final median balance fell from 4.06 to 2.75 s.
Black gained one point overall. White lost two points.

C improved in 7 opening pairs, tied 9 and declined in 9. The two-sided
sign-flip test on pair totals gives p = 0.834 under exchangeability.
The different concurrency levels limit this comparison. More draws and
fewer decisive games could reflect changes in work per second for either
engine. Keep the option experimental. A direct on/off comparison at matched
concurrency would isolate the effect better.

```sh
NET_DIR=build/momoku50-search30-net \
RAPFI=build/clock30/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi \
MOMOKU_BIN=build/momoku100-60s/momoku.bin \
scripts/momoku_match.sh --rule standard --workers 4 --clock-ms 60000 <new-dir> 25 100
```

Local output `build/momoku50-search30`. Config SHA-256
`f43a0c2f86271af5a05958aa19cee97364681c330bcdf9c1626cced361569456`.
Games SHA-256
`e3c883246cfc486af3b8a89171fdf32b7e18dfbf5f0573f0b83588d9bfd357d4`.

## Next task

**Run [TEST-05](../instruction/TEST-05-momoku-replay.md#standard-clock60-pilot)
on the first differing moves.** The final score hides changes in both
directions. Seven A wins became draws and seven A losses became draws.
Of the 22 games with a different outcome, Momoku changed its move first
in 10. Those 10 games cannot show how Rapfi would choose between two
moves on the same board at that point.

| A result, Rapfi perspective | C win | C draw | C loss |
|---|---:|---:|---:|
| Win | 2 | 7 | 1 |
| Draw | 2 | 22 | 4 |
| Loss | 1 | 7 | 4 |

The [50 positions](2026-12-30-search30-divergences.jsonl) store the longest
identical move prefix for each opening ID and Rapfi color. Each history
starts with Black, uses zero-based coordinates and ends before the two
alternatives. `ply_before` counts stones already played. `actor` names
the engine choosing the next move. W/D/L always describe Rapfi.

Rapfi diverged first on 31 boards, including 12 with changed results and
19 with unchanged results. Keep both groups. Momoku diverged first on the
other 19 boards. Only three divergences occurred on the first reply after
the book, one by Rapfi and two by Momoku.

- **0730, Rapfi White.** On the same three-stone board A played (4,4)
  and lost. C played (4,5) and won. The [cold pilot](../todo/SEARCH-30-opening-clock.md)
  produced the opposite ordering of moves with the switch off and on.
  This is a useful check for sensitivity to search depth.
- **0818, Rapfi Black.** A won and C lost. Momoku chose (9,9) versus
  (9,10) after 15 stones. Keep this as a check on mover attribution.
- **0768, 0878, 0887 and 0701.** Rapfi changed its move first and lost
  both games in each case. Check whether a stronger alternative appears
  at higher fixed work. The first difference need not be the losing move.

Use these positions for diagnosis only. Reserve fresh openings for strength
tests. For a decision specifically about enabling SEARCH-30, the relevant
experiment remains a direct on/off match at identical concurrency.
