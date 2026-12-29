# PERF-16 — First writes to Mix9SVQ convolution scratch

28 December 2026 · Integrated PERF-13 evaluator · Foreground alpha-beta

**Keep the PERF-13 evaluator unchanged.** The first-write implementation
preserved all 154 search results. Its isolated scatter and pool took 4.65%
fewer cycles on the BENCH trace, but the [full engine](#acceptance-measurements)
won only one of five network pairs and one of five book pairs. Standard
single-thread MCTS used 2.47% more cycles and lost every pair. No strength
test or playing-strength claim.

## Which operations could disappear?

A physical move is one worker call to `Accumulator::move` for one perspective.
For each root the diagnostic recorded both a histogram and the chronological
sequence of played cells. Every histogram agreed with its trace. The
[per-root counts](2026-12-28-perf16-counts.csv) join to the
[PERF-15 root results](2026-12-28-perf15-roots.csv) by suite and ID.
BENCH roots 3 and 4 use size 20. The others use size 15.

| Suite | Rule | Physical moves | Off-center inputs | First writes | Later adds | Baseline clears |
|---|---|---:|---:|---:|---:|---:|
| BENCH | Freestyle | 1,216,175 | 41,714,647 | 148,090,264 | 238,287,134 | 137,722,462 |
| BENCH | Standard | 740,498 | 25,179,127 | 88,883,503 | 144,393,122 | 81,223,014 |
| BENCH | Renju | 518,669 | 18,644,386 | 66,235,845 | 106,231,650 | 60,759,447 |
| BENCH | All | 2,475,342 | 85,538,160 | 303,209,612 | 488,911,906 | 279,704,923 |
| Book | Freestyle | 1,535,850 | 53,361,736 | 189,051,016 | 305,027,258 | 173,606,342 |
| Book | Standard | 1,935,821 | 67,103,729 | 237,704,530 | 383,651,420 | 218,303,473 |
| Book | Renju | 2,131,406 | 74,121,234 | 262,605,260 | 423,668,500 | 241,119,711 |
| Book | All | 5,603,077 | 194,586,699 | 689,360,806 | 1,112,347,178 | 633,029,526 |

Each input, including the center, contributes to nine padded slots. First
writes include the border. Only playable outputs are pooled and cleared.
Visiting each center of a 15×15 board once gave 6,520 off-center inputs,
60,705 contributions, 22,937 distinct padded slots summed over plans,
20,329 playable outputs and 18 distinct off-center masks. The center always
has mask 511. A set bit at spatial index k selects kernel weight 8 − k.

An independent oracle ranks playable inputs by direction and signed
distance, then searches for the earliest contributor to **each output**.
All 3,795 plans for sizes 1 through 22 matched. The C++ screen uses the
frozen constructor and checks input slots, ordered playable outputs and
all nine group ends against those plans. Changing one bit fails the oracle.
Filling every scratch lane with 0xa5a5 left the same output rows and
group sums as clean replay, including on zero deltas. Removing one
required first write on a zero input exposed all 32 poisoned lanes.

## What Clang emitted

The uninstrumented PGO release's VQ move starts at 0x1699a0. Its stack
reservation is 0x700 bytes after alignment. The off-center scatter, like
the center, uses one memory-source add per slot. For example, at +0x752
the first two signed products round separately. The load is part of the
add. The pooling loop at +0x970 through +0x9e6 includes a separate zero
store at +0x99b. Offsets below are relative to this binary's VQ symbol.

```asm
+752  vpmulhw   zmm15,zmm9,zmm14
+758  vpmulhw   zmm16,zmm9,zmm13
+75e  vpsubw    zmm15,zmm15,zmm16
+769  vpaddw    zmm15,zmm15,[r8+rax]
+776  vmovdqa64 [r8+rax],zmm15
...
+994  vpaddw    zmm4,zmm3,[r8+rax]
+99b  vmovdqa64 [r8+rax],zmm0
+9a2  vmovdqa64 [r13],zmm4
```

The [standalone screen](../../scripts/perf16/screen.cpp) times scatter and
pooling together. It replays the exact center order with deterministic,
pre-scaled synthetic vectors, nine resident weights, wrapping arithmetic,
ReLU, widening and output and group stores. It omits shape lookup,
version indirection, direct features, global reduction and search. The
parent rows use fixed contiguous storage. This isolates the cost of choosing
a first writer. Cache pressure, loop placement and branch prediction can
differ inside the engine.

- **Clear** uses the original read-add-store and clears after pooling.
- **Bits** loads a 16-bit mask per line cell and branches over each of nine
  memory-source adds. The first test at 0x2e71 jumps to the store at
  0x2e7d, skipping the read at 0x2e77. This adds 769,843,440 bit decisions
  over the BENCH trace.
- **Dispatch** uses a predecoded pattern ID and a jump table at 0x3466–0x3472.
  Each target has constant first-write decisions. The compiler shares
  tails. Both variants overwrite all nine center destinations directly.

The three standalone update functions occupy 1,193, 1,200 and 4,561 bytes respectively.
Neither first-write path spills vectors. The table holds 624 bytes per plan
plus a separate 80 bytes for 40 masks or IDs, with no per-move copy.
For size n that is 624n² → 704n² bytes shared between workers, or
140,400 → 158,400 for 15, 249,600 → 281,600 for 20 and
302,016 → 340,736 for 22. The engine's 24-byte OnePointChange and its
40-element stack array are untouched. No global alignment change.

## Cost screen

The [raw replay runs](2026-12-28-perf16-screen.csv) include all four
user-mode events for each rule and the complete trace. Five rounds reversed
the order on alternate rounds. Each cell is a ratio of medians with the
paired range and count lower out of five. A range crossing zero shows no
consistent difference.

| Suite | Method | Cycles | Instructions | Branches | Branch misses |
|---|---|---|---|---|---|
| BENCH | Bits | −2.90% [−4.59, −1.04] 5 | +14.29% [14.29, 14.29] 0 | +187.01% [187.01, 187.01] 0 | Not shown [−4.32, 6.52] 4 |
| BENCH | Dispatch | −4.65% [−5.03, −2.49] 5 | +0.74% [0.74, 0.74] 0 | +41.39% [41.39, 41.39] 0 | +10.56% [9.70, 14.91] 0 |
| Book | Bits | −3.61% [−4.72, −2.89] 5 | +14.33% [14.33, 14.33] 0 | +188.75% [188.75, 188.75] 0 | −8.83% [−9.58, −7.57] 5 |
| Book | Dispatch | −3.03% [−5.93, −0.10] 5 | +0.75% [0.75, 0.75] 0 | +41.59% [41.59, 41.59] 0 | +2.93% [1.50, 4.00] 0 |

One network BENCH process took 30,080,898,677 user cycles, so the 1% gate
requires about 301 million cycles or 122 cycles per physical move.
Dispatch saved 191 million cycles in isolation, about 77 per move.
Bits saved 119 million, about 48 per move. Both paid for their own checks.
Dispatch gave the larger BENCH saving and much less instruction growth.
Bits had the larger book saving. The full trial therefore used dispatch.

The baseline worker profile also suggested a full trial was worthwhile.
The worker VQ symbol at 0x16a7d0 matched the release's instructions after
normalizing addresses. One sample per 300,007 cycles, filtered by worker
TID and monotonic search windows. All four event counters ran throughout
each window. These sample counts only establish the scale of the regions.

| Region | VQ offsets, hex, half open | BENCH samples | Book samples |
|---|---|---:|---:|
| Total worker | | 104,530 | 214,906 |
| Entire VQ move | 0–bdd | 45,606 | 92,375 |
| Center scatter | 533–68f | 291 | 627 |
| Line scatter | 730–885 | 5,939 | 14,190 |
| Mixed tail | 885–8dd | 1,741 | 4,263 |
| Pool and clear | 8ef–a71 | 19,584 | 40,864 |
| Last four regions | | 26.36% | 27.89% |

The pool includes lookup, ReLU, reduction and version stores. The mixed tail
also contains direct channels. A proportional 4.65% reduction across
26.36% of the worker would be 1.23% of worker cycles, an optimistic estimate.
The isolated replay and proportional estimate fall on opposite sides of
the target. Neither gives a whole-process result. Logical scratch bytes
do not measure memory traffic.

### Independent baseline checks

One process per binary, four user counters at 100% coverage. Search time
excludes Move Bench. The installed copy searches a different tree and stays
outside the comparison.

| Binary | Nodes / hash | Search ms | Cycles | Instructions | Branches | Misses |
|---|---|---:|---:|---:|---:|---:|
| Frozen release | 3678521 / 6c2f3346 | 8,888 | 30,080,898,677 | 49,004,741,195 | 2,570,228,270 | 70,249,046 |
| Installed yixin-net | 4587838 / 4447fd06 | 10,145 | 35,284,501,559 | 60,904,950,733 | 3,601,051,024 | 84,872,344 |

## Full evaluator trial

The [experiment patch](../../tests/experiments/perf16-first-write.patch)
derives masks in the constructor's existing touched array. The 18 masks fit
in a table indexed by a byte per point. The ID travels with the input in
the unused byte of OnePointChange. AVX-512 dispatches to constant masks.
AVX2 decodes the same ID and tests each bit for both batches. Dense and VQ
use the same scratch invariant. Each first writer initializes every channel.
No pool clears a row. Plan size grows from 624 to 664 bytes, an increase
of 40n² bytes per board size. Total storage is 149,400 bytes at size 15,
265,600 at 20 and 321,376 at 22. The 40 × 24 byte change array stays fixed.

Clang's record layouts place the ID at byte 7 between the group and the
first pointer. Both release functions align the stack to 64 bytes and
reserve 0x700 bytes. The VQ function grew from 3,037 to 6,073 bytes.
The candidate starts at 0x16a8e0. Its nine weights stay in registers
with no ZMM spills beyond the intended direct-channel sums. The loop
now tests for the center at 0x16af78 on each visit. Off-center points
read the ID at 0x16afef, check the range, and jump via the table at
0x2773d0. Following each of the 18 signed table offsets and the shared
tails recovered the exact nine-bit masks from the loads preceding the
nine stores. The center enters the all-first body at 0x16b489.

```asm
16b040  movsxd    rax,DWORD PTR [rdx+rcx*4]
16b044  add       rax,rdx
16b047  jmp       rax
...
16b489  vpmulhw   zmm14,zmm9,zmm13
16b48f  vpmulhw   zmm15,zmm9,zmm12
16b495  vpsubw    zmm14,zmm14,zmm15
16b49b  vmovdqa64 [r11],zmm14
...
16ba0e  mov       r14,[rsp+0x30]
16ba13  add       r14d,ebx
16ba16  mov       [r13+rax*2],r14w
16ba1c  mov       r14,[rsp+0x30]
...
16ba2e  vpaddw    zmm4,zmm3,[r15+rax]
16ba35  vmovdqa64 [r12],zmm4
```

The pool loses its zero store but gains two scalar stack reads for the
new row index. Its loop grows from 118 to 121 bytes. At each point
the change array also supplies an extra byte load, a range check and
an indirect jump. The replay uses a separate table and does not include
the version index calculation.

### Correctness

- The isolated diagnostic passed 709/709. Removing the counter caused
  the expected two-move test failure. The original accumulator with
  scratch poisoning failed the scalar global sum comparison.
- The experiment passed 719/719 AVX-512 VNNI, 705/705 AVX2 and 719/719
  AVX-512 VNNI with AddressSanitizer. All four test builds used
  `-UNDEBUG` and aborted at the deliberate assertion sentinel.
  The twelve additional cases use the existing test driver. They compare
  VQ and dense maps, physical version rows, wide group and global sums,
  float bits for both perspectives and requested policy scores after
  passes, overlapping siblings and partial or multi-ply flushes.
- All ten search checks agreed. Classical BENCH returned
  `13849671 / b3f429d2`, network BENCH `3678521 / 6c2f3346`. All six
  MCTS goldens and both VC goldens agreed. All 24 depth-8 VCN rows
  agreed excluding elapsed time. Use the built-in config here. The GUI
  config's UCI-like output leaves the VCN script's search columns empty.
  The driver rejects incomplete rows.
- The Python suites passed 14/14 PERF-16 and 16/16 PERF-11 tests.

## Acceptance measurements

[Raw gate runs](2026-12-28-perf16-gates.csv) list all four counters for
each trial, including the worker totals by rule. The process counts include
startup and Move Bench for AB. Standard MCTS ran one thread for 250,000
nodes with edge mass 0.99. All ten timed MCTS outputs matched after masking
time and speed. Book counts cover only the foreground worker. Every pair
alternated order, starting with the baseline on odd trials. Each number is
the percentage change in the ratio of the two medians, followed by the
range of within-pair changes and the number of pairs lower out of five.

| Workload | Cycles | Instructions | Branches | Branch misses |
|---|---|---|---|---|
| Network AB | +0.87 [−4.12, +2.63] 1 | +2.39 [+2.39, +2.39] 0 | +13.61 [+13.61, +13.61] 0 | −1.85 [−4.66, −0.10] 5 |
| Classical AB | −2.06 [−4.82, +0.78] 4 | +1.16e−6 [−1.63e−6, +5.60e−6] 1 | +4.25e−6 [−2.81e−5, +6.54e−5] 1 | −0.08 [−0.24, +0.35] 2 |
| Standard MCTS | +2.47 [+0.20, +4.10] 0 | +2.47 [+2.47, +2.47] 0 | +10.37 [+10.37, +10.37] 0 | −5.17 [−5.37, −4.90] 5 |
| Book worker | +1.52 [−0.18, +2.87] 1 | +2.71 [+2.71, +2.71] 0 | +15.64 [+15.64, +15.64] 0 | +5.97 [+5.65, +6.44] 0 |

A cycle improvement was **not shown** on either AB configuration or the
book. Only one of five network pairs had fewer cycles, and Standard
one-thread MCTS took more cycles in every pair. Network medians were
29.373 and 29.629 billion cycles. A 1% gain would have required at most
29.080 billion. The additional 1.172 billion instructions and 350 million
branches are whole-process differences. Their individual costs were not
isolated.

| Rule | Book worker cycles, billions | Change | Pair range | Lower | BENCH worker cycles, billions¹ |
|---|---|---:|---:|---:|---|
| Freestyle | 16.209 → 16.629 | +2.59% | −0.43 to +2.59% | 1/5 | 12.808 → 12.904 |
| Standard | 20.918 → 21.226 | +1.47% | −0.41 to +4.45% | 1/5 | 7.733 → 7.938 |
| Renju | 24.691 → 24.965 | +1.11% | +0.19 to +2.83% | 0/5 | 6.227 → 6.244 |

¹ One separate BENCH worker identity run per binary. These counts are
descriptive. The book medians use each run's total across its 48 positions
per rule. Each of the 144 depth-16 book roots in all ten runs and all ten
depth-19 BENCH roots on both sides matched the diagnostic on ID, rule,
size, depth, opening moves, nodes, value and best move. The book returned
`7866727 / bb5a3c68`. All four counters had 100% coverage. The worker used
one foreground thread, a cleared 16 MiB TT per root and the integrated
policy cache. CPU 2 was 81.93% idle before the gates and 87.67% after.

### Branch placement check

The [PERF-14 local control](2026-12-28-perf14-local.md) changed only the
location of the inner pooling loop in copies of each release. Moving its
leading NOP to the end moved the baseline head from 0x16a310 to 0x16a307
(offset 16 → 7 within a 64-byte line) and the candidate from 0x16ba00 to
0x16b9f6 (0 → 54). Disassembly confirmed that the jumps at 0x16a37b and
0x16ba6d return to the moved heads. Each loop retained its exact bytes.

On [two alternating network pairs](2026-12-28-perf16-placement.csv), the
branch-miss difference reversed from −1.85% to +4.78% [+4.54, +5.03].
The instruction and branch differences remained +2.39% and +13.61%.
The cycle result was inconclusive at −1.09% [−2.15, +0.02], one pair lower.
All four signatures matched with full counter coverage. The original
miss reduction is sensitive to placement. These diagnostic copies do
not enter the speed decision.

## Reproduction

The snapshot included tracked and untracked inputs from the working
tree at `1d9f311aef40c392970e9eedb3deffa07042919c`. An independent
extraction reproduced the engine manifest and the patched inputs of all
five trees byte for byte. The manifest matches PERF-15. SHA-256 of the
manifest is `224bf6dd97dec77f460fd562f87cd194a188baa2c3fe905a50a2981e66f03096`.
The [PERF-11 reader](../../scripts/perf11/positions.py) checks all three
source books. Digest prefixes follow. The full manifest and digests are
generated in the run directory.

| Input | SHA-256 prefix |
|---|---|
| Combined book | b35190564271 |
| Config and MCTS config | 1361838432f2, fe29677cb7ef |
| Classical, Freestyle, Standard | 8d4f518c58f9, 6bc0d1b0ff8e, 84334f5db96f |
| Renju Black and White | 7ab8c974c30d, a31f318518d3 |
| Process baseline and first write | 005e5e6f1031, 3be5736f8e62 |
| Worker baseline and first write | 481989b5c7e6, a9aa740a98eb |
| Installed release | 4ec8ce3050e9 |

Clang 21.1.8, Linux i7-1165G7, power limits 24/51/105 W, logical CPU 2
with sibling 6. All four releases used independent x64-clang-AVX512VNNI
PGO and LTO builds trained on both built-in and network BENCH. The
standalone kernel used Clang PGO trained on the BENCH trace, with all
three modes in one executable. There was no parallel build during timing.
Desktop processes remained active. CPU 2 was 86.70% idle before the screen
and 87.02% after it.

Run from Rapfi/ in a fresh directory with Linux PMU access. Recheck
the VQ disassembly offsets in `replay.py` before attributing worker samples.
The diagnostic uses a test-only thread-local trace. Neither release pair
contains the diagnostic. The process driver adds `branches:u` to the same
`perf stat` invocation in a private copy of `engine_bench.py`.

```sh
export PERF16_DIR=build/perf16-repeat
python3 scripts/perf11/test_positions.py
python3 -m unittest discover -s scripts/perf16
scripts/perf16/build.sh
scripts/perf16/collect.sh counts
scripts/perf16/collect.sh time
objdump -dC -Mintel "$PERF16_DIR/worker/build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi" > "$PERF16_DIR/worker.asm"
python3 scripts/perf16/replay.py "$PERF16_DIR"
scripts/perf16/candidate.sh
scripts/perf16/gates.sh verify
scripts/perf16/gates.sh time
python3 scripts/perf16/results.py "$PERF16_DIR"
```

For the two exact releases above, run
`taskset -c 2 python3 scripts/perf16/placement.py "$PERF16_DIR"` after the
gates. The script checks binary digests, padding and branch displacements.
Recheck those values against disassembly before adapting it to another build.
