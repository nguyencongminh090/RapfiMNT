# PERF-07 — `Board::move` 4-direction unroll, MCTS `EVALUATOR_ONLY` & unchanged-color `PCODE` skip, and zero-materialize MCTS hash probe

**Status:** done (2026-12-17)
**Class:** B (board move update & MCTS traversal). Pure speedup; **must remain 100% bit-identical** on built-in `BENCH` (`17621937 / 8c1f72e5`), `mix9svq` `BENCH` (`4587838 / 4447fd06`), and MCTS golden outputs. (Does NOT alter board encoding, bitkeys, LUTs, or Zobrist — not Class A.)

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md); sibling reference: `Rapfi_V3_PTR/dev/rapfi/Rapfi/docs/audit/2026-12-16-PERF-09.md`.

## Decision note (what / expected / how measured)

- **What:**
  1. **Unroll the 4 directions in `Board::move` (`game/board.cpp:324`)** — port the physical-board core of V3_PTR `PERF-09`: `#pragma clang loop unroll_count(4)` (or `unroll` template helper so GCC also benefits) makes `d1, d2, d3` compile-time constants (`(dir+1)&3`, etc.) and simplifies addressing of the three unchanged directions. Also benchmark **direction-outer (`for dir=0..3` unrolled, `for i=-L..L`)** so `bitKey[dir]` is one live register and `dir=0` walks contiguous memory addresses; keep whichever benchmarks faster under Clang PGO+LTO.
  2. **Add `Board::MoveType::EVALUATOR_ONLY` for MCTS `BoardPath::materialize` (`game/board.h`, `game/board.cpp`, `search/mcts/search.cpp:1265-1269`):** MCTS NEVER calls `Evaluation::evaluate()` and NEVER reads `st.valueBlack` (only `computeEvaluatorValue` and `evaluatePolicy`), yet `BoardPath::materialize` calls `Board::move<R, NORMAL>` which computes `deltaValueBlack` (~88 table lookups per move into `PCODE` + `EVALS`). `EVALUATOR_ONLY` invokes `evaluator_->beforeMove/afterMove/beforeUndo/afterUndo/afterPass/afterUndoPass` while skipping `deltaValueBlack` (same as `NO_EVAL` for classical eval).
  3. **Skip unchanged-color `PCODE` lookup when `!ComputeClassicalValue` (`MT == NO_EVAL || MT == NO_EVAL_MULTI || MT == EVALUATOR_ONLY`):** `PCODE[14][14][14][14]` is 76.8 KiB (> 48 KiB L1d). When `newP2x != oldP2x`, often only one color's line pattern changed (`newP2x.patBlack == oldP2x.patBlack` or `newP2x.patWhite == oldP2x.patWhite`). When `deltaValueBlack` is not needed, reuse `Pattern4(p4Pair & 0xF)` (or `p4Pair >> 4`) and skip the entire 76.8 KiB `PCODE` lookup for the unchanged color! Benefits BOTH MCTS `BoardPath` (`6.4%`) AND `SimpleVCF` `NO_EVAL` (`7.6%` of MCTS!) AND Renju `checkForbiddenPoint` (`NO_EVAL_MULTI`)!
  4. **Zero-materialize MCTS child hash probe (`search/mcts/search.cpp:1370-1378`):** Currently, when `!childNode`, `searchNode` calls `path.materialize(ply + 1)` (full `Board::undo` + `Board::move` replay!) ONLY to compute `mctsNodeKey(...)` before `allocateOrFindNode(searcher, hash)`. If the node already exists (transposition hit, `allocatedNode == false`), the entire board materialization is wasted! Since MCTS graphs contain no pass edges (VCN-04), the child's key is `node.getHash() ^ Hash::zobrist[side][move]` (1 CPU cycle! Verify `side = Color((path.rootSide ^ (ply & 1)))` and confirm VCN key invariance when no passes occur!). Call `allocateOrFindNode` FIRST and call `path.materialize(ply + 1)` ONLY when `allocatedNode == true` (right before `evaluateNode`).
