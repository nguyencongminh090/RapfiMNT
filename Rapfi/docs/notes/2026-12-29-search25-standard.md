# SEARCH-25 · Standard 15×15 · 2026-12-29

[Task](../todo/SEARCH-25-game-clock.md) · [Pilot declaration](../instruction/SEARCH-25-game-clock.md#standard-only-2026-12-29-declared-before-new-play)

**Decision.** Keep all three switches off by default. One scored pass met the
spending and correctness targets. Forecasting credits moved work earlier and
left much less margin. Neither observation establishes playing strength.
Only Standard was selected for clock experiments.

## Frozen inputs and identity

Private root `build/search25-resume.EQ6JGK` under Rapfi. Revision
`1d9f311aef40c392970e9eedb3deffa07042919c` plus the working changes recorded
in `status` and `src/`. The source list `tree.sha256` has SHA-256
`f1b5c6e588167fab93754c8f7af206d65724a99bda1d0f8a35f9258d39628c53`.
The first run reproduced the retained s0 vs s1 ten-case report byte for byte.
On retained s0 with its old private config, 23 blocks took 6.4% at each
clock (133 ms at 10+0.1, 147 ms at 14+0). No flag. Keep that historical
repeat separate. The old s4 verification file was empty, its detailed
replay incomplete and the proposed original pilot directory absent.

For the current comparisons, the production source directories, top-level
engine files and preset matched the retained CMD-07 candidate. Reused its
Clang 21.1.8 AVX512VNNI network-trained PGO + ThinLTO executable and final
assert-enabled checker. The CMake differences were test registration only.
One executable per experiment, different private configs. Both arms charge
setup, use the budgeted cache, one worker, no coordinate transform and no
pondering. The host was a shared i7-1165G7. At most two concurrent clock
runs. See `load-old`, `load-replay`, `load-verify` and `pilots/load.log`.
Search work and wall times vary with scheduling.

| Input | SHA-256 |
|---|---|
| PGO | `c6dcf73319e63e9078e55fe3e6f736bef5988d9f1a25e7e985fdebc12d73788e` |
| Checker | `bab32278e5b461f9fc56118b52f32d4d92bd50cff573aa65c7b8f8dc6bd5ea71` |
| Standard network | `84334f5db96f45b3e36ebdde06d2259d878ae1eb347b7cf74574ac908b8d9e7d` |
| Four-game replay source, full log | `9a609587ab28f13ac12e17ad843984a5710b943fff0327c95443861944c5ca01` |
| Pilot STC | `cb10a327e58588826b81b05c570b0a9c23279b8bffdef94dfbbdf96526580af4` |
| Pilot LTC | `54535be764969766e4db1331b76cb94737510545aadf3e0659d8b6c32ac6c5c7` |

The input, frozen and pilot SHA-256 lists include configs, models and runner
sources. The match plans also hash the effective brief-mode configs.
The current engine vs retained s1 passed all ten fixed-work comparisons,
including classical `13849671 / b3f429d2`, network `3678521 / 6c2f3346`,
six MCTS and two VCN cases. All 24 VCN measurement rows matched on move,
score, depth and nodes. The test flags ended the NDEBUG settings with
`-UNDEBUG`. The isolated assertion sentinel exited 134 as expected.

## Clock spending

Standard games 0, 1, 3 and 13 from `build/momoku100/match/games.jsonl`,
one side from ply five, 64 MiB. Each row covers the same 182 decisions,
including 23 unique blocks. The original driver, without INFO detail, gave
the following means. No deadline misses.

| Clock | Control block ms / share | One pass ms / share | Other moves ms, control → one pass |
|---|---:|---:|---:|
| 10+0.1 | 153 / 7.4% | 2 / 0.1% | 276 → 297 |
| 14+0 | 178 / 7.8% | 2 / 0.1% | 305 → 323 |

Separate INFO runs follow. The first 20 decisions cover plies 5–14. Mean
depth and pass count exclude the direct zero-node win in game 3 at ply 105.
The minimum margin is the least time before the external deadline, across
all moves. Changed replies compare with s1 except that s4 compares with s3.
Reply differences include wall-time variability.

| Clock | Arm | Block share | First 20 mean ms | Mean depth / passes | Min margin ms | Changed replies |
|---|---|---:|---:|---:|---:|---:|
| 10+0.1 | s1 control | 6.217% | 490 | 18.68 / 17.68 | 1539.7 | — |
| 10+0.1 | s2 block | 0.083% | 479 | 16.30 / 15.30 | 1570.6 | 45 |
| 10+0.1 | s3 plan | 4.807% | 935 | 17.99 / 16.99 | 32.5 | 59 |
| 10+0.1 | s4 plan + half | 4.679% | 768 | 17.22 / 31.90 | 35.6 | 52 |
| 10+0.1 | s5 all | 0.072% | 623 | 15.70 / 28.78 | 35.3 | 50 |
| 14+0 | s1 control | 5.855% | 774 | 18.63 / 17.63 | 692.6 | — |
| 14+0 | s2 block | 0.079% | 709 | 16.28 / 15.28 | 767.5 | 44 |

All 46 s2 blocks and 23 s5 blocks completed exactly one depth-2 pass with
positive nodes, score and matching PV head. No flags in 1,274 detailed
decisions. On searched turns the pass counts were depth − 1 for whole
steps and twice depth − 3 or twice depth − 2 for half steps. At 10+0.1
s1 finished with 2,378–3,141 ms, s3 with 664–1,096 ms and s5 with
840–1,904 ms. The smallest plan margin was close to the 30 ms reserve.

The Standard protocol probe passed 60 cases across six configs. With 10,000
ms and +100 at ply six the budget changed from 476/1,398 to 888/3,552 ms
(optimum/maximum). An 800 ms report before the timeout commands yielded
188/630 ms for the plan and the legacy 476/1,398 otherwise. Fixed turns,
nodes, depth, analysis, whitelist, NBEST, VCN and reordered fixed work
agreed. At 217 ms without credit, setup consumed the 1 ms ordinary cap in
these probes. At 210 ms with +100, s3 and s5 searched and played 8,7 in
161.04 and 161.81 ms. Without a plan the same board returned 0,0 without
a completed pass. Very small banks still carry a risk of unscored replies.

## Paired integration results

All seven color pairs replayed with byte-identical reports. No time losses,
failures or exclusions. Both colors loaded the Standard network in each game.
The [per-row data](2026-12-29-search25-pairs.csv) include the plan and game
digests, pentanomial bins, runner Elo estimates, nominal 95% error half-widths,
clock margins and forced-block spending. Each row has one pair. The smallest
reported half-width was 798 Elo. Every row ended **INCONCLUSIVE**.

| Candidate vs control | Clock | W/D/L | LLR | Minimum margin ms |
|---|---|---:|---:|---:|
| Block vs s1 | 10+0.1 | 1/0/1 | +0.000930 | 8014.1 |
| Block vs s1 | 14+0 | 1/0/1 | +0.000930 | 529.7 |
| Plan vs s1 | 10+0.1 | 1/0/1 | −0.014461 | 5115.7 |
| Plan + half vs plan | 10+0.1 | 1/0/1 | −0.014461 | 5171.3 |
| All vs s1 | 10+0.1 | 1/0/1 | −0.014461 | 5189.2 |
| Block vs s1 | 60+0.6 | 0/1/1 | −0.015687 | 15954.8 |
| All vs s1 | 60+0.6 | 1/1/0 | +0.059989 | 6369.2 |

The four 10+0.1 pairs all ended by ply 29 with Black winning. On the LTC
block row the candidate spent 28.190 ms on 14 unique blocks and the control
spent 12,167.003 ms on 14. These are different positions in live games.
Use the fixed-board results above for a like-for-like spending comparison.
Neither the short games nor the single LTC opening support a strength claim.

## Openings and feasibility

The original 2,048 Standard STC positions were the TUNE-03/05 tuning
inventory. For this run, the STC source instead used unused `opengen` rows
from the TUNE-03/05 archives. The LTC source used unplayed entries of
`build/tune05/valid.json`. The scan used both games and late logs from
paired directories, matching IDs within each book before comparing
`opening_books.position_key` across books. This ignores reflections,
rotations and reordering within a color. Each position covers both seat
assignments. Of 5,120 LTC entries, 4,435 remained, including 856 of the
original 1,024. There were 469 STC rows. No shared positions with either
SPSA book or between the two splits. The checked-in preparation script
reproduced both pilot inputs byte for byte when excluding this run's logs.
This audit covers local archives only. After the three pilot openings were
removed, the checker accepted every remaining position. No overlap across
splits. Keep these candidate books under `unused/` and repeat the exclusion
check if other selection data arrive.

| Split | Remaining | SHA-256 |
|---|---:|---|
| STC | 467 | `9739145308af62a20d48e194c1a379f7d403bc2602e7bb6472ec498b21cc3760` |
| LTC | 4,434 | `5e8239bd6bcd651b511c3d2c7aec797aca372f7f58fe1d1c5d7736d84f1e71b2` |

### Power before a strength run

The ten historical TEST-04 Standard qualification pairs at 10+0.1 gave
bins [0, 2, 7, 1, 0] and sample second central moment 0.018125 on the
0, ¼, ½, ¾, 1 score scale. This is a very uncertain planning input.
For sensitivity, use 0.04 and 0.068 as higher variance scenarios. These
are fixed-size normal approximations, separate from the runner's sequential
test. For 95% power and one-sided α = .05, use
`ceil(variance × (2 × 1.644854 / |score(H1) − score(H0)|)²)`, with
logistic Elo scores.

| Pair variance | −5 vs 0 pairs | 0 vs +20 pairs |
|---:|---:|---:|
| 0.018125 | 3,789 | 238 |
| 0.040000 | 8,362 | 524 |
| 0.068000 | 14,216 | 891 |

Even the optimistic non-regression estimate exceeds a 1,000-pair cap.
Additional independent openings and compute are needed to plan that test
with high power. Do not widen the loss tolerance based on pilot results.
For a future Standard run, first freeze the primary all-vs-s1 gain test
at 10+0.1. Confirm on separate 60+0.6 openings only after an STC pass.
Use block vs s1 at all three clocks, plan vs s1 and plan + half vs plan
at both increment clocks as separate comparisons. Use the declared
−5/0 or 0/+20 hypotheses, α = β = .05, LLR boundaries ±2.944439, and
stop without a claim at the cap. Each row needs its own cap and manifest
before play. Do not promote the block alone on a package win.
