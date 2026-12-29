# TUNE-03 — SPSA of the policy parameters for Standard on a rented CPU

**Status:** done 2026-12-27, candidate not favored, defaults unchanged

**Class:** B (offline search parameter experiment, no engine code change)

[Execution guide](../instruction/TUNE-03-standard-spsa.md) · follows [TUNE-01](TUNE-01-spsa.md)

## Decision

Tune the four `policy` parameters for Standard with mix9svq. The user chose Standard and a budget of
25,600 tuning games (2026-12-27): 100 updates of 128 color-swapped pairs, learning rate 2.0. The games
run on a rented 64-core machine, one game per physical core. Shipping defaults stay unchanged.
New defaults need a separate review and a confirmation with the AVX-512 release.

**Why these numbers.** Simulated with the real update code and the Freestyle pair spread, 25,600 games
recover 65 to 94% of the available Elo if the defaults are 1 to 1.5 steps off, against 28 to 78% for
the TUNE-01 budget. The model assumes a quadratic loss and independent parameters. If the defaults are
already good, the expected gain is about zero.

**Expected.** Unknown sign and size. The TUNE-01 candidate does not transfer: Standard has scale 176
against 360, and a reduction cap of 3.07 plies against 5.18.

## Tests to write before implementation

| Function | Test cases |
|---|---|
| `loadParameters` | `loadParameters_currentValues_reproducesBaseline` checks every declared rule, `loadParameters_wrongRule_rejectsGroup` uses Renju |
| `check_effective` (ON build) | `checkEffective_standardVector_reportsOnlyStandard` |
| `make_book.parse_position` | `parsePosition_lettersAndNumbers_mapsToZeroBased`, `parsePosition_badText_rejects` |
| `make_book.build_shards` | `buildShards_knownOrSymmetricPosition_skipsIt`, `buildShards_illegalOrFinished_skipsIt`, `buildShards_enoughPositions_makesDisjointValidBooks`, `buildShards_tooFewPositions_refuses` |
| `pool_matches.pool` | `pool_validShards_sumsPairs`, `pool_invalidShard_isExcludedAndReported`, `pool_overlappingOpenings_refuses`, `pool_differentEngine_refuses`, `pool_differentSettings_refuses`, `pool_sequentialMatch_refuses` |
| `host_check.concurrency_table` | `concurrencyTable_slowerCores_reportsRatio` |
| `tune_backup.Backup.sync` | `sync_growingLog_appendsOnlyWholeLines`, `sync_restartedLog_keepsOldCopy`, `sync_otherPlan_refuses`, `sync_changedSmallFile_isReplacedAndKeepsMode`, `sync_vanishedFile_isKept` |
| `tune_backup.remote` | `remote_loginNoise_isIgnored`, `remote_failure_raises` |
| `tune_backup.watch` | `watch_connectionLost_retries`, `watch_failedCheck_warnsAndContinues`, `watch_doneRun_syncsOnceMoreAndStops` |
| `host_check.read_nodes` | `readNodes_lastTotal_isUsed`, `readNodes_missing_rejects` |

## Completion criteria of the preparation

- Standard entry in `spsa_params.json`, steps chosen from a sweep. Freestyle and Renju unchanged in it.
- Static `AB_TUNING` engine and checker for AVX2 and AVX-512. At the defaults, the tuning build equals a
  normal build of the same instruction set.
- Validation openings disjoint from every imported book.
- One archive that runs from an empty directory: host check, plan, run, resume, replay, validation.

## Parameters · 2026-12-27

| Name in config | Default | Range | Step |
|---|---:|---:|---:|
| `policy_reduction_scale` | 176 | 60–300 | 35 |
| `policy_reduction_bias` | 264 | 140–390 | 30 |
| `policy_prune_bias` | 363 | 200–540 | 40 |
| `policy_prune_scale` | 63 | 20–110 | 10 |

Sweep at depth 16 on 48 STC openings, nodes in % of the default (2,602,492), − step / + step. All 48
Standard searches changed in every case, no Freestyle or Renju search did.

| Parameter | Small step | Nodes | Large step | Nodes |
|---|---:|---:|---:|---:|
| `policy_reduction_scale` | 25 | −5.9 / +15.5 | 50 | −9.8 / +39.5 |
| `policy_reduction_bias` | 25 | +18.1 / +7.7 | 40 | +50.0 / −9.6 |
| `policy_prune_bias` | 40 | +1.8 / +2.0 | 60 | +8.1 / +0.9 |
| `policy_prune_scale` | 10 | +6.0 / +2.4 | 15 | −0.7 / +8.5 |

The two reduction steps lie between the tested sizes: the large ones changed the tree by up to 50%.
The bias step also keeps the start (294) below the cap of 307, above which moves with a score of zero
or less no longer react.

## Protocol

Frozen when `tune.sh start` wrote `runs/spsa/manifest.json` (2026-12-27 03:06 UTC).

