# TUNE-04 — Execution guide

[Task and frozen protocol](../todo/TUNE-04-momoku-standard-match.md) ·
[TUNE-03 guide](TUNE-03-standard-spsa.md)

- Start only after TUNE-03 prints `DONE`. Both matches play on a real-time clock.
- Run in `tune04/` beside `tune03/` on the rented machine. Never write under `tune03/runs`: its `pool`
  and `pack` steps read that tree.
- `spsa.py validate` takes its candidate from the pilot center, so call the bundled
  `scripts/paired_match.py run` with the arguments of `runs/shard1/validation.json`, changing the
  output, candidate config, book and seed.
- A nonzero exit of `paired_match.py` only reports the test decision. Require `match/report.json`,
  replay every shard, then pool.
- `scripts/tune_backup.py` follows the TUNE-03 run only and ends with it. Copy `tune04/` back apart.
- Evidence on this computer: `build/tune04/`.
