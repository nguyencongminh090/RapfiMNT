# SEARCH-27 policy reductions, 30 December 2026

## Decision

The dynamic cap never activated on this workload. The score interaction showed
no clear strength gain. Both trials are [archived](../../tests/experiments/search27-policy-lmr.patch). No change to installed configs, pruning, history,
move generation, base reduction, extension limits or TT format.

The starting point was a clean 376030e71e0760921e9faf48f9f03829b6bc000a.
I used the [SEARCH-26 control](2026-12-29-search26-adaptive-candidates.md)
and its TEST-05 positions from the first six momoku100 pairs. The read-only
Momoku reference ec762459468a8b76e6039a806317c781e4e791c3 uses half-plies,
a two-dimensional term and quantization. Here depth stays in full plies.
For the traced decisions the Pearson correlation of log(depth) × log(rank)
with Rapfi's adjusted base reduction was 0.849. Adding the whole term again
would duplicate much of the existing reduction.

## Reachability

All arms used Standard, 15×15, full-board Mix9SVQ, one thread, 128 MiB TT,
no policy cache, no parallel clock, fresh process, 30,000 nodes per position.
The diagnostics count PV and non-PV interior moves after pruning and before
the reduced search. Root, TT move, pass, forced defence, singular verification,
restricted searches, ponder, database, training and fallback are excluded.
Both controls default to zero, accept finite values in [0,1] and reset on reload.
Setting both positive fails the load. Enabling compact candidates disables the trial.

**A.** For 116,317 baseline decisions (16,912 PV), adjusted integer picker
scores ranged from −28 to 706. With s = score × (0.1 / 32), the raw term
2.64 − 1.76s ranged from −1.243 to 2.794. Zero upper clips. With
`policy_cap_slope = 0.10`, the cap rose by min(0.5, 0.10g) for
g = log(max(1, depth)) × log(max(1, rank)). No policy or child-depth changes.
All 21 traces of completed iterations, final summaries and replies were identical.
No games spent on A. The result concerns this sample and default tuning.

**B.** Baseline score quartiles were 204, 257 and 306. Round the scaled
median to 0.80 and the interquartile width to 0.32. With
`policy_interaction_weight = 0.05`, a rank-four move near median depth
6.42 gets at most about 0.13 ply before saturation. Limit the change to
a quarter ply even in the tail. Add
clamp(0.05g × clamp((0.8 − s) / 0.32, −1, 1), −0.25, 0.25)
before the original [0, 3.07] clamp. No dynamic cap. The signed term changed
116,781 of 118,140 reductions and 84,580 actual child depths.
Re-search frequency was 4.67% against 4.94% on the baseline.

These trees diverge. Shorter and deeper compare B with a second calculation
of the legacy reduction at the **same** B node, through the same child clamp.
Each re-search column counts actual second null-window searches in that arm.
The first four rows partition by frozen score quartile. The next nine
partition by full-ply depth and one-based move rank. Upper clips were zero
in every group. The summary script also emits their intersections.

| Group | Baseline | Re-search | B | Shorter | Deeper | Re-search B |
|---|---:|---:|---:|---:|---:|---:|
| Q1 | 29482 | 599 | 30395 | 22104 | 0 | 424 |
| Q2 | 28703 | 953 | 28341 | 17659 | 397 | 841 |
| Q3 | 29144 | 1767 | 28454 | 0 | 20096 | 1636 |
| Q4 | 28988 | 2428 | 30950 | 0 | 24324 | 2619 |
| <4, 2 | 7837 | 809 | 7851 | 242 | 3026 | 770 |
| <4, 3 | 1934 | 198 | 1970 | 52 | 394 | 243 |
| <4, 4+ | 4013 | 402 | 3907 | 111 | 430 | 243 |
| [4,8), 2 | 17053 | 1589 | 17071 | 2668 | 11633 | 1604 |
| [4,8), 3 | 16060 | 809 | 15982 | 3408 | 7465 | 843 |
| [4,8), 4+ | 32609 | 1327 | 33205 | 9845 | 8634 | 1241 |
| 8+, 2 | 3932 | 168 | 4007 | 642 | 3243 | 164 |
| 8+, 3 | 3769 | 92 | 3852 | 1433 | 2381 | 96 |
| 8+, 4+ | 29110 | 353 | 30295 | 21362 | 7611 | 316 |
| Total | 116317 | 5747 | 118140 | 39763 | 44817 | 5520 |

