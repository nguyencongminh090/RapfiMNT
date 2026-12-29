# PERF-17 · Policy caching under MAX_MEMORY

[Task](../todo/PERF-17-budgeted-policy-cache.md) · [Planner](../../search/ab/memory.h) · [Protocol trials](../../scripts/perf17.py)

## Interface for protocol review

In a private copy of the Mix9SVQ config put `budgeted_policy_cache = true` in
the existing `[search]` table. Removing that key or setting it to false on
reload restores the legacy allocation policy. It defaults to false even
when an earlier config opted in. No release config changes.

- `INFO MAX_MEMORY` takes **bytes**. Zero assigns 350 MiB. The controller
  stores the normalized value in `SearchOptions::maxMemoryBytes`, where a
  zero field means that no cap has arrived. A new cap replaces the old one
  and clears any earlier hash override.
- A subsequent `INFO HASH_SIZE` supplies a **KiB** TT ceiling in the
  experiment. For instance, 8193 requests exactly 8,193 KiB if the rounded
  allocation fits. At 8191 the cache is off. Legacy AB and MCTS keep their
  replacement semantics. HASH_SIZE alone leaves PERF-13 unchanged.
- `Command::setSearcherMemoryLimit(options, boardSize)` waits for idle and
  reads the actual worker count, falling back to the configured count before
  START. Pass 15 before the board exists. START corrects this for the actual
  size. RULE, THREAD_NUM, SEARCH_TYPE and successful explicit or automatic
  config reloads derive a fresh plan from the request. START and RESTART
  preserve the cap. A failed config parse cannot publish a new plan.
  SEARCH_TYPE skips the intermediate copy of a reduced limit. BENCH keeps
  its usual 16 MiB control unless opted into capped AB, where it replans
  per board and rule for one worker and restores the saved engine state.
- The controller sets `policyCacheEntries` only if the requested TT size
  was obtained. The worker reads the copied grant, never a shared running
  balance. Identical TT requests return early in `HashTable::resize`. There
  is no per-move resize. Ponder, VCN, database, policy training and other
  evaluator types still bypass the cache. MCTS owns its existing budget
  split. The experiment does not assign unused cache space back to the TT
  mid-search. A failed worker allocation costs that worker its cache only.
- The cache still stores raw scores in candidate order. Rows, side, full
  key and the entire clipped bitset must match. History and countermove
  scoring run again. Each worker releases its entries at the end of the root.

## Accounting

This is an admission policy for ordinary 15×15 searches on one NUMA node
with the supplied models. The accounting uses the larger of the configured
rule reserve and the following estimate. The two allowances cover the same
non-TT costs. No Momoku allocation estimate or code was imported.

| Component | Allowance and basis |
|---|---|
| Shared weights | 18 MiB per VQ weight. Two 65,536 × 64 int16 codebooks, 2 × 442,503 uint16 indices, alignment and 153,408 bytes of head give 18,700,672 bytes before 2 MiB rounding. The registry shares a path on the same node. Renju has separate black and white paths, so reserve 36 MiB. |
| Per worker | 10 MiB. At 15×15 the two sets of seven accumulator arrays in `eval/mixcommon.h` request 6,860,260 bytes. There are also two 36 KiB delta buffers, history (the continuation table alone is 1,881,800 bytes), board, stacks, PV and queues. For larger boards use 20 MiB and no capped cache. |
| Fixed | 24 MiB for executable and libraries, game tables, caller, loading scratch, allocator slack and safety margin. Packed input uses 5,120-byte batches. VQ reorder uses the 512 KiB scores, three 128 KiB vectors, 64 KiB visited set and two variable vectors. It permutes in place. Network loads are serialized by the registry. |
| TT | 16 buckets of 64 bytes per logical KiB. Round available space down to 2 MiB pages before taking a smaller KiB ceiling. Linux rounds the allocation up even on the ordinary aligned fallback. Keep the existing 1 KiB logical floor when infeasible. |
| Policy | Up to 16,384 entries total. Leave 8 MiB for the TT, divide remaining bytes by `sizeof(Entry)`, cap the total, divide by worker count, then round down to a power of two. Charge only the resulting total. No slot means no allocation. |

For Standard at 134,217,728 bytes and one worker the reserve is 54,525,952
bytes, entries take 16,384 × 832 = 13,631,488 bytes, TT takes 65,011,712
bytes and 1,048,576 bytes remain. With three workers each gets 4,096 entries
and all three take 10,223,616 bytes. The TT gets 48,234,496 bytes.

