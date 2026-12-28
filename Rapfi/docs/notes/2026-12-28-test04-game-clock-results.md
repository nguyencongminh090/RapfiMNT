# TEST-04 results: matches on a game clock, and RapfiMNT against Momoku

[Task](../todo/TEST-04-game-clock-matches.md) · [Execution guide](../instruction/TEST-04-game-clock-matches.md) · [Measurement guide](../process/measurement.md)

All runs are from 2026-12-28 on one shared desktop (i7-1165G7, 24 W limit). Run directories are under
`build/test04/`, which git does not track.

## Short answer

- **Runner.** `paired_match.py` can play and replay matches on a game clock (base plus increment). It records
  every balance and keeps time losses apart from engine failures and from the strength result. In 60
  same-binary games at 10+0.1 there was no time loss and no failure, and every replay was identical.
- **Freestyle at 10+0.1.** RapfiMNT scored 23 wins, 61 draws and 56 losses against Momoku in 70 pairs:
  **−83.5 Elo, 95% interval −129.2 to −40.4**.
- **Two limits.** Only Freestyle was played. The user stopped the match at 70 of 100 planned pairs, after
  seeing interim results. The interval therefore does not have its nominal 95% coverage, and there is no SPRT verdict.

## RapfiMNT against Momoku, Freestyle

Run directory: `momoku-freestyle/match`, 11:17:27 to 11:51:10.

| Item | Result |
|---|---|
| Complete pairs | 70 of 100 planned (140 games), all verified |
| W/D/L of RapfiMNT | 23/61/56, score 38.2% |
| Pentanomial (0, ½, 1, 1½, 2 points) | 11, 26, 20, 11, 2 |
| Elo | −83.5, 95% −129.2 to −40.4 |
| RapfiMNT as Black / as White | 9/30/31 and 14/31/25 |
| Time losses, failures, excluded pairs | 0, 0, 0 |

| Time | RapfiMNT | Momoku |
|---|---:|---:|
| Moves | 9706 | 9723 |
| Mean / median / longest move | 179 / 96 / 1375 ms | 209 / 99 / 3558 ms |
| First move, mean / longest | 453 / 1098 ms | 846 / 3058 ms |
| Lowest balance sent | 1134 ms | 140 ms |
| Smallest margin to the deadline | 1035 ms | 41 ms |

A game had 145 plies on average. The 1-minute load was 3.2 on average and 5.0 at most, and the mean core clock was 2.74 GHz.

**What the interval does not cover.** The protocol fixed 100 pairs with no early stop. Interim results were
shown every five minutes. The last one shown was 64 pairs, 20/55/53, about −92 Elo [−141, −46], and the
user then ended the match. An interval computed after such looks can be off by more than its width says. It also
covers only this rule, clock, book, machine and pair of builds.

**Settings.** `ltc_freestyle`, seed 20261228, color-swapped pairs, 1 thread, 2 games at a time, zero grace,
`MAX_MEMORY` 128 MiB per engine, pondering off, draw at ply 225. Both engines used the same
`mix9svqfreestyle_bsmix` network, and each game log names it for both.

### Conditions that differ between the engines

These are differences, not an explanation. Nothing here measured what causes the gap.

| Condition | RapfiMNT | Momoku |
|---|---|---|
| PGO | yes | no |
| Transposition table | 128 MiB | 86 MiB, computed from `reserved_memory_mb` in its source, not observed |
| Network loading | in the first search, on the clock | at `START`, off the clock |
| Increment | `TIME_INCREMENT` is ignored | used |

### Not comparable with

- **TEST-03** (−17.4 ± 40.3 Elo, 100 games). That was Standard with a fixed 1 s per move, 4 games at a time and an
  older RapfiMNT build. Rule, clock and build all changed.
- **The FishTest numbers** in the [review note](2026-12-28-momoku-upstream-review.md). They compare Momoku with
  upstream Rapfi 0.45.2, not with RapfiMNT, on other hardware and books.

## Runner qualification

Same PGO binary on both sides, `stc_<rule>`, ten pairs per rule, 10+0.1, seed 2604, one game at a time,
zero grace. Run directories: `qualify-<rule>`.

| Rule | Games W/D/L | Time losses | Failures | Replay | First move mean / longest | Later moves mean | Lowest balance |
|---|---|---:|---:|---|---|---:|---:|
| Freestyle | 3/11/6 | 0 | 0 | identical | 460 / 1313 ms | 166 ms | 1197 ms |
| Standard | 2/15/3 | 0 | 0 | identical | 482 / 926 ms | 153 ms | 1328 ms |
| Renju | 5/5/10 | 0 | 0 | identical | 595 / 1417 ms | 200 ms | 1061 ms |

The 1-minute load was 1.7 on average and 2.9 at most, and the mean core clock was 2.96 GHz.

**First-move cost.** The first move contains the network loading and a full search. RapfiMNT's own messages
give a median loading time of 30 ms (Freestyle), 33 ms (Standard) and 57 ms (Renju, two networks). The longest
was 121 ms.

**Smoke tests**, one pair each, seed 42:

| Directory | Clock | Result |
|---|---|---|
| `smoke-zero-freestyle`, `-standard`, `-renju` | 3+0 | valid, replay identical |
| `smoke-60-0.6` | 60+0.6 (needs `--timeout-ms 120000`) | valid, replay identical |
| `smoke-late` | 2+0.1, third reply held back 3 s | one time loss per color for the delayed side, no failure, run invalid (exit 1), replay identical |

**Low balance.** In `smoke-zero-freestyle` RapfiMNT played its first root move without searching once
about 210 ms or less was left, for example (2,0), (3,0), (5,0) in a row. In the code, the maximum time is the
balance divided by 7, minus 30 ms. RapfiMNT never went that low in the qualification or in the Momoku match (lowest 1061 ms).

**Automatic tests.** Python: openings 19, paired_match 94, spsa 38 (3 skipped, as before), spsa_tools 18,
tune_backup 10, momoku_tools 12, all passed. C++: 612 of 612. CTest: 7 of 7. The replay of the TEST-03 match with
its original checker is byte-identical to its output before the change (plan `afde368a...`, games `9a609587...`). With
the same inputs the old and the new runner write the same `plan.json` for `--nodes` and `--turn-ms`, and their
fixed-node games are equal apart from the times. The checker was built with `-DNDEBUG -UNDEBUG`, so its asserts are on. The PGO engine and a build without PGO agree in all ten
`engine_bench.py verify` cases (built-in `13849671 / b3f429d2`, network `3678521 / 6c2f3346`).

## Side-bias check

The first 34 same-binary pairs (4 smoke, 30 qualification) split 12 to 1 in favor of `base`, with 21 level pairs.
A sign test gives p = 0.003, but the test was chosen after the split had been seen. Two checks were declared
before their first game:

| Check | Directory | Result |
|---|---|---|
| Fixed 20,000 nodes, 3 pairs per rule, seed 2605 | `sides-nodes-<rule>` | both games of a pair identical in 9 of 9 pairs |
| 3+0.03, `stc_renju`, 100 pairs, seed 2605, 2 games at a time | `aa-renju` | 26 pairs for `base`, 29 for `candidate`, 45 level. Sign test p = 0.79 |

The timed run had no time loss or failure, W/D/L 67/68/65 and an identical replay. So no side bias was shown, and
the first split is taken as chance. This does not rule out a small bias, or one that appears only in
Freestyle, in Standard or at another clock: the timed check covers Renju at 3+0.03 only.

## Not run

Momoku in **Standard and Renju**. The user cut the comparison to Freestyle for time. The uncounted pilots
(`pilot-<rule>`, two pairs per rule) only show that the setup works and are no substitute.

`momoku-standard` and `momoku-renju` hold only a `NOT_RUN.txt` note. They kept the running script from starting
those rules, because the wrapper refuses an existing directory. Use new names, from `Rapfi/`:

```sh
export RAPFI=$PWD/build/test04/bin/rapfi-pgo CHECKER=$PWD/build/test04/bin/rapfi_tests \
    MOMOKU_BIN=$PWD/build/test04/bin/momoku
for r in standard renju; do
    scripts/momoku_match.sh --rule $r --clock-ms 10000 --inc-ms 100 --grace-ms 0 --workers 2 \
        build/test04/momoku-$r-later 100 20261228
done
```

In the Renju pilot Momoku came within 42 ms of its deadline. With zero grace, one stall of the machine can invalidate the run.

## Reproduction

The stopped match has no `report.json`, and the normal replay needs the full schedule. `verify_partial.py`
checks the complete pairs with the runner's own `validate_plan`, `verify_game` and `score_pair`:

```sh
python3 -B build/test04/verify_partial.py build/test04/bin/rapfi_tests build/test04/momoku-freestyle/match
```

The finished runs replay with the normal command. The pilots are at `pilot-<rule>/match`:

```sh
python3 -B scripts/paired_match.py replay --checker build/test04/bin/rapfi_tests --output build/test04/<directory>
```

The runs were started by `smoke.sh`, `qualify.sh`, `aa.sh`, `pilot.sh` and `compare.sh` in `build/test04/`.
The fixed-node check was started by hand, for each rule:

```sh
python3 -B scripts/paired_match.py run --checker build/test04/bin/rapfi_tests --output build/test04/<new-dir> \
    --book build/openings/stc_<rule>.json --base build/test04/bin/rapfi-pgo --candidate build/test04/bin/rapfi-pgo \
    --config build/yixin-net/config.toml --seed 2605 --threads 1 --workers 1 --nodes 20000 \
    --min-pairs 3 --max-pairs 3 --elo0 0 --elo1 5
```

| Checker | Replays |
|---|---|
| `build/test04/bin/rapfi_tests` | `smoke-*`, `qualify-*`, `sides-nodes-*`, `aa-renju` and `pilot-<rule>/match`. For `momoku-freestyle/match` only through `verify_partial.py` |
| `build/test04/old/rapfi_tests-dec27` or `build/x64-clang-AVX512VNNI-tests/rapfi_tests` | TEST-03, `build/momoku100/match` |