- **Expected:** **~5–7% faster Classical AB**, **~2.5–4% faster `mix9svq` AB**, **~4–6% faster MCTS**, all 100% bit-identical.
- **How measured:** Interleaved PGO+LTO `perf stat` on built-in `BENCH`, `mix9svq` `BENCH`, and MCTS 1T/4T.

## Scope

- `game/board.h`, `game/board.cpp` — 4-dir unroll (and direction-outer A/B benchmark), `MoveType::EVALUATOR_ONLY`, unchanged-color `PCODE` skip for non-classical `MoveType`s
- `search/mcts/search.cpp` — `BoardPath::materialize` using `EVALUATOR_ONLY` (verify `Board::trace` / `expandNode` never read `st.valueBlack`), 1-cycle child hash before `allocateOrFindNode`
- `tests/` — board move/undo parity tests (`EVALUATOR_ONLY` vs `NORMAL`) and MCTS child-hash parity tests (plain & VCN modes)

## Function → test-case list (write before code)

`Board::move<R, EVALUATOR_ONLY>` / `Board::undo<R, EVALUATOR_ONLY>`:
- `boardMove_evaluatorOnly_matchesNormalOnAllPatternsP4CountsZobristAndCandidates` — random 100-move games × {FREESTYLE, STANDARD, RENJU}, assert `zobristKey`, `pattern2x`, `pattern4`, `p4Count`, `lastPattern4`, `lastFlex4AttackMove`, `emptyBB`, `candidatesBB`, `candArea`, and evaluator hook calls match `NORMAL` byte-for-byte on every move and undo (only `valueBlack` omitted).
- `boardMove_noEvalUnchangedSingleColor_matchesFullPcodeLookup` — targeted positions where placing a stone changes Black's pattern but not White's (and vice versa), assert `pattern4x2`, `p4Count`, and `undo` match reference on all 3 rules including Renju `FORBID`.
- `boardMove_passWithEvaluatorOnly_invokesAfterPassAndAfterUndoPass` — verify pass handling matches `NORMAL`.

`MCTS` child Zobrist key computation:
- `mctsChildNodeKey_incrementalXor_matchesMaterializedBoardKey` — across Freestyle, Standard, Renju, normal and VCN (VC2/VC3/VC4) with non-zero `rootDefenderPasses` and odd/even root sideToMove (including roots with prior passes!), assert `incrementalChildKey(node.getHash(), sideAtPly, move) == mctsNodeKey(materializedBoard, options, rootDefenderPasses)` on every edge!
- `mctsSearchNode_transpositionHit_doesNotMaterializeUnnecessarily` — deterministic diamond transposition graph confirming identical node table, visits, and values.

## Verification

1. `rapfi_tests` (asserts live) passes all new + existing tests (including `vcn`, `mcts_vcn`, `movesort`).
2. Built-in `BENCH` (`17621937 / 8c1f72e5`), `mix9svq` `BENCH` (`4587838 / 4447fd06`), and MCTS 1T golden (normal + VCN) bit-identical.
3. Retrained PGO+LTO `perf stat` comparison recorded in the todo doc.

## Deviations from instruction

