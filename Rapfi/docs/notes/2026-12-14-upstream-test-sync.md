# Note: upstream `test` sync (1387d11 -> b8455f7) and the PGO training fix

Date: 2026-12-14. Type: event and measurement note. Commits: `3e9308d` (sync, pushed to
`origin/main`), `569c3d4` (PGO training, BUILD-01 follow-up). Search behaviour unchanged: bench
Nodes/Hash identical before and after.

## 1. What was synced

Upstream `dotb1ue/rapfi` (git remote `upstream`), branch `test`, 62 commits after v0.44.1
(`1387d11`, the base of the 2026-11-03 sync) up to `b8455f7`. 111 files, about +26.3k / -3.8k
lines. Scope: `Rapfi/` and `AUTHORS`. `Readme.md` stays the local rewrite (da5e06b) on purpose.

Upstream content by area:

| Area | Change | Effect |
|---|---|---|
| Board / movegen | Journal of changed cells for linear undo; both colours' pattern-count deltas in one pass; packed-row scan for VCF candidates; freestyle four completions from both rays | Faster make/undo and generation, all modes |
| Move ordering | Classical candidates scored during generation, tail sorted on demand (`MAIN_REMAINDER`); cached weighted history; precomputed classical policy terms | Cheaper AB nodes |
| AB search | Parent complexity computed only when LMR first needs it; worker board storage reused at classical roots | Less work per node |
| MCTS | Worker board reused between leaf evaluations (`BoardPath`); admitted root edges cached in published order (`AdmittedRootEdges`); PV selection buffers reused | Cheaper playouts |
| Mix9svq / Mix10 | Coalesced centre updates; cached regional value outputs; paired updates from shared checkpoints; tiled int8 affine kernel; SIMD-lane prepacked policy weights; AVX2 special paths (several based on mglyn PR #42) | Faster NN updates and inference |
| Eval loading | Dense/compact Mix10 variants (F64/F96/F128, D32/D64, VQ); ONNX masked, rule-conditioned and pattern-input models; validated layouts | More model formats |
| Database | New on-disk `rapfidb` backend (checked segments, WAL, manifest, `memory_mib`, `DBCOMPACT`, YXDB interchange); YXDB arena storage, durable saves, LZ4 level; PASS positions | New storage, not used by the current config |
| Fixes | Signed and validated balance target; `numNodesAfterSingularRoot <= 0` disables the singular-root stop; DB setting validation and resync after a forced move; softmax only over requested cells; Mix weight release on construction failure; WASM heap views | Correctness |
| Refactor | Shared CRC32 and v11 shard encoder (tuning), shared board-text parser and RenLib string I/O (database), root membership/policy-trace settlement | No behaviour change |

## 2. Method

Upstream history is unrelated to this repo, so `git merge` has no base. The sync is a content
three-way merge on a branch:

```
git switch -c sync-upstream-test-b8455f7
git diff --binary 1387d11 b8455f7 -- Rapfi AUTHORS | git apply --3way --index
```

Precondition checked first: `git diff 1387d11 f4f28f3 -- Rapfi` (the previous sync) only adds
local docs/tests, so `1387d11` is a valid merge base for the engine sources. The upstream blobs
are local after `git fetch upstream test`, so `--3way` merges per file and only overlapping hunks
conflict. Re-porting local work on top of a verbatim copy (the 2026-11-03 method) was rejected:
the local delta is now about 117 files (PERF-01..04, SEARCH-09..16, VCN, CMD).

**Next sync starts from `b8455f7`.**

## 3. Problems and resolutions

### 3.1 Textual conflicts (7 files, 22 hunks)

| File | Conflict | Resolution |
|---|---|---|
| `command/gomocup.cpp` | Upstream balance-target parser vs local YXANALZ whitelist clear | Both: clear the whitelist, then upstream parsing |
| `search/movepick.h` | Local VCN members vs `useSmallPolicy` | Both |
| `search/movepick.cpp` | (1) `fastPartialSort` moved to `movesort.h` locally (PERF-01/02) vs upstream hoisting `InsertionSortLimit`; (2) constructor init list; (3) `vcnThreatBonus` vs new `classicalMoveScore`; (4) threat bonus vs `orderingScorer` refactor | Sort stays in `movesort.h`, `InsertionSortLimit` becomes `inline constexpr` at `Search` namespace scope there; init both members; keep both functions; threat bonus added inside `orderingScorer` on `m.rawScore` |
| `search/ab/search.cpp` | MovePicker args; LMR condition (pass exemption vs `applyLmr`) | `!PvNode && depth <= 4` first, then the VCN args; `applyLmr = ... && move != Pos::PASS` |
| `search/mcts/search.cpp` | 10 hunks: `selectChild` signature, closed-graph check, edge generation, `widenNode` vs `BoardPath`, board vs path, node key, undo/widen, SEARCH-16 safepoint vs admitted edges, singular-root stop | See 3.3 |
| `eval/mix9svqnnue.cpp` | EVAL-01 bias fold vs AVX2 up-projection prepack; EVAL-01 kernel call vs Windows AVX2 down-projection | Upstream prepack then the fold; upstream `#if` branch kept, `#else` is the EVAL-01 call (the fold is a no-op off VNNI, and that branch requires no VNNI) |
| `eval/simd/linear.h` | EVAL-01 input-bias XOR vs tiled affine kernel | Tiled kernel with the `UseInputBias128` XOR per broadcast chunk and the u7i8 dot path |

### 3.2 Semantic conflicts (applied cleanly, broken at build or run)

| Problem | How found | Resolution |
|---|---|---|
| Upstream inserted `useSmallPolicy` before `useNormalizedPolicy` in the aggregate `ExtraArgs<MAIN>`. Positional initializers shift silently (`true, PolicyTemperature` became `useSmallPolicy, useNormalizedPolicy`) | Narrowing errors in `vcn_tests.cpp`; review of every positional initializer | Updated AB search, MCTS `generateNodeMoves`, `vcn_tests.cpp`, `mcts_vcn_tests.cpp` |
| EVAL-01 had inserted `InputBiased128` before `Alignment` in `simd::linear`; new upstream Mix10 code passes `Alignment` positionally | `mix10nnue.cpp` errors: "narrowing conversion of 32 to bool" | `InputBiased128` moved to the last template parameter; new wrapper `simd::linearInputBiased128<Out, In>`; call sites in `mix9svqnnue.cpp` and `simd_linear_tests.cpp` updated |
| Upstream replaced `curScore`/`curPolicy` with a `lastMove` pointer; the VCN defender pass set the removed fields | Build error | Pass sets `lastMove = nullptr` (score 0); `curMoveNormalizePolicy()` returns 0 when `lastMove` is null (a pass has no generated entry) |
| Upstream fast path `generateClassicalMain` bypasses `scoreAndSortMoves`, so the VCN attacker would lose threat-strength ordering | Review | Fast path skipped when `vcnAttackOrder` is set |
| Upstream restricted `hasPolicyScore()` to evaluator policy (9040be7) and dropped the assert in `Node::createEdges`; the local copy of that loop in `generateNodeMoves` still asserted | `rapfi_tests` abort at `search.cpp:1044` | Assert removed, as upstream did |

### 3.3 MCTS: `BoardPath` against local features

Upstream no longer keeps the worker board at the current node: `BoardPath::materialize(ply)`
rebuilds it from the common prefix only when a leaf needs it. Local code that assumed the board
sits at the node was adapted:

- Node key: `mctsNodeKey(path.materialize(ply + 1), options, rootDefenderPasses)` (VCN key, not
  the plain Zobrist key upstream uses). The hash assert moved to the leaf-expansion branch.
- SEARCH-10 widen: `widenNode(node, options, path.materialize(ply))` after the visit, in place
  of the removed `board.undo`.
- SEARCH-03: `selectChild<Root, Restricted>(node, rootEdges, graphClosed)`; a closed graph still
  offers no unexplored edge.
- SEARCH-16: safepoint scope kept before the admitted-edge cache. `AdmittedRootEdges` holds root
  `Edge*`; safe because reclaim never trims the root and SEARCH-10 never widens it.
- `th.rootMoves` is only resized during root setup (`searchengine.cpp`), so the cached admitted
  set stays valid for the whole search.
- Singular-root stop: upstream "0 disables" plus the local VCN exemption (SEARCH-13).

### 3.4 PGO release slower on the network evaluator

`scripts/pgo_build.sh` trained only on the built-in BENCH (classical evaluator). The release
built after the sync was faster on that BENCH but slower than the previous release on mix9svq,
the network actually played. Attribution with plain (non-PGO) clang builds: merged `3e9308d`
about equal to pre-sync `d14b636` on mix9svq, so the loss came from the profile (NN code
profiled as cold after upstream rewrote it), not from the merge. In every round the
classical-trained PGO binary was the slowest of the four.

Fix (`569c3d4`, BUILD-01 follow-up): `PGO_NET_DIR` adds a network BENCH to each training round,
run from a scratch copy so the network directory is never written; the script stops if no
evaluator loads or the directory/config is missing. Release command (also in `CLAUDE.md`):

```
PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI
```

## 4. Verification

| Check | Result |
|---|---|
| `rapfi_tests` (asserts live) | 319/319 gcc AVX512VNNI, 319/319 clang AVX512VNNI, 312/312 clang AVX2 |
| Builds | gcc Release; clang presets `x64-clang-AVX512VNNI` and `x64-clang-AVX2` with command modules (new `database/`, `tuning/` compiled) |
| BENCH built-in | Nodes `17621937`, Hash `8c1f72e5`: unchanged, equal to a pure upstream `b8455f7` build |
| BENCH mix9svq (`build/yixin-net` config) | Nodes `4587838`, Hash `4447fd06`: equal for merged, pure upstream and pre-sync builds |
| MCTS, `FORCE_ASSERTION=ON`, 8 threads | 12 runs (positions P1, P3, P8; normal, VCN, 24 MB budget): no assert; SEARCH-16 reclaim fired 18-19 times in the 24 MB runs |
| PGO script error paths | Missing `PGO_NET_DIR` and missing `config.toml` stop before any build directory is deleted |

## 5. Measurements

clang 21, `x64-clang-AVX512VNNI`, PGO+LTO, i7-1165G7 (power-limited, see `notes.md`): compare
within one round only. Interleaved runs, same Nodes/Hash in every run.

Round A (pre-sync release vs post-sync release with built-in training, 3 runs each, means):

| Metric | Pre-sync `d14b636` | Post-sync `3e9308d` | Change |
|---|---|---|---|
| Built-in search Nodes/s | 1076519 | 1348083 | +25.2% |
| Built-in move-gen bench Moves/s | 2694405 | 3035994 | +12.7% |
| mix9svq search Nodes/s | 320086 | 293165 | -8.4% |

Final round (3 runs each, means):

| Binary | mix9svq Nodes/s | Built-in Nodes/s |
|---|---|---|
| Pre-sync release | 287389 | 992338 |
| `3e9308d`, built-in training only | 268658 (-6.5%) | 1219260 (+22.9%) |
| `3e9308d`, built-in + network training (installed) | **314159 (+9.3%)** | **1204668 (+21.4%)** |

The installed `build/yixin-net/pbrain-rapfi` is the last row. Backups:
`pbrain-rapfi.bak-20261214-0153` (pre-sync release), `pbrain-rapfi.bak-20261214-0235`
(built-in-only training).

## 6. Not measured

- Playing strength (no self-play/SPRT). Search output is identical, so only speed differs.
- MCTS speed: BENCH under `config_mcts.toml` did not finish in 15 minutes (pre-sync binary too);
  only correctness was checked (section 4).
- Mix10, ONNX models and the `rapfidb` backend: not used by the current config.

## 7. For the next sync

- Base is `b8455f7`; use the same `git diff | git apply --3way` method on a branch.
- Review every positional aggregate initializer and positional template argument that upstream
  touches (`ExtraArgs<...>`, `simd::linear`).
- MCTS code must not assume the worker board is at the current node; use `path.materialize`.
- After the release build, compare mix9svq BENCH Nodes/s with the previous release, not only the
  built-in BENCH.
