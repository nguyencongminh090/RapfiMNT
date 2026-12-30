# SEARCH-29 — Reduce compact candidate cost and test depth 3

[Task and tests](../todo/SEARCH-29-compact-candidate-cost.md) · [SEARCH-26 reproduction](../notes/2026-12-29-search26-adaptive-candidates.md#verification-and-reproduction) · [Shared checks](momoku-handoff.md#freeze-and-validate)

[Measurement note and decision](../notes/2026-12-30-search29-compact-candidates.md) · [Reproduction](#reproduce-the-december-30-experiment)

## Freeze the controls

Schedule after SEARCH-27 and hold its settings fixed in every arm. Freeze the actual working tree, configs, models and binaries. Reproduce the 21 SEARCH-26 roots and the 12-root worker benchmark on the same baseline. Include `b3k10g2`, `o8o7a8` and `o8a8o7` as separate development checks. Verify that interior nodes actually use the mask. Root replies alone cannot establish coverage.

| Arm | Candidate set | Remaining depth after reductions |
|---|---|---|
| A | Full board, switch off | All |
| B | Current SEARCH-26 | (0, 2] |
| C | Faster construction, identical bits to B | (0, 2] |
| D | Same implementation as its depth-2 control | (0, 3] |

## Measure and optimize the mask

1. In a private diagnostic build count eligible nodes, TT cutoffs before generation, generated lists, cells, cache hits and recoveries. Measure mask, policy and ordering costs as shares of all worker cycles. The previous 151 ns median included timer overhead. Estimate the maximum possible saving before choosing a kernel. Skip C if marginal savings cannot justify it.
2. Compare local row operations or SIMD with [the scalar reference](../../search/compact.h) and an independent geometric oracle. If exploring precomputed masks maintained across move and undo, first follow the [class A process](../process/change-process.md). Include initialization, passes, copies, undo, siblings, memory and overhead with the feature off.
3. Require B and C to agree on bitsets, order, scores, cache behavior, searched moves, completed nodes, PVs and replies at fixed work. Check both cache settings. Repeat CTest with live assertions, BENCH, MCTS and VCN. Time fresh matching PGO releases without instrumentation on an idle pinned worker. Use at least five interleaved pairs and report raw counters, medians and paired ranges for B/A, C/B and C/A.

## Isolate the depth change

4. Use B as D's control unless C passed identity and speed checks. Extend the private [observer](../../tests/experiments/search26-observe.patch) and [summary](../../scripts/search26/summarize.py) to cover (2, 3] explicitly. Before filtering, measure that band separately for top-1/3/5/9 misses, searched moves, alpha raises, cutoffs, forced replies and sole escapes. Keep the same radius and all exclusions. Check fractional depths on both sides of 2 and 3.
5. Compare D with its depth-2 control and A. Inspect the first divergence at fixed nodes, including distant defence, interrupted recovery and TT moves outside the mask. Report nodes and time to fixed depth when trees differ. Cycles per node alone cannot establish a gain.
6. For a viable candidate, predeclare the hypothesis, power, pair cap and clock before play. Use color-reversed Standard openings disjoint from development, with identical setup charging, reserve, threads, memory and cache policy. Check cold starts before choosing a clock. Replay all games and audit losses. Confirm against A on independent LTC openings before recommending a default change. Record commands, results and the decision in a new measurement note.

## Reproduce the December 30 experiment

Start with three private copies of `Rapfi/` including local changes and
excluding build outputs. Use the [SEARCH-26 config and model set](../notes/2026-12-29-search26-adaptive-candidates.md#verification-and-reproduction)
in `$N`, the validated momoku100 match in `$M` and an empty results
directory `$O`. Use absolute paths. Keep the off/on and cached-off/cached
pairs separate. The only difference within each pair is the compact
switch. Leave SEARCH-27 at zero. From the directory containing
`base/`, `trial/` and `diag/` run

```sh
P=x64-clang-AVX512VNNI
(cd trial && patch -p1 <tests/experiments/search29-depth.patch)
(cd diag && patch -p1 <tests/experiments/search29-observe.patch &&
 cmake --preset "$P" -B build/probe -DENABLE_LTO=OFF &&
 cmake --build build/probe --target rapfi &&
 cp build/probe/pbrain-rapfi "$O/observer")
for dir in base trial; do
    (cd "$dir" && PGO_NET_DIR="$N" bash scripts/pgo_build.sh "$P")
done
cp "base/build/$P-pgo-use/pbrain-rapfi" "$O/B"
cp "trial/build/$P-pgo-use/pbrain-rapfi" "$O/D"
cd trial
cmake --preset "$P" -B build/test -DBUILD_TESTS=ON -DENABLE_LTO=OFF
cmake --build build/test --target rapfi_tests
ln -s "$O/D" build/test/pbrain-rapfi
(ulimit -c 0 && build/test/rapfi_tests --check-asserts-live)  # expected 134
ctest --test-dir build/test --output-on-failure
export PYTHONPATH="$PWD/scripts"
NET_DIR="$N" BENCH_DIR="$O/bench" python3 scripts/engine_bench.py verify "$O/B" "$O/D"
for arm in B D; do bash tests/vcn_measure.sh "$O/$arm" >"$O/vcn-$arm"; done
python3 tests/search27_paths.py "$M" "$O/D" "$N/off.toml" "$N/on.toml"
```

Repeat verify with a private copy of `$N` containing
`compact_candidates = true` under `[search]` in both config.toml and
config_mcts.toml. Compare VCN columns except time. Repeat paths with
`--local` after setting both ranges to `square2_line3` in another copy.

The diagnostic patch is standalone. Use Linux x86 with permission for
user perf counters and RDPMC. Keep trace and profile runs separate.
The full observer needs the on config to enter worker scope. Omit all
three environment switches unless indicated.

```sh
unset SEARCH26_ACTIVE SEARCH29_THREE SEARCH26_TRACE SEARCH29_PROFILE
PYTHONPATH=scripts:scripts/search26 taskset -c 2 python3 scripts/search29/profile.py \
    "$M" "$O/observer" "$N" "$O/profile" >"$O/profile.jsonl"
for set in roots dev; do
    extra=""
    if [ "$set" = dev ]; then extra=--development; fi
    for mode in full2 full3 active2 active3 cache3; do
        (
            cfg=on
            case "$mode" in *3) export SEARCH29_THREE=1;; esac
            case "$mode" in active*|cache*) export SEARCH26_ACTIVE=1;; esac
            if [ "$mode" = cache3 ]; then cfg=cached; fi
            python3 scripts/search26.py "$M" "$O/observer" "$N/$cfg.toml" \
                "$O/$mode-$set" --observe $extra >"$O/$mode-$set.jsonl"
        )
    done
    for mode in full2 full3 active2 active3 cache3; do
        args=(--limit 80)
        case "$mode" in *3) args+=(--upper-band);; esac
        case "$mode" in active*|cache*) args+=(--active --control "$O/full${mode: -1}-$set");; esac
        python3 scripts/search26/summarize.py "$O/$mode-$set" "${args[@]}"
    done
    for arm in B D; do
        for cfg in off on cached-off cached; do
            name="$O/$arm-$cfg-$set"
            python3 scripts/search26.py "$M" "$O/$arm" "$N/$cfg.toml" "$name" $extra >"$name.jsonl"
            cmp "$O/full2-$set.jsonl" "$name.jsonl"
        done
    done
done
taskset -c 2 python3 scripts/search26/worker.py "$M" "$O/B" "$N/off.toml" "$N/on.toml" \
    --three "$O/D" --pairs 6 >"$O/worker.jsonl"
```

Use Bash for the loop. For the [predeclared pilots](../todo/SEARCH-29-compact-candidate-cost.md#predeclared-paired-pilots)
use the Standard STC book in `$BOOK`. Preserve each output directory.

```sh
for arm in B A; do
    cfg=on; seed=29030
    if [ "$arm" = A ]; then cfg=off; seed=29031; fi
    game="$O/vs$arm"
    python3 scripts/paired_match.py run --checker build/test/rapfi_tests --output "$game" \
        --book "$BOOK" --base "$O/B" --candidate "$O/D" --config "$N/$cfg.toml" \
        --candidate-config "$N/on.toml" --threads 1 --workers 4 --memory-mb 128 \
        --turn-ms 250 --grace-ms 5000 --seed "$seed" --min-pairs 4 --max-pairs 4 \
        --elo0 0 --elo1 5 --alpha 0.05 --beta 0.05
    python3 scripts/paired_match.py replay --checker build/test/rapfi_tests --output "$game"
    python3 scripts/search22/turns.py "$game" 250
    python3 scripts/search26/pilot.py "$game" "$O/D" "$N/$cfg.toml" "$N/on.toml" --baseline "$O/B" --losses
done
```