The first representable cached plan requires the reserve plus 8 MiB plus
one 832-byte entry per worker. With zero configured reserve and one worker
this is 60 MiB + 832 bytes for Standard and 78 MiB + 832 for dual Renju.
These are arithmetic admission boundaries. A full one-worker cache needs
73 and 91 MiB respectively. At 128 MiB eight workers get no grant. Standard
has room for a 6 MiB TT and the Renju allowance alone exceeds the budget.
The base engine cannot promise arbitrary small caps. No process limit is
claimed for unsupported boards, more than eight workers, custom model
layouts, additional NUMA copies, database storage, manual TT dump loads,
allocator retention across arbitrary config or rule changes, or MCTS.

## Experiment and reproduction

The private baseline was the whole working source at
`1d9f311aef40c392970e9eedb3deffa07042919c`, including tracked edits and untracked
inputs. The read-only Momoku sibling was at `ec762459468a8b76e6039a806317c781e4e791c3`.
Use a fresh output directory with independent `base` and `cand` engine copies.
Keep identical `build/yixin-net` files in each. The local output root was
`Rapfi/build/perf17.p7BRW7` with status, manifests, logs and private configs.
Host was an i7-1165G7, Linux, 2 MiB huge pages, zero reserved hugetlb pages,
24 W long power limit, Clang 21.1.8. No random opening selection.

The smallest failure on the frozen allocator is a null-returning reservation
of one worker's share. It left `entries == nullptr` and `mask == 16383`.
The isolated assertion for zero mask exited 134. The new
`allocate_allocationFailure_safeFallback` covers failure after a successful
write. Run the same driver for the one-byte boundary and compact mask cases.

```bash
cd "$OUT/cand"
cmake --preset x64-clang-AVX512VNNI -B build/tests -DBUILD_TESTS=ON \
  -DENABLE_LTO=OFF -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
ninja -C build/tests rapfi_tests
(ulimit -c 0; build/tests/rapfi_tests --check-asserts-live)  # expect 134
build/tests/rapfi_tests
python3 scripts/perf17.py check "$PWD/build/tests/rapfi_tests" "$OUT/check"
for arm in base cand; do
  (cd "$OUT/$arm" && PGO_NET_DIR=build/yixin-net bash scripts/pgo_build.sh x64-clang-AVX512VNNI)
done
bin=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
base="$OUT/base/$bin"
cand="$OUT/cand/$bin"
python3 scripts/engine_bench.py verify "$base" "$cand"
for arm in base cand; do
  bash tests/vcn_measure.sh "$OUT/$arm/$bin" > "$OUT/$arm-vcn.txt"
  awk '{print $1,$2,$3,$4,$5,$7}' "$OUT/$arm-vcn.txt" > "$OUT/$arm-vcn-stable.txt"
done
diff -u "$OUT/base-vcn-stable.txt" "$OUT/cand-vcn-stable.txt"
python3 scripts/perf17.py rss "$cand" "$OUT/rss"
taskset -c 2 python3 scripts/perf17.py cycles "$cand" "$OUT/cycles"
```

The diagnostic uses `RAPFI_CACHE_STATS=1` only on `rapfi_tests --cache-bench`.
The release uses separate PGO profiles with LTO, built-in and network BENCH.
Linux measurements start a fresh engine per row, load through BEGIN, read
VmHWM, reset only that child's peak with `clear_refs=5`, then send BOARD
(7,7), (6,8), (9,8) to depth 15. Compare all completed depths, exact node
counts, evaluations, PV and move at one worker. At multiple workers check
legality, ownership, RSS and teardown independently.

Keep the stock zero-reserve uncached run separate from the matched trials.
At 128 MiB, A uses the non-TT allowance as `memory_reserved_mb` with caching
off. B increases that reserve by the TT reduction, still uncached. C uses
the opt-in with zero configured reserve. One Standard worker gets 76/62/62
MiB TT in A/B/C. One Renju worker gets 58/44/44. The release cycle screen
uses Standard, one worker, depth 18 on the same stones, all six orders,
one binary. Count user-mode work for BOARD through reply, including the
caller and cache setup, excluding startup and cold weight loading. B/C
isolates policy caching. A/B checks changing the TT. A/C tests the tradeoff.