Three directories have nothing to replay: `momoku-standard`, `momoku-renju` and `pilot-standard-interrupted`. The
last is the first Standard pilot. A 175 s limit on the command that ran it stopped it before its first game was
recorded, and the pilot was then run again in full. It was not an engine or runner failure.

| File | SHA-256 |
|---|---|
| RapfiMNT, `bin/rapfi-pgo` (uncommitted tree on `d0bb6a0`, Clang 21.1.8, AVX-512 VNNI, LTO, PGO) | `2afab7896af9f56517286cbc36ceed0c243a57eaa9043b64f3e6cd11a688cc6d` |
| Momoku, `bin/momoku` (`ec762459468a8b76e6039a806317c781e4e791c3`, Clang 21.1.8, AVX-512 VNNI, IPO) | `5ec72aa4c15c71d0bdd417025d112fed7cbd8b751778d8167bfa94e0c6ddc48e` |
| Checker, `bin/rapfi_tests` | `36affc1108507526e1f66ccffd74f1e50c8193d661a51eb8850af1665e8a3ab9` |
| `ltc_freestyle.json` | `56e2b8c3f0d8c2d98107732c9072ba4a01b7116ddd8b378c79aee8eb1fc0a725` |
| `mix9svqfreestyle_bsmix.bin.lz4` | `6bc0d1b0ff8e1d857f7f412923cd458f38f1a435087c91ae71fec3676c23ef62` |
| `build/yixin-net/config.toml` | `1361838432f2e7f2b37602268798dfaa8ecff9d8fae2d226fd34cfb84acc175c` |

| Run | Plan | Games |
|---|---|---|
| `momoku-freestyle/match` (70 pairs) | `3a277e0dca2f48394d7c80628848e28069e5c23fd6a10087ec33efd1e43f94e7` | `92447cd72af6d2c36576fb8ac8b8008876f6643ac75ef45c4fde90d5a03e7765` |
| `qualify-freestyle` | `c8ff1158267aa0f179ea0d50280029f9638bda7cdfc0ed1a09011504a7796d39` | `18b5d6be13a1205455e52614f61fc0025fd142faf96cbd55b2a896f81d5da681` |
| `qualify-standard` | `ab7c2d16618664e675be3e23106d1aecf784abb835a17fe771d36189db6e55d6` | `48e302d7083ab6eeedc7b6dce921a6b9fc70c5143f95248848d2c0ae6202b70e` |
| `qualify-renju` | `a048079a776046334d8e2cc36920fc0f31758f7234718abf992e63a9934b3831` | `2a87e1a9001decf23a720f06543df545821b9ce070d6d5302646ace1953f0874` |
| `aa-renju` | `11a9ad0ff4687c325616de212df3e0a7281a33992eb8448f5f3913eb6c13173f` | `21a61cd26992464a4571679660d12c95a873008fb7986a0bae502a2d5a641187` |
| `sides-nodes-freestyle` | `c0d78f7b552cfb9f02c9e9997e8703f446d63afb5838223253d4318e945e6e26` | `94cc41fe5dde1dda400015a639341bdbe41d1eb223e45aacc7e3f33e46da5dd3` |
| `sides-nodes-standard` | `414cac6b41b4814983fa3bd0f767e3d34f878d12000cebb0c80ca80ad9002ad3` | `c75ac9a967e7c83a0f9bf121be59c88f0e2c93f24d2d53266fd15054e755e105` |
| `sides-nodes-renju` | `09c8c020ad4ccec6f3b54d5e8e8655be3f2668fd9f259e5441f65f4b723c10ca` | `2a55a99768d70798cc71114624e736f9b620a45e2974731e0cb19ab4d097a2e4` |
| `smoke-zero-freestyle` | `626f228998c2065e5a7270b50c7977c9a6c936dfcc9220c986f54f28d0dfe824` | `f952855378218d398e67e95268b39debe2cb85032fa15ab3331bf670a0b7a2d7` |
| `smoke-zero-standard` | `f06d200959e97f59e5538fe0a396b6101191afab83b49efb1b6d04d88d1104b5` | `b692ab12d20cb146c622eb7d92a96516a50a9eb6cfbc7788a750dba4ba4e95a2` |
| `smoke-zero-renju` | `53340ddfefdd5ce4769c197bd1ac7c8ace05df4f1d9efdb4b0d850cf14c755eb` | `f1c0b5ae5fff889ba0a7845c04bb201197b887cb69f7285b3cfdc6f4a83dcc1d` |
| `smoke-60-0.6` | `6283f0ba6460f106c28c54bc69ba106449af1831e74b64fa81a904a14cd2a1c8` | `a2a27ce198ef651ab6049e97f502164548b090b380bead93d42cfd741e567806` |
| `smoke-late` | `36dced186a1171f5e0729da123a6cd75d602c00d52b672cc954a97e39a00915e` | `cc75aac4973c2a7fc905cbe679af861d94025fa5a9b0f6116d12b6d88fd7b5a9` |

## Open follow-up

[SEARCH-25](../todo/SEARCH-25-game-clock.md) covers how RapfiMNT uses the clock, including the ignored increment and the low balance above.
