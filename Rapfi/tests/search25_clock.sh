#!/usr/bin/env bash
# Extra PGO protocol diagnostics from Rapfi/. Prepare s0..s5 with private net/
# configs and engine binaries as in docs/instruction/SEARCH-25-game-clock.md.
# Usage: bash tests/search25_clock.sh ROOT [freestyle|standard] [THREADS]
# THREADS defaults to 1. With 0 the script sends no THREAD_NUM, so default_thread_num decides.
# A pool has no reproducible fixed work: there, only budgets, cadence and pool size are checked.
set -euo pipefail
S=$(realpath "${1:-build/search25}")
case "${2:-freestyle}" in
    freestyle) rule=0 ;;
    standard) rule=1 ;;
    *) echo "Expected freestyle or standard" >&2; exit 2 ;;
esac
threads=${3:-1}
PYTHONPATH=scripts python3 -B - "$S" "$rule" "$threads" <<'PY'
from search25_replay import Engine, MOVE, pool_size, thread_options
import os
import sys
import pathlib
import re

root = pathlib.Path(sys.argv[1]).resolve()
rule = int(sys.argv[2])
threads = int(sys.argv[3])
position = "7,7,1\n8,6,2\n6,7,1\n7,6,2\n7,3,1\n8,8,2\nDONE"
reference = {}
for i in range(6):
    d = root / f"s{i}"
    os.chdir(d / "net")
    config = (
        pathlib.Path("config.toml")
        .read_text()
        .replace('message_mode = "ucilike"', 'message_mode = "normal"')
    )
    (d / "net" / "normal.toml").write_text(config)
    for case in (
        "turn", "nodes", "analysis", "nbest", "whitelist", "vc4", "depth", "reordered",
        "play", "play_reordered",
    ):
        e = Engine([str(d / "engine"), "--config", str(d / "net" / "normal.toml")])
        e.send("START 15")
        e.wait(lambda line: line == "OK")
        for key in (
            f"RULE {rule}",
            "PONDERING 0",
            *(f"{name} {value}" for name, value in thread_options(threads)),
            "MAX_MEMORY 134217728",
            "SHOW_DETAIL 2",
            "TIME_INCREMENT 100",
        ):
            e.send("INFO " + key)
        if case in ("reordered", "play_reordered"):
            e.send("INFO TIME_LEFT 800")
        # Keep the game clock nonbinding while testing the node cap under load.
        limit = "1000000" if case == "nodes" else "10000"
        e.send("INFO TIMEOUT_MATCH " + ("0" if case in ("turn", "analysis") else limit))
        e.send("INFO TIMEOUT_TURN " + ("0" if case == "analysis" else limit))
        if case not in ("reordered", "play_reordered"):
            e.send("INFO TIME_LEFT " + (limit if case in ("nodes", "play") else "9000"))
        if not case.startswith("play"):
            e.send("INFO MAX_NODE 15000" if case == "nodes" else "INFO MAX_DEPTH 4")
        command = {"nbest": "YXNBEST 1", "whitelist": "YXANALZ\n8,7\nDONE", "vc4": "YXVCN 4"}.get(
            case
        )
        e.send(("YXBOARD" if command else "BOARD") + "\n" + position)
        if command:
            e.send(command)
        result = []
        while True:
            _, line = e.lines.get(timeout=30)
            assert not line.startswith("ERROR"), line
            if MOVE.fullmatch(line):
                result.append(line)
                break
            if re.match(
                r"INFO (DEPTH|SELDEPTH|TOTALNODES|NODES|EVAL|BESTLINE) |MESSAGE OptiTime", line
            ):
                result.append(line)
        pool = pool_size(e, threads)
        e.send("END")
        e.proc.wait(timeout=10)
        assert len(result) > 1
        (d / (case + ".txt")).write_text("\n".join(result) + "\n")
        if case.startswith("play"):
            # Timed searches can stop on different iterations. Check the actual budget.
            opt, cap = (476, 1398)
            # SEARCH-28: a pool follows the plan only in Standard and with its own switch.
            opted_in = rule == 1 and "multi_thread_clock = true" in config
            planned = i >= 3 and (pool == 1 or opted_in)
            if planned:
                if rule == 1:
                    opt, cap = (888, 3552) if case == "play" else (188, 630)
                else:
                    opt, cap = (983, 4020) if case == "play" else (202, 630)
            assert result[0] == f"MESSAGE OptiTime {opt}ms | MaxTime {cap}ms", (i, case, result[0])
            depths = [int(line.split()[2]) for line in result if line.startswith("INFO DEPTH ")]
            assert depths[:2] == ([2, 2] if planned and i >= 4 else [2, 3]), (i, case, depths)
        elif pool == 1:
            assert reference.setdefault(case, result) == result, (i, case, result, reference[case])
        print(i, case, result[0], result[-1], f"threads={pool}")
PY

# Warm up once, then replay one identical board at the low-balance boundaries.
# Capture results rather than asserting a wall-time-dependent completion.
R=$PWD
for i in 0 2 3 5; do
    d=$S/s$i
    (cd "$d/net" && PYTHONPATH="$R/scripts" python3 -B - "$d/engine" "$rule" "$threads" <<'PY'
from search25_replay import Engine, MOVE, completed, pool_size, thread_options
import sys
import time
import json

e = Engine([sys.argv[1]])
e.send("START 15")
e.wait(lambda l: l == "OK")
threads = int(sys.argv[3])
for cmd in (
    f"RULE {sys.argv[2]}",
    *(f"{name} {value}" for name, value in thread_options(threads)),
    "PONDERING 0",
    "SHOW_DETAIL 2",
    "MAX_MEMORY 134217728",
    "TIMEOUT_MATCH 10000",
    "TIMEOUT_TURN 10000",
    "MAX_NODE 0",
):
    e.send("INFO " + cmd)
board = "BOARD\n7,7,1\n8,6,2\n6,7,1\n7,6,2\n7,3,1\n8,8,2\nDONE"
for inc, bank in [(0, 1000), (0, 210), (0, 216), (0, 217), (100, 210), (100, 31), (100, 30)]:
    e.send(f"INFO TIME_INCREMENT {inc}")
    start = time.monotonic()
    e.send(f"INFO TIME_LEFT {bank}")
    e.send(board)
    lines = []
    while True:
        end, line = e.lines.get(timeout=20)
        if MOVE.fullmatch(line):
            break
        assert not line.startswith("ERROR"), line
        lines.append(line)
    result = dict(completed(lines), threads=pool_size(e, threads))
    print(inc, bank, round(1000 * (end - start), 2), line, json.dumps(result))
e.send("END")
e.proc.wait(timeout=10)
PY
    ) > "$d/low.log"
done