1. **Slice 3 child hash formula (`search/mcts/searcher.h`):** `docs/instruction/PERF-07` wrote `node.getHash() ^ Hash::zobrist[side][move]`, omitting the side-to-move flip XOR required by `Board::zobristKey()` (`currentZobristKey ^ Hash::zobristSide[currentSide]`). Implemented `Search::MCTS::mctsChildNodeKey(parentKey, sideToMove, move)` as `parentKey ^ Hash::zobrist[sideToMove][move] ^ Hash::zobristSide[BLACK] ^ Hash::zobristSide[WHITE]` (verified against materialized `mctsNodeKey` across all 3 rules, VCN modes, and roots with prior passes).
2. **Slice 1 direction-outer A/B (`s1c`):** Preserved exact `i`-outer `st.lastPattern4Move` tie-breaking in a direction-outer walk via `bestLastP4I[2][3]` (8/8 bit-identical), but PGO+LTO A/B regressed +2.73% Classical AB cycles and +0.65% `mix9svq` AB cycles vs `i`-outer + `#pragma clang loop unroll_count(4)` / `#pragma GCC unroll 4` (`s1b`). Kept `s1b`.
3. **Slice 2 unchanged-color `PCODE` skip branch (`s2b`) rejected; branchless BMI2 `_pext_u32` (`s2c`/`s2d`) kept:** Branching on `newP2x.patBlack == oldP2x.patBlack` under `!ComputeClassicalValue` regressed MCTS 1T by +2.92%..+3.98% cycles and +26.2%..+27.1% branch-misses (exact pitfall warned in `instruction/PERF-07`). Instead, loading the 4-byte `pattern2xs[posi]` row **before** writing `p2x[dir]` (avoiding store-to-load forwarding stalls) and indexing `PCODE` / `PCODERenjuBlack` via two BMI2 `_pext_u32` calls (plus nibble-XOR for `ComputeClassicalValue`, byte-splice for `!ComputeClassicalValue`; non-BMI2 `#else` fallback preserved) beat `s2a` on every workload without adding branches.

## Results (2026-12-17)

### Correctness

- **Unit tests (`x64-clang-AVX512VNNI`, `-UNDEBUG`):** **352/352 passed** (+7 new tests in `tests/board_move_mcts_path_tests.cpp`: `boardMove_evaluatorOnly_matchesNormalOnAllPatternsP4CountsZobristAndCandidates`, `boardMove_noEvalUnchangedSingleColor_matchesFullPcodeLookup`, `boardMove_passWithEvaluatorOnly_invokesAfterPassAndAfterUndoPass`, `boardMove_tacticalTieLastPattern4_preservesExactScanOrder`, `mctsChildNodeKey_incrementalXor_matchesMaterializedBoardKey`, `mctsSearchNode_transpositionHit_doesNotMaterializeUnnecessarily`, `mctsSearchNode_vcnRootWithPriorPasses_allGraphHashesMatchMctsNodeKey`). TDD failing-test-first confirmed on both Slice 2 (`EVALUATOR_ONLY`) and Slice 3 (diamond transposition zero-materialize).
- **Asserts live (`rapfi_tests --check-asserts-live`):** Aborted as expected (exit 134).
- **Non-BMI2 fallback (`-DUSE_BMI2=OFF -DUSE_AVX512=OFF -DUSE_VNNI=OFF -DUSE_AVX2=ON`):** Builds cleanly and passes **345/345 tests** (all 7 PERF-07 tests pass).
- **Regression & MCTS goldens (PGO+LTO `x64-clang-AVX512VNNI`):**
  - Classical AB `BENCH`: **Nodes `17621937`, Hash `8c1f72e5`** (bit-identical)
  - `mix9svq` AB `BENCH`: **Nodes `4587838`, Hash `4447fd06`** (bit-identical)
  - MCTS 1T goldens (6/6 byte-identical with time/speed masked): Standard 200K (`mass=0.99`, `1.0`), Renju 200K (`mass=0.99`, `1.0`), VCN VC3 50K Std, VCN VC2 50K Std.
- **Disassembly check (`objdump -d`, PGO+LTO):** `Board::move<FREESTYLE, NORMAL>` emits 10 `pext` (4 unrolled dirs × 2 + `pcodePair`); `Board::move<STANDARD, EVALUATOR_ONLY>` emits 8 `pext` (4 unrolled dirs × 2, classical eval & `pcodePair` eliminated), zero un-inlined lambdas.

### Slice-by-slice PGO+LTO interleaved A/B decisions (`x64-clang-AVX512VNNI`, `PGO_NET_DIR=build/yixin-net`)

