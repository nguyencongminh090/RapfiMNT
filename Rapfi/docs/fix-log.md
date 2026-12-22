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
