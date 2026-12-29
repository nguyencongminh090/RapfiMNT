# TUNE-04 — Momoku Standard policy values against the defaults

**Status:** done 2026-12-27, no difference shown

**Class:** B (search parameter experiment, no code change)

Asked for by the user on 2026-12-27, after [TUNE-03](TUNE-03-standard-spsa.md), on the same rented
machine. Shipping defaults stay unchanged whatever the result.

| Parameter (Standard) | Base: default | Candidate: Momoku values |
|---|---:|---:|
| `policy_reduction_scale` | 176 | 233 |
| `policy_reduction_bias` | 264 | 321 |
| `policy_prune_bias` | 363 | 372 |
| `policy_prune_scale` | 63 | 48 |

Momoku values are `makeStandardDefaultSearchParams()` of `ec762459` (`src/search_params.h`) in Rapfi
units, converted as in [TUNE-02](TUNE-02-momoku-values-match.md): the bias is 4.65 − 1.44 = 3.21, and
the prune slope of 24 per half-ply is 48 per ply. TUNE-02 used Momoku's Freestyle values.

## Protocol frozen before play · 2026-12-27

- Engine and configs as in the TUNE-03 validation: engine SHA-256
  `77408e89fc8ab12410f1609cdf1e643c2cddd440592a459959ccef44dde17129` on both sides, the base config of
  TUNE-03 shard 1, and a candidate config that differs from it in the four values only. The engine
  must report the intended live values for both configs (`YXTUNING`) before the first game.
- mix9svq, Standard, 1 thread, 150 ms per turn, 5000 ms grace, 128 MiB, draw ply 225, 64 workers.
- 5 shards of 1100 color-swapped pairs, seeds 44101–44105, one after another. Openings are the
  TUNE-03 validation books `shard_1` to `shard_5`, used a second time.
- Decision on the pooled 95% interval only (`pool_matches.py`): lower bound above 0 favors the
  Momoku values, upper bound below 0 favors the defaults, else no difference is shown.
- No early stop and no shard judged alone. One failed game voids its shard. No protocol change after
  the first game.
- Expected error about ±5 Elo.

## Limits, known before play

- Only four numbers are taken. Momoku's 2D slope, growing cap, node-type terms and 8-ply pruning limit
  are not ported, so this does not test Momoku's own formula.
- The Standard cap `PolicyReductionMax` stays 3.07 plies, below the candidate bias of 3.21, so the
  reduction of the lowest scored moves is clipped.
- Overlap of the openings with the Momoku tuning book (`stc_standard_256`) was not checked.
- A comparison with the TUNE-03 candidate through two separate matches against the defaults would have
  a combined error of about ±7 Elo.

## Result

**No difference shown.** All five shards were played, none is invalid.

| Pairs | W/D/L (Momoku values) | Pentanomial | Elo (Momoku values) | 95% interval |
|---:|---:|---|---:|---:|
| 5500 | 4085/2881/4034 | 442, 909, 2744, 966, 439 | +1.6 | −2.9 to +6.2 |

- The interval holds 0, so by the frozen rule neither side is favored. Equality is not proven.
- Both configs reported their intended live values before the first game.
- Local `paired_match.py replay` of the five shards is byte-identical to the replay on the machine,
  and `pool_matches.py` gives the same numbers.
- Played 2026-12-27, 07:03 to 08:16 UTC.
- Evidence: `build/tune04/backup/`, local replays in `build/tune04/replay-local/`.
