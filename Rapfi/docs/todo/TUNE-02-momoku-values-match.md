# TUNE-02 — Momoku policy values against the TUNE-01 candidate

**Status:** done 2026-12-27, inconclusive

**Class:** B (search parameter experiment, no code change)

Asked for by the user after [TUNE-01](TUNE-01-spsa.md). Both sides run the same `AB_TUNING` engine.
Shipping defaults stay unchanged whatever the result.

| Parameter (Freestyle) | Default | Base: TUNE-01 candidate | Candidate: Momoku values |
|---|---:|---:|---:|
| `policy_reduction_scale` | 360 | 290 | 252 |
| `policy_reduction_bias` | 253 | 296 | 342 |
| `policy_prune_bias` | 372 | 375 | 372 |
| `policy_prune_scale` | 48 | 60 | 48 |

Momoku values are the defaults of `ec762459` (`src/search_params.h`, `src/search.cpp`) in Rapfi units.
The bias is 4.86 − 1.44 = 3.42. The prune slope is 24 per half-ply, so 48 per ply. Only these four numbers
are taken. Momoku's 2D slope, growing cap, node-type terms and the 8-ply pruning limit are not ported,
so this does not test Momoku's own formula.

## Protocol frozen before play · 2026-12-27

- mix9svq, 1 thread, 150 ms per turn, 5000 ms grace, 128 MiB, draw ply 225, 4 workers, seed 41001.
- Openings: `ltc_freestyle` without the 372 openings played in TUNE-01 (652 left).
- TEST-02 SPRT, H0 = −12.5, H1 = +12.5 Elo for the Momoku values, α = β = .05, 32 to 600 pairs, at most
  about 95 minutes. H1 favors Momoku, H0 favors the TUNE-01 candidate. No crossing is inconclusive.
- The window is symmetric because there is no prior reason to favor a side. If the two are equal, a
  crossing can still happen by chance, to either side.
- One failed leg voids the run. No protocol change after the first game.
- Engine SHA-256 `c13524b7fe3aacf695d4481ed03daf44a22566473e6bcaf3c95dc6d28d04ee98`. Evidence: `build/tune02/`.

## Result · 2026-12-27

**INCONCLUSIVE.** All 600 pairs were played and neither bound was crossed.

| Pairs | W/D/L (Momoku values) | Pentanomial | Elo (Momoku values) | LLR (bounds ±2.944) |
|---:|---:|---|---:|---:|
| 600 | 369/473/358 | 51, 136, 225, 127, 61 | +3.2 ± 15.1 | +1.338 |

- The 95% interval is about −12 to +18 Elo. No difference was shown, and equality was not proven: a gap
  of several Elo in either direction is still possible.
- No failed legs. `paired_match.py replay` returned the same numbers and status.
- Cost: 91.5 minutes (03:03:42 to 04:35:10), 4 workers.
- Not tested: the Momoku values against the shipping defaults, Standard, Renju, classical evaluation,
  more threads, longer clocks, PGO.
- The TUNE-01 candidate stays the reference for a later confirmation, because it is the set that was
  tested against the defaults. Shipping defaults are unchanged.
