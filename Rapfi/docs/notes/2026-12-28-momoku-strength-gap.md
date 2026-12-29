# Where does the strength gap to Momoku come from? Freestyle, first exploration

2026-12-28. Follow-up of the [TEST-04 results](2026-12-28-test04-game-clock-results.md). No engine change.
Same binaries as TEST-04 (RapfiMNT `2afab789...`, Momoku `5ec72aa4...`), 1 thread, 128 MiB, `ltc_freestyle`.
Runs, plan and scripts are in `build/gap01/`, which git does not track.

## Short answer

- With **equal fixed time per move** no gap was shown: 0 Elo [−43, +43].
- On the **10+0.1 game clock** RapfiMNT is behind: −61 Elo [−93, −31] over both runs, −40 [−83, +2] in the
  new run alone.
- So the clock use is the main suspect, but this is **not proven**. Spending more time early did not help.
- Next hypothesis: RapfiMNT cannot spend much more on a hard move, because its per-iteration limit is low.

## Matches

70 color-swapped pairs each, all valid, no time loss or failure, replays identical. Elo from RapfiMNT's side.

| Run | Condition | W/D/L | Elo, 95% | Mean per move, RapfiMNT / Momoku |
|---|---|---|---|---|
| TEST-04, seed 20261228 | 10+0.1, stopped early after interim looks | 23/61/56 | −83 [−130, −40] | 179 / 209 ms |
| `e1`, seed 20261228 | 200 ms per turn, `turn_time_reserved = 10` | 44/52/44 | 0 [−43, +43] | 176 / 171 ms |
| `e2-space21`, seed 20261229 | 10+0.1, installed config | 33/58/49 | −40 [−83, +2] | 184 / 218 ms |
| `e2-space11`, seed 20261229 | 10+0.1, `match_space = 11` | 25/64/51 | −65 [−106, −26] | 188 / 214 ms |

- `e1` against TEST-04 on the same openings: +0.118 score, p = 0.015. TEST-04 stopped early, so this is too optimistic.
- `e1` against the unbiased `e2-space21`: +0.057 score, p = 0.20. Not shown.
- `e2-space11` against `e2-space21`, the declared test: −0.036 score, 95% [−0.117, +0.045], p = 0.39. No gain shown.

The two E2 runs were played side by side with 500 ms grace. Actual time was charged. Other sessions loaded the machine (load 8 to 12).

## Time use on the clock

| | First ten own moves | Own moves 1–20 that took over twice the median for that move number |
|---|---:|---:|
| RapfiMNT, installed (`e2-space21`) | 4.8 s | 16.3% |
| RapfiMNT, `match_space = 11` | 6.0 s | 5.8% |
| Momoku (`e2-space21`) | 6.8 s | 14.0% |

`match_space = 11` spent more, but more evenly. Longest moves relative to the median (99th percentile): 3.4
times installed, 2.3 times with 11, 4.6 times for Momoku.

The formula explains this. In [`TimeControl::checkStop`](../../search/timecontrol.cpp) no iteration starts after
`maximum() / (1.25 + 0.02 × depth^1.4)`, with a maximum of balance / 7 − 30 ms. At a 10 s balance that is 543 ms at depth
20, whatever `match_space` says. Momoku has no such depth limit: its soft limit can rise to about four times the target.
RapfiMNT also ignores the increment ([SEARCH-25](../todo/SEARCH-25-game-clock.md)).

## Not shown

- That the per-iteration limit costs Elo. It was read from the code and fits the time data, but was not tested in a match.
- That the searches are equally strong. ±43 Elo leaves room for a real difference.
- Other rules, clocks and thread counts. The engines also differ in PGO and table size, both in RapfiMNT's favour.
