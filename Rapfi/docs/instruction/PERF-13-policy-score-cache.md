# PERF-13 — Execution guide

[Task](../todo/PERF-13-policy-score-cache.md) · [Evidence](../notes/2026-12-28-momoku-upstream-review.md) · [Measurement guide](../process/measurement.md)

## Direct code reuse

You may copy implementation code and tests directly from upstream Rapfi `test` or Momoku.
List each imported helper and its dedicated test in the task before coding.

Upstream [`25c99b8`](https://github.com/dotb1ue/rapfi/commit/25c99b864603d2beb144cf4e8bdec9a1f0f59feb) implements
`MainPolicyCache::allocate`, `Entry::matches` and `Entry::store` in `Rapfi/search/movepick.cpp`.
Check the upstream row layout and candidate ordering against RapfiMNT before using the
comparisons. Preserve the local board representation, memory budget and Mix9svq eligibility.
Momoku's `test_wide_fallback_single_move_policy_consistency` in
[`tests/search_tests.cpp`](https://github.com/mglyn/momoku/blob/58bb61dce7773419baa52924acc24d47032a9d3d/tests/search_tests.cpp#L3033)
illustrates a policy comparison with and without a prior TT move. Use local candidate sets
and verify both cache hits and misses.

Follow the [reuse guide](../notes/2026-12-26-momoku-reuse.md#how-to-port-a-slice).
Preserve copyright, licence and warranty notices. Mark modifications and their date.
Keep Momoku imports GPL-3.0-only and retain Rapfi's GPL-3.0-or-later notices.

## Reproduce the hit estimate

After the [setup](../notes/2026-12-28-momoku-upstream-review.md#setup), select the first 40
rows of each rule in file order. The note's 160-position run uses a different node cap.

```sh
awk 'NF>2 && $1 ~ /^[012]$/ && ++n[$1]<=40' "$E"/recorded_positions.txt > first40.txt
b/probe search first40.txt 300000 s3 90
```

## Approach

1. Inspect `25c99b8` before allocating. Upstream enables ordinary Mix9svq AB with TT at least
   8 MiB and bypasses explicit memory limits, pondering, database use and policy training.
   Check how many target searches would qualify. Do not silently exceed `MAX_MEMORY` or shrink
   the TT to fund the cache. If the intended workload never qualifies, stop and record that.
2. Attach storage to the worker, clear on a new root and divide a fixed total byte allowance
   across workers. Compare 1,024 and 16,384 entries as **total** experiments. Include allocation,
   clearing, failed reservations, replacement and any prefetch in the cost.
3. Handle both fast and scalar paths of [`generateEvaluatorMain`](../../search/movepick.cpp).
   Reuse only unadjusted scores, apply current history and countermove terms on every hit.
   Check side, coloured stones, full candidate membership and score order even on a hash hit.
   Rule, dimensions, weights and evaluator must be fixed for the table lifetime.
4. Keep other evaluators out. [Mix10](../../eval/mix10nnue.cpp) can select a different policy head
   for the same position through `useSmallPolicy`. Also bypass normalized policy, VCN attack
   ordering and trace paths. Leave queued accumulator updates for the next real read.
5. Preserve lazy ordering and ties. Test the next value and policy after a hit with pending
   moves, undo and a different sibling. Compare fixed-work output with the cache disabled.

## Separate questions

`dd3b9dc` uses a heap for the remaining moves. Local PERF-06/09 defer `fastPartialSort` for a
prefix, then sort. These are different algorithms and any heap trial needs its own measurement.
Leave it outside the cache comparison. The other overlaps are EVAL-03's row plan (`d417c10`),
the centre sum in `Accumulator::move` (`c4fd19c`) and PERF-05's count limit (`4c054b1`).

## Replay the foreground experiment (2026-12-28)

Use isolated copies of the same Rapfi tree. The original benchmark called
`startThinking(*board, options, true)`, so a cache respecting ponder restrictions
would be idle even with the network loaded. Foreground BENCH keeps
depth, rules, TT size, weights and thread count fixed. With no clock or node cap,
`isAnalysisMode()` still prevents early stops on mate or a singular root.

Use the snapshot taken before PERF-13 as `BASE`, including any local search
changes. A checkout of HEAD without those changes can have different goldens.
The original experiment used the same source for both candidates except for the
capacity. Rebuild the integrated version below. The protocol now also forwards
a memory cap to BENCH. The cache statistics require a test build.

From `Rapfi/`, in Bash with an unused output directory, run

```bash
set -e
D=$(mktemp -d "$PWD/build/perf13-replay.XXXXXXXX")
BASE=${BASE:-"$PWD/build/perf13/base"}
test -f "$BASE/command/benchmark.cpp"
NET="$PWD/build/yixin-net"
for variant in base trial large; do
    mkdir -p "$D/$variant"
    source_dir=$PWD
    [[ $variant != base ]] || source_dir=$BASE
    tar -C "$source_dir" --exclude=./build --exclude=./docs --exclude=./.codegraph -cf - . |
        tar -C "$D/$variant" -xf -
    if [[ $variant == base ]]; then
        sed -i 's/startThinking(\*board, options, true)/startThinking(*board, options, false)/' \
            "$D/base/command/benchmark.cpp"
    elif [[ $variant == trial ]]; then
        sed -i 's/Capacity = 16384;/Capacity = 1024;/' "$D/trial/search/movepick.h"
    fi
    (cd "$D/$variant" && PGO_NET_DIR="$NET" bash scripts/pgo_build.sh x64-clang-AVX512VNNI)
done
for isa in AVX2 AVX512VNNI; do
    (cd "$D/large" && cmake --preset "x64-clang-$isa" -B "build/$isa" -DBUILD_TESTS=ON &&
        ninja -C "build/$isa" rapfi_tests && "build/$isa/rapfi_tests")
done
unit="$D/large/build/AVX512VNNI/rapfi_tests"
(
    cd "$NET"
    printf 'BENCH\nEND\n' | RAPFI_CACHE_STATS=1 "$unit" --cache-bench > "$D/uncapped" 2>&1
    printf 'INFO MAX_MEMORY 67108864\nBENCH\nEND\n' |
        RAPFI_CACHE_STATS=1 "$unit" --cache-bench > "$D/capped" 2>&1
)
for log in "$D/uncapped" "$D/capped"; do
    grep -q 'Nodes: 3678521' "$log"
    grep -q 'Hash: 6c2f3346' "$log"
done
test "$(grep -c '^cache slots=16384 .* hits=[1-9]' "$D/uncapped")" = 10
test "$(grep -c '^cache slots=' "$D/capped")" = 0
bin=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
cp "$D/base/$bin" "$D/ref"
cp "$D/trial/$bin" "$D/small.bin"
cp "$D/large/$bin" "$D/large.bin"
for variant in small large; do
    BENCH_DIR="$D/verify-$variant" scripts/engine_bench.py verify "$D/ref" "$D/$variant.bin"
done
for variant in ref small.bin large.bin; do
    bash tests/vcn_measure.sh "$D/$variant" | awk '{print $1,$2,$3,$4,$5,$7}' > "$D/$variant.vcn"
    diff -u "$D/ref.vcn" "$D/$variant.vcn"
done
```

The two timed builds have different compile-time
capacities and independent profiles. Check the host for other jobs before timing.
The following uses the existing `engine_bench.py` setup and trial functions to
share one baseline and one installed comparison across both candidates per round.
Reverse the order on alternate rounds. Preserve the raw counters and search times.

```bash
BENCH_DIR="$D/speed" PYTHONPATH=scripts taskset -c 2 python3 - <<'PY'
import csv, pathlib, re
import engine_bench as bench

d = pathlib.Path(bench.WORK).parent
assert not bench.busy()
bench.setup()
raw = pathlib.Path(bench.WORK) / "raw"
raw.mkdir(exist_ok=True)
paths = dict(base=d/"ref", small=d/"small.bin", large=d/"large.bin",
             installed=pathlib.Path(bench.NET)/"pbrain-rapfi")
bins = {k: bench.install(v, "ab-"+k) for k,v in paths.items()}
with (d/"runs.csv").open("w") as f:
    out = csv.writer(f, lineterminator="\n")
    out.writerow(["round","variant","nodes_hash","search_ms",*bench.EVENTS])
    for i in range(1,6):
        order = list(bins)
        if i % 2 == 0:
            order.reverse()
        for k in order:
            tag = f"{i}-{k}"
            r = bench.trial(bins[k], "mix", tag)
            log = (raw/(tag+".log")).read_text()
            ms = re.findall(r"Total Time \(ms\): (\d+)", log)[-1]
            assert k == "installed" or r["sig"] == "3678521 / 6c2f3346"
            out.writerow([i,k,r["sig"],ms,*(int(r[e]) for e in bench.EVENTS)])
            f.flush()
            print(tag, r, flush=True)
PY
```

For the final confirmation, use a separate `BENCH_DIR`, replace the two candidate
entries in `paths` with `final=d/"large.bin"` and write `confirm.csv`. Keep the
fresh baseline and installed binary fixed. See the [two measurements and decision](../todo/PERF-13-policy-score-cache.md#result).
