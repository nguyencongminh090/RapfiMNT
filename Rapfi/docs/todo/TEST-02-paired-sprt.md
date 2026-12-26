# TEST-02 — Run replayable color-paired matches and SPRT

**Status:** done 2026-12-26

**Class:** C (match and analysis tooling)

**Suggested Codex effort** · XHigh

[Execution guide](../instruction/TEST-02-paired-sprt.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Scope

Copy the pentanomial sequential probability ratio test (SPRT) functions
and their numeric tests from `scripts/momoku_tune.py` and
`tests/test_momoku_tune.py`. Adapt the pair scheduler and evidence checks
to the TEST-01 Piskvork driver. Provide an independent replay command.
Play each opening twice with reversed colors and score the five pair totals.
A worker finishing faster must have no effect on which pairs decide the test.

[SEARCH-20](SEARCH-20-upstream-ab-ports.md) reported a nominal interval on
658 games stopped early. Future strength tests should declare their stopping
rule before play. Use [TEST-01](TEST-01-opening-books.md) for real matches.
Tiny synthetic fixtures suffice for developing the runner.

## Tests to write before implementation

| Proposed function | Test cases |
|---|---|
| `makeSchedule` | `makeSchedule_sameSeed_repeatsOrder`, `makeSchedule_oneOpening_swapsColors` |
| `playGame` | `playGame_whiteToMove_mapsBoardOwners`, `playGame_delayedMove_waitsBeforeEnd`, `playGame_illegalMove_recordsFailure` |
| `scorePair` | `scorePair_allNineResults_mapsToFiveBins`, `scorePair_missingOrForfeit_excludesBothLegs` |
| `compute_pentanomial_sprt` | `computeSprt_pinnedVectors_matchesMomokuLlrAndBounds`, `computeSprt_lowerCrossing_favorsH0`, `computeSprt_upperCrossing_favorsH1` |
| `advanceSprt` | `advanceSprt_outOfOrderResults_waitsForPrefix`, `advanceSprt_knownSequence_crossesExpectedBound`, `advanceSprt_capWithoutDecision_isInconclusive` |
| `replayMatch` | `replayMatch_tamperedMove_rejectsGame`, `replayMatch_overshoot_reproducesScoredPrefix`, `replayMatch_changedVerdict_flagsMismatch` |
| `checkGames` | `checkGames_fiveOrOverline_appliesRuleAndFirstPly`, `checkGames_renjuDoubleThree_illegal` |
| `freezeEngine` | `freezeEngine_twoWeights_recordsEffectiveConfigAndDigests` |
| `makeSchedule` | `makeSchedule_duplicateOrMixedBook_rejectsBeforePlay` |
| `playOpeningPair` | `playOpeningPair_eachRule_reversesColors`, `playOpeningPair_realEngine_replaysBothLegs` |
| `playGame` | `playGame_timeoutOrCrash_invalidatesRunAndKeepsDiagnostics` |
| `runMatch` | `runMatch_slowFirstPair_sameDecisionAsSerial`, `runMatch_existingDirectory_preservesEvidence` |
| `replayMatch` | `replayMatch_missingDuplicateOrChangedClock_rejectsEvidence`, `replayMatch_changedPlan_rejectsRun` |
| CLI | `main_scriptedGames_reproducesAllDecisions` |
| `playGame` | `playGame_extraMove_invalidatesBothLegs`, `playGame_startTimeout_excludesPair` |
| `runMatch` | `runMatch_workerError_keepsPrefixAndDiagnostic`, `runMatch_lateFailure_invalidatesWithoutChangingPrefix` |
| `verifyGame` | `verifyGame_overBudget_rejectsClock`, `verifyGame_playAfterFive_rejectsContinuation` |
| `validatePlan` | `validatePlan_badLimitsOrPlyCap_refusesBeforeSearch` |

## Completion criteria

- Simulated games and a small real-engine smoke match exercise both colors
  under all three rules. Test timeouts, crashes, duplicate IDs, missing
  legs and late results. Flag invalid runs before making strength claims.
- Independent replay agrees on adjudication, exclusions, W/D/L, five bins,
  log-likelihood ratio (LLR) and stopping pair. Reordering worker completion
  produces the same decision for a fixed set of game records.
- Document commands, hypotheses, time controls, error rates, pair limits
  and a reproducible example of each terminal decision, including inconclusive.

## Results

2026-12-26. [Run, replay and reproduce the three decisions](../instruction/TEST-02-paired-sprt.md#run-and-replay).
No production engine or search changes.

### Verification

- CTest passed 436/436 C++ tests, 19/19 TEST-01 tests and 33/33 paired
  match tests on the AVX-512 VNNI test build. The assert sentinel aborted
  with exit 134. All 10 `engine_bench.py verify` cases matched the pre-task
  binary, including classical `13847260 / faff749a` and network
  `3640842 / d0c6a886`.
- The original and ported functions returned exactly the same LLR and
  bounds on 327 cases. Crossed the nine fixture histograms and 100 seeded
  histograms (Python `Random(42)`, five `randrange(400)` calls per row) with
  Elo hypotheses [0, 20], [−15, 2] and [−200, 200], α = .02 and β = .10.
  A separate 50-digit Decimal calculation bisected the multiplier divided
  by the total regularized count, then subtracted the two log likelihoods.
  Maximum absolute LLR difference over 324 nonempty cases was 8.53e−13.
  The three empty cases explicitly return zero before regularization.
- Scripted paired games reproduced both crossings at pair 3 and a draw-only
  inconclusive result at pair 4. Delaying the first worker gave the same
  scored prefix as serial play. With three workers the next two pairs went
  to the late log. Reversing the game lines did not change replay. Tests
  also cover duplicate or missing legs, late failures, clocks, crashes,
  extra replies, illegal moves, worker exceptions and altered evidence.

### Real-engine smoke

Both players used the same local test-build engine, mix9svq, one thread,
128 MiB, seed 42, one worker, one STC pair per rule. H0 = 0, H1 = +10,
α = β = 0.05. Draw at 225 plies. The final run used 100 ms per turn
plus 250 ms wall-clock grace. All six games ended in a five. Each replay
matched its original report byte for byte. No exclusions. All three
decisions were inconclusive. This checks the harness only.

| Rule | Opening | Plies, candidate Black / White | W/D/L | Bins | LLR |
|---|---|---:|---:|---|---:|
| Freestyle | stc-0113-opengen-8ply | 59 / 78 | 2/0/0 | 0 0 0 0 1 | +0.034712 |
| Standard | stc-standard-0717-opengen-6ply | 38 / 74 | 1/0/1 | 0 0 1 0 0 | −0.003698 |
| Renju | stc-renju-0582-opengen-6ply | 126 / 93 | 0/0/2 | 1 0 0 0 0 | −0.036079 |

The earlier 100 ms grace trial also exercised full-board draws and a
real failure. Both Renju Black players exceeded the 200 ms wall deadline
on their first move. The logs recorded 126 and 116 ms loading weights.
The whole pair was excluded with one candidate/black and one base/black
failure. Replay returned the same invalid report and exit 1. The new
250 ms grace trial used separate directories for all three rules. The
runs were kept separate under `build/test02/smoke-*` and `grace250-*`.
No LTC or UHO games or strength comparison were run.

### Provenance and adaptations

Source was mglyn/momoku `ec762459468a8b76e6039a806317c781e4e791c3`,
GPL-3.0-only, copyright 2024–2026 Momoku contributors.

- Copied `logistic_score`, `score_to_elo`, `_pentanomial_max_ll`, `SprtStats`
  and `compute_pentanomial_sprt` from `scripts/momoku_tune.py` into
  `scripts/sprt.py`. Added input checks and labeled lower and upper crossings
  H0 and H1 respectively. Adapted the gain, regression and equal-score
  cases from `tests/test_momoku_tune.py` into `tests/test_paired_match.py`.
- Adapted `play_opening_pair` to `scripts/match_game.py` with TEST-01's
  `scripts/piskvork.py` and the Rapfi Board oracle in `tests/opening_replay.cpp`.
  Adapted candidate points, ordered worker consumption and evidence checks
  to `scripts/paired_match.py`. The `audit_match_dir` behavior and
  `tests/test_match_integrity.py` informed local replay and integrity tests.
- Chose a fail-closed policy. The first failed pair stops scheduling.
  Any failed game invalidates the run, including overshoot, without
  changing a previously frozen prefix. The runner uses turn clocks or
  diagnostic fixed nodes. No UCI options or score adjudication were ported.
