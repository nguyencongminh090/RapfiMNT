# PERF-14 — Where the extra branch misses come from

28 December 2026 · Network BENCH, depth 19, one worker · i7-1165G7, CPU 2

**Keep integrated PERF-13.** Code placement explains the extra misses.
The pooling loop in `Accumulator::move<VQMapping>` accounted for about
2.2 M extra mispredictions per BENCH. The gap persisted with the policy
cache disabled. In a [direct test of loop placement](2026-12-28-perf14-local.md#speed-check),
moving only the loop reduced process misses by 3.47% in the ratio of medians.
Process cycles changed by +0.16% [−1.28%, +2.42%], lower in three of five
pairs. This failed the 1% speed gate.

`large` is PERF-13's 16,384-entry experiment, `final` its integrated build, `ref`
the build without the cache. `large` and `final` contain the same search code:
2,808 functions moved by 16 bytes, and only `runProtocol`, `main` and
`Command::benchmark` differ. M is a million, G a billion events. "Not shown"
means that the range over the pairs contains zero.

## The gap does not depend on the cache

One session, ten rounds, order reversed every round. "Off" is the same binary
with the cache's allocation refused, "capped" is `INFO MAX_MEMORY 67108864`
before BENCH. Process-wide medians [minimum, maximum]:

| Build | Cache | Cycles, G | Instructions, G | Branch misses, M | Per 1,000 instructions | Per branch |
|---|---|---|---:|---|---:|---:|
| `ref` | none | 29.53 [29.24, 30.84] | 50.188 | 67.69 [67.23, 68.01] | 1.349 | 2.582% |
| `large` | on | 29.45 [28.69, 32.55] | 49.008 | 67.55 [67.32, 69.27] | 1.378 | 2.628% |
| `large` | off | 29.81 [29.13, 31.07] | 50.085 | 67.94 [67.25, 68.54] | 1.357 | 2.607% |
| `final` | on | 29.21 [28.74, 29.74] | 49.008 | 69.81 [69.52, 70.65] | 1.425 | 2.715% |
| `final` | off | 29.51 [29.06, 30.25] | 50.085 | 69.93 [69.54, 70.60] | 1.396 | 2.683% |
| `final` | capped | 29.79 [29.23, 30.60] | 50.090 | 70.11 [69.73, 71.14] | 1.400 | 2.690% |
| `ref` | capped | 29.71 [29.34, 30.20] | 50.193 | 67.61 [67.30, 68.10] | 1.347 | 2.579% |

The worker thread inside the ten searches, ten pairs each:

| Comparison | Misses, M | Cycles, M |
|---|---|---|
| `final` − `large`, cache on | +2.30 [+0.99, +2.59] | −233 [−2,751, +516], not shown |
| `final` − `large`, cache off | +1.93 [+1.28, +2.55] | −319 [−913, +357], not shown |
| Cache on − off in `large` | −0.41 [−0.80, +1.13], not shown | −405 [−1,129, +2,137], not shown |
| Cache on − off in `final` | −0.05 [−0.84, +0.30], not shown | −320 [−1,080, +219], not shown |

PERF-13's diagnostic still gives 105,627 hits in 343,687 probes over the ten roots,
and no probes with the cap. The caller (1.03 to 1.04 M misses) and Move Bench
(1.2 to 1.3 M) carry none of the gap. The capped runs agree with the refused
allocation. The TT resize in the capped command changes nothing measurable in `ref`.

Against `ref`, `final` has 3.13% [+2.22, +4.03] more misses and `large` −0.21%
(not shown), so PERF-13's two results repeat side by side. PERF-13's cycle gain is
not shown by this session alone: −1.09% [−5.12, +0.55], lower in 8 of 10 pairs.
[The six layouts below](#moving-the-code-reproduces-it) measure the cache itself, on against off, more precisely.

## One branch carries it

Four sampling passes per build and cache state. Samples times period give 99.9% of
the counter, and every sample has an address. Millions of misses per BENCH, ± sampling error:

| Place | In `large` | `final` − `large` | Cache on − off |
|---|---:|---:|---:|
| All samples | 64.89 | +2.39 ± 0.13 | +0.16 ± 0.13 |
| Later accumulator reads: `Accumulator::move<VQMapping>` | 15.63 | +2.332 ± 0.065 | −0.158 ± 0.065 |
| of which the pooling loop's exit test | 9.62 | **+2.194 ± 0.052** | −0.113 ± 0.052 |
| Cache lookup and candidate packing, inlined in `generateEvaluatorMain` | 0.34 | +0.000 ± 0.009 | +0.390 ± 0.009 |
| Policy evaluation: `MixEvaluator::evaluatePolicy` | 0.90 | +0.025 ± 0.015 | −0.133 ± 0.015 |
| Policy evaluation: `Accumulator::evaluatePolicy` | 0.88 | −0.004 ± 0.015 | −0.164 ± 0.015 |
| Lazy ordering: `MovePicker::operator()` | 1.53 | +0.094 ± 0.020 | −0.009 ± 0.020 |
| Lazy ordering: `insertionBranchByScore` | 0.67 | −0.039 ± 0.013 | +0.022 ± 0.013 |
| Value head: `starBlock` | 0.12 | +0.136 ± 0.007 | +0.003 ± 0.007 |

The loop is `for (int i = start; i < end; ++i)` over the changed outputs of one
value group in `eval/mix9svqnnue.cpp`. It runs for each of the nine groups on every
accumulator update, and its length changes from group to group. The branch was
selected on the odd passes (+2.18 M). The even passes confirm it (+2.21 M).

The cache moves misses around. Its probe and hit path add 0.39 M, and the policy
evaluations it saves remove about as many.

Branch records, two passes per build, show which way the branch goes when it is mispredicted:

| Pooling loop, M per BENCH | `large` | `final` |
|---|---:|---:|
| The loop ended, but was predicted to continue | 8.10 | 10.46 |
| The loop continued, but was predicted to end | 1.55 | 1.20 |

The gap consists of unpredicted exits. Loops of 15 to 25 outputs account for 2.19 M
of the 2.36 M. As a check, an indirect jump that is always taken was classified as
taken in every sample. The records do not say why the predictor does worse at
another address. **The mechanism inside the predictor is not identified.**

## Moving the code reproduces it

`scripts/perf14/pad.py` relinks the objects of `final` with 16 × N bytes of NOPs ahead
of the hot code. N = 0 reproduces `final` byte for byte. For every other N the script
checked that all functions have the same instructions, that the 2,739 functions behind the
pad moved by exactly 16 × N bytes, that the 2,783 ahead of it stayed, and that no data moved. The
[prediction](../todo/PERF-14-branch-misses.md#prediction-for-the-relinked-layouts) was
written before the first run. Worker medians of four rounds. The loop exit column comes from
two separate sampling passes per layout with the cache on.

| Layout | Loop start within its 64-byte line | Misses on, M | Misses off, M | Loop exit, sampled, M | Cycles on, G | Cycles off, G |
|---|---:|---|---|---:|---:|---:|
| `large` | 0 | 64.32 [64.07, 64.56] | 64.62 [64.30, 66.77] | 9.53 | 27.18 | 27.86 |
| N = 3 | 0 | 64.63 [64.61, 64.79] | 64.77 [64.31, 64.95] | 9.39 | 27.36 | 27.85 |
| `final` | 16 | 66.69 [66.26, 67.06] | 66.89 [66.74, 67.97] | 11.56 | 27.26 | 27.84 |
| N = 4 | 16 | 67.17 [67.05, 67.28] | 67.32 [67.10, 67.52] | 11.75 | 27.18 | 27.57 |
| N = 1 | 32 | 67.06 [66.75, 67.78] | 67.10 [67.01, 68.83] | 11.57 | 27.36 | 27.87 |
| N = 2 | 48 | 67.30 [66.80, 69.29] | 67.34 [67.21, 67.48] | 11.92 | 27.44 | 27.73 |

- **The prediction held.** N = 4 − N = 3 is +2.54 M [+2.34, +2.62] with the cache on and +2.55 M
  [+2.24, +2.91] with it off. `final` − `large` repeats at +2.37 M [+2.06, +2.88] and, with the
  cache off, +2.28 M [−0.02, +3.26]. One slow run of `large` causes that lower end. The loop's exit
  has 9.4 to 9.5 M misses at offset 0 and 11.6 to 11.9 M elsewhere. At offset 0 the 118-byte loop
  covers two 64-byte lines, at the other offsets three.
- **A smaller part does not follow the offset.** With the cache on, N = 3 has 0.32 M
  [+0.05, +0.53] more misses than `large`, and N = 4 has 0.48 M [+0.21, +0.78] more than `final`.
  With it off neither is shown. These misses are in other branches of the same hot block: 51.1 M in
  `large` and `final`, 51.4 to 51.8 M in the padded layouts. The code behind that block, which only the
  padding moves, has 4.05 to 4.11 M in all six. The reason is unknown.
- **Misses depend on the layout.** The standard deviation is 1.40 M between layouts and
  0.48 M between runs of one layout (cache off: 1.23 and 0.61 M). Identical code spans
  64.3 to 67.3 M, or 4.6%.
- **Cycles show no layout effect overall.** The standard deviation is 119 M (on) and 149 M (off)
  between layouts, 753 and 744 M between runs of one layout. Noise alone produces that (F = 1.1 and
  1.2). Two of eight single comparisons do exclude zero: N = 4 − N = 3 with the cache on, −179 M
  [−465, −14], and N = 4 − `final` with it off, −270 M [−602, −164]. Four pairs fall on one side by chance
  in one of eight comparisons. In both cases the layout with at least as many misses is the cheaper one.
- **The cache pays across the layouts.** Take the median of cache on − off over the rounds of each
  layout, then the mean over the six layouts: −552 ± 77 M cycles (−2.0%), lower in 6 of 6. With means
  instead of medians it is −521 ± 231 M, lower in 5 of 6. Three slow runs weigh in there: N = 2 with the
  cache on (30.9 G cycles) hides part of the gain, `large` (30.2 G) and N = 1 (31.0 G) with the cache
  off inflate it. A second session of two rounds gave −486 ± 105 M, 6 of 6. Misses change by
  −0.23 ± 0.06 M (6 of 6 lower) and −0.11 ± 0.09 M (4 of 6). This compares one binary with itself,
  not with `ref`.
- **The shim does not cause it.** A separate check ran four rounds with plain `perf stat`, no preloaded
  shim, cache on. Process-wide misses were 68.15 M in `large`, 67.95 M at N = 3, 70.52 M in `final` and
  71.05 M at N = 4. `final` − `large` was +2.37 M [+1.73, +3.09] and N = 4 − N = 3 was +3.10 M
  [+2.77, +3.44] ([16 runs](2026-12-28-perf14-repeat.csv)).

PERF-13's own table fits this. `ref` and `large` start the loop at offset 0 and had 67.6
and 67.7 M misses. The integrated build starts it at 16 and had 69.8 M. The 1,024-entry
build starts it at 32 and had 70.5 M, although its smaller cache also changes the work.

## Moving only the pooling loop

The relink moved 2,739 functions together. The [follow-up](2026-12-28-perf14-local.md)
kept every other branch fixed and moved nine bytes of padding from before the
118-byte loop to just after it. In `final`, moving the loop from offset 16 to 7
reduced sampled misses at its exit from 11.65 M to 9.10 M. In `pad03`, moving
it from offset 0 to 55 raised them from 9.24 M to 11.49 M.

**Exact 64-byte alignment was unnecessary on this CPU.** In a separate
[one-byte comparison](2026-12-28-perf14-local.md#one-byte-across-the-boundary),
misses rose from 9.94 M at offset 10 to 11.43 M at offset 11, where the jump's
last byte entered a third 64-byte line. The jump and its target moved together.
The predictor mechanism remains unknown.

## What the misses cost

| Estimate | Result |
|---|---|
| Needed for the 1% gate | 290 M cycles, or 127 per extra miss |
| Average price of a miss on the worker | about 30 cycles: 13.7 to 14.0 for recovery and resteer, 15.7 to 16.6 for issuing the wrong path |
| Estimated cost of 2.29 M extra misses at that price | about 70 M cycles, 0.24% of process cycles. The five pairs could not resolve an effect this small |
| Recovery and resteer cycles, `final` − `large`, eight pairs | +10 M [−43, +14] with the cache on, +10 M [−2, +25] off, not shown |
| Sampled cycles in the loop over the nine groups, offsets 16 to 48 against 0 | +52 ± 37 M (24 passes) and −19 ± 38 M (8 passes), not shown |
| Cycle difference / miss difference, `final` − `large`, eight pairs | −103 [−1,113, +23] per miss with the cache on, −36 [−213, +4] off: noise |

The recovery, resteer and issue events also count machine clears, so 30 is rather high. The
loop takes about 5.4 G cycles, a fifth of the worker's time, and 2.2 M fewer misses do
not make it measurably faster. The two sampled estimates average +16 ± 27 M cycles. Two standard
errors above that is 70 M again, and the less favourable session alone allows 52 + 2 × 37 = 126 M,
under half the gate. These estimates give little reason to expect a 1% gain
from moving this loop or reordering symbols.

The branch as a whole has 11.7 M misses in `final`. At 30 cycles that is 350 M, more than
the gate on paper. A change would have to remove over 80% of them and add no work. Nothing
measured here suggests that this is possible, so no candidate was built.

## Limits

- One CPU model, one compiler, one worker, BENCH only. User-mode counters.
- Desktop programs were open: the sibling CPU was busy 6% of the time (median, range 2 to 30%).
  No run was left out for being slow.
- No new PGO build was made. `ref`, the 1,024-entry build, `large` and `final` come from four separate
  PERF-13 profiles, and their misses follow the loop offset.

## Data and commands

| File | Content |
|---|---|
| [`perf14-runs.csv`](2026-12-28-perf14-runs.csv) | Counters of the 222 original runs with the shim. Every event was counted 100% of the time, and every run gave `3678521 / 6c2f3346`. The sessions `smoke` (one round of `counts`) and `probe` (one sampling pass) only tested the tools |
| [`perf14-local.csv`](2026-12-28-perf14-local.csv) | [Loop placement follow-up](2026-12-28-perf14-local.md#reproduction) with 16 sampling passes and five unsampled pairs. All 26 matched `3678521 / 6c2f3346` |
| [`perf14-sites.csv`](2026-12-28-perf14-sites.csv) | Misses per pass by branch and arm, at the addresses of `large`. Error = √(value × 1,009 / passes) |
| [`perf14-cycle-sites.csv`](2026-12-28-perf14-cycle-sites.csv) | The same for cycles. Error = √(value × 300,007 / passes) |
| [`perf14-loop.csv`](2026-12-28-perf14-loop.csv) | The pooling loop in every single sampling pass. The ± values for its cycles come from these |
| [`perf14-repeat.csv`](2026-12-28-perf14-repeat.csv) | The 16 runs without the shim, process-wide. In `build/perf14/bench/net`: `printf 'BENCH\nEND\n' \| taskset -c 2 perf stat -x, -e cycles:u,instructions:u,branches:u,branch-misses:u -o OUT ../../bin/NAME`, order reversed every round |

A column name of the site files is session, arm and number of passes.

The binaries come from `build/perf13/` (SHA-256 `ref` e06f2381d7f9, `large` fa5adb46f577, `final`
b8ba8a4cf567), the layouts from `pad.py` (N = 1 to 4: 9f1c0c6400ef, 6ec22ce4d2bb, 00f4cf21ed2d,
1aa7b9ac83dd). Clang 21.1.8, GNU ld 2.46, perf 7.0.14, kernel 7.3.8, microcode 0xbe, 24 W sustained
limit, governor `powersave`. Inputs: tracked sources 1ec2e8743e5f (as `collect.py freeze` computes
it, equal to `build/perf13/final`), `config.toml` 1361838432f2, weights freestyle 6bc0d1b0ff8e,
standard 84334f5db96f, Renju black 7ab8c974c30d and white a31f318518d3. If `build/` was cleaned,
rebuild with the [PERF-13
replay](../instruction/PERF-13-policy-score-cache.md#replay-the-foreground-experiment-2026-12-28)
and check the loop offsets in `hot_loop()` of `collect.py`. Existing sessions are not overwritten:
set `PERF14_DIR` to a new directory and use it as `W`. Run from `Rapfi/` on an idle machine:

```bash
cd scripts/perf14
python3 test_analysis.py
./collect.py freeze
./collect.py run counts 10 core ref_on_ lrg_on_ lrg_off fin_on_ fin_off fin_cap ref_cap
./collect.py run cost 8 cost lrg_on_ lrg_off fin_on_ fin_off
./collect.py run misses 4 misses lrg_on_ lrg_off fin_on_ fin_off
./collect.py run cycles 2 cycles lrg_on_ lrg_off fin_on_ fin_off
./pad.py 0 1 2 3 4
all="lrg_on_ lrg_off fin_on_ fin_off p01_on_ p01_off p02_on_ p02_off p03_on_ p03_off p04_on_ p04_off"
./collect.py run layouts 4 cost $all
./collect.py run laysites 2 misses lrg_on_ fin_on_ p01_on_ p02_on_ p03_on_ p04_on_
./collect.py run records 2 lbr lrg_on_ fin_on_
./collect.py run laycycles 2 cycles $all

W=../../build/perf14
./report.py counts $W/counts.jsonl
./report.py cost $W/cost.jsonl
./report.py layouts $W/layouts.jsonl
./report.py layouts $W/laycycles.jsonl
for s in misses cycles laysites laycycles; do ./sites.py $W/$s.jsonl $W/$s.json; done
./sites.py show $W/misses.json
./sites.py csv sites.csv $W/misses.json $W/laysites.json
./sites.py csv cycle-sites.csv $W/cycles.json $W/laycycles.json
./sites.py loop loop.csv $W/misses.json $W/laysites.json $W/cycles.json $W/laycycles.json
./report.py csv runs.csv $W/*.jsonl
./sites.py layouts $W/laysites.json
./sites.py layouts $W/laycycles.json
./sites.py layouts $W/cycles.json
./sites.py records $W/records.jsonl
./layout.py $W/bin/large $W/bin/final
```

The shim (`shim.c`) is preloaded into unmodified binaries. It refuses the cache's allocation,
and it reads one counter group per thread at the clock calls that BENCH makes around each search.
The ten windows must add up to the search time that BENCH prints, or the run is rejected.