## Tactical replay

17 of 21 iteration logs changed in B. All seven unique blocks (including
6-white-24) and the +M13 win at 2-white-61 survived. Four short −M4
positions were identical. Only 5-black-24 changed reply, from (5,6) to (8,6)
with final evaluations +11 and +32. Its first traced B move had depth 3.6576,
rank 2 and score 330. The signed correction changed the child from 2.29626 to
2.32873. At 300,000 nodes both chose (5,6), scoring +16 and +15. A maximal
change on 5-white-180 (child key 5873855196318045378, depth 15.58208, rank 9,
score 145) shortened the child from 10.35691 to 10.10691. Both deeper replays
chose (14,10) and scored zero. The +M13 replay retained (14,9) and the same PV
at 265,722 and 266,456 nodes. No lost forced decision to attribute to a rank.

## Reproduce

[Restore the experiment](../instruction/SEARCH-27-policy-lmr.md#restore-the-experiment) in the candidate copy only.
Use private baseline and candidate source copies with identical
`build/yixin-net` inputs. The run directory here was `Rapfi/build/search27`.
Compiler was Ubuntu Clang 21.1.8, i7-1165G7. Use absolute MATCH (the original
`build/momoku100/match`), BOOK (`build/openings/stc_standard.json`), BASE,
CAND, CHECKER and a fresh OUT. Run from the candidate copy after building both
PGO engines with `PGO_NET_DIR=build/yixin-net bash scripts/pgo_build.sh x64-clang-AVX512VNNI`.
The test directory used a symlink to its matching PGO engine. Run the sentinel
separately in both test directories and expect SIGABRT.

```bash
preset=x64-clang-AVX512VNNI
net="$PWD/build/yixin-net"
sed -e '/^policy_cap_slope =/d' -e '/^policy_interaction_weight =/d' \
    -e 's/budgeted_policy_cache = true/budgeted_policy_cache = false/' \
    -e 's/multi_thread_clock = true/multi_thread_clock = false/' \
    "$net/config.toml" >"$net/off.toml"
sed '/^\[search\]/a policy_cap_slope = 0.10' "$net/off.toml" >"$net/a.toml"
sed '/^\[search\]/a policy_interaction_weight = 0.05' "$net/off.toml" >"$net/b.toml"
cmake --preset "$preset" -B build/test -DBUILD_TESTS=ON -DENABLE_LTO=OFF
ninja -C build/test rapfi_tests
ln -s "$CAND" build/test/pbrain-rapfi
cmake --preset "$preset" -B build/probe -DBUILD_TESTS=ON -DENABLE_LTO=OFF \
    -DAB_TUNING=ON -DCMAKE_CXX_FLAGS=-DSEARCH27_TRACE
ninja -C build/probe rapfi rapfi_tests
for mode in test probe; do
    ctest --test-dir "build/$mode" --output-on-failure
done
for m in off a b; do
    python3 scripts/search27.py "$MATCH" "$PWD/build/probe/pbrain-rapfi" \
        "$net/$m.toml" "$OUT/trace-$m" >"$OUT/trace-$m.jsonl"
    python3 scripts/search26.py "$MATCH" "$CAND" "$net/$m.toml" \
        "$OUT/release-$m" >"$OUT/release-$m.jsonl"
    cmp "$OUT/trace-$m.jsonl" "$OUT/release-$m.jsonl"
done
python3 scripts/search26.py "$MATCH" "$BASE" "$net/off.toml" "$OUT/control" >"$OUT/control.jsonl"
cmp "$OUT/control.jsonl" "$OUT/release-off.jsonl"
cmp "$OUT/control.jsonl" "$OUT/release-a.jsonl"
PYTHONPATH=scripts python3 tests/search27_paths.py "$MATCH" "$CAND" "$net/off.toml" "$net/b.toml"
python3 scripts/engine_bench.py verify "$BASE" "$CAND"
bash tests/vcn_measure.sh "$BASE" >"$OUT/vcn-base"
bash tests/vcn_measure.sh "$CAND" >"$OUT/vcn-cand"
diff -u <(awk '{print $1,$2,$3,$4,$5,$7}' "$OUT/vcn-base") \
        <(awk '{print $1,$2,$3,$4,$5,$7}' "$OUT/vcn-cand")
```

For the local-candidate check replace full_board with square2_line3 in both
private configs and run the paths test with `--local`. For the deeper replay
change MAX_NODE in the private search26.py to 300000. Repeat the B replay
with the invariant patch in a separate probe copy. Apply
`patch -p1 < tests/experiments/search27-check.patch` and build with
`-DFORCE_ASSERTION=ON` (the original check compiled only search.cpp with
-UNDEBUG). The patch assumes default tuning constants. Never train or time
the probe. A preliminary observer used separate buffered streams for PV and
non-PV, corrupting some trace lines. The shared-stream rerun supersedes it.

Each trace row contains rule, PV, depth, rank, adjusted score, base,
raw policy term, cap, remaining adjustments, change in total reduction,
legacy and actual clamped child depth, re-search flag, child key and move.
The six summary columns count decisions, legacy upper clips, changes in
total reduction, shorter children, deeper children and re-searches.

## Verification

The red compile failed on the missing config members and policy helpers.
The Python test initially failed to import search27. Both test builds used
-UNDEBUG and both sentinels aborted (134). Regular passed 897/897 C++ and
12/12 CTest. AB_TUNING passed 906/906 C++ and 11/11 CTest plus the newly
registered search27_trace separately. The invariant build reproduced B on
all 21 roots. The assertions are in the private test patch so they exercise
the real picker and move loop. They check the base plus policy against an
independent double-precision formula, excluded moves, first root moves,
re-search and the exhausted extension budget.

Both fresh PGO builds agreed on all ten verify cases, including classical
13,849,671 / b3f429d2, network 3,678,521 / 6c2f3346 and six MCTS checks.
All 24 VCN rows agreed apart from time. PGO matched the diagnostic logs
for off, A and B. Repeating B with one thread reproduced the exact log.
Using the budgeted cache on both sides reproduced the respective 21-root
logs as well. Two-thread B returned 21 legal replies. On the first root,
B and off matched at depth 12 in Freestyle, Renju, analysis, whitelist,
VC2 and local-candidate controls. Database, training and ponder exclusions
were inspected in source. They have no dedicated runtime measurements here.

### Development pilot

The [frozen plan](../todo/SEARCH-27-policy-lmr.md#frozen-stage-b-development-pilot)
uses four independent workers on four physical cores, each playing one
color pair with one search thread per side. No concurrent builds or other
matches. Both configs use the candidate release. This includes log costs on
the active path. All four STC histories were distinct from the diagnostic
histories. No LTC positions were used.

```bash
run="$OUT/pilot"
CHECKER="$PWD/build/test/rapfi_tests"
python3 scripts/paired_match.py run --checker "$CHECKER" --output "$run" \
    --book "$BOOK" --base "$CAND" --candidate "$CAND" \
    --config "$net/off.toml" --candidate-config "$net/b.toml" \
    --threads 1 --workers 4 --memory-mb 128 --turn-ms 1000 --grace-ms 5000 \
    --seed 27030 --min-pairs 4 --max-pairs 4 --elo0 0 --elo1 5 --alpha 0.05 --beta 0.05
python3 scripts/paired_match.py replay --checker "$CHECKER" --output "$run"
python3 scripts/search22/turns.py "$run" 1000
PYTHONPATH=scripts python3 scripts/search26/pilot.py "$run" "$CAND" "$net/off.toml" "$net/b.toml"
```

**Result.** Replay valid. Candidate W/D/L 2/4/2, pentanomial [0,2,0,2,0],
0 Elo (approximate 95% interval −186.24 to +186.24), LLR −0.00168
against ±2.94444. Inconclusive at the cap. Zero exclusions or flags.
All 1,200 measured turns were under 1,000 ms, with maxima 952.1 ms
(control) and 951.3 ms (B). Control took both immediate wins and all 78
unique blocks. B took both wins and all 60 blocks. At the first divergence
of each color pair (plies 12, 5, 6, 14) both configurations picked the same
reply on the 30,000-node replay despite different iteration traces.
The test did not establish a gain. Do not promote B or combine it with A.
Any future promotion needs powered paired selection and untouched LTC
confirmation with the proposed production config, plus independent review.

## SHA-256

The private `build/search27/manifest` records binary, model, config, input
and result hashes. Source manifests use sorted relative paths excluding build,
docs, Markdown and Python bytecode. The matching model hashes are also in the
SEARCH-26 note. Both configurations used mix9svqstandard_bs15.bin.lz4.

```
f2e6c0c841ec7222161fbbcac82bf2303b3ab1d2422de68afac738684a7c2a95  base-src.sha
dd6ab7d5db140a2ab2b493b34541e075fcf8ecfe738fd56f6a74db2195ba61c6  dev-src.sha
3eab2636255ffbbdbe6e1893e9eb28fca8175f14183e0c63a24a97b16267b8bb  base PGO
3319cdbd6b77bad308b90b9205e33586eab702420eabf66960bd6ae1919d3925  candidate PGO
572417faf88805ccc546dea63527ff88dca7d5709ae6d398d3be98edd0d5af59  AB_TUNING probe
94edd0d7d09b802269e8b29726956521bb4061c84f31af2aa9ad424122ddf1e3  dev/build/test/rapfi_tests
d7ae8dc7e6c88dce93c87c151db1ec8030c8c94f28e2bab6a303f1ce0aa7325e  dev/build/yixin-net/config.toml
d2aa50adbe902cfe11781837138752041479d54801f47bbf2b3dd1f3f2082ee4  dev/build/yixin-net/off.toml
e30e5ea6cf02d356b7887de57dfa02e01ab9bee0cf9ac9138dfb9bdf01e58a2d  dev/build/yixin-net/a.toml
6267f3253081b436f8ed034e870640adbd4ceda1d591d03c7a0559b59051f0ac  dev/build/yixin-net/b.toml
2c59f58984519afa4ac033559ff683ef1ee62b4e7abe91cc7c9ad9dea7e11463  dev/build/yixin-net/cached-off.toml
fb91373bbbf29b86b722a67428b8f5371baeec484f426c6d443f8d4666747783  dev/build/yixin-net/cached-b.toml
6bc0d1b0ff8e1d857f7f412923cd458f38f1a435087c91ae71fec3676c23ef62  dev/build/yixin-net/mix9svqfreestyle_bsmix.bin.lz4
7ab8c974c30da07717ce6a504616a62ac8c981500503f0ced0fadefd3f46c5ec  dev/build/yixin-net/mix9svqrenju_bs15_black.bin.lz4
a31f318518d3b5630489054d9eb013fd5353c553999640c2bcfd8d95e6fe4e4e  dev/build/yixin-net/mix9svqrenju_bs15_white.bin.lz4
84334f5db96f45b3e36ebdde06d2259d878ae1eb347b7cf74574ac908b8d9e7d  dev/build/yixin-net/mix9svqstandard_bs15.bin.lz4
8d4f518c58f9c7abe017de383a87d2d7506c62936ea5188004b7eb1780b99393  dev/build/yixin-net/model260809.bin
9a609587ab28f13ac12e17ad843984a5710b943fff0327c95443861944c5ca01  momoku100/match/games.jsonl
eeb153814cdb47a523bb406cc40dc95a07c2a4305310ae6fdc9d1654ee82fb4a  final-off.jsonl
eeb153814cdb47a523bb406cc40dc95a07c2a4305310ae6fdc9d1654ee82fb4a  final-a.jsonl
bd642e9183a553d9588b00182a4fbcc8f993436e36f810663aee9b75469c2fde  final-b.jsonl
aa2a30fbdf3050792547148c887f7897c74b8dbc8dba6f5d8a4deb601ec1dc06  final-off/groups.json
aa2a30fbdf3050792547148c887f7897c74b8dbc8dba6f5d8a4deb601ec1dc06  final-a/groups.json
6f6c6eef8cd0966741179b70d56681a4ca8fbe7ae2d1aaeccb367b3d6b76d668  final-b/groups.json
887c334ab866392bc5e715e853fbd41fc3ba6d3f4aac07c2465f6ebc0a94fc60  pilot/book.json
c9fd248dc5a9699888ea575b7e2162321f0a2c11c51d2a1abf6c0ae71269541a  pilot/plan.json
53ba3d729af8a86694fe3d2e43d2d494f125c715abb023b21f9e9e5b5b9aa4a2  pilot/games.jsonl
cf7595fd990d4fc2e5705e3a40c6d299a9b601fe30e6593c2ddd710f292ca616  pilot/report.json
```
