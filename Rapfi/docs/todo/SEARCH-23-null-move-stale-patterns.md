# SEARCH-23 — Clear the attack patterns before a null move

**Status:** done 2026-12-28 (implementation and measurement complete, non-regression inconclusive for all three rules)

**Class:** B (search behaviour)

**Suggested Codex effort** · Medium

[Execution guide](../instruction/SEARCH-23-null-move-stale-patterns.md) · [Review note](../notes/2026-12-28-momoku-upstream-review.md)

## Decision

Step 9 of `search` in [search.cpp](../../search/ab/search.cpp) sets `ss->currentMove = Pos::PASS` but
leaves `ss->moveP4` from the last sibling move. Descendants read `(ss - 2)->moveP4` and
`(ss - 4)->moveP4` as if the pass had made a threat. Set both sides to `NONE`. Upstream `3a8737c`.

Counted on 160 recorded positions per rule, 120,000 nodes each: the repeated-four extension changes its
condition under a virtual clear in 4.4% (Freestyle), 1.2% (Standard) and 3.3% (Renju) of its reads.

**Expected** — the tree can change. The counts are predicate comparisons on an unchanged tree.
FishTest figures in the [note](../notes/2026-12-28-momoku-upstream-review.md#stale-patterns-after-a-null-move-search-23)
cover two changes together, restoring patterns after singular exclusion (`405ca629`) and clearing
both fields before a null move (`fd1e9cb2`). The 10+0.1 estimates span −1.6 to +2.1 Elo, with
two non-regression passes and two undecided. They establish no strength effect for `3a8737c` alone.

Measure the standalone correction first. Consider removing PERF-05's compensating reset in an
independent cleanup only if its output matches the corrected build.

## Code reuse

You may copy relevant code and tests directly from upstream Rapfi `test` or Momoku, verbatim
or with local adaptations. Write and run the failing tests first. See the
[reusable sources and licence notes](../instruction/SEARCH-23-null-move-stale-patterns.md#direct-code-reuse).

## Tests to write before implementation

| Function | Test cases |
|---|---|
| `search`, step 9 | `search_nullMoveAfterFourSibling_clearsBothPatterns`, `search_nullMoveAfterQuietSibling_keepsNone`, `search_nullMove_twoPlyLookbackSeesNoFour`, `search_nullMove_fourPlyLookbackSeesNoThreat`, `search_vcnEnabled_skipsNullMove` |
| `search`, early break | `search_earlyBreakWithoutReset_sameNodesMoveValueAndPv` (optional cleanup against the corrected build) |

## Completion criteria

- For copied or adapted code and tests, record the source commit, file, symbols, destination
  and changes in the task results. Preserve the applicable notices and licence terms.
- Trigger step 9 on a reused frame. Confirm the first test fails on the base and passes after
  the change. Run `rapfi_tests` with `-UNDEBUG` confirmed. Register any new file in `TEST_DRIVER_SOURCES`
  and enumerate tests for any new helper before coding.
- On the same recorded inputs show zero stale null patterns and zero affected lookback predicates.
  Run all ten `scripts/engine_bench.py verify` checks and `tests/vcn_measure.sh`. MCTS and VCN
  should match. Trace AB changes and record any moved baselines in `CLAUDE.md` and the process docs.
- Run paired non-regression against the immediate parent on Freestyle, Standard and Renju, with
  rule-specific hypotheses, error rates, clock and pair cap declared before play. Require the
  non-regression boundary (H1, parity against a predeclared negative H0) for a pass. Record H0
  as a regression signal and a cap without a decision as inconclusive. An invalid run cannot pass.
- Compare the optional cleanup separately. Keep the reset if any signature or targeted result moves.

## Measurement plan (2026-12-28, before play)

Use the current working tree including SEARCH-24 as the parent. Compare the isolated
step 9 change with the parent, then compare removal of the early-break reset with
the corrected build. Use the same Clang AVX512VNNI test preset without PGO or LTO.
Check the two AB signatures per position, the eight goldens, the VCN grid and all
480 recorded positions at 120,000 nodes. Count any non-NONE field on a null move,
including the opponent's field. Compare the actual trees separately from the
virtual-clear predicates.

Test-only helpers `seedNullMove` and `observeNullHistory` are covered by the two
sibling cases and the two lookback cases above. The single-thread `runSearch`
fixture also covers VCN and the separate early-break comparison. No new engine helper.

Run three independent TEST-02 pentanomial SPRTs for the isolated change. Each uses
its matching 15×15 STC book, seed 42, colors reversed, mix9svq, one search thread,
128 MiB, draw after 225 plies, 50 ms per turn plus 250 ms external grace. Use one
worker per rule. Logistic Elo, 0.1 pseudocount per bin, ordered stopping and replay.
Exclude the entire failed pair and invalidate the run on any failure, including late
failures. The short cap limits power. Only an upper crossing passes that rule.

| Rule | H0 Elo | H1 Elo | α | β | Minimum pairs | Cap |
|---|---:|---:|---:|---:|---:|---:|
| Freestyle | −10 | 0 | .05 | .05 | 16 | 64 |
| Standard | −10 | 0 | .05 | .05 | 16 | 64 |
| Renju | −10 | 0 | .05 | .05 | 16 | 64 |

## Results (2026-12-28)

### Change and tests

Adapted the two assignments from upstream Rapfi
[`3a8737c8169b105feb3304ee19eafe3d7d39f6bd`](https://github.com/dotb1ue/rapfi/commit/3a8737c8169b105feb3304ee19eafe3d7d39f6bd),
`Rapfi/search/ab/search.cpp`, `search<Rule, NT>` step 9, in the same file and function.
The local code writes one side per line, matching the defender pass. It keeps
`!vcnEnabled` and the original singular exclusion. The dated change retains Rapfi's
GPL-3.0-or-later and warranty notices. The tests and separate PERF-05 cleanup are local.

The single-worker [regression tests](../../tests/null_move_tests.cpp) use the built-in
Freestyle evaluator on a 15×15 board after `7,7 6,6 5,5 6,7 6,8` at depth 15.
The test-only hooks seed a slot only if its old move was a board move and inspect
the live ancestors as the search enters each descendant. At depth 11 this position
never reached step 9. At 15 all five null moves reused a slot. With Black seeded to
`E_BLOCK4` and White to `D_BLOCK4_PLUS`, the parent failed the first test on
`result.stale[1] == 0`. All 5 immediate, 9 two-ply and 4 four-ply observations
were stale. All three counts fell to zero with the same coverage. The quiet seed
also stayed clear. VC2 made defender passes and zero step 9 attempts. Removing
just `!vcnEnabled` in a temporary build failed the VC2 test on the attempt count.

Registered the file in `TEST_DRIVER_SOURCES`. Clang 21.1.8 compiled both the fixture
and test search with `-DNDEBUG` followed by `-UNDEBUG`. The deliberate
`--check-asserts-live` failure exited 134. The corrected and cleanup builds each
passed 612/612 tests. Final CTest passed 6/6. The match binaries contain neither
test hooks nor diagnostic counters.

### Recorded positions

Used [the review inputs](../notes/2026-12-28-momoku-upstream-review/recorded_positions.txt)
and the review probe's position loader, `think` and four search counters. Each build
searched each position independently with a cleared 16 MiB TT, one thread,
`SQUARE3_LINE4`, mix9svq and a 120,000-node limit. In diagnostic copies only, count
both fields just before incrementing `numNullMoves`. Compare each predicate with the
same expression treating any pass as `NONE`. Restrict QVCF to
`!vcfOnly && depth < DEPTH_QVCF_FULL`. Omit the probe's `useNew`, win-check,
generator and policy changes.

Each cell shows parent → isolated correction. The last four rows count predicates
that would change under a virtual clear on that build's own tree.

| Observation | Freestyle | Standard | Renju |
|---|---:|---:|---:|
| Null moves | 61,514 → 60,932 | 7,224 → 7,222 | 21,180 → 21,173 |
| Either field stale | 61,175 → 0 | 7,219 → 0 | 21,092 → 0 |
| Own four or stronger | 16,931 → 0 | 1,914 → 0 | 6,144 → 0 |
| Repeated-four reads | 210,780 → 210,717 | 352,094 → 352,069 | 374,698 → 373,740 |
| Eligible QVCF reads | 546,075 → 545,974 | 451,514 → 451,514 | 517,497 → 516,907 |
| Futility changes | 77 → 0 | 0 → 0 | 3 → 0 |
| Continuous-attack LMR changes | 363 → 0 | 29 → 0 | 310 → 0 |
| Repeated-four changes | 9,175 → 0 | 4,064 → 0 | 12,418 → 0 |
| Gated QVCF changes | 0 → 0 | 0 → 0 | 0 → 0 |

No eligible QVCF read saw a pass in either build. Actual root comparisons over
160 positions per rule showed no best-move or mate-status changes, including mate
sign. The totals include early stops and node-limit overshoot.

| Rule | Total nodes, parent → correction | Different node count | Different value | Different PV |
|---|---:|---:|---:|---:|
| Freestyle | 17,201,663 → 17,201,995 | 33 | 3 | 2 |
| Standard | 16,792,986 → 16,792,787 | 23 | 0 | 0 |
| Renju | 17,530,841 → 17,530,246 | 42 | 2 | 1 |

### Search signatures

`scripts/engine_bench.py verify` matched all eight MCTS cases, including VC3
and VC2. Both AB signatures moved. Classical went from `13847260 / faff749a`
to `13849671 / b3f429d2` (+2,411 nodes). Network went from
`3666497 / 54ea0af6` to `3678521 / 6c2f3346` (+12,024). The per-entry trace
of [the depth-19 suite](../../command/benchmark.cpp) accounts for both deltas.
The last column counts affected futility / LMR / extension decisions on the parent.

| Evaluator | Entry (one-based) | Nodes | Root value | Affected predicates |
|---|---|---:|---:|---:|
| Classical | 4, Freestyle 20×20 | 1,499,829 → 1,371,913 | 90 → 102 | 2 / 1 / 2 |
| Classical | 9, Renju 15×15 | 2,142,381 → 2,272,708 | +M41 → +M47 | 5 / 16 / 2 |
| Network | 9, Renju 15×15 | 378,568 → 390,592 | 67 → 137 | 4 / 0 / 5 |

As a cross-check, a temporary build kept the parent's writes and substituted
`frame->currentMove == Pos::PASS ? NONE : frame->moveP4[self]` only at the four
history consumers. It reproduced all 20 corrected node counts and values and both
hashes. This isolates the lookbacks from any other use of the shared stack.

### PERF-05 comparison

Removed the compensating reset only after measuring step 9 separately. The
early-break guard excludes `skipMove`, so the same-frame singular exclusion still
walks the original loop. History classification runs after a searched move,
before the next loop guard. The final best-move update reads the board.
An early return before making a move creates no descendant that reads that slot.
Normal moves, VCF moves, defender passes and now null moves each set both fields
before descending. The same-frame internal iterative search supplies a TT move,
whose patterns are filled in the move loop.

Against the step 9 build, the cleanup matched 10/10 checks and all 480
node counts, moves, values and PVs. Both comparisons matched all 24 depth-10
`tests/vcn_measure.sh` rows excluding wall time. On the original test position,
a temporary counter registered 5,107 early breaks with `!oppo4` on both builds.
The [two-binary test](../../tests/null_move.sh) reported 102,697 nodes, move
`8,6`, value −130 and identical 16-ply PVs. A one-node perturbation failed the
comparison. The cleanup is retained.

### Clocked non-regression

Ran the declared plan against the immediate working-tree parent. The local snapshots
are in `build/search23/{base,fix,cleanup}`. Only `base` and `fix` played. The three
one-worker runs shared the laptop and overlapped with single-thread diagnostic
searches and some checks. At this short clock the engine reserves 30 of the 50 ms.
External grace also covers first-move network loading. These conditions limit
inference for longer clocks, other hardware, classical play and multiple threads.

Candidate W/D/L, pentanomial bins from LL to WW and log likelihood ratio (LLR)
use the TEST-02 sign convention. H0 requires LLR ≤ −2.9444 and H1 requires
LLR ≥ +2.9444.

| Rule | Pairs | W/D/L | Bins | LLR | Decision |
|---|---:|---:|---|---:|---|
| Freestyle | 64 | 44/22/62 | 11, 10, 33, 6, 4 | −0.786 | Inconclusive |
| Standard | 64 | 52/26/50 | 7, 10, 28, 12, 7 | +0.180 | Inconclusive |
| Renju | 64 | 65/2/61 | 12, 1, 36, 1, 14 | +0.203 | Inconclusive |

All 384 games replayed with the archived parent checker. No failures, exclusions or
late pairs. The plans, game logs and reports are under `build/search23/pairs-<rule>/`.
Engine digests matched the two snapshots. Both sides used identical effective configs
and model digests. All three runs hit the cap. **No rule passed non-regression or
crossed the regression boundary.** Freestyle had the lowest observed score (43.0%).
The functional correction is verified, and the strength question remains open.
