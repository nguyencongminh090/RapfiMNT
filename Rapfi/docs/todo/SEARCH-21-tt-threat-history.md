# SEARCH-21 — Test TT threat history and a strong cutoff bonus

**Status:** done 2026-12-26 · both switches off by default

**Class:** B (alpha-beta move ordering)

**Suggested Codex effort** · High

[Execution guide](../instruction/SEARCH-21-tt-threat-history.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Decision

[Momoku PR 127](https://github.com/mglyn/momoku/pull/127) reports a gain for two history changes together
on held-out Freestyle games. Rapfi currently gives history credit only to
quiet TT cutoffs and uses depth alone for ordinary best-move bonuses.
Test whether rewarding informative threats and unusually strong cutoffs
improves Rapfi’s move ordering enough to win more games at equal time.

Port `select_tt_cutoff_history_bucket` and `compute_history_bonus_depth`
from Momoku’s `src/search.cpp` into Rapfi’s `HistoryTracker`. Adapt the
boundary tests to Rapfi’s pattern types and depth units. Run four variants
against one baseline with the same opening schedule and settings. Keep
the two switches independent.

| Variant | TT attack history | Extra depth for strong ordinary cutoffs |
|---|---|---|
| Control | Off | Off |
| A | On | Off |
| B | Off | On |
| A+B | On | On |

## Tests to write before implementation

| Function | Test cases |
|---|---|
| `HistoryTracker::updateTTMoveStats` | `updateTTMoveStats_attackFailHigh_rewardsAttackOnce`, `updateTTMoveStats_attackFailLow_penalizesAttackOnce`, `updateTTMoveStats_quietMove_preservesKillerBehavior` |
| TT exclusions | `updateTTMoveStats_passOrOccupied_skipsHistory`, `updateTTMoveStats_opponentFive_skipsAttack`, `updateTTMoveStats_forbiddenBlackMove_skipsAttack`, `updateTTMoveStats_shallowThreat_neverReversesSign` |
| `HistoryTracker::updateBestmoveStats` | `updateBestmoveStats_marginAtThreshold_usesNormalBonus`, `updateBestmoveStats_strongCutoff_addsOnePly`, `updateBestmoveStats_shallowNode_usesNormalBonus`, `updateBestmoveStats_balanceRoot_preservesRawValue` |
| `MainHistory::update` | `update_validPredecessors_updatesBothRowsOnce`, `update_missingPredecessor_keepsPassRowZero` |

## Completion criteria

- After [TT-01](TT-01-empty-entry.md), establish a clean baseline separate
  from [PERF-10](PERF-10-ab-node-cost.md). With both switches off, match
  all ten search checks. With each enabled, run live-assert tests, record
  AB changes and check unaffected MCTS and VCN paths.
- Use [TEST-01](TEST-01-opening-books.md) and [TEST-02](TEST-02-paired-sprt.md)
  for color-paired, clocked STC screening. Freeze the selected variant before
  an independent LTC test. Report Freestyle, Standard and Renju separately.
- Record costs, pair counts, effect estimates and stopping decisions. Keep
  current defaults for inconclusive or losing results. A rejected change
  is a valid outcome.

## Protocol frozen before play · 2026-12-26

Use one AVX-512 VNNI engine with independent opt-in `[search]` flags.
Compare A, B and A+B to off/off on identical TEST-01 STC schedules (seed
21021), separately by rule. Primary comparison is A+B vs control in
Freestyle. The single-switch comparisons are exploratory. Advance A+B
unless it favors H0 in the primary screen. If it does, advance the
single switch with the higher Freestyle score (A on a tie), unless both
favor H0. Freeze the choice before opening the independent LTC schedules
(seed 21022). Retain defaults unless the candidate favors H1 in LTC in
all three rules. A capped run is a pilot with limited power.

Use TEST-02 clock mode, mix9svq, one thread, 128 MiB, draw ply 225,
4 workers, 50 ms/turn STC (16–32 pairs per comparison), 150 ms/turn
LTC (8–16 pairs), 500 ms wall grace for network loading. Use the
runner's logistic pentanomial SPRT, H0 = 0, H1 = +10 Elo, α = β = .05,
0.1 per bin for likelihood only, bounds ±2.944439. Stop at first
eligible crossing or cap. Exclude both legs on failure, halt and retain
invalid runs separately. Replay all runs before using results.

Additional boundary tests before implementation

- `readSearch_historySwitches_parseIndependently`
- `updateTTMoveStats_legalBlackThreat_rewardsAttack`, `updateTTMoveStats_whiteFour_rewardsAttack`,
  `updateTTMoveStats_quietFailLow_preservesKiller`, `updateTTMoveStats_disabled_skipsAttack`,
  `updateTTMoveStats_opponentFlexFour_allowsAttack`
- `updateBestmoveStats_mateAgainstInfinity_usesNormalBonus`,
  `updateBestmoveStats_deepCutoff_capsBonus`, `updateBestmoveStats_disabled_usesNormalBonus`,
  `updateBestmoveStats_strongCutoff_scalesPenalties`, `historyStats_vcn_keepsOriginalDepthAndBuckets`
- Additional Renju and predecessor checks after initial verification
  `updateTTMoveStats_falseForbiddenBlack_preservesQuietBucket` and
  `update_onePredecessor_updatesReplyOnly`.

### Power check and supplementary analysis before LTC

The original caps make these fixed-size screens in practice. Even all
WW gives TEST-02 LLR +0.916 at 32 pairs and +0.462 at 16 pairs. For a
target score p above .5, mixing any H1 distribution with mass at LL
by a factor .5/p yields a feasible H0 distribution. Thus even the
upper bound (pairs + 0.5) × log(2p) falls short. The converse bound
uses WW and −log(2(1−p)). Do not use a capped decision to argue a tie.

Keep the registered stopping and default rules. Before any LTC play,
add a supplementary fixed-sample check for the selected variant at all
16 pairs per rule. Report the two-sided exact sign-flip probability for
the total pair score minus 16, conditional on the magnitudes of the
pair deviations from a split. Assume exchangeable engine labels within
each independent opening under the null. Report all three raw p-values,
with .05/3 for a familywise .05 check. This can flag large effects
despite the pilot cap. It does not override the SPRT.

## Implementation and checks · 2026-12-26

Used mglyn/momoku `ec762459468a8b76e6039a806317c781e4e791c3`
as a behavioral reference. No source or fixtures copied. Adapted
`src/search.cpp` decisions `select_tt_cutoff_history_bucket` and
`compute_history_bonus_depth` in [HistoryTracker](../../search/ab/history.cpp)
and the `tests/search_tests.cpp::test_tt_threat_history_contracts` boundaries
in [ab_history_tests.cpp](../../tests/ab_history_tests.cpp).

- A uses the same attack threshold as Rapfi's move picker. A static Renju
  Black `FORBID` ranks below that threshold. Reject a real foul, leave a
  legal false positive in its existing quiet bucket. Only TT attacks
  get a magnitude floor of 1 because the shallow quadratic goes negative.
  The TT bounds, depth checks, quiet killer logic and counter moves are unchanged.
- B maps Momoku depths 3 → 5 half-plies to 1.5 → 2.5 plies when the
  margin strictly exceeds 100. It uses the ordinary node's raw best
  score and beta, including the existing cap on the resulting bonus and
  matching maluses. Balance roots keep their original depth. Both switches
  bypass VCN.
- Saved the post-TT-01 engine from the working tree at `d0bb6a0` plus
  pending PERF-09 and TT-01 changes. Its SHA-256 matches `build/tt01/new`
  (`c5d4447cb876e4c84bbea9fad7991891fa40dc8dcc51858450b4d9a40d40a1ee`).
  No PERF-10 changes. The first attack fail-high test failed on this code
  at the raw attack entry. The assertion sentinel aborted as expected.
- One Clang AVX-512 VNNI optimized test build without LTO or PGO for
  all four arms. Engine SHA-256
  `1486af411f7cbfc23cf01dc9d239b5a618cebe3839ea1b4677f552cdbf51ac27`.
  The replay checker in `build/search21/checker` has SHA-256
  `43600249803a988c2d959120f91c224e6c631998bb9da9e3eb30e3423ef7e391`.
  This checker predates two extra history fixtures. The final live-assert
  suite passed 462/462 tests in each configuration, including 26 history
  cases. CTest also passed 19 opening and 33 match tests. Corrected a
  [Renju test setup](../fix-log.md#2026-12-26--renju-tt-history-fixture-masked-a-foul-check-search-21)
  that masked a legal quiet update. The final engine matched the archived
  match executable byte for byte.

| Switches | Classical BENCH nodes / hash | mix9svq BENCH nodes / hash | MCTS including VC3, VC2 | AB VCN rows |
|---|---|---|---:|---:|
| Off | 13847260 / faff749a | 3640842 / d0c6a886 | 8/8 | 24/24 |
| A | 10390026 / ef40f17f | 3075836 / 81e2a2ef | 8/8 | 24/24 |
| B | 12370266 / 106bcadf | 3233308 / 697f263a | 8/8 | 24/24 |
| A+B | 11564501 / ee4d92fd | 3334089 / 769b5098 | 8/8 | 24/24 |

All ten checks match with both flags off. Both history changes reorder
AB moves, so the changed trees cannot establish a speed or strength gain.
All depth-10 AB VCN rows matched on evaluation, depth, nodes and move.

### Fixed-node diagnostics

Single-thread mix9svq, 200,000 requested nodes on the three-stone
`engine_bench.run_search` position. TT counts include cutoffs with no
usable move. The +/− columns count new TT attack updates. First counts
ordinary beta cutoffs with move count one. Strong counts B depth boosts.
Δ columns sum signed changes to raw main history after damping, including
maluses, excluding continuation rows.

| Rule | Arm | TT | TT +/− | Ordinary | First | Strong | Attack Δ | Quiet Δ |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Freestyle | Off | 9149 | 0/0 | 36528 | 32086 | 0 | 735986 | -2572768 |
| Freestyle | A | 8469 | 3038/81 | 38536 | 34445 | 0 | 753095 | -1701425 |
| Freestyle | B | 8830 | 0/0 | 38438 | 34229 | 15524 | 892344 | -1440848 |
| Freestyle | A+B | 8341 | 3086/62 | 38130 | 34103 | 15447 | 844751 | -1890410 |
| Standard | Off | 11714 | 0/0 | 33032 | 28474 | 0 | 722280 | -1823656 |
| Standard | A | 11835 | 4077/49 | 34316 | 29739 | 0 | 764144 | -1382336 |
| Standard | B | 10386 | 0/0 | 33176 | 28797 | 13233 | 778437 | -1569287 |
| Standard | A+B | 12387 | 4240/63 | 33922 | 29400 | 14248 | 680137 | -1466921 |
| Renju | Off | 11242 | 0/0 | 36801 | 32455 | 0 | 747011 | -1764827 |
| Renju | A | 7492 | 2610/66 | 37664 | 33617 | 0 | 752062 | -1520683 |
| Renju | B | 7884 | 0/0 | 37032 | 32822 | 15190 | 743787 | -1871132 |
| Renju | A+B | 10127 | 3781/66 | 37492 | 33364 | 15178 | 688859 | -1999113 |

### Clocked screening and freeze

TEST-01 revalidated 15,360 openings from the pinned revision. All six
serialized schedules matched the existing imports byte for byte. TEST-02
used the same opening IDs and color order across arms within each rule.
All nine STC runs stopped inconclusive at the 32-pair cap. The 576 games
replayed with no failures, exclusions or late pairs. Scores are from
the candidate side. Elo and nominal 95% error are descriptive.
The middle bin combines a win and a loss with two draws.

| Rule | Arm | Pairs | W/D/L | LL LD split WD WW | Score | Elo ± err95 | LLR |
|---|---|---:|---:|---|---:|---:|---:|
| Freestyle | A | 32 | 32/8/24 | 4 3 13 5 7 | 56.25% | +43.7 ± 77.8 | +0.249 |
| Freestyle | B | 32 | 29/12/23 | 3 6 11 6 6 | 54.69% | +32.7 ± 74.7 | +0.196 |
| Freestyle | A+B | 32 | 23/11/30 | 5 6 15 3 3 | 44.53% | -38.2 ± 68.6 | -0.344 |
| Standard | A | 32 | 30/12/22 | 3 4 14 4 7 | 56.25% | +43.7 ± 74.5 | +0.275 |
| Standard | B | 32 | 33/10/21 | 2 4 13 6 7 | 59.38% | +65.9 ± 72.2 | +0.449 |
| Standard | A+B | 32 | 32/13/19 | 2 5 12 4 9 | 60.16% | +71.6 ± 78.1 | +0.442 |
| Renju | A | 32 | 24/9/31 | 7 3 15 4 3 | 44.53% | -38.2 ± 73.7 | -0.314 |
| Renju | B | 32 | 26/6/32 | 7 2 16 4 3 | 45.31% | -32.7 ± 73.0 | -0.282 |
| Renju | A+B | 32 | 34/6/24 | 4 0 16 6 6 | 57.81% | +54.7 ± 72.5 | +0.344 |

Frozen before LTC on 2026-12-26. Advance **A+B** on all three rules.
The primary Freestyle comparison ended at −0.344, above the H0 boundary.
The choice follows the registered rule even though A and B individually
scored higher there. Keep exactly the screened engine, checker and
configuration (A+B config SHA-256
`9c46872d1d4482ba2101c833bb25ce9086cb9fb08b9eca9865caedf0d694fbf4`).

### Independent LTC and decision

| Rule | Arm | Pairs | W/D/L | LL LD split WD WW | Score | Elo ± err95 | LLR | Exact p |
|---|---|---:|---:|---|---:|---:|---:|---:|
| Freestyle | A+B | 16 | 13/16/3 | 0 2 5 6 3 | 65.62% | +112.3 ± 90.0 | +0.437 | 0.0391 |
| Standard | A+B | 16 | 10/14/8 | 0 3 9 3 1 | 53.12% | +21.7 ± 67.6 | +0.140 | 0.7656 |
| Renju | A+B | 16 | 14/5/13 | 1 3 8 2 2 | 51.56% | +10.9 ± 89.6 | +0.028 | 1.0000 |

Each comparison hit 16 pairs with an inconclusive decision. All 96
games replayed with no failures, exclusions or late pairs. The three
exact checks also miss the .0167 threshold. For example, Freestyle
has two LD, six WD and three WW pairs. Of the 2,048 sign assignments
to these eleven nonzero deviations, 80 give an absolute deviation
of at least five points.

**Keep both defaults off.** The Freestyle score changed direction
between the two samples. Standard and Renju LTC were close to 50%.
The small screens cannot resolve a 10 Elo change. No inference for
longer clocks, multiple search threads, classical play or UHO books.
These are short local clocks even on the LTC book. The engine reserves
30 ms per turn, leaving nominal search budgets of 20 and 120 ms.
The TEST-02 grace is an external deadline allowance on every move.

The local evidence under `build/search21/{stc,ltc}-<rule>-<arm>/`
includes the plans, selected books, clocked games and reports. Replaying
with the archived checker reproduced every report. Engine and model
digests matched across sides.

### Fixed-node costs

Five interleaved pairs per comparison on the same 200k-node inputs
as the counters. Alternate control-first and candidate-first. Whole
process user-mode counters include startup and network load. Divide
median cycles by the requested node budget, including the cost of
different trees and small stop-check overshoots. Percentages give
ratios of medians with min to max paired changes. A range spanning
zero is marked “not shown”. No diagnostic counters in these binaries.

| Rule | Arm | Cycles/node off → on | Cycles % | Instructions % | Branch misses % |
|---|---|---:|---|---|---|
| Freestyle | A | 10053 → 9066 | -9.82 (-16.34 to -6.29) | -7.68 (-7.68 to -7.68) | -3.34 (-6.19 to -1.89) |
| Freestyle | B | 9913 → 9483 | -4.34 (-6.06 to -3.58) | -3.94 (-3.94 to -3.94) | -1.43 (-2.46 to -0.94) |
| Freestyle | A+B | 9971 → 9348 | -6.25 (-8.27 to -3.03) | -4.93 (-4.93 to -4.93) | -3.42 (-5.13 to -1.78) |
| Standard | A | 9270 → 8997 | -2.94 (-4.45 to -0.48) | -2.31 (-2.31 to -2.31) | not shown (-2.24 to +0.71) |
| Standard | B | 9218 → 9547 | +3.57 (+1.76 to +8.30) | +0.63 (+0.63 to +0.63) | +1.85 (+0.12 to +3.54) |
| Standard | A+B | 9252 → 8697 | -6.00 (-8.46 to -1.25) | -4.82 (-4.82 to -4.81) | -2.39 (-3.20 to -0.67) |
| Renju | A | 9280 → 9969 | +7.43 (+6.40 to +12.23) | +6.40 (+6.40 to +6.40) | +1.77 (+0.81 to +5.99) |
| Renju | B | 9427 → 9897 | +4.98 (+2.29 to +7.88) | +5.76 (+5.76 to +5.76) | +2.24 (+1.23 to +4.99) |
| Renju | A+B | 9380 → 9540 | not shown (-1.81 to +5.53) | +1.74 (+1.74 to +1.74) | not shown (-0.74 to +1.74) |

A+B used fewer cycles on this Freestyle and Standard input. The Renju
cycle range crosses zero. The changes in instruction counts include
different positions being visited, so these results describe just
the measured search workloads.

## 60 s matches against Momoku, 2026-12-30

Both switches were on, with `compact_candidates`, in one 50-game Standard run: 8/25/17 against
10/28/12 without them. The gap is not shown and cannot be assigned to one switch. Defaults stay off.
[2026-12-29/30 matches against Momoku](../notes/2026-12-30-momoku-clock60-switches.md).
