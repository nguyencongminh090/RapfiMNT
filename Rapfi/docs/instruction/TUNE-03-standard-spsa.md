# TUNE-03 — Execution guide

Done 2026-12-27, defaults unchanged: [task, protocol and result](../todo/TUNE-03-standard-spsa.md#result--2026-12-27) · [spsa.py commands](TUNE-01-spsa.md#commands)

## On the rented machine

Rent a machine whose CPU is given whole (`128/128 CPU`, not `128/256`), with at least 64 physical
cores, AVX2 and 64 GB of free RAM. The image needs Python 3.11 or newer. On Vast use `python:3.12-bookworm`.
The engines are static, so the distribution does not matter. No GPU is used. Allow 10 GB of disk.

```sh
# From Rapfi/ on this computer. Port and address come from the rental page.
scp -P <port> build/tune03/tune03.tgz root@<address>:
ssh -p <port> root@<address>
# There:
tar xzf tune03.tgz && cd tune03
./tune.sh check      # about 2 minutes, read the last line
./tune.sh start      # continues after a disconnect. Run it again after a crash or restart.
./tune.sh status
# Back on this computer, also useful during the run as a backup:
ssh -p <port> root@<address> 'cd tune03 && ./tune.sh pack'
scp -P <port> root@<address>:tune03/results.tgz build/tune03/
```

- **`check` decides `WORKERS`.** It measures the nodes per second (NPS) of 1 to 64 simultaneous searches.
  Pairs per minute cannot show an overloaded machine, because the time per move is fixed. Go on if
  `median_nps` at 64 is at least 70,000. That limit is a judgement: the laptop varied
  from 53,000 to 133,000 with 4 searches, depending on its power limit (AVX2 build, 2026-12-27). Expect a drop against
  one search, which has the whole L3 cache and the highest clock. Below the limit, use fewer workers:
  `WORKERS=48 ./tune.sh start`. The plan binds the value.
- **Delete the rental only after** `runs/spsa` was replayed on this computer (below).
- `ENGINE=$PWD/bin/engine-avx2` forces one build. By default AVX-512 VNNI is used where it exists.

### Backup during the run

On this computer, in its own terminal, from `Rapfi/`:

```sh
python3 scripts/tune_backup.py --ssh "ssh -p <port> root@<address>"
```

One round every 120 s, about one update. It only reads on the server and sends just the new log lines, plus
47 MB once for the engine and weights. The copy is `build/tune03/backup/runs`. Each round makes the check of
`spsa.py run` and prints `can resume after update N, M pairs safe`. It retries after a lost connection
and ends after `DONE`. Ctrl-C and a new start are harmless. Log in once by hand first, because it cannot
ask for a password or a host key. It pauses while this computer sleeps: `systemd-inhibit python3 ...`.

If the server is lost, continue on a new one with the same variables as before:

```sh
# After uploading and unpacking tune03.tgz there. The new server has no tune03/runs yet.
tar cf - -C build/tune03/backup runs | ssh -p <port> root@<address> 'tar xf - -C tune03'
ssh -p <port> root@<address> 'cd tune03 && ./tune.sh start'
```

At most the pairs since the last round are played again. A shard that was cut off starts over.

### Traps

- **Vast image (seen 2026-12-27 while renting).** Plain `python:3.12` (Debian trixie) never started sshd, its
  launch script failed on `software-properties-common`. `python:3.12-bookworm` worked. To switch:
  `vastai update instance <id> --image ...`, then `vastai recycle instance <id>`.
- **Do not recycle after `start`.** It recreates the container, so expect `runs/` to be lost. The direct SSH port
  changes too: stop `tune_backup.py` and start it with the new port.
- **Repeat the same variables on every `start`.** The SPSA plan binds `WORKERS`, but the validation shards
  read it, `TURN_MS`, `SEED` and `SHARD_PAIRS` from the environment again. A plain `./tune.sh start` after
  `WORKERS=48 ./tune.sh start` plays the shards with 64 workers.
- **A wrong plan is not replaced.** `start` prints `plan exists` and uses it. Before any scored game, move
  `runs/` away and start again. Afterwards, keep it: the protocol is frozen.
- **`already running` after a kill.** The Python controller holds the lock too. Stop
  `scripts/spsa.py` or `scripts/paired_match.py` of this directory as well, then start.
- **Two `FAILED` states that a restart cannot fix.** `"status": "BUDGET"` in `runs/spsa/report.json` means
  that 13,300 pairs were started without finishing. `the candidate equals the baseline` during validation
  is a result, not a crash.
- **An invalid shard does not stop the run.** Look for `replay exit` in `runs/tune.log` and for `invalid` in
  `runs/pooled.json`.
- **No `check` or builds during the run.** They take cores from clocked games.

## Afterwards, on this computer

For the run of 2026-12-27 the files are in `build/tune03/backup/runs`, copied by `tune_backup.py`. Skip the
`tar` line and use that path in place of `build/tune03/runs`.

```sh
tar xzf build/tune03/results.tgz -C build/tune03
python3 scripts/spsa.py replay --output build/tune03/runs/spsa --checker build/tune03/bin/checker
python3 scripts/pool_matches.py build/tune03/runs/shard[0-9]/match
```

The pooled result did not favor the candidate, so there was no confirmation. For a candidate that is
favored, confirm it with the AVX-512 engine on `ltc_standard`, which
nothing here has played. Use `paired_match.py run` directly with two configs, because
`spsa.py validate` reuses the engine of the pilot. The two configs are
`runs/shard1/{base,candidate}/config.toml`.

## Rebuild the bundle

```sh
for v in "avx2 x64-clang-AVX2" "avx512 x64-clang-AVX512VNNI"; do set -- $v
  cmake --preset $2 -B build/tune03/$1 -DAB_TUNING=ON -DBUILD_TESTS=ON -DCMAKE_EXE_LINKER_FLAGS=-static
  cmake --build build/tune03/$1 --target rapfi rapfi_tests
done   # copy to build/tune03/bin as engine-avx2, engine-avx512 and checker (AVX2 rapfi_tests)
python3 scripts/make_book.py generate --engine build/tune03/bin/engine-avx512 \
    --config build/yixin-net/config.toml --output build/tune03/openings-raw \
    --count 1450 --processes 4 --nodes 300000 --rule standard
python3 scripts/make_book.py build --input build/tune03/openings-raw \
    --manifest build/openings/manifest.json --checker build/tune03/bin/checker \
    --output build/tune03/shards --shards 5 --size 1100 --rule standard
scripts/tune_bundle.sh build/tune03/bin build/yixin-net build/tune03/shards build/tune03/tune03.tgz
```

`opengen` seeds itself, so the shards cannot be generated again. Keep the files.
