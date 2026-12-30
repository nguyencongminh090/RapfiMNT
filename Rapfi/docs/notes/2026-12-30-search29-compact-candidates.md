# SEARCH-29 · Cost of shallow Standard candidates

**Keep compact candidates off by default.** Building the mask cost
0.0104% of worker cycles. Extending the gate to three plies preserved
all 24 fixed-work replies and showed no reliable speed or strength gain.

## Controls

A and B use the same fresh release of the working tree at
`376030e71e0760921e9faf48f9f03829b6bc000a`, including the local
SEARCH-27 edits. A has full candidates. B enables the existing
`compact_candidates` switch at (0, 2]. D applies the
[three-ply patch](../../tests/experiments/search29-depth.patch)
to a separate copy. Only the limit passed at MAIN changes in play.
The patch also parameterizes the test entry point and tests the two
limits independently. Both releases use the SEARCH-26 SQUARE3_LINE4
stencil, 80-stone ceiling and all existing exclusions. Neither
SEARCH-27 coefficient is enabled. No installed files changed.

All measurements use Standard 15×15 Mix9SVQ, one search thread,
128 MiB and the original SEARCH-26 private configs unless stated.
The diagnostic build uses a [separate patch](../../tests/experiments/search29-observe.patch)
on the baseline. It records completed eligible nodes, including
TT-first decisions. On full passes it observes both masks from the
original observer but only SQUARE3_LINE4 participates in SEARCH-29.
It never requests an extra policy evaluation.

## Fixed work

Replay 30,000 nodes in a fresh process per root. The original 21 roots
match the SEARCH-26 control byte for byte. The six selected block
positions and the incidental unique block at pair 6 ply 24 all kept the
forced move. Check the three additional positions separately, in
piskvork coordinates. Replies for `b3k10g2`, `o8o7a8`, `o8a8o7`
were (5,5), (6,7), (10,5).

| Full pass | Nodes | Lists | Full cells | Retained | Searched | Raises / cuts |
|---|---:|---:|---:|---:|---:|---:|
| 21 roots (0, 2] | 2,159 | 1,854 | 317,680 | 232,162 | 2,337 | 1,231 / 1,231 |
| 21 roots (2, 3] | 5,259 | 4,618 | 896,626 | 577,108 | 7,155 | 2,364 / 2,364 |
| Extra (0, 2] | 233 | 218 | 47,014 | 29,114 | 243 | 136 / 136 |
| Extra (2, 3] | 1,531 | 1,389 | 299,086 | 186,316 | 2,010 | 811 / 811 |

In the added band, zero raw or history-adjusted misses at top 1/3/5/9
out of 4,618/13,854/23,090/41,562 slots and 1,389/4,167/6,945/12,501
extra slots respectively. Zero searched, raise or cutoff misses before
filtering. No outside TT move or exhaustive sole escape occurred.
Immediate forced defences are excluded from this gate. Active D scored
the exact geometric subsets in generation order with 496 and 33 list
hits when cached. Histories, returned child results, raw and adjusted
scores of retained moves agreed with the full pass. No recovery occurred
in those traces. No first divergent decision was found.

The synthetic three-ply NonPV test seeded all child TT scores except
(14,14) as losing. Both pickers returned +10 and the compact search
published the corner after a second policy call. Interrupting that call
left the parent without a bound. An outside TT move appeared once and
first across both lists. The edge overlap test checks every word after
undo. The existing every-square oracle and scalar/SIMD cache tests cover
the unchanged construction and scoring paths.

## Why skip C

The [diagnostic counters](2026-12-30-search29-profile.jsonl) cover
AB worker search, including the depth-4 warmup and twelve depth-16
BOARD requests. Each arm had 2,596 early TT cutoffs matching the
two-ply gate at probe time, 1,556 eligible nodes reaching the picker,
1,395 generated lists and 177,423 rejected Standard NonPV gate checks.
TT probe counts precede reductions. They are separate from picker
counts. No recovery occurred. Full scored 274,524 cells and compact
174,383. Cached compact had 15 hits.

| Worker cycle share | Mask | Policy call | Other picker work | Rejected checks |
|---|---:|---:|---:|---:|
| Full lists inside B's gate | 0 | 0.1954% | 0.0377% | 0.0509% |
| B | 0.0104% | 0.1527% | 0.0429% | 0.0526% |
| B with cache | 0.0098% | 0.1670% | 0.0652% | 0.0549% |

Read user cycles via perf and RDPMC on the search thread. Subtract the
minimum empty bracket (81 cycles over 1,000 tries) per timed region.
Other picker work includes ordering, flags, extraction, cache operations,
TT handling and nested timing overhead. Rejected checks include diagnostic
branching. Treat these as estimates. The observer has different code layout
and neither trace formatting nor file I/O runs inside the measured search.
B spent 648,822 of 6,219,920,335 cycles in mask construction. Even
eliminating the whole measured region would recover about 0.01%, far
below 2%. Skip C and the associated SIMD trials. Keep D's control at B.

## Release cost

Six interleaved triples, A/B/D then D/B/A. Fresh PGO process per arm,
one pinned worker on CPU 2 of an i7-1165G7, 24 W long limit. Builds
and other checks had finished. Desktop activity remained. Warm at
depth 4, then request depth 16 on the twelve opening and middlegame
roots in order with a shared TT. Count user events only on the worker
TID. Wall time includes protocol waits across those twelve requests.
All 18 runs searched 731,188 nodes with the original SEARCH-26 digest
for replies, completed nodes, evaluations and PVs.
[Raw counters](2026-12-30-search29-worker.jsonl).

