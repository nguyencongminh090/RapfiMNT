# SEARCH-15 — MCTS does not prove P4 VC3 / VC2 at a forced root

**Status:** done 2026-11-09, rechecked 2026-12-28. Investigation only. The original Part C
graph closed under a 32 MiB budget before either proof finished. After VCN-04 and SEARCH-16,
VC3 proves at 32 MiB with enough visits. VC2 still benefits from more memory.
See the [current results](#recheck-2026-12-28). Follow-up of SEARCH-13.

**Class:** B (MCTS search behaviour, VCN mode only). Investigation only; no fix is recommended.

## Problem

- After SEARCH-13 the singular-root stop is skipped under VCN, so MCTS runs the full budget on
  forced roots. P4 VC3 (AB: `-M8`) and P4 VC2 (AB: `+M13`) are still unproven in the slice-5
  Part C grid (5 s / 30 s, 1 / 8 threads): values are ordinary scores (VC3 -522..-789, VC2
  730..778), with no mate bound, after hundreds of millions to billions of nodes.
- Data: `Rapfi/build/search13/partc/results_base.tsv`, `results_after.tsv` (not in git; see the
  Results section of `SEARCH-13-mcts-vcn-singular-root-stop.md`).

## Suspects (unverified)

- pass-edge prior (VCN-03 slices 2-4);
- `Node` bound propagation (proven win/loss not reaching the root);
- edge cut at 0.99 hiding the needed defence/attack move.

## Scope

1. Reproduce on P4 VC3 with a fixed node budget; dump root edges (visits, value, bound, prior).
2. Find which suspect (or another) stops the proof; write the finding with evidence.
3. Decide a fix as a separate step (decision note), then test list before code.

## Out of scope

- Any change before the cause is shown. AB remains the VCN searcher (VCN-03 conclusion), so this
  is low priority.

## Verification

- Cause identified with data. Any later fix: bench `17621937 / 8c1f72e5`, MCTS golden with VCN off
  identical, Part C zero wrong.

## Findings (2026-11-09)

All runs: 1 thread, real network (`build/search13/cfg_vcn`), HEAD `443204a`, release build `build/pbrain-rapfi` (objects
of the same build for the diagnostic), P4 = `P4-counterFourBlockWithoutFour`. Tools and raw outputs are in
`Rapfi/build/search15/` (not in git): `diag15.cpp` + `build.sh` (throw-away tree dumper, links the unmodified
engine objects; never in the repo tree), `run_vcn_mem.py` (Part C runner plus `PC_MAX_MEMORY`), `ab_L3.out`,
`ab_L2.out`, `d3_*.txt`, `d2_*.txt`, `protocol_runs.tsv`.

### 1. AB reference line (`ab_L3.out`, `ab_L2.out`, 20 s, 1 thread)

Black is the attacker (side to move), white the defender. Root: white has a four on x = 12, black's only move is the block M10.

| Level | AB result | AB nodes | PV (levels: the defender pass raises the level by one) |
|---|---|---|---|
| `YXVCN 3` | `-M8` at depth 5 | 4052 at first `-M8`, 35K at 11 ms | M10 (B, VC3) C8 (W, VC3) H8 (B, VC3, split four) G8 (W, forced block) E9 (B, VC3) Pass (W) then black at VC4 has no VCF: black loses |
| `YXVCN 2` | `+M25` first at depth 11 (25K nodes, 50 ms), `+M13` from depth 28 (1.1M nodes, 1.3 s), 3.2M nodes at 3.2 s | M10 (B, VC2) C8 (W) E9 (B) C7 (W) G7 (B) D10 (W) G9 (B) Pass (W): VC3 attacker wins |

So at VC3 the proof is: after the block, white must first stop the open three (C8 or G8), then every black move has to be refuted,
mostly by the defender pass (black at VC4 without a VCF loses). Black nodes have 211-213 legal moves (the config uses
`default_candidate_range = full_board`). They are the AND nodes of the VC3 proof; every one of those moves needs an edge, a visit and a proven child.

### 2. Walk in the MCTS tree with the default config (budget 1M / 10M / 100M visits, `d3_*.txt`)

The tree at HEAD has no bug on the line:

- The pass edge exists and is not starved: white node after M10 has `Pass` P = 0.25 (the config prior), it is visited and proven (the
  pass gives black an immediate VCF: terminal `[29985,29985]`). At the white node after E9, `Pass` has 932 visits at 1M and is a proven loss for black, bound `[-29982,-29982]` terminal.
- Bounds propagate: at ply 12 (black, after C8) 66 of 68 kept children carry `lower >= 29982`; at ply 14 (after C8 H8 G8) 191 of 204 visited children are proven.
  Terminal leaves (VC4 no VCF) are found (`evaluateNode` step 5).
- The key / level is right: every node on the line is found with `mctsNodeKey` (level 2 = VC3 before the pass, 3 after).
- The edge cut (0.99 mass) is present (`edges=68/213, cut=1` at ply 12) but is not what blocks: the node still has two unproven kept children.

First node on the line where the tree lacks what a proof needs, 100M visits: **ply 14, black to move after M10 C8 H8 G8**
(an AND node, all moves must be refuted): `edges 211/211`, 204 visited, 191 proven, **13 visited but unproven, 7 never visited**
(first unvisited edge P = 2e-5), node visits 7.2M, and the unproven children are leaves that are not expanded (their edge counts stay
at 34/211, 192/209 ... with 33, 187 unvisited edges). The same shape is at 10M (206 visited, 200 proven, 6 unproven) and 100M. Between
10M and 100M the node gained 7M visits and not one new edge or node. That is the signature of a graph that no longer accepts nodes.

The selection arithmetic at that node says the next edge should have been taken (`nextSel` -0.60 against the best explored -0.98
at 100M), so selection is not the blocker either: `selectChild(..., graphClosed)` offers no unexplored edge and `searchNode` does not expand a leaf when
`searcher.graphClosed()`.

### 3. Cause

The harness gives MCTS a **32 MB graph budget**. `default_tt_size_kb = 32768` in `cfg_vcn` is also the MCTS memory limit
(`config.cpp:213`, `setMemoryLimit`), and `run_vcn.py` sends no `INFO MAX_MEMORY`. Graph limit 30720 KB, closes at 85 %
(26112 KB, `GraphSoftLimitPercent`):

| Search | graph closes at | nodes in graph | then |
|---|---|---|---|
| VC3 | about 2.3M visits (2.2M: 70,397 nodes; 2.4M: 73,414, 26111 KB) | 73,414 | frozen up to 100M+ visits |
| VC2 | before 0.3M visits | 52,699 (26112 KB) | frozen |

After closing, no node and no edge array is added, so an AND node with unvisited moves cannot be proven, and the search spends the rest
of the budget revisiting the same nodes (21-24K visits/ms on one thread, which is why "93M-2144M nodes" never helped). The PV of the Part C
log (`M10 G8 C8 B8 J8 L12 J10 K12`) is the same as the frozen-graph dump. The SEARCH-13 expectation (proof after the stop is gone) was wrong
for this reason, not because of the stop removal. The three suspects of the todo are refuted: pass prior (works, defaults), bound
propagation (works), edge cut (present in the run that proves).

### 4. Controlled run: one change, the memory limit (`INFO MAX_MEMORY`, same 10M visits, defaults unchanged)

VC3, `d3_10M_*mb.txt` (graph in KB):

| Memory | graph nodes / KB | result |
|---|---|---|
| 32 MB (Part C) | 73,414 / 26111 | -565 (unproven) |
| 40 MB | 91,155 / 32640 | -558 |
| 48 MB | 110,639 / 39164 | -550 |
| 64 MB | 146,451 / 52219 | **-M8** |
| 96 / 128 / 256 / 512 MB | 229K / 313K / 609K / 609K nodes | **-M8** (first `-M8` at 4.4M visits with 4 GB, 2.0 s) |

VC3 4 GB, budgets 1M / 2M / 4M / 6M / 8M visits: `-469`, `-474`, `-488`, `-M8`, `-M8` (graph 254K nodes, 86 MB at 6M). Pass prior 0.25 and edge
mass 0.99 unchanged and the proof exists, so neither of them blocks.

VC2, `d2_10M_*mb.txt`, same 10M visits:

| Memory | graph nodes / KB | result |
|---|---|---|
| 64 / 128 / 256 / 320 MB | 106K..578K nodes | 705 / 697 / 681 / 675 (unproven, graph closed or at its limit) |
| 384 MB | 703,271 / 327255 | **+M17** |
| 448 / 512 MB | 831K / 960K nodes | +M17 |
| 1024 MB | 1,638,531 / 735917 | **+M15** (first `+M` at 2.6M visits as `+M17`, 17 s) |

Through the real protocol (`protocol_runs.tsv`, 20 s, 1 thread, `build/pbrain-rapfi`): VC3 32 MB `-531` (390M nodes), 1 GiB `-M8` (proof printed
at 2.4 s, 15M nodes); VC2 32 MB `770` (127M), 1 GiB `+M15` (proof at 10.2 s, 5.2M nodes).

### 5. Too deep or too narrow for visit-driven search?

No. With memory, MCTS needs about 4.4M-6M visits (VC3, AB 35K nodes) and about 2.6M visits for the first VC2 proof (AB: first `+M25` at 25K nodes, shortest `+M13` at 1.1M nodes), so MCTS needs
about 100x AB's nodes for a first proof at VC2 and about 100x at VC3. Its mate distance is longer than AB's (`+M15`/`+M17` against AB `+M13`), because MCTS proofs are not distance-minimal. The proof needs more
than a quarter of a million graph nodes (VC3) and about 0.5-1.6M nodes (VC2), which is the memory cost.

### 6. Decision: not worth a search change

- The root cause is a budget setting of the test harness plus the SEARCH-03 closed-graph design (a full graph is allowed to
  keep playing in the explored part). A GUI normally sends `INFO MAX_MEMORY`, and `MAX_MEMORY 0` means 350 MB (`gomocup.cpp`): VC3 proves, VC2 is borderline
  (needs about 330-380 MB at 10M visits).
- AB stays the VCN searcher (VCN-03), so a change that makes MCTS prove faster or in less memory has little value. A proof-number style
  searcher was already rejected there.
- Considered and not recommended (no todo created): print a one-time message when the graph closes (it would have shown this in
  seconds; class C, small, optional, only if the user wants it); stop the search or recycle old nodes when the graph is closed under VCN.
- SEARCH-13 "Remaining" is answered by this item. Part C numbers for P4 VC3/VC2 should be quoted as "32 MB graph limit"; re-measure the grid
  with `INFO MAX_MEMORY` >= 1 GiB if the full table is ever needed. Not done here.

### Verification

- `git diff --stat -- search eval game command tests` is empty (investigation only), so no bench, golden or unit tests are needed.
  Only docs (`TODO.md`, `instruction.md`, this file, a pointer in SEARCH-13) changed.
- The diagnostic (`diag15.cpp`) lives only under `build/search15/`; no diagnostic code was added to `tests/` or the repo.
- Caveat: 1-thread runs, one run each; node counts are deterministic for one thread, times are not.

## Recheck (2026-12-28)

The November measurements apply to `443204a`. Since then, [VCN-04](VCN-04-false-positive-win.md)
replaced defender pass edges with a test at the leaf, and [SEARCH-16](SEARCH-16-mcts-node-reclaim.md)
enabled reclamation during search. The original harness was gone. This rerun used the current
working tree (`1d9f311` plus local changes), AVX-512 VNNI PGO binary (SHA-256 prefix
`2afab7896af9f565`) and Freestyle Mix9SVQ weights (`6bc0d1b0ff8e1d85`).

Use P4 from [vcn_measure.sh](../../tests/vcn_measure.sh) on a fresh 15×15 board, rule 0,
one thread. From `build/yixin-net`, use `--config` with a copy of `config_mcts.toml`
and set `coord_conversion_mode = "none"`. Set `INFO MAX_MEMORY` in bytes and
`INFO MAX_NODE` before `YXBOARD`, then send
`YXVCN 3` or `YXVCN 2`. Wait for `12,9` (M10) before `END`. Each row used a fresh process.
The graph counts below came from a temporary reader linked to the same engine objects
that followed child pointers after the workers stopped.

| Level | MCTS visits | 32 MiB | 1 GiB |
|---|---:|---|---|
| VC3 | 10M | −1609 | −1609 |
| VC3 | 40M | `-M8` | Unmeasured |
| VC2 | 10M | +720 | `+M15` |

**VC3.** Alpha-beta first reported `-M8` at depth 5 (4,050 nodes) on
`M10 C8 H8 G8 E9 Pass`. At 10M visits, MCTS gave M10 prior 1 and all 10M visits.
After C8, 66 of 68 kept replies were refuted. Following H8 G8 reached the first
incomplete set of replies on this line. All 211 moves were available. White won after
every visited move, including E9 (17,304 visits, terminal bound `[29982,29982]`).

| Visits at root, 32 MiB | Visits after M10 C8 H8 G8 | Replies visited and refuted | Graph bytes |
|---:|---:|---:|---:|
| 1M | 19,109 | 83/211 | 46,099 |
| 10M | 189,909 | 173/211 | 70,744 |
| 40M | 750,009 | 211/211 | 102,914 |
| 100M | 1,874,309 | 211/211 | 116,495 |

At 10M the first unvisited reply was F2 (prior 0.00002336). Disabling the policy cut
(`mcts_edge_policy_mass = 1.0`) still gave −1609. The graph stayed open throughout.
At 40M, the node after C8 had widened to 213/213 replies, all refuted, and the root
bound tightened from `[-29982,30001]` to `[-29982,-29982]`. White needed only C8 to
prove the loss. The alternative G8 was still unresolved.

**VC2.** With the same network and `default_searcher = "alphabeta"`, AB first reported
`+M13` at depth 20 (507K nodes) on `M10 G8 E9 G7 C7 B6 C9 Pass`. The final pass raises
VC2 to VC3. The VC3 reference above ends with a pass from VC3 to VC4.

At 3M visits, both MCTS runs had explored both replies to M10. After M10 G8 E9,
Black needed to refute every White reply. Changing only `INFO MAX_MEMORY` gave these
snapshots after search.

| Budget | Live nodes | Reclaim passes | White replies refuted / kept / generated | Root result |
|---|---:|---:|---:|---|
| 32 MiB | 68,066 | 132 | 185 / 196 / 212 | +698 |
| 1 GiB | 1,264,839 | 0 | 212 / 212 / 212 | `+M17` |

At 32 MiB, 11 kept replies remained unresolved and 16 were still cut. The graph had
reopened after reclamation. Disabling reclamation at 32 MiB also left the result
unproven (+745 at 10M). With 1 GiB the proof preceded the first reclaim and improved
to `+M15` by 10M. A high win rate alone does not establish a mate bound.

**Decision.** Keep AB for VCN. For this P4 check, allow 40M visits at VC3 and 1 GiB
at VC2 with 10M visits. These are sufficient settings in these single-thread runs,
not minimum requirements. Neither line showed a bound propagation defect. Changing
selection or memory defaults for one position would affect other searches without
evidence of a wider benefit. No engine change or follow-up recommended.

Protocol inputs, logs and snapshots are under `build/search15/` locally. The recheck
changed only this document. No bench or golden comparison was needed.
