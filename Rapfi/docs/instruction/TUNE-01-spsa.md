# TUNE-01 — Execution guide

[Task](../todo/TUNE-01-spsa.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Extract the optimizer

Copy the [schedule and perturbations](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L5129-L5178)
and [parameter update](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/scripts/momoku_tune.py#L5233-L5258)
from `cmd_spsa`. Feed one fixed seed, ordered parameter list and scripted
W/D/L sequence to both versions. Compare signs, bounded plus/minus
vectors and the updated center. Port the [group selection tests](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/test_match_integrity.py#L2712-L2749)
to the Rapfi manifest.

Replace UCI parameter discovery with local definitions. Call the
[TEST-02 pair runner](TEST-02-paired-sprt.md) with plus as candidate.
Momoku’s history rows round the center. Save the full-precision center
and RNG state separately so resume reproduces an uninterrupted run.

## Define the pilot

Map [Momoku’s parameter groups](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/search_params.h#L102-L137)
to the search options that Rapfi actually exposes.
Select a few related parameters supported by local measurements. For each,
record its Rapfi name, unit, default, range, rounding, perturbation size,
step schedule and applicable rule, evaluator and clock.

Use existing configuration where possible. If a tuning build is needed,
keep it opt-in and verify default equivalence with live assertions. Keep
NNUE and classical experiments separate. Limit this task to local search
parameter tuning. Leave network training and distributed workers out.

## Run and reproduce

1. Freeze the baseline, opening manifest, seed, number of updates, games
   per update and total budget. Use only the STC screening split.
2. Draw seeded signs and construct the plus and minus vectors around the
   current center. Check bounds and integer rounding before play. Record
   the actual vectors and handle collapsed perturbations explicitly.
3. Play matched openings with reversed colors using the TEST-02 runner.
   Use a fixed batch of valid pairs per update. Keep incomplete pairs out
   of the gradient and enforce the overall budget even on retries.
4. Persist RNG state, schedule cursor, vectors, outcomes and completed
   update IDs. Verify a restart applies each update exactly once. Test
   optimizer direction on a deterministic objective before spending games.
5. Lock the candidate and test against the original baseline via the
   TEST-02 SPRT on untouched LTC books. Keep those outcomes out of all
   updates. Report an inconclusive pilot as such.

## Commands

From `Rapfi/`, Python 3.11+, standard library only. Protocol and results of the pilot are in the
[task file](../todo/TUNE-01-spsa.md#protocol-frozen-before-play--2026-12-27).

```sh
d=build/tuning
cmake --preset x64-clang-AVX512VNNI -B "$d" -DAB_TUNING=ON -DBUILD_TESTS=ON
cmake --build "$d" --target rapfi rapfi_tests && ctest --test-dir "$d" --output-on-failure
# Keep copies: a rebuild changes the digests that a plan binds.
mkdir -p build/run && cp "$d/pbrain-rapfi" build/run/engine && cp "$d/rapfi_tests" build/run/checker

# 1. Does every parameter change the search of its rule, and only that rule?
python3 scripts/spsa.py sweep --engine build/run/engine --config build/yixin-net/config.toml \
    --rule freestyle --books build/openings --depth 16 --positions 48
# 2. Freeze the plan. The directory must be new.
python3 scripts/spsa.py plan --output build/run/stc --engine build/run/engine \
    --checker build/run/checker --config build/yixin-net/config.toml \
    --book build/openings/stc_freestyle.json --rule freestyle --group policy \
    --seed 31001 --updates 320 --pairs 8 --lr 0.5 --max-attempts 2720 \
    --turn-ms 50 --grace-ms 5000 --workers 4
# 3. Play. The same command continues an interrupted run.
python3 scripts/spsa.py run --output build/run/stc --checker build/run/checker
python3 scripts/spsa.py replay --output build/run/stc --checker build/run/checker
# 4. Independent LTC match of the final vector against the defaults.
python3 scripts/spsa.py validate --output build/run/stc --checker build/run/checker \
    --validation build/run/ltc --book build/openings/ltc_freestyle.json --seed 31002 \
    --turn-ms 150 --grace-ms 5000 --workers 4 --min-pairs 32 --max-pairs 600 --elo0 0 --elo1 25
python3 scripts/paired_match.py replay --output build/run/ltc/match --checker build/run/checker
```

- **To add a parameter:** field in `ABTuning` (`search/searchconfig.h`), row in
  `search/ab/tuning.cpp`, use in `search/ab/parameter.h`, entry in `scripts/spsa_params.json`,
  case in `tests/ab_tuning_tests.cpp`. Do not expose a table that is read in a `constexpr`
  (`NMM*`) or at static initialisation (`FutilityMC`). Then run `sweep`.
- **`plan`** copies engine, config and weights (40 MB) and binds them with the parameters, book,
  checker, clock, schedule, seed and pair budget. `A` depends on the number of updates, so a run
  cannot be extended. Make a new plan.
- **Before every update** both engines report their live values through `YXTUNING`. A normal build,
  a dropped key or a wrong value stops the run before a game is played.
- **`pairs.jsonl`** gets a `start` row before and a `pair` row after each pair. A pair lost to a crash
  still counts toward `--max-attempts`. Only a torn last line is accepted as an interruption.
  Status `BUDGET` means the budget ran out: no vector is reported.
- **Clocked games do not repeat.** A resumed clock run keeps its logged results but is not equal to
  a run that was never stopped. Use `--nodes` to compare the two.

Differences from Momoku, on purpose:

| Momoku `cmd_spsa` | Here |
|---|---|
| A forfeit aborts the run | The pair is replayed on the same opening and charged to a hard cap |
| History rows round the center, no resume | Full-precision center and RNG state, resume from the log |
| One-unit fallback for equal plus and minus | Error. With `c >= 1` it needs an empty range, where the fallback fails too |
| Batch capped at the book size | A batch larger than the book is rejected |
| Adjudication by score, NPS-scaled game clock | TEST-02 rules: five, full board or draw ply, fixed time per turn |
