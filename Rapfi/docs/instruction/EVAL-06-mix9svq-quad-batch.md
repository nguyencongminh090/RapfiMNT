# EVAL-06 — Execution guide

[Task](../todo/EVAL-06-mix9svq-quad-batch.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

The [experiment](../todo/EVAL-06-mix9svq-quad-batch.md#experiment) kept
the original path. To rerun it, use the [archived patch](../../tests/experiments/eval06-quad.patch)
and the [reproduction steps](#reproduce-the-experiment).

## Extract the four-input kernel

If PERF-10 supports the experiment, port [`starBlock4`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/nnue/backends/backend_avx512.cpp#L899-L1017)
and the minimum tile operations it needs. Map its two up projections,
pair products and down projection to Rapfi’s preprocessed weights. Check
the tile order and bias conventions with a known input before timing.
Momoku also batches corners and edges. Leave these on Rapfi’s cached path.
Use its [reference-versus-SIMD check](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/nnue_simd_tests.cpp#L255-L262)
as an integration test alongside Rapfi’s per-lane scalar oracle.

## Kernel boundary

Inspect [Accumulator::evaluateValue](../../eval/mix9svqnnue.cpp) after the
nine group computations and average pooling. Compare with [Momoku’s AVX-512
backend](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/nnue/backends/backend_avx512.cpp#L1362-L1365).

- Feed `group2[0][0]`, `[0][1]`, `[1][0]` and `[1][1]` through the same
  `bucket.value_quad` weights in row-major order. Store in the four existing
  `layer0` slices. Keep pooling order, quantization, clipping and rounding.
- Try reusing a weight tile across independent accumulators. Check signed
  input handling and VNNI bias correction. Inspect generated code for
  spills and extra shuffles. Preserve AVX2 and other fallback paths.
- Extend the scalar oracle in [mix9svq_value_tests.cpp](../../tests/mix9svq_value_tests.cpp).
  Use different lane inputs, a single active lane, saturated values,
  negative weights and seeded random data. Cover a mix of cache hits and
  misses, a bucket change, move and undo. Keep policy and weights untouched.

## Measurement

First isolate cost per four outputs against four existing calls. Then use
fresh `x64-clang-AVX512VNNI` PGO+LTO builds trained on both configurations
and at least five interleaved pairs per workload. Compare all ten search
signatures before timing. Include Standard MCTS 1T, network AB and classical
AB. Report median ratios, paired ranges and instructions. Treat a range
crossing zero improvement as inconclusive even if the microbenchmark wins.

## Reproduce the experiment

Use Bash from the Git root. The patch contains the isolated candidate,
its tests and a standalone driver. Apply it only to the experimental copy.
Each copy has its own PGO build directories. Use an empty output directory.

```bash
set -eu
w=$(mktemp -d Rapfi/build/eval06.XXXXXXXX)
export NET_DIR="$PWD/Rapfi/build/yixin-net"
export PGO_NET_DIR="$NET_DIR"
preset=x64-clang-AVX512VNNI
for side in base quad; do
    mkdir "$w/$side"
    cp -a Rapfi/{CMake*,*.cpp,*.h,command,core,database,eval,external,game,scripts,search,tests,tuning} "$w/$side/"
done
git apply --directory="$w/quad" Rapfi/tests/experiments/eval06-quad.patch
for side in base quad; do
    (cd "$w/$side" && scripts/pgo_build.sh "$preset")
done
base="$w/base/build/$preset-pgo-use/pbrain-rapfi"
new="$w/quad/build/$preset-pgo-use/pbrain-rapfi"
BENCH_DIR="$w/id" python3 Rapfi/scripts/engine_bench.py verify "$base" "$new"
```

Run the three live-assert builds and compare complete traces. The separate
driver uses the test fixture with section garbage collection so it only
needs two engine translation units. Its timing build disables assertions.

```bash
(
    cd "$w/quad"
    ulimit -c 0
    for isa in AVX512VNNI AVX512 AVX2; do
        cmake --preset "x64-clang-$isa" -B "build/$isa" -DBUILD_TESTS=ON -DENABLE_LTO=OFF
        ninja -C "build/$isa" rapfi_tests
        (cd "build/$isa" && ./rapfi_tests)
        status=0
        "build/$isa/rapfi_tests" --check-asserts-live || status=$?
        test "$status" = 134
        flags=(-DUSE_AVX512 -mavx512f -mavx512dq -mavx512bw)
        case "$isa" in
            AVX512VNNI) flags+=(-DUSE_VNNI -mavx512vl -mavx512vnni) ;;
            AVX2) flags=(-mavx2 -mfma) ;;
        esac
        clang++ -O3 -DNDEBUG -DRAPFI_TESTS -std=c++17 -ffunction-sections -fdata-sections \
            -DUSE_SSE -DUSE_AVX2 -DUSE_BMI2 -DMULTI_THREADING -mbmi2 "${flags[@]}" \
            -Iexternal/simde/include -Iexternal/lz4/include tests/quad_bench.cpp \
            eval/mix9svqnnue.cpp core/platform.cpp -Wl,--gc-sections -o "../kernel-$isa"
        "../kernel-$isa" trace >"../$isa.trace"
        test "$(wc -c <"../$isa.trace")" = 67456
        cmp ../AVX512VNNI.trace "../$isa.trace"
    done
)
```

The default MCTS config reclaimed nodes during profiling. Add an explicit
256 MiB budget in a scratch copy of the harness and recheck Standard before
timing. Keep the standard ten checks above at their original settings.

```bash
sed 's/msgs = \["START 15",/msgs = ["START 15", "INFO MAX_MEMORY 268435456",/' \
    Rapfi/scripts/engine_bench.py >"$w/large.py"
BENCH_DIR="$w/big" python3 "$w/large.py" verify "$base" "$new" std-099
for i in {0..6}; do
    order=(four batch)
    if ((i % 2)); then order=(batch four); fi
    for side in "${order[@]}"; do
        taskset -c 2 perf stat -x, -e cycles:u,instructions:u,branch-misses:u \
            -o "$w/$i-$side.csv" "$w/kernel-AVX512VNNI" "$side" >"$w/$i-$side.sum"
        cmp "$w/0-four.sum" "$w/$i-$side.sum"
    done
done
BENCH_DIR="$w/bench" taskset -c 2 python3 "$w/large.py" ab "$base" "$new" \
    quad mix:5 mcts1t:5 classical:5
```

Divide each kernel count by 1,048,576 four-output groups. For both
comparisons report the change in the ratio of medians and the range of
changes within each pair. Check that all AB signatures match and that each
MCTS log reaches 250K with the same final move and no reclamation.