- **Players.** One `AB_TUNING=ON` engine from the TUNE-01 source state. Only docs, tests and scripts
  changed since. No PGO or LTO. mix9svq, one thread, 150 ms per turn (120 ms search), 5000 ms grace,
  128 MiB, draw ply 225.
- **Tuning.** `stc_standard` (2048 openings), seed 33001, 100 updates of 128 pairs, lr 2.0, 64 workers,
  at most 13,300 started pairs. `A = 10`.
- **Candidate.** The rounded final center. If it equals the defaults, report that and stop.
- **Validation.** Five shards of 1100 new openings, seeds 33102 to 33106, same clock, each of fixed size.
  No shard is stopped early or judged alone. `pool_matches.py` adds them up: the candidate is
  favored if the 95% interval of the pooled Elo lies above 0. Expected error about ±5 Elo.
- **Failures.** One failed game voids its shard. That shard is left out and reported, not replayed. A shard
  cut off by the machine has no report and is played again, its pieces are kept.
- **Not covered:** other clocks and threads, Freestyle, Renju, the PGO release.
- **Estimated cost.** 3.0 h for tuning and 1.4 h for validation, from the logged Freestyle game lengths.

## Preparation result · 2026-12-27

- Bundle `build/tune03/tune03.tgz` (46 MB, SHA-256 `bb35b1790fb4644435044d9c3906e683b0250d82dab9568f204d35754e563729`), sources in `build/tune03/sources.tar.gz`.
  Everything is untracked and `build/` gets cleaned.
- **Openings:** 5800 generated with 300,000 balance nodes, 28 known and 64 repeated positions dropped.
  Five shards of 1100, no position shared with each other or with any imported book (3 to 8 plies).
- **Engines:** AVX2 tuning build at the defaults against a normal AVX2 build: 10/10 identical.
  AVX2 against AVX-512: 9/10, `free-099` (MCTS) differs, both `BENCH` signatures are equal.
- **Tests:** CTest 5/5 in the AVX2 and AVX-512 tuning builds (495 C++ tests with AVX2). The SPSA tests
  also pass with a normal build.
- **Trial from an unpacked archive** (2 updates of 6 pairs, 2 shards of 4): SIGKILL after 8 pairs, then
  resumed. The log at the kill is a prefix of the final log and no pair was scored twice. The trial
  exposed that `pool_matches.py` compared file paths between shards. Fixed, with a test.
- **Controller cost:** 0.7 ms of CPU per move, about 0.4 core for 64 games.
- **Not tested:** 64 workers and the rented host. `tune.sh check` covers the speed part.
- **Backup (`scripts/tune_backup.py`, added after the bundle, runs on this computer):** trial with a local
  shell in place of ssh. The first server was killed and removed after 7 pairs. The copy was restored in a second folder
  and finished there. Everything saved before the loss is an exact prefix of the final log, the final copy
  equals the server files, and `replay` accepts it. Not tried over a real ssh connection.

## Result · 2026-12-27

**The candidate is not favored.** The 95% interval of the pooled Elo contains 0, so the Standard defaults stay.

| Parameter | Default | Final center | Played |
|---|---:|---:|---:|
| `policy_reduction_scale` | 176 | 139.14 | 139 |
| `policy_reduction_bias` | 264 | 264.77 | 265 |
| `policy_prune_bias` | 363 | 321.63 | 322 |
| `policy_prune_scale` | 63 | 68.70 | 69 |

| Validation pairs | W/D/L (candidate) | Pentanomial | Elo (candidate) | 95% interval |
|---:|---:|---|---:|---:|
| 5500 | 4005/2989/4006 | 452, 897, 2789, 924, 438 | −0.03 | [−4.57, +4.51] |

- **Tuning:** 100 updates, 12,800 pairs started and finished, no failed pair. `policy_reduction_scale` and
  `policy_prune_bias` each ended about one step below the default, the other two within 0.6 steps.
- **Validation:** all five shards valid with 1100 pairs each, no failed game.
- **Meaning:** no difference was shown, and equality was not proven. Under these conditions a gain above
  about 4.5 Elo is unlikely. The run does not tell whether the defaults were already near the best
  values or the tuning missed a better point.
- **Replay on this computer:** the SPSA replay and all five match replays are byte-identical to the
  server's. The pooled report differs only in the shard paths.
- **Time:** 2 h 42 min for tuning and 1 h 14 min for validation with 64 workers (03:06:40 to 07:03:34 UTC).
- **Not tested:** the LTC confirmation, which was planned only for a favored candidate, and everything
  under "Not covered".
- Evidence, untracked: `build/tune03/backup/runs` and `build/tune03/replay-local`. Engine: the AVX2 build,
  SHA-256 `77408e89fc8ab12410f1609cdf1e643c2cddd440592a459959ccef44dde17129`.
