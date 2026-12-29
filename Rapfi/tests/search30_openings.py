"""Replay the first eight clock60 openings with and without opening_clock.

Run from Rapfi with PYTHONPATH=scripts. Each search starts with a fresh engine
and bank. Compare budgets exactly. Elapsed times and depths are observations.
"""

import argparse
import csv
import os
import re
import sys
import time
from pathlib import Path
from tempfile import TemporaryDirectory

from search25_replay import MOVE, Engine, completed, pool_size

# In match order, one board per color pair, before either engine has moved.
OPENINGS = {
    "0207": [[8, 9], [4, 6], [3, 10], [4, 10], [6, 7]],
    "0412": [[9, 10], [7, 11], [8, 11], [10, 10], [7, 14], [10, 13], [9, 11]],
    "0050": [[8, 4], [12, 5], [7, 0], [8, 5], [7, 5], [9, 5]],
    "0482": [[12, 11], [8, 9], [12, 12], [14, 8], [10, 7], [9, 11], [12, 7], [8, 12]],
    "0428": [
        [2, 8],
        [3, 13],
        [5, 13],
        [0, 11],
        [2, 13],
        [5, 9],
        [4, 8],
        [1, 12],
        [0, 13],
    ],
    "0730": [[6, 0], [3, 2], [3, 4]],
    "0964": [[6, 5], [5, 5], [9, 2], [7, 3], [8, 3], [5, 6], [6, 2]],
    "0725": [
        [11, 13],
        [13, 8],
        [14, 8],
        [10, 11],
        [12, 8],
        [14, 10],
        [12, 13],
        [11, 7],
    ],
}


def search(engine, config, moves):
    client = Engine([str(engine), "--config", str(config)])
    try:
        client.send("START 15")
        client.wait(lambda line: line == "OK")
        for option in (
            "RULE 1",
            "THREAD_NUM 1",
            "PONDERING 0",
            "MAX_MEMORY 134217728",
            "SHOW_DETAIL 2",
            "TIMEOUT_MATCH 60000",
            "TIMEOUT_TURN 60000",
            "TIME_INCREMENT 0",
            "TIME_LEFT 60000",
        ):
            client.send("INFO " + option)
        board = [
            f"{x},{y},{1 + (len(moves) - i) % 2}" for i, (x, y) in enumerate(moves)
        ]
        start = time.monotonic()
        client.send("\n".join(["BOARD", *board, "DONE"]))
        lines = []
        while True:
            end, line = client.lines.get(timeout=15)
            if line.startswith("ERROR"):
                raise RuntimeError(line)
            if MOVE.fullmatch(line):
                break
            lines.append(line)
        pool_size(client, 1)
        budget = next(s for s in lines if s.startswith("MESSAGE OptiTime"))
        soft, hard = map(int, re.findall(r"(\d+)ms", budget))
        info = completed(lines)
        return (
            soft,
            hard,
            round((end - start) * 1000),
            info["depth"],
            info["totalnodes"],
            line,
        )
    finally:
        client.send("END")
        client.proc.wait(timeout=10)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("net", type=Path)
    args = parser.parse_args()
    engine = args.engine.resolve()
    net = args.net.resolve()
    os.chdir(net)
    text = (
        (net / "config.toml")
        .read_text()
        .replace('message_mode = "ucilike"', 'message_mode = "normal"')
    )
    text = text.replace(
        'coord_conversion_mode = "flipY_X"', 'coord_conversion_mode = "none"'
    )
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(("id", "enabled", "soft", "hard", "ms", "depth", "nodes", "move"))
    with TemporaryDirectory() as temp:
        config = Path(temp) / "config.toml"
        for i, (name, moves) in enumerate(OPENINGS.items()):
            results = {}
            for enabled in (i % 2, 1 - i % 2):
                flag = "true" if enabled else "false"
                config.write_text(
                    text.replace(
                        "[search.timectl]", f"[search.timectl]\nopening_clock = {flag}"
                    )
                )
                results[enabled] = search(engine, config, moves)
                writer.writerow((name, enabled, *results[enabled]))
                sys.stdout.flush()
            soft, hard = results[0][:2]
            expected = soft * (2000 + 15 * (40 - len(moves))) // 2000
            assert results[1][:2] == (expected, hard), results


if __name__ == "__main__":
    main()
