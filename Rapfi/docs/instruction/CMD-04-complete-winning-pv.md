# CMD-04 — Execution guide

[Task](../todo/CMD-04-complete-winning-pv.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Port the display logic

Adapt [`complete_pv_from_tt`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/search.cpp#L392-L522)
to Rapfi’s `Board` and `Pos`. Start with prefix replay, immediate wins
and forced blocks. Translate extra threat shortcuts only where Rapfi can
verify them under the active rule. Replace any fallback to the first
plausible move with a stop on ambiguous evidence.

For TT hints, adapt [`probe_readonly`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L317-L326)
to Rapfi’s payload decoder and current storage. Reuse the existing lookup
checks without refreshing the entry. Port the [forced-reply and read-only
tests](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/search_tests.cpp#L2907-L3029)
alongside the position below.

## Position regression

Use [Momoku’s P1-09 regression](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/search_tests.cpp#L3964-L3984).
For P1-09 use 15×15 Renju, White to move, one thread, mix9svq, maximum
depth 12, brief output and unconverted coordinates.

```text
h8e9h10f9h12g9i6m9i7i4i8g8j9j11k9e12l9k5d9l5i12h6j13j4m7
```

| Observation | Moves |
|---|---|
| Rapfi prefix at `+M9` | `I5 I10 I9 H9 H11` |
| Additional moves seen in Momoku | `J5 G7 F8 K3` |

Reconstruct the position with alternating colors. Replay the example to
a White win. Use a controlled fixture for exact output tests so different
weights or TT contents can select another valid line in live search.

## Limit the change to final output

1. Follow [ABSearcher::searchMain](../../search/ab/search.cpp) through
   worker selection and database overrides. At
   [SearchPrinter::printSearchEnds](../../search/searchoutput.cpp), copy
   the selected line and replay it on an independent board. Check that any
   `previousPv` fallback begins with the returned move.
2. Verify each additional move against the side, rule, occupancy and
   tactical evidence. Reject Renju forbidden moves. Stop at a win, missing
   evidence, ambiguity, stale move, pass, reported mate distance or the
   engine’s PV limit. A legal TT suggestion alone cannot prove a forced line.
3. Ordinary `HashTable::probe` refreshes generation. If TT hints are
   needed, use a read-only lookup with [TT-01](../todo/TT-01-empty-entry.md)
   semantics. Avoid new searches, history updates, worker votes and writes
   to root moves. Measure the added final-print time on ambiguous positions.

## Reproduce the checks

From `Rapfi/`, use a control binary built with the same flags before
CMD-04. Set `BASE` to its path. The protocol test uses the local
`build/yixin-net` config and weights.

```sh
d=build/cmd04/check
cmake --preset x64-clang-AVX512VNNI -B "$d" -DBUILD_TESTS=ON -DENABLE_LTO=OFF
ninja -C "$d" rapfi rapfi_tests
ctest --test-dir "$d" --output-on-failure
PYTHONPATH=scripts python3 tests/winning_pv.py "$d/pbrain-rapfi"
BENCH_DIR=build/cmd04/verify python3 scripts/engine_bench.py verify "$BASE" "$d/pbrain-rapfi"
bash tests/vcn_measure.sh "$d/pbrain-rapfi" 10
```

The cold P1-09 search may stop after H11. The C++ fixture supplies the
missing branch choices. See the [recorded results](../todo/CMD-04-complete-winning-pv.md#results-on-2026-12-26).
