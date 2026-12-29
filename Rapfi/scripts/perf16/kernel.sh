#!/usr/bin/env bash
set -euo pipefail
d=$(realpath "${PERF16_DIR:-build/perf16}")
# Isolate the engine's exact plan type, constants and constructor for the replay.
{
    sed -n '/^inline constexpr int LineShapeLength/,/^}();/p; /^inline constexpr int D[XY]\[/p' "$d/frozen/eval/mixcommon.h"
    sed -n '/^constexpr int MaxOuterCells/,/^};/p; /^MovePlan::MovePlan/,/^}/p' "$d/frozen/eval/mix9svqnnue.cpp"
} > "$d/plan.inc"
flags=(-std=c++17 -Wall -O3 -flto -mavx512f -mavx512dq -mavx512bw -mavx512vnni -mavx512vl
       -mbmi2 -I"$d" -I"$d/frozen" scripts/perf16/screen.cpp)
clang++ "${flags[@]}" -fprofile-instr-generate -o "$d/train"
(cd "$d"
 awk -F, '$1=="bench"{print $4, $5}' counts.csv | LLVM_PROFILE_FILE=screen.profraw ./train bench train > /dev/null
 llvm-profdata merge screen.profraw -o screen.profdata)
clang++ "${flags[@]}" -fprofile-instr-use="$d/screen.profdata" -o "$d/screen"
objdump -dC -Mintel --no-show-raw-insn "$d/screen" > "$d/screen.asm"
(cd "$d"; ./screen)
