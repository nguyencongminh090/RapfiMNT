"""Show whether a machine can play N clocked games at once without slowing each search (TUNE-03).

With a fixed time per move, pairs per minute and turn times look normal on an overloaded machine.
Only the nodes per second of each search show the loss.
"""

import argparse
import json
import os
import statistics
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Barrier

from piskvork import RULES, Rapfi


def read_nodes(lines):
    totals = [int(line.split()[-1]) for line in lines if "TOTALNODES" in line]
    if not totals:
        raise ValueError("no TOTALNODES in the engine output")
    return totals[-1]


def concurrency_table(samples):
    """samples maps the number of simultaneous searches to the nodes per second of each one."""
    single = statistics.median(samples[min(samples)])
    return [
        {
            "searches": n,
            "median_nps": round(statistics.median(nps)),
            "nps_vs_single_pct": round(100 * statistics.median(nps) / single, 1),
            "slowest_vs_single_pct": round(100 * min(nps) / single, 1),
        }
        for n, nps in sorted(samples.items())
    ]


def measure(args, openings, count):
    """Every process searches the same positions, all starting each search together."""
    start = Barrier(count)

    def work(_):
        nodes = elapsed = 0
        try:
            with Rapfi(args.engine, args.config, args.rule) as engine:
                for command in (
                    "YXSHOWINFO",
                    "INFO SHOW_DETAIL 2",
                    "INFO THREAD_NUM 1",
                    f"INFO MAX_MEMORY {args.memory_mb << 20}",
                    "INFO TIMEOUT_MATCH 0",
                    f"INFO TIMEOUT_TURN {args.turn_ms}",
                ):
                    engine.send(command)
                engine.search(openings[0], 60)  # Loads the weights.
                for moves in openings:
                    start.wait(120)
                    begin = time.monotonic()
                    _, lines = engine.search(moves, 60)
                    elapsed += time.monotonic() - begin
                    nodes += read_nodes(lines)
        except BaseException:
            start.abort()
            raise
        return nodes / elapsed

    with ThreadPoolExecutor(count) as pool:
        return list(pool.map(work, range(count)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--config", required=True, type=Path)
    parser.add_argument("--book", required=True, type=Path)
    parser.add_argument("--rule", required=True, choices=RULES)
    parser.add_argument("--searches", default="1,16,32,64", help="simultaneous searches to test")
    parser.add_argument("--turn-ms", type=int, default=1030, help="includes the 30 ms reserve")
    parser.add_argument("--memory-mb", type=int, default=128)
    parser.add_argument("--positions", type=int, default=4)
    args = parser.parse_args()
    book = json.loads(args.book.read_bytes())
    openings = [o["moves"] for o in book[: args.positions]]
    counts = sorted(int(n) for n in args.searches.split(","))
    print(f"cpus allowed {len(os.sched_getaffinity(0))}, load {os.getloadavg()[0]:.1f}", flush=True)
    for row in concurrency_table({n: measure(args, openings, n) for n in counts}):
        print(json.dumps(row))


if __name__ == "__main__":
    main()
