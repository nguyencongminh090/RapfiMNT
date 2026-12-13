# oppo4 eval: theory and instrumented measurements (2026-11-06)

Scope: Standard only, 1 thread, 114k nodes per move, self-play of base with TT kept across a game.
Runs: passive and probe (+6 ply reference), m2 (+10 ply reference, quiet futility baseline),
m3 (margin table, improvement flips); 60 games each. Counters do not change the base search:
BENCH stays 4587838/4447fd06 with them on (except the probe modes, which do perturb).
Reproduce: `instr/patch.py`, `instr/run_meas.sh`, `run_m2.sh`, `run_m3.sh`, `instr/agg.py runs/<x>`.
No knowledge note matches alpha-beta pruning in SKILLS_TREE (one query).

## What base does at non-PV `oppo4 && !oppo5` nodes (passive, n = 60.2M, 14% of non-PV)
| Path | Count | Note |
|---|---|---|
| d < 2.6 drop to vcfsearch | 29.74M (49.4%) | fresh eval plus own VCF, ~2.4 nodes each |
| d < 2.6 moves loop | 0.65M (1.1%) | Standard margin is 0, so only the mate guard blocks the drop |
| d >= 2.6 moves loop | 29.75M (49.4%) | no futility, no likelyFailHigh, no null move |
| d >= 2.6 drop (`alpha > 2765`) | 0.07M (0.12%) | alpha < 6000: 0 cases; alpha < 29500: 44 of 70538 |

So the 2765 threshold never fires on a real eval. In effect the sentinel implements:
"below razor depth treat as a VCF leaf, otherwise search all defences without static pruning".

## Measurements
Parent-derived eval minus fresh NN eval: mean +16..+19, median 0, sd 138-146. It is noise, not bias
(the expected large optimistic bias was not found).

Verdict "value > alpha" at dropped nodes against a deeper search of the same node:
| Predictor | vs +6 ply (n=74466) | vs +10 ply (n=18699) | Mean nodes |
|---|---|---|---|
| parent eval | 66.9% | 64.3% | 0 |
| fresh eval | 82.3% | 79.6% | 1 eval |
| vcfsearch (base) | 84.7% | 82.4% | 2.4 |
| moves loop | 87.4% | 85.2% | 5.7 |
The loop runs just before the reference and shares TT, so its lead is an upper bound.
The cost of removing the drop shows in time, not nodes: D has fewer BENCH nodes than A (4.36M vs 4.59M) but takes about 17% longer to the same depth.

Futility false-cut rate (would fire, but the same-depth search fails low):
| Depth bucket | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9+ |
|---|---|---|---|---|---|---|---|---|
| quiet node, real rule (sampled) | 2.5 | 1.4 | 0.7 | 0.8 | 0.4 | 0.4 | 0.1 | 0.4 |
| oppo4, fresh eval | 9.6 | 8.9 | 12.9 | 17.2 | 18.7 | 32.1 | 53.7 | 65.2 |
| oppo4, parent eval | 18.3 | 18.8 | 26.4 | 35.2 | 43.3 | 63.4 | 81.4 | 89.4 |
All in %. Overall: fresh 12.1%, parent 25.9%, quiet about 1%.

Wider futility scale with fresh eval (Standard rule scale is 43):
| Scale | 43 | 60 | 80 | 100 | 130 | 160 | 200 | 260 | 340 |
|---|---|---|---|---|---|---|---|---|---|
| False cut % | 11.4 | 9.8 | 8.5 | 7.5 | 6.5 | 5.9 | 5.1 | 4.1 | 3.6 |
| Direct node saving % | 2.65 | 1.61 | 0.95 | 0.57 | 0.30 | 0.16 | 0.07 | 0.02 | 0.01 |
No margin reaches the quiet error rate. Direct saving excludes cascades (BENCH with futility on: -44% nodes).

Stale eval side effects in base:
- TT: `search()` stores the parent-derived eval; `vcfsearch` reads it as stand-pat. 961k reads of
  99.4M vcf nodes (0.97%), stand-pat or delta verdict changes in 0.24% of vcf nodes.
- `improvement`: 17.1M of 368.6M quiet nodes (4.6%) compare against a stale ss-2; sign flips at 3.02M (0.82%).
  Flips are symmetric (1.46M towards improving, 1.56M away).

## Conclusions
1. The missing assignment is real, but the resulting behaviour is sound and worth keeping.
2. Explains the earlier A/B results (consistent, each CI is wide):
   - B: parent eval futility has 25.9% false cuts against about 1% on quiet nodes. Faster to depth, yet weaker.
   - C: likelyFailHigh on; D has less pruning yet 4.36M nodes, C 91.8M, so the blow-up comes from that extension.
   - D, E: pay 17-48% BENCH time to depth for about 2.8 points of verdict accuracy.
3. Report evidence 4 is wrong in direction: a dropped node never returns a mated score unless proven
   (stand-pat is an eval, eval is clamped to +-6000; delta prune cannot fire at a mated alpha since
   -6000 + 768 is above it). So a dropped node cannot create a false attacker mate. Shown from code, not tested on p1.
4. Upstream history: `eval` has never been assigned at oppo4 since the first public commit (d17d398, 2022-09-30),
   so all tuning happened on this behaviour. `FailHighOppo4Bonus` is a dead parameter.

## Candidates (cand/mk.py; binaries in R0, H, J)
| Id | Change | BENCH (test config) | Verdict |
|---|---|---|---|
| R0 | explicit rule, futility and likelyFailHigh guarded by `!oppo4` | identical: 4587838/4447fd06, built-in 17621937/8c1f72e5 | the fix; provably no-op for all rules; no A/B needed |
| H | R0 + own static eval on searched threat nodes, no parent eval in TT | 4131367 nodes, about 13.1 s (A/R0 12.9-14.5 s) | same rules, less noisy inputs, but no predicted Elo sign (BENCH -10% nodes is not explained by the small flip rates; params were tuned around the noise), so it does not qualify for an A/B |
| J | H + futility on | 2578015 nodes, 8.8 s | rejected: 12% false cuts, no safe margin |

A/B resolution from earlier data (386 games: +-21 Elo at 95%): +-10 needs about 1700 games (about 8.5 h), +-5 about 6800 (about 34 h).

## Limits
Standard only. Reference is the same engine searched deeper, not ground truth. Quiet baseline runs only at
sampled firing nodes and uses its real margin, including `improving`; oppo4 shadow uses improving=false, the
conservative side. BENCH time is 1-2 runs. R0 equivalence for Freestyle and Renju is by algebra plus the BENCH hash.

## Evidence 4 re-run (`instr/mate.py`, Freestyle as in the report, 1 thread)
A and B both report +M13 on p1 at depth 16 and 24 (different first moves) and +M15 on p9 at depth 16.
The report's +M25 for the fix did not reproduce on this build and net, so base's +M13 is not a false mate here.