| Median | A | B | D |
|---|---:|---:|---:|
| Cycles/node | 8,015.16 | 8,000.85 | 8,340.07 |
| Instructions/node | 12,867.18 | 12,868.39 | 12,844.07 |
| Branch misses/node | 14.153 | 14.103 | 14.672 |
| Wall ms | 1,741.0 | 1,718.3 | 1,891.5 |

| Change in % (ratio of medians and paired range) | B/A | D/B | D/A |
|---|---:|---:|---:|
| Cycles | −0.18 [−1.02, +7.51] | +4.24 [−5.81, +7.62] | +4.05 [−1.59, +9.12] |
| Instructions | +0.00941 [+0.00940, +0.00941] | −0.18905 [−0.18906, −0.18904] | −0.17966 [−0.17968, −0.17965] |
| Branch misses | −0.35 [−3.92, +4.09] | +4.04 [−3.64, +6.32] | +3.67 [−2.12, +7.11] |
| Wall | −1.30 [−2.73, +14.96] | +10.08 [−13.70, +19.89] | +8.65 [−10.06, +22.58] |

B used fewer cycles than A twice. D used fewer cycles than B three
times and fewer than A once. All cycle and time ranges cross zero.
The small instruction reduction did not establish a speed gain.
Different binary layouts and timing variation preclude attributing
branch misses to the new depth.

## Verification

Clang 21.1.8, O3, ThinLTO, AVX512VNNI, FP contraction off. Separate
PGO training on classical and network BENCH. The first test build
failed at the missing depth arguments. With the patch, the live
assertion sentinel aborted with status 134 and all 904 C++ cases passed.
CTest passed 13/13 including the new depth-band tests. Both switch
settings matched 10/10 checks including all six MCTS goldens.
Classical BENCH stayed at `13849671 / b3f429d2` and network BENCH at
`3678521 / 6c2f3346`. BENCH is excluded from narrowing. All 24 VCN rows
agreed apart from timing. Freestyle, Renju, analysis, whitelist, VC2
and a configured local range retained their depth-12 results.
The two-thread cached smoke returned 21 legal replies.

At fixed nodes both releases, switch settings and cache settings,
the repeated D pass and full/active observers agreed on all completed
iteration nodes, scores, PVs, replies and final summaries across 21+3
positions. The separate D run with the switch off also matched.

## Equal-time pilots

The [plan](../todo/SEARCH-29-compact-candidate-cost.md#predeclared-paired-pilots)
fixed both four-pair caps before play. Use four workers, one thread each,
Standard STC, 250 ms per turn with 60 ms reserve, setup charged on BOARD,
5 s grace, 128 MiB, no budgeted cache and no parallel clock. START and
initial TT allocation preceded the clock on both sides. Four concurrent
fresh-process probes on the first four five-stone development histories
completed depths 10–15 for B (173–191 ms) and 13–18 for D (191–193 ms).
B was probed during other checks. These probes test for cold-start fallback,
not relative speed. The two opening sets have disjoint IDs and no common
D4-equivalent prefix of three or more plies with one another or the
development histories. Each opening was played with reversed colors.
Report D's results, paired logistic Elo with approximate 95% intervals
and LLR for 0 vs +5, bounds ±2.944. Do not pool the tests.

| Control | Seed | W/D/L | Pentanomial | Elo | LLR |
|---|---:|---:|---:|---:|---:|
| B | 29030 | 2/5/1 | 0,1,1,2,0 | +43.7 [−109.4, +196.7] | +0.029 |
| A | 29031 | 0/6/2 | 0,2,2,0,0 | −88.7 [−182.1, +4.7] | −0.056 |

All 16 games replayed, with no exclusions, illegal moves, failures or
turns over 250 ms. Longest turns were B/D 202.7/203.7 ms and A/D
201.3/200.9 ms. B/D took all 1/2 immediate wins and 62/67 unique
blocks. A/D took all 2/0 wins and 42/66 unique blocks. At each pair's
first differing move the two releases agreed on a fresh 30k-node replay
in all eight cases, including completed iterations.

Replay the loser's last decision with neither an immediate win nor an
opposing winning point. Both releases agreed at fixed nodes in all five
decisive games. Rows use zero-based coordinates and pre-move stone counts.

| Control | Pair | Loser | Stones | Played | Both fresh |
|---|---:|---|---:|---|---|
| B | 1 | B | 78 | 6,9 | 6,9 |
| B | 3 | B | 111 | 2,2 | 0,4 |
| B | 4 | D | 69 | 12,8 | 12,8 |
| A | 3 | D | 70 | 12,6 | 12,3 |
| A | 4 | D | 44 | 12,2 | 12,2 |

Fresh replays lack the live TT and clock history. The two changed
moves do not identify the cause of the losses. Neither pilot establishes
a strength difference. With no repeatable speed gain or supported
strength gain, stop here without LTC confirmation. Retain the existing
two-ply opt-in and leave it off by default.

## Artifacts

See the [commands](../instruction/SEARCH-29-compact-candidate-cost.md#reproduce-the-december-30-experiment)
and [SHA-256 inventory](2026-12-30-search29-inputs.txt). Paths through
the match reports are relative to the local ignored `build/search29/`
directory, followed by harness paths relative to `Rapfi/`. That directory
holds private source copies, revision and initial status, manifests,
builds, config and model copies, traces, checks and game logs.
