# SEARCH-30 · Standard opening time

Class B. Test an opt-in increase in the soft search budget on single-worker
Standard 15×15 game clocks with no increment. Taper from 30% to zero by
ply 40 and stop boosting below half the starting bank. Preserve the existing
hard cap. Compare fixed-work identity and timed searches on recorded openings.
Require paired strength evidence before changing defaults.

| Function | Cases |
|---|---|
| readSearch | readSearch_openingClock_defaultsOff |
| boostOpening | boostOpening_earlyAndLate_tapersWithinCap |
| searchMain | searchMain_openingClock_onlyEligibleTurns |

## Pilot · 2026-12-30

[Protocol and reproduction](../instruction/SEARCH-30-opening-clock.md) ·
[Match analysis](../notes/2026-12-30-momoku-clock60-switches.md#follow-up--match-by-complete-opening-and-color) ·
[Per-opening measurements](../notes/2026-12-30-search30-openings.csv)

Keep off. The extra iteration changed one decision, which reverted at greater
depth. No evidence of a strength gain. The default-off switch allows direct
comparisons without rebuilding.

The PGO binary at `build/clock30/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi`
had SHA-256 `1e774b74212b2822302454c600f9c4f6a409e07b7a243e7963f581e8a689d24e`.
The comparison against the original match binary passed all ten fixed-work
checks with the option off, including classical 13849671 / b3f429d2 and
network 3678521 / 6c2f3346. CTest 10/10, C++ 879/879, assert sentinel 134.

On eight fresh 60+0 opening searches per arm, the soft budget rose from
2857 ms to 3521–3649 ms. Every hard limit stayed at 8511 ms. Four searches
finished one ply deeper. Four had identical node counts. Total elapsed time
rose from 15.090 to 20.655 s and total nodes from 5,412,384 to 7,208,595.

Opening 0730 accounted for 4.640 s of the extra 5.565 s. A separate search
with config A, the same unflipped board, one thread, 128 MiB, no time limit
and MAX_NODE 6000000 chose (4,5) at depth 21, (4,4) at 22 and (4,5) at
23–25. In the original matches White lost with (4,4) in A and drew with
(4,5) in B. Neither a single game nor a deeper PV establishes the best move.

The diagnostic only tests opening searches. It does not measure full-game
clock pressure, late mistakes or Elo. A paired strength test remains open.

## Momoku follow-up · 2026-12-30

[50 games at 60+0](../notes/2026-12-30-momoku-clock60-switches.md#c--search-30-against-momoku-2026-12-30)
with four concurrent games scored 5/36/9. No clock losses. The historical
control ran serially. A direct paired on/off test remains open.

**Decision.** Leave `opening_clock` off by default. C spent 4.23 s more
through ten replies (median within games matched by opening and color).
The comparison cannot isolate the strength effect because concurrency changed.
[TEST-05](../instruction/TEST-05-momoku-replay.md#standard-clock60-pilot)
can now replay the shared positions before tuning search parameters.