| Sub-experiment | Baseline → Variant | Classical AB Δ cyc | `mix9svq` AB Δ cyc | MCTS 1T Std Δ cyc | MCTS 1T Renju Δ cyc | MCTS 1T VC3 Δ cyc | Decision |
|---|---|---:|---:|---:|---:|---:|---|
| Slice 1a (4-dir lambda unroll, no `always_inline`) | `base` → `s1a` | -2.37% (-7.42% ins) | -0.65% (-3.34% ins) | -0.63% (-9.67% bm) | — | — | Superseded by `s1b` |
| Slice 1b (`i`-outer + `#pragma unroll 4`) | `base` → `s1b` | **-2.63%** (-7.35% ins) | **-0.38%** (-3.28% ins) | **-0.31%** (-10.03% bm) | — | — | **Kept** |
| Slice 1c (`dir`-outer + `bestLastP4I`) | `s1b` → `s1c` | +2.73% (+2.96% ins) | +0.65% (+1.22% ins) | -0.69% (+0.76% ins) | — | — | **Rejected** |
| Slice 2a (`MoveType::EVALUATOR_ONLY` for MCTS) | `s1b` → `s2a` | — | — | **-2.32%** (-1.41% ins) | **-0.49%** (-1.27% ins) | **-2.15%** (-1.45% ins) | **Kept** |
| Slice 2b (unchanged-color `PCODE` skip branch) | `s2a` → `s2b` | — | +0.01% | **+3.98%** (**+26.39% bm**) | **+2.92%** (**+26.24% bm**) | **+3.13%** (**+27.14% bm**) | **Rejected** |
| Slice 2c (branchless BMI2 `_pext_u32` on `!ComputeClassicalValue`) | `s2a` → `s2c` | — | — | **-1.56%** (-2.44% ins) | **-2.14%** (-2.48% ins) | **-1.67%** (-2.46% ins) | **Kept** |
| Slice 2d (branchless BMI2 `2× _pext_u32` + nibble-XOR on `ComputeClassicalValue`) | `s2c` → `s2d` | **-4.83%** (-5.25% ins) | **-1.83%** (-2.33% ins) | — | — | — | **Kept** |
| Slice 3 (zero-materialize MCTS child hash probe) | `s2d` → `s3` | — | — | **-0.10%** (-0.06% ins) | **-0.20%** (-0.40% bm) | +0.70% (-0.06% ins, -0.58% bm) | **Kept** |

### Cumulative PGO+LTO interleaved `perf stat` (`366dbeb` → `PERF-07`, ratio of medians)

| Workload | Pairs | `cycles:u` (base → PERF-07) | Δ cycles (pair range) | `instructions:u` | Δ insns | Δ branch-misses |
|---|---:|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 5 | 39.825G → 37.197G (2260 → 2111 cyc/n) | **-6.60%** (-6.88..-3.91%) | 110.734G → 97.047G | **-12.36%** | +1.51% |
| `mix9svq` AB `BENCH` (4.59M) | 5 | 45.132G → 44.147G (9837 → 9623 cyc/n) | **-2.18%** (-3.11..-1.88%) | 90.381G → 85.334G | **-5.58%** | -0.19% |
| `mix9svq` MCTS 1T (250K Std) | 5 | 8.952G → 8.587G (35808 → 34348 cyc/n) | **-4.08%** (-5.16..-2.73%) | 16.709G → 15.689G | **-6.10%** | **-11.22%** |
| `mix9svq` MCTS 1T (250K Renju) | 3 | 10.875G → 10.451G (43500 → 41804 cyc/n) | **-3.90%** (-4.91..-2.50%) | 19.406G → 18.177G | **-6.34%** | -1.20% |
| `mix9svq` MCTS 1T (100K VCN VC3) | 3 | 3.885G → 3.724G (38850 → 37240 cyc/n) | **-4.16%** (-5.13..-4.00%) | 7.420G → 6.964G | **-6.14%** | **-12.10%** |
| `mix9svq` MCTS 4T (600K Std) | 5 | 21.429G → 20.245G (35715 → 33742 cyc/n) | **-5.52%** (-8.58..+1.12%) | 35.879G → 33.554G | **-6.48%** | **-11.11%** |
