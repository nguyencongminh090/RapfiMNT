# TT-02 — Execution guide

[Task](../todo/TT-02-atomic-entries.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Design before implementation

Write `docs/design/TT-02-atomic-entries.md` using the
[class A audit](../process/change-process.md). Trace the following consumers
to named call sites before choosing storage.

- Capacity and lifetime through allocation, large pages, bucket indexing,
  resize, clear, load, destruction and `hashSizeKB`.
- Position identity through AB, VCF, VCN level and skipped-move keys, with
  Zobrist and database keys unchanged.
- Compile-time sizes, field masks and alignment assumptions. Account for
  all five 12-byte entries and four padding bytes per 64-byte bucket.
- Derived state through generation refresh, replacement, `hashUsage`,
  invalidation and dump restoration. Identify any cache rebuild required.

## Translate storage without changing the format

Port the three word loads and stores into Rapfi’s TT implementation.
Momoku [packs 10 depth bits and 6 generation bits](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L31-L50).
Rapfi stores 8 bits each and offsets moves to encode pass. Keep those
local fields and adapt the [generation tests](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/search_tests.cpp#L1546-L1570)
to verify 63 → 64 and 255 → 0. Preserve replacement scoring, refresh
policy and the [MEM-01 allocation guarantees](../todo/MEM-01-linux-hugetlb-and-alignment.md).

## Shared storage and snapshots

Use [Momoku’s snapshot implementation](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L130-L164)
to adapt three relaxed atomic 32-bit words with a plain
local snapshot. Confirm lock freedom and layout on supported targets.
Route every live field access through the same scheme, including generation
refreshes. Analyze a refresh racing with a newer store. The XOR check can
reject many mixed snapshots. It cannot guarantee a coherent 96-bit read.

Respect object lifetimes in the aligned allocator. Review zeroing and
parallel clearing, worker quiescence for resize and load, and ownership
of the global generation. Encode legacy dumps through explicit plain
storage including padding. Validate before replacing a live table.

## Verification

Stress a small hot bucket set with simultaneous readers, writers and
generation refreshes. Exercise repeated start, stop, clear and resize
between searches. Compare parallel legality and throughput across repeated
runs. Reserve exact output comparisons for single-thread searches.

Keep same-generation write suppression separate. The prior
[performance audit](../audit/2026-12-17-deep-performance-research.md)
found no clear benefit. Keep [PERF-10](../todo/PERF-10-ab-node-cost.md)
measurements independent of this storage change.

## Reproduce the TT-02 checks

Use separate source directories for the pre-change TT-01 control and
candidate. Run `PGO_NET_DIR=/absolute/path/to/yixin-net bash scripts/pgo_build.sh`
in each. Copy the two PGO-use executables to a directory without a config
and set `base` and `new` to their paths. From the candidate's `Rapfi/` run

```sh
d=build/tt02
cmake --preset x64-clang-AVX512VNNI -B "$d/tests" -DBUILD_TESTS=ON -DENABLE_LTO=OFF
cmake --build "$d/tests" --target rapfi_tests rapfi
ctest --test-dir "$d/tests" --output-on-failure
# This check must abort with the sentinel assertion.
"$d/tests/rapfi_tests" --check-asserts-live
```

Use separate sanitizer build directories. Run the commands below in a
shell where `base` and `new` still name the release binaries.

```sh
for sanitizer in thread address,undefined; do
    build="$d/$sanitizer"
    flags="-O1 -gline-tables-only -DNDEBUG -fno-omit-frame-pointer -fsanitize=$sanitizer"
    cmake --preset x64-clang-AVX512VNNI -B "$build" -DBUILD_TESTS=ON \
        -DENABLE_LTO=OFF -DCMAKE_CXX_FLAGS_RELEASE="$flags"
    cmake --build "$build" --target rapfi_tests rapfi
    "$build/rapfi_tests"
done
TSAN_OPTIONS=halt_on_error=1 PYTHONPATH=scripts python3 tests/tt_parallel.py "$d/thread/pbrain-rapfi"
BENCH_DIR="$d/verify" python3 scripts/engine_bench.py verify "$base" "$new"
for side in "$base" "$new"; do
    bash tests/vcn_measure.sh "$side" 10
done
# Compare VCN fields except time. Run timings on an idle host.
BENCH_DIR="$d/cost" python3 scripts/engine_bench.py ab "$base" "$new" tt02 classical:5 mix:5
PYTHONPATH=scripts python3 tests/tt_parallel.py "$new" --base "$base" --pairs 5
```

The last command cross-loads and compares occupied VER 001 dumps, then
alternates the order of four-thread trials on a three-stone Standard
position. For the diagnostic match use the [TEST-02 procedure](TEST-02-paired-sprt.md#run-and-replay)
with distinct binaries, `--threads 4 --nodes 3000 --min-pairs 4 --max-pairs 4`
and the [predeclared conditions](../todo/TT-02-atomic-entries.md#predeclared-self-play-conditions).
Omit `--turn-ms` for this fixed-node run. Use a fresh output directory per
family and replay with the same checker.
