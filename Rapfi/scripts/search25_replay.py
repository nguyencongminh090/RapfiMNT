"""SEARCH-25 fixed-board diagnostics. Run in a private, unflipped network directory.

As in the review, replay only one side and continue after flags. This is not a referee.
Use --first15 with the Freestyle TEST-04 game log to start after the actual book.
"""

import argparse
import json
import math
import re
import runpy
import time
from pathlib import Path

review = runpy.run_path(
    str(
        Path(__file__).resolve().parents[1]
        / "docs/notes/2026-12-28-momoku-upstream-review/clock_replay.py"
    )
)
Engine, fives, MOVE = (review[k] for k in ("Engine", "fives", "MOVE"))
thread_options, pool_size = (review[k] for k in ("thread_options", "pool_size"))


def completed(lines):
    result, current = {"passes": 0}, {}
    for line in lines:
        if line == "INFO PV DONE":
            result = dict(current, passes=result["passes"] + 1)
            current = {}
        elif line.startswith("INFO "):
            _, key, value = line.split(" ", 2)
            if key != "PV":
                current[key.lower()] = value
    return result


def trace(lines):
    """Time stamps, if the engine has tests/experiments/search28-timing.patch."""
    for line in lines:
        if line.startswith("MESSAGE SEARCH28 "):
            return {"trace": json.loads(line.split(" ", 2)[2])}
    return {}


def check_blocks(control, trial):
    """Validate one-pass INFO replays against the same boards and return time share."""
    reference = {(r["game"], r["ply"]): r for r in control}
    if len(reference) != len(control) or len(control) != len(trial):
        raise ValueError("missing or duplicate replay turn")
    total = spent = 0.0
    for row in trial:
        key = row["game"], row["ply"]
        base = reference.pop(key, None)
        if base is None or base["forced"] != row["forced"]:
            raise ValueError(f"unmatched turn or block at {key}")
        if not (
            base["margin"] > 0 and row["margin"] > 0 and 0 < row["used"] < math.inf
        ):
            raise ValueError(f"invalid timing at {key}")
        total += row["used"]
        if not row["forced"]:
            continue
        if not (
            row["passes"] == 1
            and row.get("depth") == "2"
            and int(row.get("totalnodes", 0)) > 0
            and re.fullmatch(r"[+-]?(?:[0-9]+|M[0-9]+)", row.get("eval", ""))
            and row["move"] == base["move"]
            and row.get("bestline", "").split()[:1] == [row["move"]]
        ):
            raise ValueError(f"expected one scored block at {key}")
        spent += row["used"]
    if not 0 < spent < total * 0.01:
        raise ValueError(
            f"expected blocks below 1% of elapsed time, got {spent}/{total} ms"
        )
    return spent / total


def replay(
    engine, moves, side, start, rule, base, inc, threads=1, memory=None, bank=None
):
    """Yield one row per turn. Zero threads leave the pool size to the engine's config.

    Each worker reserves memory first. 64 MiB leaves no transposition table from four threads on.
    A given bank is reported on every turn, whatever the earlier turns took.
    """
    fixed = bank
    client = Engine([engine])
    try:
        client.send("START 15")
        client.wait(lambda line: line == "OK")
        for key, value in (
            ("RULE", rule),
            *thread_options(threads),
            ("PONDERING", 0),
            ("MAX_MEMORY", (memory or (64 if rule else 128)) << 20),
            ("SHOW_DETAIL", 2),
            ("TIMEOUT_MATCH", base),
            ("TIMEOUT_TURN", base),
            ("TIME_INCREMENT", inc),
        ):
            client.send(f"INFO {key} {value}")
        bank, stones = base if fixed is None else fixed, {}
        waited = None
        for ply, move in enumerate(moves):
            if ply >= start and ply % 2 == side:
                own, opp = (fives(stones, c, rule == 1) for c in (side, 1 - side))
                forced = not own and len(opp) == 1
                client.send(f"INFO TIME_LEFT {int(bank)}")
                before = time.monotonic()
                board = [
                    f"{x},{y},{1 if i % 2 == side else 2}"
                    for i, (x, y) in enumerate(moves[:ply])
                ]
                client.send("\n".join(["BOARD", *board, "DONE"]))
                lines = []
                while True:
                    end, line = client.lines.get(timeout=60)
                    if line.startswith("ERROR"):
                        raise RuntimeError(line)
                    if MOVE.fullmatch(line):
                        break
                    lines.append(line)
                if forced and tuple(map(int, line.split(","))) not in opp:
                    raise RuntimeError(f"wrong block at {ply}: {line}")
                used = (end - before) * 1000
                earlier, waited = waited, client.cpu_wait_ms()
                left = max(0, bank - used) + inc
                yield dict(
                    ply=ply,
                    forced=forced,
                    move=line,
                    bank=bank,
                    used=used,
                    left=left,
                    margin=min(base, bank) - used,
                    threads=pool_size(client, threads),
                    peak_kb=client.peak_kb(),
                    wait_ms=None if earlier is None else waited - earlier,
                    **completed(lines),
                    **trace(lines),
                )
                bank = left if fixed is None else fixed
            stones[tuple(move)] = ply % 2
    finally:
        client.send("END")
        client.proc.wait(timeout=10)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine")
    parser.add_argument("games", type=Path)
    parser.add_argument("base", type=int, help="milliseconds")
    parser.add_argument("increment", type=int, help="milliseconds")
    parser.add_argument("--pick", default="0,1,3,13")
    parser.add_argument("--first15", action="store_true")
    parser.add_argument(
        "--threads", type=int, default=1, help="0 keeps the engine's own choice"
    )
    parser.add_argument(
        "--memory",
        type=int,
        help="MiB, by default 64 for Standard and 128 for Freestyle",
    )
    parser.add_argument(
        "--bank", type=int, help="report this balance in ms on every turn"
    )
    args = parser.parse_args()
    games = [json.loads(line) for line in args.games.read_text().splitlines()]
    for index in map(int, args.pick.split(",")):
        game = games[index]
        moves, start = game["moves"], 5
        if args.first15:
            start = len(moves) - len(game["turns"])
            moves = moves[: start + 30]
        for row in replay(
            args.engine,
            moves,
            index % 2,
            start,
            int(not args.first15),
            args.base,
            args.increment,
            args.threads,
            args.memory,
            args.bank,
        ):
            print(json.dumps(dict(game=index, **row)), flush=True)
