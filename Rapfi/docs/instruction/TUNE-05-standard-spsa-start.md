# TUNE-05 — Execution guide

[Task and frozen protocol](../todo/TUNE-05-standard-spsa-start.md) ·
[TUNE-03 guide](TUNE-03-standard-spsa.md)

- Parameter file: `build/tune05/params.json` (`spsa_params.json` with the Standard rows of the table).
  `scripts/spsa_params.json` stays unchanged.
- Run in `/root/tune05` on the rented machine: `bin`, `net`, `scripts`, `tests` and `tune.sh` of
  TUNE-03, the new `spsa.py`, no `runs/`, and a new `SHA256SUMS`.
- `tune.sh` cannot pass `--params`, a learning rate or a sequential test. Use `build/tune05/tune05.sh`:
  plan, check that the checkpoint center is the start point, run, replay, validate, replay. It logs to
  `runs/tune.log`, so `scripts/tune_backup.py --folder tune05 --output build/tune05/backup` follows it.
- Evidence on this computer: `build/tune05/`.
