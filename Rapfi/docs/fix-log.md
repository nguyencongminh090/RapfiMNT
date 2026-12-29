# Fix log

Append-only log of first fixes and recorded causes that proved wrong: the fix touched the layer where
the symptom was *visible* and not the one that *produces* it, the fix measured worse, or the cause was
the test setup (see [`process/tracking-files.md`](process/tracking-files.md)). One entry per
occurrence, newest last. Read it before you diagnose.

Entry format: date, symptom, first fix or cause, real cause, corrected fix, the check that would have
caught it earlier.

---

The first three entries were added on 2026-12-22 from the todo files; the dates are those of the events.

## 2026-11-06 — alpha-beta reads an unset `eval` at flex-four threat nodes (SEARCH-01)

- **Symptom:** in `search()`, nodes with `oppo4 && !oppo5` do arithmetic on `VALUE_NONE`.
- **First fix (never committed):** `eval = ss->staticEval`. It measured weaker, not stronger: -32 Elo [-55, -8] over 293
  games on Standard. No other variant tried was stronger than base either.
- **Real cause:** no defect in strength. The sentinel makes the node drop to `vcfsearch` and keeps
  futility off, and the measurements support both
  ([research](audit/2026-11-06-oppo4-threat-node-research.md)).
- **Corrected fix:** `razorThreatNode` states the same behaviour explicitly, bit-identical.
- **Earlier check:** list which later steps read the value and what the odd value makes them do,
  before replacing it.

## 2026-11-09 — MCTS does not prove P4 VC3 / VC2 (SEARCH-13, SEARCH-15)

- **Symptom:** alpha-beta proves the forced root, MCTS leaves a plain value.
- **First fix:** skip the singular-root stop under VCN. The stop was a real limit, but after the fix no
  cell of the grid changed class, with up to 2144M nodes.
- **Real cause:** the test setup. The harness sent no `INFO MAX_MEMORY`, so the graph had 32 MB and
  closed after about 2.3M visits; a closed graph cannot finish a proof.
- **Corrected fix:** none in the engine. With 64 MB (VC3) and 384 MB (VC2) the defaults prove both.
- **Earlier check:** compare the graph memory with its limit, or repeat with a larger `MAX_MEMORY`.

## 2026-11-10 — VCN shows a near-certain win while a defence exists (VCN-04)

- **Symptom:** MCTS at VC2 reports `C8` at 98 % in a long run; the ordinary search does not list it.
- **First cause recorded:** the network value of the pass child, from 20K to 30K node runs. It inflates
  some positions, but the user's position was not reproduced in 12 minutes.
- **Real cause:** the closed graph together with the pass edge. A defender node caught with only its
  pass explored when the budget filled could never try another reply.
- **Corrected fix:** the pass is a test, not an edge (option G).
- **Earlier check:** reproduce with the memory and time of the report, and watch the node rate for the
  jump that marks a full graph. SEARCH-15 had shown the same mechanism one day earlier.

## 2026-12-22 — `evaluatePolicy` slow because of the horizontal sum (EVAL-05)

- **Symptom:** `perf annotate` puts 48.5 % of `evaluatePolicy` on the `reduceadd` instructions.
- **First cause recorded (2026-12-17 audit):** a serial dependency stall of about 28 cycles per cell, to be
  removed by summing four cells in parallel.
- **Real cause:** port 0 throughput. Out-of-order execution already overlaps the sums of neighbouring
  cells; the samples pile up on the instructions that wait for the multiply-adds. The parallel sum alone
  gained 41 -> 38 cycles per cell.
- **Corrected fix:** fewer port 0 operations: one relu per row and `vpdpwssd` with an embedded broadcast
  (41 -> 23). Intrinsics are not enough, clang splits them again; read the disassembly.
- **Earlier check:** time the kernel alone with port counters (`uops_dispatched.port_0`) before writing
  the plan. A stall percentage shows where instructions wait, not what they wait for.

## 2026-12-22 — AVX-512 `starBlock` slow because of spills and permutes (EVAL-04)

- **Symptom:** the `starBlock` calls are 13 % of network AB cycles.
- **First cause recorded (2026-12-17 audit):** the unfused AVX-512 path spills `upi32` / `up1` / `up2` to the
  stack and runs five `vpermd`; a fused kernel was expected to give most of 3 to 5 % of AB cycles.
- **Real cause:** port 0 throughput. One call needs 320 `vpdpbusd zmm` and about 17 other port 0
  operations, and 512-bit VNNI has no second port on this CPU, so 337 cycles of about 380 to 420 are the
  multiplies. The compiled code had no spill: clang keeps the inlined `linear` + `crelu` + `dot2` in registers.
