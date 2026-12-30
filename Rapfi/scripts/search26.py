"""SEARCH-26 fixed-work replay. Input is the validated momoku100 match, see the measurement note."""

import argparse
import json
import os
import re
from pathlib import Path

from piskvork import Rapfi
from search25_replay import fives


def roots(match):
    seen = set()
    for line in (match / "games.jsonl").read_text().splitlines():
        game = json.loads(line)
        pair, moves = game["pair"], game["moves"]
        if pair > 6:
            continue
        positions = []
        if pair not in seen:
            seen.add(pair)
            positions.extend([5, 24])
            stones = {tuple(p): i % 2 for i, p in enumerate(moves)}
            for ply in reversed(range(25, len(moves))):
                del stones[tuple(moves[ply])]
                if len(fives(stones, 1 - ply % 2, True)) == 1 and not fives(
                    stones, ply % 2, True
                ):
                    positions.append(ply)
                    break
        if len(moves) == 225:
            positions.append(180)
        for ply in positions:
            yield f"{pair}-{game['candidate']}-{ply}", moves[:ply]


def replay(engine, config, moves, threads):
    with Rapfi(engine, config, "standard") as e:
        for command in (
            "YXSHOWINFO",
            "INFO SHOW_DETAIL 2",
            f"INFO THREAD_NUM {threads}",
            "INFO MAX_MEMORY 134217728",
            "INFO MAX_NODE 30000",
        ):
            e.send(command)
        reply, lines = e.search(moves)
    assert list(reply) not in moves and all(0 <= x < 15 for x in reply)
    # Completed iterations and final score. The last interrupted iteration has no full PV.
    trace = [
        l[5:]
        for l in lines
        if l.startswith(("INFO TOTALNODES ", "INFO EVAL ", "INFO BESTLINE "))
    ]
    final = [
        re.sub(r" \| Time .*", "", l.split(" | ", 1)[1])
        for l in lines
        if l.startswith("MESSAGE Speed ")
    ]
    return {"reply": reply, "final": final, "iterations": trace}


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    for key in ("match", "engine", "config", "out"):
        ap.add_argument(key, type=Path)
    ap.add_argument(
        "--development", action="store_true", help="only the three SEARCH-29 checks"
    )
    ap.add_argument("--observe", action="store_true")
    ap.add_argument("--threads", type=int, default=1)
    args = ap.parse_args()
    if args.observe and args.threads != 1:
        ap.error("the observer requires exactly one thread")
    args.out.mkdir()
    positions = roots(args.match)
    if args.development:
        positions = (
            (
                name,
                [
                    [ord(x) - ord("a"), int(y) - 1]
                    for x, y in re.findall(r"([a-o])(\d+)", name)
                ],
            )
            for name in ("b3k10g2", "o8o7a8", "o8a8o7")
        )
    for name, moves in positions:
        if args.observe:
            os.environ["SEARCH26_TRACE"] = str((args.out / (name + ".trace")).resolve())
        row = replay(args.engine, args.config, moves, args.threads)
        print(json.dumps(dict(name=name, **row)), flush=True)
