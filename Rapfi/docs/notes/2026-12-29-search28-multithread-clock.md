# SEARCH-28 · Standard 15×15 with several search threads · 2026-12-29

[Task](../todo/SEARCH-28-multithread-game-clock.md) · [Guide](../instruction/SEARCH-28-multithread-game-clock.md) · [One-thread measurements](2026-12-29-search25-standard.md)

**Local activation.** On user request, `build/yixin-net` now runs the candidate PGO
engine with `multi_thread_clock = true` and `turn_time_reserved = 60`. The reserve
applies to the entire config, including ordinary clocks. Source defaults remain
off and 30 ms. The installed config already enabled all three SEARCH-25 switches.
The installed engine automatically started eight workers and published depths
2, 2, 3, 3, 4. With only message output changed to normal, the six-stone probe
reported 888/3,552 ms at 10,000 ms and 77/77 ms at 137 ms. To roll back the
installation, restore both `config.toml` and `pbrain-rapfi` from
`build/search28/activation/before`. Restart the engine after restoring them.

**Experiment.** The multi-thread switch makes the three SEARCH-25 switches
work with 2, 4 and 8 search threads, and one-thread results do not change. Forced
blocks take less than 0.2% of the replayed time. Three points stay open:

- **The default reserve missed a deadline with eight threads.** On an almost
  empty clock only the 30 ms reserve is left for a late stop. One of 5,066 such
  turns was answered 7 ms too late. This blocks the plan, and the half steps that
  need it, at the default reserve. The [60 ms trial](#eight-thread-reserve-sweep)
  met all deadlines and finished a pass on every turn. No replayed game lost on time.
- No match was played. Nothing here says whether the engine plays better.
- Neither GUI on this PC would use the clock. They send commands that exclude it
  with any number of threads.

## What the GUIs send

The command sequences come from the source code of the two GUIs and were sent to the
engines with the six-stone fixture, 10 s and +100 ms. The GUIs themselves were not
run. The ordinary budget is 476/1,398 ms (optimum/maximum), the plan 888/3,552 ms.

| Commands, all four switches on | Threads | Budget ms |
|---|---:|---:|
| RapfiGui as sent | 1 and 8 | 476/1,398 |
| Without `max_depth` | 8 | 476/1,398 |
| With `time_left` added | 8 | 476/1,398 |
| Without `max_depth`, with `time_left` | 8 | **888/3,552** |
| Yixin-Board as sent | 1 and 8 | 476/1,398 |
| Without `max_depth` | 8 | 476/1,398 |
| Without `max_depth` and `max_node` | 8 | 476/1,398 |
| Without those and `caution_factor` | 8 | **888/3,552** |

The base engine gave 476/1,398 ms in every row. The plan needs a reported balance, and
the engine drops that balance after a depth limit or a chosen candidate range. A node
limit excludes the clock too. RapfiGui always sends `max_depth` and never `time_left`.
Yixin-Board sends `time_left` with `max_depth`, `max_node 1000000000` and
`caution_factor`. SEARCH-28 kept these rules. Before local activation, RapfiGui started a
2026-12-24 build without the switches. Its protocol exclusions still apply. The saved GUI
settings also have no time limit and no increment.

## Frozen inputs and identity

Private root `build/search28` under Rapfi. `s0/src` is the working tree before the
first edit. Its production sources match the CMD-07 candidate and the frozen
SEARCH-25 tree, so their PGO engine is the base. The CMake difference is test
registration only. The candidate is a PGO + ThinLTO build of the final sources
(Clang 21.1.8, preset `x64-clang-AVX512VNNI`, trained on the built-in and the
network BENCH). `cand/sources.sha256` lists its files.

| Input | SHA-256 |
|---|---|
| Base PGO engine | `c6dcf73319e63e9078e55fe3e6f736bef5988d9f1a25e7e985fdebc12d73788e` |
| Candidate PGO engine | `a7b22c37089ac765ca552570324ffc4905eb91831f80f6322328601eb192c728` |
| Candidate `rapfi_tests` | `605aacbcd1dd6a8c2edb2c93cd5ab2a356193670dc588a0735701d1f9facadc2` |
| Standard network | `84334f5db96f45b3e36ebdde06d2259d878ae1eb347b7cf74574ac908b8d9e7d` |

- All ten fixed-work comparisons match with `multi_thread_clock` off and on
  (`13849671 / b3f429d2`, `3678521 / 6c2f3346`, six MCTS, two VCN).
- All 24 VCN rows match on move, score, depth and nodes.
- With one thread the 48 fixed-work replies of the clock probe match the base byte for
  byte, with the switch off and on.
- 843/843 C++ tests with live assertions (the sentinel exits 134) and CTest 10/10.

The clock probe gave 888/3,552 ms with the switch on at 1, 2, 4 and 8 threads, and
188/630 ms for an 800 ms balance reported before the timeouts. Fixed turns, nodes,
depth, analysis, whitelist, NBEST and VCN kept the ordinary budget. The base gave
476/1,398 ms at 8 threads. With `default_thread_num = 0` and no `THREAD_NUM` the engine
started 8 search threads and used the plan. The drivers count the threads of the
running process instead of trusting the request.

## Replays

Standard games 0, 1, 3 and 13 of `build/momoku100/match/games.jsonl`, one side from ply
five, 64 MiB, detailed output. One run at a time on a shared i7-1165G7 (four cores,
eight logical CPUs), started when less than 15% of the CPU was in use. Each run has 182
decisions and 23 forced blocks. The control keeps `charge_setup` and the budgeted cache
and leaves the three switches out. The candidate made 6,552 decisions at 64 MiB and 2,002 at
1,024 MiB, the base engine 1,456. None missed its deadline.

### Forced blocks

Mean time per block and share of the replayed time. Every one-pass block finished
exactly one depth-2 pass with a score, positive nodes and a PV that starts with the
reply.

| Threads | 10+0.1 control | One pass | Longest ms | 14+0 control | One pass | Longest ms |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 114.0 ms / 5.57% | 1.6 ms / 0.08% | 1.8 | 113.3 ms / 5.09% | 1.7 ms / 0.08% | 2.0 |
| 2 | 143.7 / 6.97% | 2.2 / 0.11% | 3.3 | 97.0 / 4.28% | 2.1 / 0.10% | 2.6 |
| 4 | 133.7 / 6.29% | 2.7 / 0.13% | 4.2 | 112.2 / 4.87% | 2.6 / 0.12% | 3.9 |
| 8 | 107.4 / 4.97% | 3.9 / 0.19% | 5.3 | 94.9 / 4.12% | 3.4 / 0.15% | 5.0 |

Brief output at 8 threads gave the same picture: 3 ms per block with all switches and
110 ms in the control.

### Plan and half steps at 10+0.1

The first 20 decisions cover plies 5 to 14. The margin is the least time left before the
deadline on any move. The last column is the balance after the last move of each game.

| Threads | Arm | First 20 mean ms | Mean depth / passes | Least margin ms | Left ms |
|---:|---|---:|---:|---:|---:|
| 1 | control | 539 | 19.09 / 18.09 | 1540.3 | 2,362–3,250 |
| 1 | block | 506 | 16.51 / 15.51 | 1588.9 | 2,447–3,468 |
| 1 | plan | 926 | 18.64 / 17.64 | 34.3 | 803–1,041 |
| 1 | plan + half | 682 | 18.12 / 33.67 | 35.8 | 844–1,343 |
| 1 | all three | 682 | 15.91 / 29.20 | 36.6 | 846–2,197 |
| 2 | control | 507 | 19.03 / 18.03 | 1715.3 | 2,529–2,790 |
| 2 | block | 479 | 16.75 / 15.75 | 1624.0 | 2,512–4,003 |
| 2 | plan | 921 | 19.11 / 18.11 | 34.4 | 741–912 |
| 2 | plan + half | 657 | 18.34 / 34.07 | 37.0 | 862–1,126 |
| 2 | all three | 615 | 16.07 / 29.54 | 34.7 | 908–1,955 |
| 4 | control | 506 | 15.28 / 14.28 | 1283.5 | 1,791–2,935 |
| 4 | block | 397 | 13.82 / 12.82 | 1395.1 | 1,938–2,971 |
| 4 | plan | 1,061 | 15.20 / 14.20 | 29.5 | 560–787 |
| 4 | plan + half | 827 | 14.36 / 26.14 | 31.1 | 598–938 |
| 4 | all three | 800 | 12.31 / 22.06 | 31.2 | 550–1,426 |
| 8 | control | 570 | 14.13 / 13.13 | 1197.3 | 1,686–2,763 |
| 8 | block | 447 | 12.31 / 11.31 | 1301.0 | 1,825–3,023 |
| 8 | plan | 1,073 | 14.12 / 13.12 | 17.8 | 512–750 |
| 8 | plan + half | 803 | 12.91 / 23.22 | 20.1 | 521–788 |
| 8 | all three | 744 | 11.48 / 20.30 | 28.3 | 553–1,270 |
| 8 | all three, `multi_thread_clock` off | 525 | 14.14 / 13.14 | 1287.4 | 1,782–2,852 |

Mean depth includes the blocks, which stop at depth 2 in the block and package arms. With
automatic thread selection the control and the package gave 1,368.9 and 28.2 ms. At 14+0
there is no increment to plan. The least margins at 8 threads were 433.9 ms for the
control, 560.2 for the block and 519.0 for the package.

## Low balances

With the plan the balance at 10+0.1 settles near 137 ms. Every move then spends about
100 ms and earns 100 ms, and `turn_time_reserved` (30 ms) is all that covers a late stop. The
runs below report 137 ms on every turn of the same four games. The first turn of a game
is left out because it also loads the network.

| Threads | Arm | Turns | Least ms left | Lowest 1% | Median | Below 20 ms | Too late |
|---:|---|---:|---:|---:|---:|---:|---:|
| 1 | plan | 4,984 | 32.2 | 33.8 | 37.2 | 0 | 0 |
| 2 | plan | 4,984 | 30.2 | 32.8 | 37.1 | 0 | 0 |
| 4 | plan | 4,984 | 25.8 | 28.7 | 36.2 | 0 | 0 |
| 6 | plan | 890 | 24.2 | 26.8 | 35.7 | 0 | 0 |
| 7 | plan | 890 | 17.8 | 24.6 | 35.7 | 1 | 0 |
| 8 | plan | 4,450 | 0.5 | 18.4 | 35.3 | 69 | 0 |
| 8 | plan, separate sample | 616 | −6.8 | | | 9 | **1** |
| 8 | all three | 890 | 8.5 | 17.6 | 47.3 | 10 | 0 |
| 8 | plan, 1,024 MiB | 1,780 | 13.0 | 24.4 | 37.0 | 5 | 0 |

The late turn is game 13, ply 35, in `build/search28/logs/62-sched.txt`. That sample leaves out
forced blocks and winning moves, so it has 154 turns per run instead of 178.

The main thread checks the clock, and with eight search threads it often has to wait for
a CPU. In the late turn it ran for 57 ms and waited for 83 ms. Where less than 25 ms were
left it had waited 57 ms at the median, in the other turns 10 ms. With four threads the
median wait was 0.5 ms. Eight search threads fill every logical CPU while a browser and other
desktop programs use up to one more. Linux divides the CPU between applications first, so one
busy browser thread gets far more of a shared CPU than one of eight engine threads. The runs
had nice 5, inherited from the session, which matters little between applications.

The ordinary budget cannot lose this way because it gives up at such a balance: 177 of its
178 answers came without a finished pass. With 210 ms left and +100 ms, the plan
searched for 103 to 168 ms, and the ordinary budget answered within 4 ms with an unscored
`0,0`, at every thread count. At 30 and 31 ms, and at 210 to 217 ms without an increment, both
answer within 8 ms and nearly always without a finished pass. The base engine does the same.

### Eight-thread reserve sweep

**Use 60 ms for the next private trial.** It was the smallest reserve tested here
that met every deadline and finished a pass on every turn. Keep the shipped settings
unchanged. The earlier 30 ms result came from a separate session.

We ran the frozen candidate and Standard network above with the plan alone, eight
verified search threads, 64 MiB and a fixed 137 ms balance at 10+0.1. Only
`search.timectl.turn_time_reserved` differed between the three private configs.
Each of 29 rounds rotated the starting reserve. Each run began at 9.4–14.9% CPU
use and covered the same 182 positions and 23 blocks. We checked every reply was
in bounds and on an empty square. [Per-run results](2026-12-29-search28-reserve.csv)
include the four first requests separately under `cold_*`.

Each row covers 5,162 turns after network loading. Margin is the balance minus
wall time through receipt of the reply, before the increment.

| Reserve ms | Late | No finished pass | Min margin ms | 1st percentile ms | Median ms | Mean passes | Mean spent ms |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 60 | 0 | 0 | 28.4 | 40.6 | 57.1 | 10.73 | 69.4 |
| 100 | 0 | 0 | 67.2 | 83.4 | 97.7 | 9.17 | 34.9 |
| 150 | 0 | 5,133 | 132.4 | 133.5 | 134.5 | 0.006 | 2.5 |

The tightest turn at 60 ms used 108.6 ms (round 18, game 13, ply 69). The main
thread waited 66.2 ms for CPU time. Separately, all 116 first requests per reserve
met their deadlines. At 60, 100 and 150 ms respectively, 0, 57 and 116 of those
requests finished no pass. The minimum margins were 26.6, 51.8 and 73.0 ms.

On the six-stone fixture the engine reported optimum/maximum budgets of 77/77
and 37/37 ms at 60 and 100 ms. At 150 ms the balance falls below the reserve,
so `planIncrement` returns early and the ordinary budget is zero. The fixture
returned `0,0` without a budget line. The 29 scored replies in that arm were
all the same immediate win (game 3, ply 105, `+M1`). None searched any nodes.

A larger reserve changes the balance at which the engine can spend the full
100 ms increment. With 60 ms reserved and 160 ms left, the fixture reported
100/100 ms. Five additional runs at that balance used the proposed match limit
of 128 MiB (6 MiB table). All 890 warm turns finished a pass, with 38.9 ms
minimum margin and 58.5 ms median. The 20 first requests also finished a pass
and had at least 32.3 ms left. Both balance and memory changed, so this sample
is separate.

The fixed balance resets on every move. Repeating four games cannot rule out
rare timeouts under other loads or establish strength. Even assuming independent
turns with a constant risk, zero misses in 5,162 gives a one-sided 95% upper
bound of 0.058% per turn.

## Where the time goes

A private build with [the timing patch](../../tests/experiments/search28-timing.patch)
stamps each step. It has no PGO or LTO, so it is slower than the engine under test. The
first request of a game is left out. Median / maximum in ms, all three switches,
10+0.1.

| Threads | Block: setup | Block: search | Other moves: setup | Stop to last helper idle | Reply outside the engine |
|---:|---:|---:|---:|---:|---:|
| 1 | 0.25 / 0.55 | 0.12 / 0.64 | 0.27 / 0.57 | no helper | 1.21 / 1.80 |
| 2 | 0.48 / 0.85 | 0.40 / 1.00 | 0.46 / 1.23 | 0.12 / 0.94 | 1.15 / 2.00 |
| 4 | 0.63 / 1.01 | 0.77 / 1.53 | 0.68 / 2.54 | 0.27 / 1.96 | 1.16 / 2.15 |
| 8 | 1.22 / 1.69 | 0.86 / 1.53 | 1.34 / 2.66 | 0.54 / 2.68 | 1.19 / 3.15 |

Only the main thread was active in a one-pass block. The control stops its helpers about as
fast (0.45 / 1.31 ms at 8 threads). What grows with the thread count is the delay of a hard
stop behind its limit. The main thread looks at the clock once per 1,024 of its nodes and may
wait for a CPU in between. The longest delays at 10+0.1 were 4.2 ms with 1 thread, 6.3 with
2, 8.5 with 4 and 32.9 with 8. With 8 threads the control reached 7.9 ms at this clock and
16.5 ms with 1,024 MiB, which its larger margins absorb.

## Leader share across the pool

The plan ends a search earlier once more than 88% of the nodes went into the leading move. In
a pool it now counts the leader's nodes and all nodes over every worker. A worker adds the
nodes of a root move when it has finished that move, while its unfinished nodes already count
in the total. The pool share is therefore never too high and cannot end a search too early.
But it passes the threshold much less often than the share of the main thread alone, so a pool
saves less time this way. The table shows the stop checks from depth 6 on.

| Threads | Limit | Arm | Checks | Above 88%, pool as used | Above 88%, main thread alone |
|---:|---|---|---:|---:|---:|
| 1 | 64 MiB | plan | 2,036 | | 573 (28%) |
| 2 | 64 MiB | plan | 2,015 | 364 (18%) | 565 (28%) |
| 4 | 64 MiB | plan | 1,020 | 229 (22%) | 347 (34%) |
| 8 | 64 MiB | plan | 920 | 156 (17%) | 297 (32%) |
| 8 | 1,024 MiB | plan | 1,753 | 124 (7%) | 477 (27%) |
| 8 | 1,024 MiB | all three | 2,539 | 36 (1%) | 379 (15%) |

The threshold was not retuned. Preparing the counters took 11 to 13 µs per move at 8
threads, and one check 0.3 µs instead of 0.08 µs. That is below 0.01% of an average move. The
counters need less than 2 KiB per worker. Peak memory at the 64 MiB limit was 44 to 45 MiB with
2 threads, 53 with 4 and 75 to 77 with 8, with no trend between the arms.

## The 64 MiB limit removes the hash table

Each worker reserves memory before the transposition table gets any
([PERF-17](2026-12-28-perf17-budgeted-policy-cache.md)). From four threads on the replay
limit leaves only the 1 KiB minimum.

| Limit | | 1 thread | 2 | 4 | 8 |
|---|---|---:|---:|---:|---:|
| 64 MiB | table | 8 MiB | 2 MiB | 1 KiB | 1 KiB |
| | policy cache slots per worker | 4,096 | 0 | 0 | 0 |
| 128 MiB | table | 62 MiB | 52 MiB | 32 MiB | 6 MiB |
| | policy cache slots per worker | 16,384 | 8,192 | 4,096 | 0 |
| 1,024 MiB | table | 958 MiB | 948 MiB | 928 MiB | 888 MiB |
| | policy cache slots per worker | 16,384 | 8,192 | 4,096 | 2,048 |

This is why the control reached depth 19 with one thread and only 14 with eight, on both
engines. The saved GUI settings give the engine 1,024 MiB, so the replays were repeated with
that limit. The control then reached depth 18 with eight threads.

| Clock | Threads | Arm | Block mean ms / share | First 20 mean ms | Mean depth / passes | Least margin ms |
|---|---:|---|---:|---:|---:|---:|
| 10+0.1 | 4 | control | 103.1 / 5.07% | 591 | 19.49 / 18.49 | 1794.2 |
| 10+0.1 | 4 | plan | 115.3 / 4.84% | 1,018 | 19.46 / 18.46 | 33.5 |
| 10+0.1 | 4 | all three | 2.5 / 0.10% | 778 | 16.03 / 29.50 | 33.8 |
| 10+0.1 | 8 | control | 137.3 / 6.71% | 557 | 17.98 / 16.98 | 1685.1 |
| 10+0.1 | 8 | block | 3.5 / 0.17% | 529 | 15.78 / 14.78 | 1517.7 |
| 10+0.1 | 8 | plan | 124.6 / 5.21% | 1,043 | 18.36 / 17.36 | 29.9 |
| 10+0.1 | 8 | plan + half | 144.3 / 6.12% | 846 | 17.40 / 32.25 | 36.3 |
| 10+0.1 | 8 | all three | 3.0 / 0.13% | 838 | 15.53 / 28.41 | 30.5 |
| 14+0 | 8 | control | 121.0 / 5.43% | 679 | 18.13 / 17.13 | 847.7 |
| 14+0 | 8 | block | 3.3 / 0.15% | 755 | 16.03 / 15.03 | 787.9 |
| 14+0 | 8 | all three | 3.3 / 0.15% | 751 | 16.12 / 15.12 | 1134.5 |

## Lifecycle and races

`tests/search28_stress.py` mixes planned turns, stops during a turn, during a first pass and
during the reply, blocks, resizing (8 → 1 → 4 → 8), restarts, rule changes, cancelled
pondering, brief output and fixed-node searches. Each run had 250 rounds and 492 requests.
Every request got exactly one legal reply, and the last one-thread search matched a
fresh process.

| Engine | Threads | Limit | Replies | Longest stop ms | Least margin ms |
|---|---:|---|---:|---:|---:|
| Candidate | 2 | 64 MiB | 492/492 | 5.6 | 22.0 |
| Candidate | 4 | 64 MiB | 492/492 | 6.1 | 20.2 |
| Candidate | 8 | 64 MiB | 492/492 | 7.6 | 21.4 |
| Candidate | 8 | 512 MiB | 492/492 | 7.2 | 19.4 |
| Base | 8 | 64 MiB | 492/492 | 8.3 | 21.3 |

ThreadSanitizer reported nothing in the full test suites (base 806/806, candidate
843/843) or in shorter stress runs of both engines at 2, 4 and 8 threads. It did find the
deliberate race of a control program. It only sees interleavings that occur, and
its build has neither PGO nor LTO. The checked candidate sources differ from the final ones in one
comment and in a macro that selects single tests.

## Prepared matches, not played

`build/search28/match` holds the engine, the referee, the configs, the books and one frozen plan
per row. Each plan is byte for byte the one that `paired_match.py run` writes. This was checked by
stopping the runner before it starts an engine. `bash build/search28/match/<row>.sh` starts a
row, for example `all10-8t.sh`. Both sides use the candidate engine. Their configs differ only in
the tested key. One match worker, 128 MiB, no pondering, no grace, 225 plies, 120 s watchdog,
α = β = .05, at least 50 pairs. Seeds and opening IDs are in the plans.

| Row, for `8t`, `4t` and `2t` | Candidate against control | Clock | H0 / H1 | Cap in pairs | Hours at the cap |
|---|---|---|---|---:|---:|
| `all10` | all three, `multi_thread_clock` on against off | 10+0.1 | 0 / +20 | 467 | 8 |
| `all60` | same | 60+0.6 | 0 / +20 | 524 | 50 |
| `plan10`, `plan60` | plan, on against off | both | 0 / +20 | 467, 524 | 8, 50 |
| `half10`, `half60` | plan + half against plan | both | 0 / +20 | 467, 524 | 8, 50 |
| `block14` | block, on against off | 14+0 | −5 / 0 | 467 | 7 |
| `block10` | same | 10+0.1 | −5 / 0 | 467 | 8 |
| `block60` | same | 60+0.6 | −5 / 0 | 3,789 | 358 |
| `all10-8t-1024m`, `all60-8t-1024m` | as `all10` and `all60`, 1,024 MiB | both | 0 / +20 | 467, 524 | 8, 50 |

Hours are for one thread count, from about 60 s per pair at 10+0.1, 51 s at 14+0 and 340 s at
60+0.6 in earlier matches. SEARCH-25 measured pair variances from 0.018 to 0.068. For 95% power with a
fixed number of pairs they give:

| Pair variance | 0 against +20 | −5 against 0 |
|---:|---:|---:|
| 0.018 | 238 | 3,789 |
| 0.040 | 524 | 8,362 |
| 0.068 | 891 | 14,216 |

The sequential test needs about half as many when one hypothesis is true. Before any row starts:

- The frozen plans still use 30 ms. For an eight-thread trial at 60 ms, set the reserve
  on both sides and freeze new configs and plans. A time loss ends a run as INVALID.
  The following risk estimate applies to 30 ms only. With the plan about 19
  turns of a long game started with less than 200 ms, and 28 of 36 earlier Standard games at 10+0.1
  went past ply 50, where that begins. That makes about 14,000 low-balance turns in `plan10-8t`. At
  one late turn in 5,066 about three of them would be late, and the run would probably not finish. The
  same holds for `half10-8t`. This rests on a single event: the 95% interval runs from 0.1 to 15 late
  turns. The package gets there less often. The same rate gives 0.5 late turns in `all10-8t`, with an
  interval from 0.01 to 2.8.
- With two and four threads there was no sign of the problem. None of 4,984 turns each was late, and
  the least left was 26 ms. But this only limits the rate to 0.06%, `plan10-4t` would have about
  12,900 such turns, and one turn with four threads waited 43 ms for a CPU. An INVALID run is
  not excluded there either.
- Decide the memory. With eight threads 128 MiB leaves a 6 MiB table. The two `1024m` rows match
  the GUI setting.
- There are only 467 unused STC openings. All STC rows share them, and SEARCH-25 needs them for its
  own acceptance. They cover a gain of 20 Elo only up to a variance of about 0.036, and they
  cannot decide a −5 / 0 row. Generate more openings or give each task its own part.
- The variances come from one-thread pilots with few pairs.

## Not covered

- Paired play, including pilots.
- The GUIs themselves, an idle PC and normal process priority.
- The ONNX evaluator, a build without threads and the policy training build. Their changed files only
  passed a syntax check.

## Reproduce

Run from Rapfi. ENGINE is an absolute path. ARMS holds one private network directory per arm with
`coord_conversion_mode = "none"`. PROBE is the layout from the
[SEARCH-25 guide](../instruction/SEARCH-25-game-clock.md#reproduce-the-standard-checks).

```sh
export PYTHONPATH=$PWD/scripts
R="python3 tests/search28_replays.py"; GAMES=build/momoku100/match/games.jsonl
bash tests/search25_clock.sh PROBE standard 8
$R run ENGINE $GAMES ARMS OUT --clock 10000 100 --threads 1 2 4 8 --arms off block plan half all
$R run ENGINE $GAMES ARMS OUT --clock 14000 0 --threads 1 2 4 8 --arms off block all
$R report OUT
# About 16 s per run. Repeat with LOW/2, LOW/3 and so on.
$R run ENGINE $GAMES ARMS LOW/1 --clock 10000 100 --bank 137 --threads 8 --arms plan
$R tail LOW/*
STRESS=$PWD/tests/search28_stress.py; (cd ARMS/all && python3 $STRESS ENGINE --threads 8 --rounds 250 --capped)
```

The logs are in `build/search28/logs`, the raw rows in `replays`, `replays-1g`, `replays-base`,
`replays-trace`, `replays-trace-1g`, `low`, `low-wait` and `low-1g` beside it.

To repeat the reserve sweep from Rapfi, use a fresh output directory. The original
logs, configurations and hashes are under `build/search28/reserve`.

```bash
export PYTHONPATH=$PWD/scripts
s=build/search28
d=$(mktemp -d "$s/reserve.XXXXXX")
for r in 60 100 150; do
    cp -a "$s/arms/plan" "$d/r$r"
    sed -i "/^\[search.timectl\]/a turn_time_reserved = $r" "$d/r$r/config.toml"
done
replay=(python3 -B tests/search28_replays.py run "$s/cand/engine" build/momoku100/match/games.jsonl "$d")
arms=(r60 r100 r150)
for i in {01..29}; do
    "${replay[@]}" "$d/low/$i" --clock 10000 100 --threads 8 --bank 137 --arms "${arms[@]}"
    arms=("${arms[@]:1}" "${arms[0]}")
done
for i in {1..5}; do
    "${replay[@]}" "$d/extra/$i" --clock 10000 100 --threads 8 --bank 160 --memory 128 --arms r60
done
for group in low extra; do
    python3 -B tests/search28_replays.py tail "$d/$group"/*
done
```
