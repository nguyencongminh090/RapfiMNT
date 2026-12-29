# What changed after SEARCH-19, SEARCH-20 and PERF-09?

**2026-12-26 · Alpha-beta BENCH · Intel i7-1165G7 · core 2 · 24 W sustained**

PERF-09 reduced CPU work at the SEARCH-20 node counts and hashes. Compared
with the older installed engine, it also finished the network suite sooner
while searching fewer nodes per second. Both observations held across all
five network pairs in the comparison with the installed engine.

## Two separate experiments

These are medians. The two sessions have independent baselines. Each pair
ran sequentially and the order alternated. The percentages use unrounded
medians. Brackets show the minimum and maximum paired changes.

| Network BENCH | SEARCH-20 | PERF-09 | Change over 5 pairs |
|---|---:|---:|---:|
| Search nodes | 3,640,842 | 3,640,842 | 0% |
| Hash | `d0c6a886` | `d0c6a886` | matched |
| Process cycles / search node | 8,349 | 7,993 | −4.26% [−4.99, −3.66] |
| Search NPS | 436,918 | 443,680 | gain not shown, +1.55% [−3.82, +7.10] |
| Search time (ms) | 8,333 | 8,206 | gain not shown, −1.52% [−6.63, +3.98] |

| Network BENCH | Installed older binary | PERF-09 | Change over 5 pairs |
|---|---:|---:|---:|
| Search nodes | 4,587,838 | 3,640,842 | −20.64% |
| Hash | `4447fd06` | `d0c6a886` | different |
| Process cycles / search node | 7,449 | 7,953 | +6.76% [+4.97, +7.49] |
| Total process cycles (billions) | 34.175 | 28.954 | −15.28% [−16.70, −14.69] |
| Search NPS | 495,928 | 469,846 | −5.26% [−10.79, −0.26] |
| Search time (ms) | 9,251 | 7,749 | −16.24% [−20.43, −11.04] |

The installed binary has the pre-SEARCH-19 signatures. Its exact source
revision is unconfirmed. The five-pair run here is separate from the earlier
three-pair installed comparison in the [PERF-09 report](../todo/PERF-09-main-move-scoring.md).
On the classical control, the installed binary and PERF-09 recorded 2.36M
and 2.57M median NPS respectively (+9.08% [+7.04, +11.22], two pairs).

## Why the denominator matters

`scripts/engine_bench.py` starts the process under `perf stat`. The CPU
counter includes loading, roughly two million move/undo iterations, board
setup, search and teardown. In `command/benchmark.cpp`, the search timer
only spans `startThinking()` through `waitForIdle()` for each position.
Only those searches contribute nodes.

```text
process cycles / search nodes
    = search cycles / search nodes + other process cycles / search nodes
```

With fewer nodes, even identical setup work contributes more cycles per
node. The 504-cycle difference in the second table is a measurement of the
left-hand side. The split on the right remains unknown. The earlier 41%
recovery estimate combined runs from different sessions and is withdrawn.

## What may have changed inside search

- [SEARCH-19](../todo/SEARCH-19-four-three-futility-guard.md) prevents a reverse
  futility cut against an opponent four-three.
- [SEARCH-20](../todo/SEARCH-20-upstream-ab-ports.md) changed two cutoff return
  values, resolved counter-checks during VCF defence and added two-ply
  continuation history. The tables use 1,881,800 bytes per thread. The
  earlier no-PGO experiment with a zero contribution measured +1.3% network
  cycles at matching output. It cannot isolate the cost in these PGO runs.
- PERF-09 scores consecutive candidates together on AVX-512 and delays
  sorting. Its two BENCH signatures, eight MCTS/VCN cases and 24 depth-8
  VCN results matched SEARCH-20 after masking timing.

The proportions of cheap TT exits, forced defences and network evaluations
may differ between trees. A cache penalty from the tables is also plausible.
Neither was measured here. [PERF-10](../todo/PERF-10-ab-node-cost.md) will
test these explanations. These runs provide no estimate of playing strength.

## Reproduce the comparisons

From `Rapfi/`, using the saved AVX-512 VNNI binaries and the same network
configuration. SHA-256 prefixes for installed, SEARCH-20 and PERF-09 were
`4ec8ce3050e9`, `5eccf4684810` and `e70229441740` respectively.

```sh
net=build/yixin-net
new=$net/perf09-pbrain-rapfi
BENCH_DIR=build/perf09/bench taskset -c 2 scripts/engine_bench.py ab \
    "$net/search20-pbrain-rapfi" "$new" perf09 classical:5 mix:5
BENCH_DIR=build/perf09/compare-old taskset -c 2 scripts/engine_bench.py ab \
    "$net/pbrain-rapfi" "$new" old classical:2 mix:5
```

For each trial, divide `cycles:u` in the label's JSON file by the node count
in that trial's `sig`. Read NPS and the **last** total time from the matching
`raw/<label>-mix-<pair>-<side>.log`. The first total time belongs to Move Bench.
