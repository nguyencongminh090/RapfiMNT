# TUNE-05 — Standard policy SPSA from a chosen start point

**Status:** done 2026-12-27, candidate not favored

**Class:** C (tuner option) and B (search parameter experiment)

Asked for by the user on 2026-12-27 after [TUNE-03](TUNE-03-standard-spsa.md) and
[TUNE-04](TUNE-04-momoku-standard-match.md): tune the four Standard policy parameters again on
Momoku's openings, from a better start point chosen by an Opus agent.

TUNE-03 already tuned on Momoku's `stc_standard_256` (the bundle book holds the same 2048 move
lists), so the start point is the main difference of this run.

## Tuner change

`scripts/spsa.py` gets an optional integer `start` per rule in the parameter file. It sets the initial
center only. `default` stays the engine value, which the engine check, the plan and the validation
baseline keep using. Plans without `start` behave and replay as before.

## Tests to write before implementation (`tests/test_spsa.py`)

| Function | Test cases |
|---|---|
| `load_parameters` | `loadParameters_startValue_keptBesideDefault`, `loadParameters_invalidStart_rejectsSpec` |
| `Pilot` | `pilot_startGiven_startsFromIt`, `pilot_noStart_startsFromDefault` |

## Protocol

Frozen before play, 2026-12-27. Amended the same day, still before the first game: the user asked
for fewer tuning games and an early stop, then went back to 64 updates, and the machine changed.

| Parameter (Standard) | Default | Start | Min | Max | Step |
|---|---:|---:|---:|---:|---:|
| `policy_reduction_scale` | 176 | 180 | 80 | 360 | 50 |
| `policy_reduction_bias` | 264 | 300 | 200 | 420 | 40 |
| `policy_prune_bias` | 363 | 300 | 180 | 520 | 60 |
| `policy_prune_scale` | 63 | 60 | 15 | 105 | 15 |

**Start point.** Chosen by an Opus agent from a quadratic fit to the TUNE-03 trajectory and the
TUNE-03 and TUNE-04 validations, with priors at the defaults and at Momoku's values. Low confidence:
the model predicts about +2 Elo, which a match of this size cannot measure. It is within about one
step of both the defaults and the TUNE-03 center, so the run is close to a repeat of TUNE-03.

**Tuning.** 64 updates × 128 color-swapped pairs (16,384 games), lr 3, seed 35001, at most 8520
attempted pairs, 150 ms per turn, 5000 ms grace, 48 workers, one thread per engine. Book: Momoku
`stc_standard_256`, the same 2048 openings as TUNE-03. Engine and net files are those of TUNE-03.

**Machine.** Vast offer 59216615 (EPYC 7K62, 96 threads), not the TUNE-03 machine. `median_nps` of the
host check must be at least 70,000 with 48 searches.

**Validation.** One sequential test of the rounded final center against the engine defaults
(`spsa.py validate`): H0 = 0, H1 = +10 Elo, α = β = .05, at least 200 and at most 5120 pairs, seed
35102. One book: Momoku `ltc_standard_256` (1024, not played before) and 4096 new openings that share
no position with the older books (by `position_key`).

**Decision.** H1 favors the tuned values. H0 does not favor them. No crossing at 5120 pairs is
inconclusive. One failed game voids the run. No pooling with TUNE-03 or TUNE-04. The Elo and interval
of a run that stopped early are biased. Shipping defaults stay unchanged whatever the result.

## Result

**H0 accepted, the tuned values are not favored.** Defaults stay.

Tuning: 64 updates, 8192 pairs, no failed pair. Final center 130.83 / 250.20 / 330.98 / 57.12, played as
131 / 250 / 331 / 57 against 176 / 264 / 363 / 63.

| Pairs | W/D/L (tuned) | Pentanomial | Elo (tuned) | LLR (bounds ±2.944) |
|---:|---:|---|---:|---:|
| 571 | 381/339/422 | 58, 112, 260, 95, 46 | −12.5 ± 14.9 | −3.010 |

- The Elo and its interval come from a run that stopped early, so they are biased. Only the decision
  (not +10 Elo rather than 0) stands. Pairs still in flight at the stop are reported as late.
- Local `spsa.py replay` and `paired_match.py replay` are byte-identical to the machine's.
- `policy_reduction_scale` ended low again (131, TUNE-03 139) from another start and seed, without a
  gain in either validation.
- Played 2026-12-27, 09:16 to 11:27 UTC, 48 workers.
- Evidence: `build/tune05/backup/`, local replays in `build/tune05/replay-local/`.
