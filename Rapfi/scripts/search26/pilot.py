"""Audit a replay-validated Standard pilot. Compare each pair at its first differing ply."""

import argparse
import json
from collections import Counter, defaultdict
from pathlib import Path

from search26 import fives, replay

if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    for key in ("match", "engine", "off", "on"):
        ap.add_argument(key, type=Path)
    ap.add_argument(
        "--baseline", type=Path, help="separate release for the control arm"
    )
    ap.add_argument(
        "--losses",
        action="store_true",
        help="also replay each loser's last unforced decision",
    )
    args = ap.parse_args()
    report = json.loads((args.match / "report.json").read_text())
    assert report["rule"] == "standard" and report["valid"]
    counts = Counter()
    pairs = defaultdict(list)
    for line in (args.match / "games.jsonl").read_text().splitlines():
        game = json.loads(line)
        moves = game["moves"]
        pairs[game["pair"]].append(moves)
        last_free = None
        stones = {}
        for ply, move in enumerate(moves):
            side = ply % 2
            if ply >= len(moves) - len(game["turns"]):
                arm = "on" if ("black", "white")[side] == game["candidate"] else "off"
                own = fives(stones, side, True)
                other = fives(stones, 1 - side, True)
                if own or len(other) == 1:
                    key = arm + (" win" if own else " block")
                    counts[key] += 1
                    counts[key + " skipped"] += tuple(move) not in (own or other)
                if not own and not other and ("black", "white")[side] != game["winner"]:
                    last_free = ply
            stones[tuple(move)] = side
        if args.losses and game["winner"]:
            loser = "off" if game["candidate"] == game["winner"] else "on"
            tag = ("loss", game["pair"], game["candidate"], loser)
            if last_free is None:
                print(*tag, "no unforced move")
                continue
            prefix = moves[:last_free]
            off = replay(args.baseline or args.engine, args.off, prefix, 1)
            on = replay(args.engine, args.on, prefix, 1)
            print(
                *tag, last_free, moves[last_free], off["reply"], on["reply"], off == on
            )
    print(dict(counts), flush=True)
    for pair, (a, b) in pairs.items():
        ply = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), None)
        if ply is None:
            print(pair, "identical")
            continue
        off = replay(args.baseline or args.engine, args.off, a[:ply], 1)
        on = replay(args.engine, args.on, a[:ply], 1)
        print(
            pair, ply, a[ply], b[ply], off["reply"], on["reply"], off == on, flush=True
        )
