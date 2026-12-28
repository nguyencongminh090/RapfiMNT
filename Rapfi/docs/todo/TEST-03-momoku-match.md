# TEST-03 — RapfiMNT against the Momoku engine, Standard

**Status:** done 2026-12-27, no difference shown

**Class:** C (measurement harness, no engine change)

[Execution guide](../instruction/TEST-03-momoku-match.md)

Asked for by the user on 2026-12-27: 100 games against Momoku, Standard rule, then NPS at 1 and 8 threads.

## Setup

- RapfiMNT: the working tree on `d0bb6a0` with its uncommitted engine changes (matches the PERF-12
  manifest), fresh AVX-512 VNNI PGO build. Built-in `BENCH` `13847260 / faff749a`.
  SHA-256 `4f7e01d4d73a7871abdd558f4f2517a12fbae5329bfc7959a507be556c57b0e0`.
- Momoku `ec762459`, Clang 21.1.8, AVX-512 VNNI, IPO on, no PGO.
  SHA-256 `5ec72aa4c15c71d0bdd417025d112fed7cbd8b751778d8167bfa94e0c6ddc48e`.
- Both use `mix9svqstandard_bs15.bin.lz4`. Intel i7-1165G7 laptop (4 cores, 8 threads).
- Match: 50 color-swapped pairs of `ltc_standard`, seed 100, fixed length, 1000 ms per turn,
  5000 ms grace, 1 thread, `MAX_MEMORY` 128 MiB, draw ply 225, 4 workers.

## Result · match

| Games | RapfiMNT W/D/L | Pentanomial | Elo (RapfiMNT) | 95% interval |
|---:|---:|---|---:|---:|
| 100 | 20/55/25 | 1, 17, 18, 14, 0 | −17.4 | −57.7 to +22.9 |

- No failed games. `paired_match.py replay` agreed with the report.
- Mean time per move: 876 ms RapfiMNT (max 1122), 886 ms Momoku (max 974).
- The interval holds 0, so neither side is shown stronger. 100 games cannot show a gap under about 40 Elo.

## Result · speed

Median over the first 8 `ltc_standard` openings, 1000 ms each, 128 MiB table, after the match.

| Threads | RapfiMNT kN/s (range) | Momoku kN/s (range) | Ratio |
|---:|---:|---:|---:|
| 1 | 455 (401–563) | 397 (338–462) | 1.15 |
| 8 | 1974 (1748–2492) | 1727 (1521–1835) | 1.14 |

Both scale 4.3 times from 1 to 8 threads. The engines may count nodes differently, so the ratio is not a
pure speed comparison. Two earlier 1-thread runs gave 430 and 400, then 416 and 375, so single
sessions move by about 10%.

## Limits

- RapfiMNT had PGO and Momoku did not.
- In the match Momoku's table was about 86 MiB, because it takes its own state out of `MAX_MEMORY`.
  Rapfi's was 128 MiB.
- Shared desktop, not an idle machine: Firefox content processes were active during the speed run, and
  one of them had started during the match.
- Each speed search ran 1 s with a 3 s pause. This laptop loses about 33% NPS after 10 to 25 s
  ([measurement](../process/measurement.md) section 3), so sustained 8-thread speed, and speed during
  the 4-worker match, are probably lower than the table.
- Not tested: Freestyle, Renju, more threads or longer clocks in play.

Evidence in `build/momoku100/`: `match/`, `match.log`, `nps-1-8.log` (the speed table) and
`nps-raw.json` (the first 1-thread run, 430 and 400).