- **Corrected fix:** none for the main cost. The fused kernel is kept for a small gain (about 1 % per call).
  Only skipped calls remove multiplies, and the measured cache hit rates are too low to show a gain.
- **Earlier check:** read the disassembly of the release binary before writing "spills" into a plan, and
  count the multiplies against the port they need. This gives the floor without writing a kernel.

## 2026-12-23 — `prepareMoveMaps` costs 14 % of network AB cycles (EVAL-03)

- **Symptom:** `prepareMoveMaps` is 14.3 % of network AB and 14.8 % of MCTS 1T cycles; `poolMove` another 6-7 %.
- **First cause recorded (2026-12-17 audit):** copy-on-write allocation into a cold 5.7 MiB arena; an in-place L1-resident state with an undo journal and a one-ply leaf overlay was expected to save 12-20 %.
- **Real cause:** the extra pass over 169 `mapConv` rows per move (zero, then scatter, then pool reads them again), not the versioning. The arena is a bump stack, so siblings rewrite the same hot rows. In place, the undo copy-back (about 1,250 cycles per undo), the double store of a commit and the overlay commits cost as much as the removed pass: Slice 1 +4.0 %, Slice 1+2 +0.9 % (not shown) on network AB.
- **Corrected fix (proposed, not applied):** keep the versioned rows and the free undo, and use the new kernel: scratch scatter, exact star mask, one write of the <= 145 touched rows. Measured -4.2 % network AB, -4.4 % MCTS 1T, bit-identical.
- **Earlier check:** count the bytes written and read per move and per undo for both designs before building one, and note that the 1 KB index-table copy (`memmove` 0.61 %) is the only cost the versioning itself adds.

## 2026-12-24 — Extra convolution outputs near the edge (EVAL-03)

- **Symptom.** The original star mask predicted 20,569 changed outputs across all 225 stone
  positions on a 15×15 board. An independent inverse check counted 20,329.
- **First implementation.** Expand all 41 potential inputs by a square of radius one, then
  clip the resulting star. The first test made the same assumption.
- **Cause.** An input outside the board can contribute a spurious playable output. For example,
  with a stone at (0, 2), the off-board input (3, −1) adds (4, 0). The old kernel copied
  the parent's row and pooled a zero difference. Output parity could not detect the extra work.
- **Correction.** Clip input lines first. Mark their 3×3 footprints, then enumerate only the
  marked outputs in the nine playable group rectangles during plan construction.
- **Earlier check.** Invert the relation. For every playable output, look for an on-board input
  among its neighbors on one of the four affected lines. The test now covers all 3,795
  possible stone positions for sizes 1 through 22 and fails on the old mask.

## 2026-12-24 — Closing the accumulator experiment (EVAL-03)

