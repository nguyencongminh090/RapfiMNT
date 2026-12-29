# SEARCH-21 — Execution guide

[Task](../todo/SEARCH-21-tt-threat-history.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Port two independent decisions

Extract the [history helpers](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/search.cpp#L272-L285)
and adapt their [boundary cases](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/search_tests.cpp#L2344-L2363).
Map `HIST_THREAT` to `HIST_ATTACK` and use Rapfi’s rule checks for each
side. Momoku’s `Forbid` classification has engine-specific semantics.
Test the local decision with legal and forbidden Black moves and a legal
White threat. Compare equivalent full-ply inputs after converting units.

## A · History on TT cutoffs

Start at the existing early return in [AB search](../../search/ab/search.cpp)
and [HistoryTracker](../../search/ab/history.cpp). Compare the
[Momoku update](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/search.cpp#L1279-L1298).
Keep bound, depth and cutoff tests intact. Give an eligible
`selfP4 >= H_FLEX3` move a positive
`HIST_ATTACK` update for `ttValue >= beta` and a negative one otherwise.

- Ignore missing moves, pass, occupied cells, opponent fives and illegal
  Renju attacks. `Board::isLegal` alone accepts pass and does not decide
  Renju forbidden moves. Test before indexing any cell or history row.
- Use `MainHistory::update` once. It updates the scaled score and both
  valid continuation rows. Keep quiet killers, quiet penalties and
  counter-move behavior unchanged. Check shallow depths where Rapfi’s
  `statBonus` can be negative and guard against reversing reward and penalty.

## B · Strong ordinary cutoffs

Pass the relevant beta from the ordinary best-move update in AB search.
Keep the existing raw score for balance mode and exclude incomparable
balance-root windows. Use a widened comparison for the score margin.
Leave TT cutoff bonuses at their original depth.

Momoku’s [bonus depth](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/search.cpp#L272-L276)
counts half-plies. As a starting hypothesis, use `depth >= 1.5f`
and `bestValue > beta + 100`, then evaluate `statBonus` at `depth + 1.0f`.
Test equality, just above the threshold, the bonus cap and mate scores.
Keep the margin and depth conversion distinct from any later tuning.

## Measurement

Use the same binaries with the switches controlled, or equivalent separate
PGO builds. Record cutoff counts, history deltas, first-move cutoffs and
cost per node outside strength matches. Use fixed nodes for diagnostics.
Declare the primary comparison and stopping rule before using held-out
books. [Momoku’s result](https://github.com/mglyn/momoku/pull/127) concerns the combination on its engine.

## Reproduce the experiment

Both optional Boolean keys live in `[search]`. A sets `tt_attack_history`
and B sets `strong_cutoff_bonus`. Both default to false. Omitted keys keep
their live values on reload. Use a fresh process for each configuration.

Build from `Rapfi/` with preset `x64-clang-AVX512VNNI`,
`-DBUILD_TESTS=ON -DENABLE_LTO=OFF`. Save the matching post-TT-01
baseline as `$d/base`. Copy the new engine and test executable to
`$d/engine` and `$d/checker` in a fresh directory. Keep the original
checker for replay. The following prepares the same configs as the pilot.

```bash
d="$PWD/build/search21"
BENCH_DIR="$d/control" python3 scripts/engine_bench.py verify "$d/base" "$d/engine"
for v in A B AB; do
    dir="$d/$v"
    mkdir -p "$dir/classical"
    a=false; b=false
    if [ "$v" != B ]; then a=true; fi
    if [ "$v" != A ]; then b=true; fi
    for cfg in config.toml config_mcts.toml; do
        sed -e 's/\r$//' -e "/^\\[search\\]$/a tt_attack_history = $a\\nstrong_cutoff_bonus = $b" \
            "build/yixin-net/$cfg" >"$dir/$cfg"
    done
    ln -s "$PWD"/build/yixin-net/{*.lz4,model*.bin} "$dir/"
    # Reuse the complete built-in classical model when setting the two keys.
    sed -n '/R"internalConfig(/,/^)internalConfig";/p' internalConfig.cpp |
        sed '1d;$d' >"$dir/classical/config.toml"
    printf '\n[search]\ntt_attack_history = %s\nstrong_cutoff_bonus = %s\n' "$a" "$b" \
        >>"$dir/classical/config.toml"
    (cd "$dir/classical" && "$d/checker" && bash "$OLDPWD/tests/vcn_measure.sh" "$d/engine")
    # The baseline ignores the new keys. Expect only the two AB signatures to differ.
    NET_DIR="$dir" BENCH_DIR="$dir" python3 scripts/engine_bench.py verify "$d/base" "$d/engine"
done
```

For counters, build a separate diagnostic target in a different build
directory with `-DCMAKE_CXX_FLAGS=-DRAPFI_HISTORY_DIAGNOSTICS`.
Each worker writes one summary to stderr on exit. From the directory
layout above, set `PYTHONPATH=scripts BENCH_DIR="$d"` and call Python's
`engine_bench.run_search([absolute_binary_path], v + "/net", rule, 200000)`
for `v` in `control, A, B, AB` and `rule` in `0, 1, 4`. For process costs
use the uninstrumented engine and wrap the command with
`perf stat -x, -e cycles:u,instructions:u,branch-misses:u -o FILE`.
Keep builds and speed runs separate from clock matches.

Use the [TEST-01 import](TEST-01-opening-books.md#reproduce-the-import)
and [TEST-02 match and replay](TEST-02-paired-sprt.md#run-and-replay)
commands with the [registered settings](../todo/SEARCH-21-tt-threat-history.md#protocol-frozen-before-play--2026-12-26).
Use `--base "$d/engine" --candidate "$d/engine" --config build/yixin-net/config.toml
--candidate-config "$d/$v/config.toml" --checker "$d/checker"`.
The STC order was Freestyle, Standard, Renju, each A+B, A, B. Reserve
a new LTC schedule for the frozen choice.
