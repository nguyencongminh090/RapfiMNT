"""Measure the sole AB worker over a fixed series of BOARD requests, excluding model load."""

import argparse
import hashlib
import json
import subprocess
import time
from pathlib import Path

from piskvork import Rapfi
from search26 import roots


def trial(engine, config, boards, depth):
    with Rapfi(engine, config, "standard") as e:
        for command in (
            "YXSHOWINFO",
            "INFO SHOW_DETAIL 2",
            "INFO THREAD_NUM 1",
            "INFO MAX_MEMORY 134217728",
            "INFO MAX_NODE 10000000",
            "INFO MAX_DEPTH 4",
        ):
            e.send(command)
        e.search(boards[0])
        e.send(f"INFO MAX_DEPTH {depth}")
        e.synchronize(30)
        (tid,) = [
            d.name
            for d in Path(f"/proc/{e.proc.pid}/task").iterdir()
            if int(d.name) != e.proc.pid
        ]
        # The shell synchronizes start/end. Only the engine worker TID is counted.
        cmd = [
            "perf",
            "stat",
            "-x,",
            "-e",
            "{cycles:u,instructions:u,branch-misses:u}",
            "-t",
            tid,
            "--",
            "sh",
            "-c",
            "echo ready; read done",
        ]
        with subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        ) as counter:
            if counter.stdout.readline().strip() != "ready":
                raise RuntimeError(counter.stderr.read())
            rows = []
            start = time.monotonic_ns()
            for board in boards:
                move, lines = e.search(board)
                info = dict(l.split(" ", 2)[1:] for l in lines if l.startswith("INFO "))
                assert (
                    int(info["DEPTH"]) == depth and int(info["TOTALNODES"]) < 10000000
                )
                rows.append(
                    (move, int(info["TOTALNODES"]), info["EVAL"], info["BESTLINE"])
                )
            elapsed = time.monotonic_ns() - start
            _, events = counter.communicate("done\n", timeout=30)
            assert counter.returncode == 0
        counts = {}
        for line in events.splitlines():
            if not line:
                continue
            value, _, name, _, pct, *_ = line.split(",")
            assert float(pct) == 100
            counts[name] = int(value)
        assert len(counts) == 3
    return dict(
        wall_ns=elapsed,
        nodes=sum(row[1] for row in rows),
        digest=hashlib.sha256(json.dumps(rows).encode()).hexdigest(),
        **counts,
    )


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    for key in ("match", "engine", "off", "on"):
        ap.add_argument(key, type=Path)
    ap.add_argument("--baseline", type=Path, help="separate engine for the off arm")
    ap.add_argument(
        "--three", type=Path, help="also run a depth-3 binary with the on config"
    )
    ap.add_argument("--depth", type=int, default=16)
    ap.add_argument("--pairs", type=int, default=5)
    args = ap.parse_args()
    boards = [m for _, m in roots(args.match) if len(m) in (5, 24)]
    seen = {}
    for pair in range(args.pairs):
        arms = [
            ("off", args.baseline or args.engine, args.off),
            ("on", args.engine, args.on),
        ]
        if args.three:
            arms.append(("three", args.three, args.on))
        for arm, exe, config in arms[:: (-1) ** pair]:
            row = trial(exe, config, boards, args.depth)
            assert row["wall_ns"] > 0
            assert seen.setdefault(arm, row["digest"]) == row["digest"]
            print(json.dumps(dict(pair=pair + 1, arm=arm, **row)), flush=True)
