# PERF-12 — Execution guide

[Task and tests](../todo/PERF-12-momoku-mix9svq.md) · [Measurement](../process/measurement.md) · [Provenance](../notes/2026-12-26-momoku-reuse.md)

Use the local Momoku checkout at `ec762459468a8b76e6039a806317c781e4e791c3`
as a reference. Keep all builds and fixtures independent of that checkout.

- Adapt the traversal from `src/nnue/nnue_accumulator.cpp`,
  `Accumulator::move` (introduced in `646e70d`). Apply it once when building
  the Rapfi plan. Keep the center separate, skip zero distance and preserve
  direction numbering, powers of three, and clipping before scatter.
- For AVX2 consult `src/nnue/backends/backend_avx2.cpp` at the same revision,
  especially `foldSignedPrebias`, `starBlockFused` and `applySparseCorr_1x64`
  (change `2090d1f`). Fold the constant before weight preprocessing.
  Correct out-of-range bytes before quantization. Preserve the existing
  VNNI path and avoid changing unrelated evaluators or the shared affine API.
- Freeze the working tree including pending engine changes. Train each
  build on both configs with `scripts/pgo_build.sh`. Use the normal
  `x64-clang-AVX512VNNI` preset for the ray comparison and matched
  `x64-clang-AVX2` builds for the AVX2 experiment. Run
  `scripts/engine_bench.py verify` and `ab` in separate work directories.

## Reproduce the comparisons

Run from `Rapfi/` in Bash. Use a new output directory. The original
snapshot includes pending changes. If it is unavailable, use the engine
tree from PERF-12 and recover just the old evaluator from Git. That
fallback omits PERF-11's test hooks, so use it only for release comparisons.

```sh
out="$PWD/build/perf12-replay"
mkdir -p "$out/base"
export NET_DIR="$PWD/build/yixin-net"
export PGO_NET_DIR="$NET_DIR" CMAKE_BUILD_PARALLEL_LEVEL=4
if [ -d build/perf12/base ]; then
    tar -C build/perf12/base --exclude=./build -cf - . | tar -C "$out/base" -xf -
else
    git ls-files -co --exclude-standard -z -- . | tar --null -T - -cf - | tar -C "$out/base" -xf -
    git show d0bb6a0:Rapfi/eval/mix9svqnnue.cpp > "$out/base/eval/mix9svqnnue.cpp"
fi
cp -r "$out/base" "$out/rays"
cp -r "$out/base" "$out/down"
cp eval/mix9svqnnue.cpp "$out/down/eval/"
cp tests/mix9svq_value_tests.cpp "$out/down/tests/"
patch -F0 -p1 -d "$out/rays" < tests/experiments/perf12-rays.patch
```

Build each source tree separately. The timing driver is a private copy
of the existing harness with a 256 MiB MCTS graph budget. Use the
original driver for the ten search checks.

```sh
sed 's/msgs = \["START 15",/msgs = ["START 15", "INFO MAX_MEMORY 268435456",/' \
    scripts/engine_bench.py > "$out/timing.py"
for comparison in rays:AVX512VNNI down:AVX2 down:AVX512VNNI; do
    v=${comparison%:*}
    isa=${comparison#*:}
    label=$v-$isa
    preset=x64-clang-$isa
    for side in base "$v"; do
        bin="$out/$side-$isa.bin"
        if [ ! -f "$bin" ]; then
            bash "$out/$side/scripts/pgo_build.sh" "$preset" || exit 1
            cp "$out/$side/build/$preset-pgo-use/pbrain-rapfi" "$bin"
        fi
    done
    base="$out/base-$isa.bin"
    BENCH_DIR="$out/check-$label" python3 scripts/engine_bench.py verify \
        "$base" "$out/$label.bin" || exit 1
    if [ "$comparison" != down:AVX512VNNI ]; then
        BENCH_DIR="$out/time-$label" taskset -c 2 python3 "$out/timing.py" ab \
            "$base" "$out/$label.bin" "$label" mix:5 mcts1t:5 classical:5 || exit 1
    fi
done
llvm-profdata show --counts --all-functions \
    "$out/down/build/x64-clang-AVX2-pgo-gen/profile/rapfi.profdata" \
    | grep -A4 -E 'correctShiftedDown|mix9svq9starBlockE'
```

For the unit checks, use the full source snapshots or the current
checkout. Run the following from the chosen engine directory. For the
sanitizer pass, use `x64-clang-AVX2`, a fresh output directory and
`-DUSE_ASAN=ON`. The sentinel should abort with exit code 134 on Linux.

```sh
ulimit -c 0
for isa in AVX2 AVX512VNNI; do
    t=build/perf12-tests-$isa
    cmake --preset "x64-clang-$isa" -B "$t" -DBUILD_TESTS=ON -DENABLE_LTO=OFF
    cmake --build "$t" --target rapfi_tests || exit 1
    grep -q -- '-UNDEBUG' "$t/build.ninja" || exit 1
    "$t/rapfi_tests" --check-asserts-live && exit 1
    test "$?" -eq 134 || exit 1
    "$t/rapfi_tests" || exit 1
done
```

For the extra opening check, use [`suites()["book"]`](../../scripts/perf11/positions.py)
in its original order. Start a [`Rapfi` client](../../scripts/piskvork.py)
with the network config once per rule. Use `THREAD_NUM 1`, `PONDERING 0`,
`MAX_MEMORY 16777216`, `TIMEOUT_MATCH 0`, `TIMEOUT_TURN 600000` and
`MAX_NODE 4096`. Convert `a1` to `(0,0)`. Compare each `search` move
and `parse_score(lines, len(moves))` with the corresponding baseline.
