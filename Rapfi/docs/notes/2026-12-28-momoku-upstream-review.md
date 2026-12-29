# Momoku, upstream `test` and FishTest: what RapfiMNT can use

2026-12-28. Analysis and final review only. The diagnostic builds used temporary copies.

| Source | State used |
|---|---|
| RapfiMNT | `d0bb6a0` plus the uncommitted tree of 2026-12-28, cited by function name |
| [Upstream test](https://github.com/dotb1ue/rapfi/tree/test) | Original [`bac4c82`](https://github.com/dotb1ue/rapfi/commit/bac4c82943ea6759cc4a51b5eaa4f95568e13077), 14 commits after `79f5d56` (0.45.2). At recheck [`c25f7b3`](https://github.com/dotb1ue/rapfi/commit/c25f7b31127bb3f96af250306a0f5c3624de23fa) replaced the tip. Both have parent `1dea50d`. |
| [Momoku](https://github.com/mglyn/momoku) | `58bb61d`, same engine source as the local checkout `ec762459` |
| [FishTest](https://test.pikafish.org/#/gomoku) | Original readings, 2026-12-28. The results API required login at recheck. No independent verification of the run records. |

**Reproduced** means rerun during this review. **Original** denotes measurements retained from
the first analysis. **FishTest** denotes the original transcription. **Claimed** denotes an
author's report. **Read** means source inspection. Elo intervals are reported at 95%.

## Short answer

1. [SEARCH-22](../todo/SEARCH-22-false-five-ply-wins.md) needs another design check. Both guards
   fix the four false claims in the fixtures. Upstream drops 1.86% of local five-ply claims in
   the recorded Renju searches. The narrow guard keeps those wins but drops a constructed win.
   The diagnostic solver also misclassifies a last-cell draw.
2. [CMD-05](../todo/CMD-05-input-errors.md) addresses an input loop that ignores `END` and
   malformed commands that can start a search or mutate the board.
3. [SEARCH-24](../todo/SEARCH-24-small-upstream-fixes.md) covers two upstream search fixes and
   an older enum correction. [SEARCH-23](../todo/SEARCH-23-null-move-stale-patterns.md) clears
   stale threat patterns. The recorded FishTest result bundles it with another change.
4. RapfiMNT drops the increment forecast. Unique blocks consumed 5.1–9.4% of time across the
   installed-config replays. Qualify [TEST-04](../todo/TEST-04-game-clock-matches.md) before
   deciding the strength of [SEARCH-25](../todo/SEARCH-25-game-clock.md).
5. [PERF-13](../todo/PERF-13-policy-score-cache.md) is an experiment. Hash hits do not imply a
   speedup. Upstream's heap for the policy tail is also distinct from local lazy sorting.
6. SEARCH-19 and SEARCH-20 already cover several useful ideas. The remaining Momoku gap is
   unexplained. Prioritize specific untested differences over repeating inconclusive trials.

Suggested order is SEARCH-22, CMD-05, SEARCH-24, SEARCH-23, TEST-04, SEARCH-25, PERF-13.
Resolve SEARCH-22 first or proceed with CMD-05 while its extra proof is being evaluated.

## Where RapfiMNT stands

| Comparison | Result | Level |
|---|---|---|
| Momoku against Rapfi 0.45.2, 10+0.1 | F15 +87.8 [72.3, 104.5], S15 +69.8 [56.4, 83.9], R15 +99.3 [80.8, 119.2] | FishTest |
| Same, 60+0.6 | F15 +62.3 [50.3, 74.9], S15 +66.5 [54.8, 78.9], R15 +89.0 [72.3, 106.8] | FishTest |
| RapfiMNT against Momoku, Standard, 1 s per move, 100 games | −17.4 [−57.7, +22.9], 20 wins, 55 draws, 25 losses | reproduced by [TEST-03](../todo/TEST-03-momoku-match.md) log replay |
| Nodes per second against the original upstream snapshot | 1.36–1.40 times (104 positions), 1.29–1.39 times (`BENCH`, 3 pairs) | original |

TEST-03 used fixed turns, only Standard and PGO on one side. It cannot explain or bridge the
62–99 Elo comparison to a different Rapfi version. TEST-04 enables controlled game-clock
comparisons. A new match must still be played.

The original speed comparison used matching non-PGO builds, weights, configuration and compiler
flags, one thread, 200,000 nodes per position, interleaved. Three processes shared a CPU at its
24 W limit. The ratios describe that workload only. Recheck fresh PGO builds under the
[measurement protocol](../process/measurement.md) before drawing release or strength conclusions.

## Errors confirmed in the local code

### False five-ply wins (SEARCH-22)

[`quickWinCheck`](../../game/wincheck.h) can report `mate_in(ply + 5)` from pattern counts.
The four-three shortcut misses `B_FLEX4`, which can be the defender's only double four
(`1dea50d`). Both shortcuts can miss a legal Renju Black four masked by `FORBID` (`ff0a541`).
A counter-four can interrupt the sequence. The position may still have a different win.

**Recorded searches, reproduced.** On the local tree, 160 positions per rule, one thread,
120,000-node limit, `s3`. Renju gave 17,530,841 nodes and 294,893 local five-ply claims.
These are calls, including repeated positions. Both comparisons remove the same four false
fixture claims and the narrow version keeps the two positive fixtures.

| Renju check | Dropped calls | Added calls | Distinct losses / additions | Shared controls checked across all rules |
|---|---:|---:|---:|---:|
| Upstream blanket guard | 5,493 (1.86%) | 11 | 2,628 / 6 | 240 |
| Narrow guard | 0 | 11 | 0 / 6 | 241 |

A separate repeat counted `o != n` before `record` and split on `o == VALUE_ZERO`.
Upstream's 5,504 differences include the additions. All distinct changed claims in this run
were wins for White. The [independent check](#independent-check-of-the-dropped-claims) proves
all 2,628 losses without the engine or solver. Of these, 63 histories contain search passes.
The control samples overlap. Neither is an exhaustive check of shared claims.

A separate temporary verifier also agreed on the six original fixtures, both extra cases and
all six distinct additions. It enumerated five-cell windows and checked Black fours by stone
set and real threes by legal extensions to straight fours, without engine pattern tables.
In fixture 6, `9,7` and `9,8` both win. The shortcut being tested is the four-three at `9,8`
with a legal quiet reply at `7,8`. Requiring the solver to return that particular first
move would conflate two different proofs.

**Counterexample to retention, reproduced.** In the [four forbidden corners](../instruction/SEARCH-22-false-five-ply-wins.md#additional-renju-cases)
position White wins at `11,11`. The four possible Black counters are illegal double fours
even after that attack. Local returns `29995` and narrow returns `0`. That loses a valid
shortcut. No remaining false positive was found with the narrow guard. Check legal counters
after the attack before recovering such wins. This extra step is untested.

**Why `B4` is a useful filter.** For a Black `FORBID`, test for a direction `>= B4`.
A single point can encode a same-line double four as `OL`. The relevant property is existence
somewhere on the line. In a possible exact Black five with three stones and two gaps, neither
outside neighbour is Black. Adding White stones can only remove such pairs. Choose the leftmost
participating gap on the line. A partner to its right cannot be skipped in favour of another
farther right, because the nearer gap would interrupt that five. In a temporary enumeration of
all 132,496 legal centre-empty directional keys (zero to five neighbours per side, edge padding),
all 6,012 with a right partner and no left partner had at least `B4`. The supplied `lines`
check over all 14,348,907 length-15 lines also missed zero fours. Raising the threshold to `F4`
missed 2,003,495. These tests cover the line filter. Whole-board legality is a separate question.

**Coverage and limits.** The original 15×15 random runs reported two local false claims
(one position and its continuation), 10,961 lost wins over 64.1 M positions for the blanket
guard and no lost wins over 55.0 M for narrow. Treat those as exploratory counts. `record`
deduplicates by hash and kind. The probe samples shared claims by local claim number
(1 modulo 4,096). It stops storing at 3,000 records per rule in `search` or per `gen` run.
Later omissions are absent from `unchecked`.
The solver also has a separate time limit. In the 45 s repeat, 25,204,129 Renju positions produced
4,316 differences but only 2,987 losses, four additions and nine controls were stored and
confirmed. Narrow saw nine additions and zero drops in 24,734,720 positions. Timing changes
the sample. Freestyle and Standard showed no differences in the recorded searches. The original
39.5 M random positions and 13,505 games also found none. Constructed cases reproduce the bug.

A temporary follow-up sampled 1,000 sequences per rule and square size 5–22, `FULL_BOARD`,
`mt19937_64(1908 + size + rule)`, random empty cells in whole or cropped boards, skipping
wins and illegal moves. The patch solver accepted all 87,310 narrow claims in 7,189,826
positions, including 25,166 Renju claims. This is a supplementary sample with shared Renju
legality code. The temporary driver is outside the supplied patch.

**Solver defect, reproduced.** `Solver::mate5` starts the no-threat branch with `win = true`.
If the attack fills the board without five, there are no replies to refute it. The solver
reports a win on a draw. See [recheck](#solver-and-counter-checks). Resolve full-board and
no-legal-reply adjudication explicitly before using this oracle for regression. The local
[referee](../../scripts/match_game.py) draws when Black has no legal move. Local AB step 19
and Momoku step 20 treat exhaustion of legal moves as a loss in ordinary search, subject to
search-specific limits. The oracle uses its own stones and five detection, but shares
`Board::checkForbiddenPoint` with the engine.

### Stale patterns after a null move (SEARCH-23)

Upstream `3a8737c`. A null move leaves `ss->moveP4` from an unrelated sibling move. Descendants read
it as if the pass had made a threat. The repeat used 160 positions per rule with a 120,000-node cap.

| | Freestyle | Standard | Renju |
|---|---:|---:|---:|
| Null moves | 61,514 | 7,224 | 21,180 |
| of them with a stale own four or better | 16,931 | 1,914 | 6,144 |
| Repeated-four extension reads | 210,780 | 352,094 | 374,698 |
| **Repeated-four condition changes if stale pass fields are cleared** | **9,175 (4.4%)** | **4,064 (1.2%)** | **12,418 (3.3%)** |
| Changed predicates in futility guard / attack LMR | 77 / 363 | 0 / 29 | 3 / 310 |
| QVCF changes after the depth and VC4 gates | 0 | 0 | 0 |

These are counterfactuals on the old tree. The patch's QVCF counter reports 46 / 0 / 3
differences in a subexpression. In [`MovePicker`](../../search/movepick.cpp), that history
test matters only for `!vcfOnly && depth < DEPTH_QVCF_FULL`. A repeat with this gate gave
546,075 / 451,514 / 517,497 eligible reads with zero pass frames.

The recorded FishTest non-regression trial at 10+0.1 bundled
[singular-search restoration](https://github.com/dotb1ue/rapfi/commit/405ca6296753037cf23d1c8d14167f46e3a6742f) and
[null-move clearing](https://github.com/dotb1ue/rapfi/commit/fd1e9cb2d49c84aad3bc24e336d1534759aa1175). The parent relationship
is confirmed from the commits. F20 +2.09 [−1.82, 5.93] and S15 +0.94 [−1.36, 3.19] passed
non-regression. F15 −1.59 [−3.66, 0.50] and R15 −1.44 [−3.90, 1.04] were undecided after
50,000 games. No isolated result was identified for `3a8737c`. Test it separately.

### Small fixes (SEARCH-24)

- `findB4InLine` in `game/movegen.cpp` (`140bc17`): in Freestyle it can return the wrong completion
  of a four-three, so the true block is missing from the defence list. 5 of 186,091 calls, four distinct records. The
  [guide's position](../instruction/SEARCH-24-small-upstream-fixes.md) recovers `4,11`. The
  root result was unchanged there. The diagnostic bundles other changes at search level.
- `SearchEngine::tryTrivialBestmove` (`7dfcb38`): when Black's only block in Renju is a foul, the
  engine plays the first empty square even if that is the foul itself. On the PGO release
  it answers `0,0` while `YXSHOWFORBID` lists `0,0`. The original upstream run gave `6,0`.
  The game is lost anyway.
- `enum Value` has no fixed underlying type (`10cb90b`). A window of 60,002 is outside its range,
  which Clang's enum sanitizer diagnosed on a runtime read. This fix predates `79f5d56`.

### Input handling (CMD-05)

The review repeated these cases on the PGO release. Error rates depend on the host and
output reader. Each of the eight inputs in the first two rows produced 712–741 unknown-command
errors before the harness stopped it at 0.85 seconds, including startup.

| Input | Result |
|---|---|
| `INFO TIMEOUT_TURN abc`, `INFO MAX_NODE x`, `INFO MAX_DEPTH 3000000000`, `TURN a,b`, `YXNBEST q` | `ERROR Unknown command:` about 870 times a second, forever. `ABOUT` and `END` are ignored |
| the value is missing: `INFO RULE`, `START`, `TURN` | the same |
| `TURN 3,`, `YXNBEST q` | both can start a search on a malformed line |
| `TAKEBACK q` after a one-stone `YXBOARD` | prints `OK`, undoes the move and enters the error loop |
| `INFO PONDER 0`, `INFO FOO 1 2 3` | every value is run as a command. `INFO FOO BEGIN` starts a game |
| `INFO MAX_NODE -1`, `INFO MAX_NODE 18446744073709551615`, `INFO TIME_LEFT 2147483647` | correct |

Upstream added the `INFO PONDER` alias (`faa9c14`) and bounded the `TIME_LEFT` and
`TIME_INCREMENT` reads in `17e9e7d`.
Other formatted reads remain vulnerable. Validate single-line commands before dispatching
their effects. Preserve multiline command boundaries.

## Game clock (SEARCH-25)

Original four Standard replays of TEST-03 games 0, 1, 3 and 13. One side per game, one thread,
`MAX_MEMORY` budget 64 MiB. The script starts at ply five even on seven-ply openings, ignores
fouls and continues after flags. Its label means no own five and one opposing winning cell.
This measures spending on fixed positions. It cannot adjudicate a game.

| 10 s + 0.1 s | Mean, plies 5–14 | Time on a unique forced block | Left at the end |
|---|---:|---:|---:|
| RapfiMNT, installed config | 594 ms | 7.0% | 2.4–3.1 s |
| RapfiMNT, `num_iteration_after_singular_root = 4` | 584 ms | 0.5% | 2.5–3.4 s |
| Upstream `test` | 821 ms | 0.1% | 0.8–1.2 s |
| Momoku | 587 ms | 0.0% | 0.8–1.4 s |

| 14 s, no increment | Time on a unique forced block | Left at the end |
|---|---:|---:|
| RapfiMNT, installed config | 9.4% | 0.5–2.2 s |
| RapfiMNT, `num_iteration_after_singular_root = 4` | 0.2% | 0.5–1.6 s |
| Upstream `test` (its new clock needs an increment) | 8.0% | 0.5–1.0 s |

Reproduced on the installed PGO binary with private coordinates. The 23 unique blocks in
182 replayed turns cost 5.1% at 10+0.1 and 8.7% at 14+0. Setting
`num_iteration_after_singular_root = 4` gave 0.4% and 0.2% respectively. Zero flags in these
four runs. The installed setting of 24 is a limit subject to other stops. The built-in 4
affects other singular roots as well. This proxy does not isolate a one-pass change.

`getOption` discards `TIME_INCREMENT`. The manager still includes earned increments in
`TIME_LEFT`. The replay alone cannot explain the unused balance. The
[SEARCH-25 guide](../instruction/SEARCH-25-game-clock.md) separates protocol, one scored
block, budgeting and iteration cadence. Its zero-increment block trial extends upstream.
Momoku shares parameter values but differs in horizon and score blending. Record provenance
and keep GPL-3.0-only notices and terms for material adapted from Momoku.

The evidence for the [upstream clock](https://github.com/dotb1ue/rapfi/commit/17e9e7d9c1b54cfe76a285814882c81329cc60b7) has different baselines.

- +32.4 Elo over `d417c10` in 768 games at 10+0.1 (claimed by the author). The schedule,
  half-ply iterations and one scored pass on a unique block were tested together.
- The bundle with two speedups and the Renju fixes at 10+0.1 scored F15 +40.3 [30.5, 50.5], F20 +59.4 [44.2,
  75.0], S15 +23.8 [16.5, 31.1], R15 +31.7 [21.8, 41.6] (FishTest). No 60+0.6 result identified.
- Upstream still lost 54.9 Elo to Momoku in 384 games (claimed).
- One scored iteration for a unique block alone scored F15 +2.03 [−0.93, 4.99] (FishTest, inconclusive).

TEST-03 and the TUNE runs used a fixed time per move and cannot validate these changes.

## Upstream `test`, commit by commit

| Commit | Content | Local |
|---|---|---|
| `1dea50d`, `ff0a541` | five-ply win check | SEARCH-22, retention case still open |
| `3a8737c` | null move patterns | SEARCH-23 |
| `140bc17`, `7dfcb38` | Freestyle block, lost Renju root | SEARCH-24 |
| `17e9e7d` | increment clock | SEARCH-25 |
| `25c99b8` | policy score cache, +1.55% claimed | PERF-13 |
| `faa9c14` | `INFO PONDER` alias | CMD-05 |
| `4a8bb31` | Renju win when the only block is a foul | not opened, see below |
| `d417c10` | compact ray updates, +7.29% claimed on AVX2 | no counterpart: EVAL-03 resolves the rows from a precomputed plan |
| `dd3b9dc` | heap for the policy tail, +2.4% claimed | PERF-06/09 defer `fastPartialSort` after a lazy prefix. A heap remains untested. |
| `4c054b1` | stop before count-pruned moves | PERF-05 |
| `6c5c85f` | clear `thinking` before the move is printed | CMD-01 |
| `bac4c82` (old tip) | keep the second root move's depth | F15 −5.26 [−14.34, 3.79] is inconclusive |
| `c25f7b3` (replacement tip) | separate shallow ordering and LMR history feedback | distinct from local continuation ordering, strength unverified |

Older upstream commits that are not local: `cf30284` (reuse worker boards, matters only for very
short searches), `a6ab252` (MCTS blend weight cache, no number given), `a85fda8` (policy row masks,
the local AVX-512 path has its own). `c4fd19c` (sum the four new rows at the centre) is already in
`Accumulator::move`.

Upstream rewrote its history. `b8455f7`, our last sync base, is not an ancestor of
`test` (merge base `1387d11`), so `git log b8455f7..test` lists old commits as new. The method of the
[sync note](2026-12-14-upstream-test-sync.md) still works, because it applies the difference between
two trees. If needed fetch `b8455f77b93788502ee452180d6ed0ceaaed7066` from upstream or
check pull request #43. The original dry run for `79f5d56` had conflicts in five engine files.

## Do not retry without a new reason

These are prioritization decisions. An inconclusive result leaves the effect unresolved.
FishTest numbers below are the original readings for upstream Rapfi, generally 10+0.1 in
F15, F20, S15, R15 order. They do not establish the effect in RapfiMNT. Most lack a run
ID or export. “In use” reflects an upstream test title only. Momoku's own reports come from
[architecture section 4](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/docs/ARCHITECTURE.md).
The rows naming functions or fields were checked selectively in Momoku
[search.cpp](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/search.cpp), [move.cpp](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/move.cpp) and
[tt.cpp](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/src/tt.cpp). Its search depth unit is a half ply. There was no line-by-line
comparison. Specific local differences matter for these decisions.

- [`parameter.h`](../../search/ab/parameter.h) uses `3 + floor(depth^1.30)` at integer
  depths ≥ 1 for move-count pruning, halves the threshold when unimproved, subtracts a
  full ply for improving futility and already clamps policy-based reductions.
- [`search.cpp`](../../search/ab/search.cpp) keeps null moves, fail-high adjustments and
  a separate VCF search. The four-three guard protects reverse futility at step 8.
  The step 7 razor has no such guard. After singular exclusion the code resets `skipMove`
  without restoring `moveP4`. The aspiration loop starts symmetrically and widens on failure.
- [`history.h`](../../search/history.h) has two predecessor rows. The strong-cutoff experiment
  and TT threat credit are separate opt-ins in [SEARCH-21](../todo/SEARCH-21-tt-threat-history.md).
  [The TT](../../search/hashtable.cpp) stores integral depth and uses generation age for
  replacement. A test title alone does not identify an equivalent implementation.
- Momoku's rejected 21-parameter trial says little about the smaller local
  [SPSA setup](../instruction/TUNE-01-spsa.md). Revisit a trial only with a specific
  difference in conditions, implementation or evidence.

| Idea | In Momoku (claimed) | In Rapfi (FishTest) |
|---|---|---|
| Strong cutoff bonus (SEARCH-21 switch B exists locally, default off) | `compute_history_bonus_depth` | +0.40 [−2.29, 3.09], −4.56 [−9.71, 0.62], −1.90 [−4.65, 0.87], +1.18 [−2.20, 4.56] |
| Linear move count pruning | `computeLmpLimit` | −1.64, −12.60 [−22.17, −3.06], −7.97, −1.90 |
| History context bonus | in use | −2.66, −0.99, −0.68, −5.62 |
| Bounded policy credit | in use | −2.65, −1.24, +0.26, +1.66 |
| Reverse futility midpoint | Step 7 returns `(eval + beta) / 2` | −5.64, +5.13 [0.80, 9.45], −2.48, +1.67 |
| Four-three razor guard | Step 6 checks `!opHasT4H3` | −0.72, −4.50, −1.07, −2.18 |
| Tuned reply ordering | `cont1HistoryPct`, `cont2HistoryPct` and `counterMoveBonus` in scoring. Exact trial settings unknown. | −2.20, −2.71, −6.36, −1.07 |
| Omit null move probes | zero FIX_NMP triggers at depths 12–18 | −6.26, +1.50, +0.42, +2.90 [−0.43, 6.23] |
| Fractional TT cutoffs | `can_tt_cutoff` compares fractional depths. `encode_tt_depth` stores eighths of a ply. | −5.65, +1.81, +0.86, −0.16 |
| Half-ply improving futility | `compute_rfp_margin` subtracts one extra half ply when improving | F15 −9.10 [−19.11, 0.86] |
| Principal variation depth floor | – | F15 −12.05 [−21.30, −2.87] |
| Restore patterns after the singular search | – | F15 −4.23 [−8.96, 0.49] |
| Correction history | −5.13, −20.02, +1.03 | – |
| ProbCut | −8.43 | – |
| Fail-high reduction | −9.46, −12.94 | removal gave R15 −8.53 [−17.09, 0.08] in July 2024, inconclusive |
| Faster TT ageing | −10.22 | – |
| Four-ply continuation history | −21.74 | – |
| Wider or asymmetric aspiration windows | −0.69 and −1.37 on game clocks, −7.66 to −8.06 with an early bailout at fixed 400 ms, +2.66 with a late bailout at fixed time | – |
| SPSA over 21 parameters | −2.22 | – |

Other recorded trials also lack an established gain.

- all rules: root retry cap (−3.6, −16.0, −21.1, −21.4), stable move time forecast (−8.7, −1.7, −1.6,
  −5.1), extended PV scout (−0.9, −5.1, +2.1, −0.1), unseeded cut nodes (+0.3, +3.4, −4.3, −0.4),
  upper-bound-only former PV (−1.4, +2.4, +1.1, −8.2), root reversal window (−0.1, −0.5, −1.3, −2.8),
  tempering a repeated static VCF cutoff (+0.1, +2.4, +0.5, +2.8);
- F15 only, all within ± 2: smaller reduction penalty for open-four defences, deferring distant quiet
  moves, scoring countermoves against four-three threats, carrying continuation history between turns,
  earlier PV inheritance from the TT, restoring the PV after an exclusion search.

**Already local** (source checked). These estimates are on upstream baselines. The
[continuation](https://github.com/dotb1ue/rapfi/commit/27bdc56c4880ce328d2c01b4c2dd07f3749fb750)
and [guard](https://github.com/dotb1ue/rapfi/commit/dcf150702ba064bc8dd5702cd21b3843338b6c7d)
commit messages corroborate the 10+0.1 point estimates in 61,266 and 69,340 games,
respectively, including the +1.18 S15 continuation run. The guard was tested on top of
continuation. The other intervals and long-clock results still need the FishTest records.

| Change | 10+0.1 | 60+0.6 |
|---|---|---|
| Conservative cutoffs together (`ab6146b`, `74e720d`, SEARCH-20) | +6.05 [2.24, 9.83], +11.31 [4.87, 17.73], +6.71 [2.75, 10.65], +12.06 [6.03, 18.08] | +0.17 [−2.01, 2.35], +13.92 [6.74, 21.10], +3.13 [0.84, 5.39], +4.14 [1.01, 7.23] |
| Continuation history (`27bdc56`, SEARCH-20) | +6.25 [2.49, 10.00], +11.37 [4.91, 17.80], **S15 undecided in two runs** +1.84 [−0.82, 4.51] and +1.18 [−1.37, 3.73], +8.64 [3.69, 13.58] | near zero, undecided |
| Opponent four-three guard (`dcf1507`, SEARCH-19) | F15 undecided +2.13 [−0.55, 4.80], +11.56 [5.04, 18.06], +9.63 [4.97, 14.28], +3.68 [0.30, 7.05] | with continuation history +10.1, +10.1, +6.2, +9.6 |

[SEARCH-20](../todo/SEARCH-20-upstream-ab-ports.md) also records the separate cutoff trials.
[AB search](../../search/ab/search.cpp) returns the discounted futility value and softens
unsearched non-PV stand pat. The four-three guard is in `trustsFutility`. The forced VCF
countercheck reply (`844c07f`, recorded +1.4, +0.8, +6.8, +2.5) is local with a VCN exception.
[Move ordering](../../search/movepick.cpp) uses continuation scores while LMR reads raw history.

At non-PV nodes of depth ≤ 4 local search selects the small Mix10 policy head. Recorded
10+0.1 results were +8.05 [3.59, 12.49], +4.43 [0.12, 8.74], +3.73 [0.83, 6.59] and
+0.88 [−2.61, 4.36]. The 60+0.6 result was undecided.
It does nothing with the installed mix9svq networks.

## Looked at and not opened

- **`4a8bb31`, Renju forbidden-block proof.** A separate proof shortcut. The search should find most of these
  wins by playing the four, but that was not measured. Upstream gives no strength number and limits it
  to neural alpha-beta. Decide after SEARCH-22.
- **Candidate range.** The installed `config.toml` uses `full_board`, the upstream example uses
  `square3_line4`. At equal nodes on 123 positions the median speed ratio is 1.005 to 1.02 and the
  mean depth difference −0.33 to +0.12, which gave no clear speed case in that original setup. A strength test
  needs no code: `paired_match.py run --candidate-config`.
- **Momoku branches.** The original review listed 16 `feat/*` and `exp/*` experiments
  without identified results. Their strength remains open.
- **SEARCH-18** stays closed by the user's decision.

## For the reviewer

### Setup

Run this inside the repository. It works on a copy in a temporary directory. The installed config flips
the Y axis, so every coordinate in these documents needs the private config made here.

```sh
R=$(git rev-parse --show-toplevel)/Rapfi
E=$R/docs/notes/2026-12-28-momoku-upstream-review
ENGINE=$R/build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
W=$(mktemp -d)
ln -s "$R"/build/yixin-net/*.lz4 "$R"/build/yixin-net/*.bin "$W"/
sed -e 's/^coord_conversion_mode = .*/coord_conversion_mode = "none"/' \
    -e 's/^default_thread_num = .*/default_thread_num = 1/' \
    "$R"/build/yixin-net/config.toml > "$W"/config.toml
mkdir "$W"/src
tar -C "$R" -cf - --exclude=./build --exclude=./.codegraph . | tar -C "$W"/src -xf -
patch -d "$W"/src -p1 < "$E"/win_check_probe.patch
cmake -S "$W"/src -B "$W"/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DUSE_SSE=ON -DUSE_AVX2=ON -DUSE_AVX512=ON -DUSE_VNNI=ON -DUSE_BMI2=OFF
ninja -C "$W"/b probe
cd "$W"
```

[`win_check_probe.patch`](2026-12-28-momoku-upstream-review/win_check_probe.patch) adds the diagnostic
target `probe` with the solver, the upstream check and the counters. It is not meant to be merged.

The `useNew` search switch also changes the null move and Freestyle move generation. Use
the static output for SEARCH-22. `s3` selects `SQUARE3_LINE4`, `full` selects `FULL_BOARD`.
Keep each `false_claims.txt` before another `search` overwrites it.

| Claim | Recheck after setup |
|---|---|
| Four false claims and two positive fixtures | `b/probe check "$E"/positions.txt 20000`, repeat with `NARROW=1` |
| New retention failure and forced legal counter | [Two extra fixtures](../instruction/SEARCH-22-false-five-ply-wins.md#additional-renju-cases) |
| Exploratory Renju sample | `b/probe gen 2 1 s3 45`, repeat with `NARROW=1` |
| 15-cell line coverage | `b/probe lines` |
| Recorded losses and stale patterns | Run the two searches below |
| Spending at 10+0.1 and 14+0 | [Replay commands](../instruction/SEARCH-25-game-clock.md#measure-first) |
| TEST-03 report | `python3 -B "$R"/scripts/paired_match.py replay --output "$R"/build/momoku100/match --checker "$R"/build/x64-clang-AVX512VNNI-tests/rapfi_tests` |
| Policy hash hits at 300,000 nodes | [First 40 per rule](../instruction/PERF-13-policy-score-cache.md#reproduce-the-hit-estimate) |
| Freestyle defence, Renju loss and enum | [SEARCH-24 inputs](../instruction/SEARCH-24-small-upstream-fixes.md), `b/probe b4 b4.txt 20000` for the first |
| Malformed input | [CMD-05 inputs](../instruction/CMD-05-input-errors.md#reproduce-before-editing) |

### Independent check of the dropped claims

```sh
b/probe search "$E"/recorded_positions.txt 120000 s3 120
cp false_claims.txt dropped.txt
NARROW=1 b/probe search "$E"/recorded_positions.txt 120000 s3 120
```

To count raw additions directly, in a temporary setup insert
`if (o != n && o == VALUE_ZERO) std::cerr << "added" << std::endl;` before
`C[R].calls++` in `src/game/probe.h`, include `<iostream>`, rebuild `probe` and count the
`added` lines on stderr for each run. Subtract that count from total disagreements.

The uppercase `PASS` is a header marker. Lowercase `pass` consumes a turn. The probe's
coordinate loader cannot replay these histories directly. For each White-to-move position,
exclude any exact Black five attainable in two moves, even granting Black every empty cell.
Then find a White move `m` such that after **every** Black reply `r` some White follow-up `t`
leaves at least two distinct winning cells. Black can occupy only one. This sufficient test
works for these losses specifically. Run with Python assertions enabled.

```sh
python3 - <<'PY'
from collections import defaultdict
from itertools import permutations

lines = []
for x in range(15):
    for y in range(15):
        for dx, dy in [(1,0), (0,1), (1,1), (-1,1)]:
            def cell(i):
                a, b = x+i*dx, y+i*dy
                return a+15*b if 0 <= a < 15 and 0 <= b < 15 else None
            if cell(4) is not None:
                lines.append(({cell(i) for i in range(5)}, {cell(-1), cell(5)}))

seen = set()
for row in open("dropped.txt"):
    rule, size, *hist = row.split()
    hist = [p for p in hist if p != "PASS"]
    assert (rule, size) == ("2", "15") and len(hist) % 2 == 1
    black, white = set(), set()
    for i, p in enumerate(hist):
        if p != "pass":
            x, y = map(int, p.split(","))
            assert 0 <= x < 15 and 0 <= y < 15 and x+15*y not in black|white
            (black, white)[i%2].add(x+15*y)
    seen.add((frozenset(black), frozenset(white)))
    moves = defaultdict(lambda: defaultdict(set))
    for line, ends in lines:
        assert line & white or ends & black or len(line-black) > 2
        if not line & black and len(line-white) == 3:
            for m, t, f in permutations(line-white):
                moves[m][t].add(f)
    empty = set(range(225))-black-white
    assert any(all(any(t != r and len(fs-{r}) >= 2 for t, fs in replies.items())
                   for r in empty-{m}) for m, replies in moves.items())
assert len(seen) == 2628
print(len(seen), "distinct White wins")
PY
```

### Solver and counter checks

```sh
echo '0 5 0,0 0,1 0,2 0,3 0,4 1,1 1,0 1,3 1,2 2,0 1,4 2,2 2,1 2,4 2,3 3,0 3,1 3,2 3,3 3,4 4,0 4,1 4,2 4,3' > draw.txt
b/probe check draw.txt 0
```

Only `4,4` is empty. Black cannot make five there. Both static checks print zero, the
solver reports a win. For the QVCF gate and the `F4` negative control use a separate
temporary setup or run the following last. These edits affect only the diagnostic copy.

```sh
sed -i 's/if (Probe::on) { auto \&pc = Probe::C\[Rule\]; pc.qvcfReads++;/if (Probe::on \&\& !vcfOnly \&\& depth < DEPTH_QVCF_FULL) { auto \&pc = Probe::C[Rule]; pc.qvcfReads++;/' "$W"/src/search/ab/search.cpp
sed -i 's/has |= q >= B4;/has |= q >= F4;/' "$W"/src/tests/probe_main.cpp
ninja -C "$W"/b probe
NARROW=1 b/probe search "$E"/recorded_positions.txt 120000 s3 120
b/probe lines   # expected exit 1 with F4
```

[`positions.txt`](2026-12-28-momoku-upstream-review/positions.txt),
[`recorded_positions.txt`](2026-12-28-momoku-upstream-review/recorded_positions.txt) and
[`clock_replay.py`](2026-12-28-momoku-upstream-review/clock_replay.py) are next to the patch.

The review did not run new strength games, a fresh PGO speed comparison or the engine unit
suite. The original random and recorded sets were 15×15. Momoku's search was not compared
line by line. The FishTest run data still need an authenticated export.