The versioned approach proposed on December 23 won the final comparison.
It keeps constant-time undo, groups the exact playable outputs, and clears
the padded board deltas while pooling the changed rows. Network AB took
12.92% fewer cycles than `b94de52` and Standard MCTS 1T took 12.15% fewer,
with five pairs each. The four update functions together took about 28%
fewer cycles in the AB profiles while total L1d load misses barely moved.
The [release measurements](todo/EVAL-03-mix9svq-inplace-accumulator-overlay.md#release-measurements)
also compare directly with the first versioned prototype.

## 2026-12-26 — Comparing cycles per node across different BENCH trees (PERF-09)

- **Symptom.** The network suite finished 16.24% sooner than on the installed
  engine, yet NPS fell 5.26% and process cycles per search node rose 6.76%.
- **First interpretation.** A 41% recovery estimate combined the original
  before/after readings with a later PERF-09 run. It also treated the remaining
  roughly 500 cycles per node as extra work inside search.
- **Cause of the measurement error.** The runs had different conditions and
  different trees. `perf stat` counted the whole process, including Move Bench.
  The denominator fell from 4,587,838 to 3,640,842 search nodes. The share
  attributable to search itself is still unknown.
- **Correction.** Withdraw the recovery percentage. At matching SEARCH-20
  signatures, PERF-09 cut process cycles by 4.26% on network and 8.49% on
  classical across five pairs each. Keep the [installed comparison](notes/2026-12-26-perf09-node-cost.md)
  separate. [PERF-10](todo/PERF-10-ab-node-cost.md) will measure search-only work.
- **Earlier check.** Check the timing interval, numerator, denominator and
  signatures first. Use one interleaved session for any claimed recovery.

## 2026-12-26 — Renju TT history fixture masked a foul check (SEARCH-21)

- **Symptom.** A legal Black move marked `FORBID` got no quiet history.
  The test for a real foul had passed with the same White stones.
- **Cause.** The intended filler stones at (0,0), (0,2), (0,4), (0,6)
  gave White a `B_FLEX4` point. The existing quiet-history guard
  suppressed both updates independently of Black's legality.
- **Correction.** Move the last filler to (2,12) in both tests and assert
  that White has no five or flex four. Black's real double three is
  rejected and the legal false positive keeps its quiet killer.
- **Earlier check.** Verify opponent threat counts in both fixtures before
  attributing a zero delta to the forbidden-point check.

## 2026-12-27 — Noise level of an SPSA run taken from a pulled simulation (TUNE-01)

- **Symptom.** The pilot moved its center by 1.07 steps (root mean square over four parameters). Against
  the predicted noise of 0.4 steps this looked like a clear signal.
- **First statement.** The frozen protocol said that noise alone moves the center by about 0.4 steps
  per parameter without any gradient.
- **Cause.** The simulated case with the optimum at the default still had a quadratic loss around it. That
  loss pulls the center back, so it is not a case without a gradient.
- **Correction.** With outcomes that do not depend on the vectors, 300 runs of the same plan move a
  parameter by 0.87 steps (root mean square), and 22% end at least as far away as the pilot.
- **Earlier check.** Simulate the null with outcomes independent of plus and minus before
  writing down a noise level.

## 2026-12-28 — Interpreting loop alignment from whole-program relinks (PERF-14)

- **Observation.** The pooling loop had about 2.2 M extra misses in the integrated build.
- **Initial interpretation.** Of the four offsets tested by relinking, only offset 0 had low
  miss counts. This left open whether the loop had to start on a 64-byte boundary.
- **Correction.** [Moving only the loop](notes/2026-12-28-perf14-local.md) recovered the low
  count at offset 7. In a separate test, misses rose between offsets 10 and 11 as the final
  byte entered a third line. The predictor mechanism remains unknown. The five paired runs
  showed no reliable cycle improvement, so the engine stays unchanged.
- **Earlier check.** Hold surrounding branches fixed and test offsets on both sides of the
  point where the loop first touches another line.

## 2026-12-28 — Guarding five-ply wins by the foul marks before the attack (SEARCH-22)

- **Symptom.** `quickWinCheck` reported a mate in five although Black had a legal four. The four was behind
  a provisional foul mark, and the counts of fours leave such cells out.
- **First fixes.** Upstream `ff0a541` gives up the claim when any cell of Black carries a foul mark. The review
  narrowed this to marked cells with a four direction.
- **Real cause.** Both guards read the marks before the attack. A mark does not say whether the four is legal,
  or whether White's move leaves it as it is. Upstream's guard loses 2,628 distinct proven wins in the
  review's searches. The narrow guard keeps those but loses the
  [four forbidden corners](instruction/SEARCH-22-false-five-ply-wins.md#additional-renju-cases).
- **Corrected fix.** Use the marks only to answer the easy cases. If a hidden four is the only obstacle, play the
  double three on the board and look for a legal four of Black.
- **Earlier check.** Solve every claim that a stricter guard gives up, and add positions where all counter-fours
  are real fouls. The recorded searches have none, so they cannot show what the narrow guard loses.

## 2026-12-29 — First BOARD search started its clock after setup (CMD-07)

The worker initialized time control after parsing the position, loading the
network and generating roots. A SEARCH-25 balance correction could reset the
clock again. On the slowest Standard baseline replay, loading took 93 ms and
the worker reported 970 ms. The external reply took 1,064.508 ms. The opt-in
fix carries one receipt timestamp through both initializations and checks the
final cap before searching. Keep the external BOARD timer unchanged. See
[the measurement note](notes/2026-12-29-cmd07-first-turn.md) for the
fake-clock proof, held-out pilot and default-enable gate.

## 2026-12-29 — One-worker rule as the reason Yixin ignores the clock switches (SEARCH-28)

- **Symptom.** An eight-thread Yixin session ignores `one_pass_block`, `increment_plan` and `half_ply`,
  although the installed config sets them.
- **First cause recorded.** `useGameClock` requires exactly one worker.
- **Real cause.** That rule is one of several. The installed engine was built on 2026-12-24 and does not
  contain the switches. Both GUIs also send commands that exclude the clock with any number of threads.
  RapfiGui always sends `max_depth` and never `time_left`. Yixin-Board sends `time_left`, but also
  `max_depth`, `max_node 1000000000` and `caution_factor`.
- **Corrected understanding.** A pool needs `multi_thread_clock`, and that alone changes nothing in either
  GUI. With the switch on, both command sequences still get 476/1,398 ms with one and with eight threads.
  They get 888/3,552 ms only [without those commands](notes/2026-12-29-search28-multithread-clock.md#what-the-guis-send),
  and RapfiGui must also report `time_left`. SEARCH-28 did not widen the eligibility rules.
- **Earlier check.** Send the GUI's own command sequence to the engine before naming a cause from the code.
