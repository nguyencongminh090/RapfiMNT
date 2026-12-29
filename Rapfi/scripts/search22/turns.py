#!/usr/bin/env python3
"""Turn times of a paired match with a time per move, by engine.

Usage: scripts/search22/turns.py MATCH_DIR LIMIT_MS

A long grace keeps one slow turn from voiding a match, and it hides slow turns. This prints how many
turns took longer than LIMIT_MS, apart for the first turn of each engine (it also loads the networks)
and for the later ones. It counts the pairs that ran past the stop as well, and the turn of a failed game.
"""
import json
import sys
from pathlib import Path


def main(match, limit):
    times = {(engine, first): [] for engine in ("base", "candidate") for first in (True, False)}
    for name in ("games.jsonl", "late.jsonl"):
        for line in (match / name).read_text().splitlines():
            game = json.loads(line)
            turns = [turn["us"] for turn in game["turns"]]
            opening = len(game["moves"]) - len(turns)
            if game["end"] == "failure":
                turns.append(game["failure"]["elapsed_us"])
            for number, us in enumerate(turns):
                color = ("black", "white")[(opening + number) % 2]
                engine = "candidate" if color == game["candidate"] else "base"
                times[engine, number < 2].append(us / 1000)
    for (engine, first), ms in times.items():
        ms.sort()
        print(f"{engine:9} {'first' if first else 'later'} turns {len(ms):6}  median {ms[len(ms) // 2]:6.1f} ms  "
              f"99% {ms[int(len(ms) * .99)]:6.1f}  longest {', '.join(f'{x:.1f}' for x in ms[:-4:-1])}  "
              f"over {limit:g} ms: {sum(x > limit for x in ms)}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(Path(sys.argv[1]), float(sys.argv[2]))