For strength the reviewer should freeze a fresh Standard 15×15 manifest
with A and C configs, one worker, 128 MiB, 1,000 ms per turn, color pairs,
valid STC IDs and disjoint LTC confirmation. Use the
[paired procedure](../instruction/momoku-handoff.md#run-a-paired-comparison).
Declare the tolerated loss, error rates, seed, grace and powered pair cap
before play. Require valid replay, no time losses and independent rule
decisions. Leave the experiment disabled pending that evidence.

## Results on 2026-12-29

Keep the option off by default. The Standard screen passed the fixed-work
and memory checks. The smaller TT had no observable effect on this tree,
so a paired match remains necessary to assess playing strength.

The new private snapshot in `build/perf17-dec29/cand` used the revision above
with current working edits including SEARCH-22. The original PERF-17 baseline
PGO binary was reused for identity only. All eight config and model hashes
matched the original manifest. The fresh PGO binary served all release arms.
The diagnostic was a copy of the up-to-date AVX-512 test target in
`build/search22-review/tests` with `-UNDEBUG`. Local logs and manifests are
in `build/perf17-dec29`. SHA-256 hashes for the binaries follow.

| Binary | SHA-256 |
|---|---|
| Baseline | `7df5c67191483d4007d04463f1acfbfe7f0a2273c6a65fee7a7c80f4db9f3b14` |
| Release | `0729518fb4888c26562678b0aa144427a068d97d6ebe78b8d80f8f04127382ee` |
| Diagnostic | `35f4466d9174855d97119a4ec8ca3609bfaa2f33c1f20a7e4dc487e68b85feed` |

The assertion sentinel exited 134, 781/781 unit tests and 7/7 CTest suites
passed, and all ten verification cases matched. Built-in BENCH returned
13849671 / b3f429d2 and network BENCH 3678521 / 6c2f3346. All 24 VCN rows
matched after removing time. Both BENCH protocol cases and both reload
checks passed. Run `PYTHONPATH=scripts python3 tests/test_perf17.py` for
the three perf control tests. The first cycle attempt stopped on a trailing
NUL in the acknowledgement. After fixing the reader we restarted from
round zero and used only the complete run in `cycles2`.

### Depth 15

[Diagnostic allocations and counters](2026-12-29-perf17-check.csv) and
[release RSS](2026-12-29-perf17-rss.csv) come from separate processes.
Blank release counters mean instrumentation was absent. Cold includes setup.
All values below are for C at 128 MiB.

| Rule | Workers | TT KiB | Cache bytes total | Hits / probes | Cold peak KiB | Search peak KiB |
|---|---:|---:|---:|---:|---:|---:|
| Standard | 1 | 63488 | 13631488 | 5529 / 12250 | 107460 | 122136 |
| Standard | 3 | 47104 | 10223616 | 6889 / 13987 | 92048 | 105528 |
| Standard | 8 | 6144 | 0 | 0 / 0 | 55932 | 63568 |
| Renju | 1 | 45056 | 13631488 | 4560 / 10943 | 107276 | 121820 |
| Renju | 3 | 28672 | 10223616 | 6544 / 16870 | 92088 | 105348 |
| Renju | 8 | 1 | 0 | 0 / 0 | 68092 | 76588 |

All A/B/C peaks stayed below 131072 KiB. Eight-worker rows are fallback
observations only. The zero-reserve legacy control exceeded the cap in
every case (176512–207324 KiB peak) and is excluded. The minimum one-slot
Standard and Renju trials above reached 56116 and 71608 KiB respectively
across both phases. They recorded 279 and 355 hits. These measurements
cover one fresh process per row and do not establish a universal RSS bound.

At one worker A, B and C agreed at each reported depth on nodes, score
and PV in both builds. Standard finished at 128429 nodes, −350 and (6,6).
Renju finished at 101310 nodes, −157 and (8,7). Multi-worker replies were
in bounds and unoccupied. Their trees varied.

### Standard depth 18

[Six interleaved rounds on CPU 2](2026-12-29-perf17-cycles.csv) all finished
at 876912 nodes, −417 and (7,6) with identical PV. Median user cycles per
node were 7681.46 for A, 7588.75 for B and 7471.19 for C. Each cell gives
the percent change in medians per node and the six paired extremes.
A range crossing zero means an effect was not shown.

| Change | Cycles | Instructions | Branch misses |
|---|---:|---:|---:|
| A → B | −1.207 [−6.005, +4.880] | +0.002 [+0.002, +0.002] | −0.223 [−2.632, +0.764] |
| B → C | −1.549 [−5.181, −0.958] | −3.185 [−3.185, −3.185] | +0.164 [−0.502, +0.300] |
| A → C | −2.737 [−7.606, −0.554] | −3.182 [−3.182, −3.182] | −0.059 [−2.340, +0.258] |

Both cached comparisons saved cycles in every round. Neither the cost of
shrinking the TT alone nor a change in branch misses was shown. This is
one Standard position. No Renju speed or Elo conclusion follows.
