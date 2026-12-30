"""Compare completed iterations and legal replies in excluded SEARCH-27 modes."""

import argparse
from pathlib import Path

from piskvork import MOVE, Rapfi
from search26 import roots


def search_disabled_legacyPV(engine, controls, moves, mode):
    traces = []
    for config in controls:
        rule = mode if mode in ("freestyle", "renju") else "standard"
        with Rapfi(engine, config, rule) as e:
            for command in (
                "YXSHOWINFO",
                "INFO SHOW_DETAIL 2",
                "INFO THREAD_NUM 1",
                "INFO MAX_MEMORY 134217728",
                "INFO MAX_DEPTH 12",
            ):
                e.send(command)
            if mode != "analysis":
                e.send("INFO MAX_NODE 30000")
            if mode in ("whitelist", "vc2"):
                e.send_board(moves, "YXBOARD")
                e.send("YXANALZ 7,7 DONE" if mode == "whitelist" else "YXVCN 2")
                lines = e.read_reply(MOVE.fullmatch)
            else:
                _, lines = e.search(moves)
            reply = list(map(int, lines[-1].split(",")))
            assert reply not in moves and all(0 <= v < 15 for v in reply)
            traces.append(
                [
                    line
                    for line in lines
                    if line.startswith(
                        ("INFO TOTALNODES ", "INFO EVAL ", "INFO BESTLINE ")
                    )
                ]
                + [lines[-1]]
            )
    assert traces[0] == traces[1], mode
    print(mode, len(traces[0]), traces[0][-4:])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("match", "engine", "off", "on"):
        parser.add_argument(key, type=Path)
    parser.add_argument(
        "--local", action="store_true", help="both configs use local candidates"
    )
    args = parser.parse_args()
    _, moves = next(roots(args.match))
    if args.local:
        search_disabled_legacyPV(args.engine, (args.off, args.on), moves, "local")
        raise SystemExit
    for mode in ("freestyle", "renju", "analysis", "whitelist", "vc2"):
        search_disabled_legacyPV(args.engine, (args.off, args.on), moves, mode)
