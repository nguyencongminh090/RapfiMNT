"""SEARCH-28. Drive one engine through stops, resizes, restarts, rule changes and pondering.

Run in a private network directory with untransformed coordinates, as search25_replay.py does:
  PYTHONPATH=scripts python3 tests/search28_stress.py ENGINE --threads 8 --rounds 200 --capped
Every request must get exactly one legal reply. A last one-thread, fixed-node search must equal the
search of a fresh process. --capped expects one-pass blocks. --slow skips the deadline checks, for
sanitizer builds.
"""

import argparse
import json
import random
import time
from collections import Counter

from search25_replay import MOVE, Engine, completed

OPEN = [(7, 7), (8, 6), (6, 7), (7, 6), (7, 3), (8, 8)]
BLOCK = [(0, 0), (2, 2), (1, 0), (3, 3), (2, 0), (5, 5), (3, 0)]  # White must answer 4,0.


class Session:
    def __init__(self, args, threads):
        self.args = args
        self.engine = Engine([args.engine])
        self.requests = self.replies = 0
        self.latency = self.unscored = 0
        self.margin = float("inf")
        self.runtime = 0
        self.sync("START 15", "OK")
        if args.slow:  # ThreadSanitizer keeps a thread of its own.
            self.runtime = self.pool(1) - 1
        self.info(rule=1, max_memory=args.memory << 20, show_detail=2, pondering=0)
        self.resize(threads)

    def info(self, **options):
        for name, value in options.items():
            self.engine.send(f"INFO {name.upper()} {value}")

    def read(self):
        when, line = self.engine.lines.get(timeout=120)
        assert not line.startswith("ERROR"), line
        self.replies += bool(MOVE.fullmatch(line))
        return when, line

    def sync(self, command, prefix):
        """Send a command that starts no search, and read up to its answer."""
        self.engine.send(command)
        while not self.read()[1].startswith(prefix):
            pass
        assert self.replies == self.requests, f"extra reply before {command}"

    def pool(self, threads):
        self.info(thread_num=threads)
        self.sync("ABOUT", "name=")
        return self.engine.workers() - self.runtime

    def resize(self, threads):
        self.threads = self.pool(threads)
        assert self.threads == threads, self.threads
        self.warm()

    def warm(self):
        """Load the network of new workers or of a new rule, which no reply time should include."""
        latency = self.latency
        self.search(OPEN, 10000, delay=0)
        self.latency = latency

    def search(self, moves, bank, delay=None, cue=None, turn=None, check=True):
        """Ask for one move. Send STOP after `delay` seconds, or on the `cue`-th output line."""
        self.info(timeout_match=10000, timeout_turn=10000, time_increment=100, time_left=bank)
        own = len(moves) % 2
        rows = [f"{x},{y},{1 if i % 2 == own else 2}" for i, (x, y) in enumerate(moves)]
        self.requests += 1
        start = time.monotonic()
        self.engine.send(turn or "\n".join(["BOARD", *rows, "DONE"]))
        stopped = None
        if delay is not None:
            time.sleep(delay)
            stopped = time.monotonic()
            self.engine.send("STOP")
        lines = []
        while True:
            end, line = self.read()
            if MOVE.fullmatch(line):
                break
            lines.append(line)
            if cue and len(lines) == cue:
                stopped = time.monotonic()
                self.engine.send("STOP")
        move = tuple(map(int, line.split(",")))
        assert move not in moves and max(move) < 15, (moves, move)
        result = completed(lines)
        self.unscored += not result["passes"]
        if stopped:
            self.latency = max(self.latency, end - stopped)
        else:
            self.margin = min(self.margin, bank - 1000 * (end - start))
        if check:  # ABOUT also ends a ponder search, so a pondering caller skips it.
            self.sync("ABOUT", "name=")
        return move, result

    def fixed(self):
        """One thread and a node limit make the search reproducible."""
        self.resize(1)
        self.sync("YXHASHCLEAR", "MESSAGE Transposition table cleared.")
        self.sync("START 15", "OK")  # The warm search left nothing but the loaded network.
        self.info(max_node=15000)
        move, result = self.search(OPEN, 10000)
        self.info(max_node=0)
        return move, {k: v for k, v in result.items() if k not in ("totaltime", "speed")}

    def close(self):
        self.engine.send("END")
        code = self.engine.proc.wait(timeout=120)
        time.sleep(0.05)
        while not self.engine.lines.empty():
            self.read()
        assert self.replies == self.requests, f"{self.requests} requests, {self.replies} replies"
        assert code == 0, code


def planned(s, rng):
    s.search(OPEN, rng.choice([1500, 800, 300, 217, 216, 210, 120, 60, 31, 30]))


def stopped(s, rng):
    s.search(OPEN, 10000, delay=rng.uniform(0, 0.05))


def published(s, rng):
    s.search(OPEN, 10000, cue=rng.randint(1, 60))


def block(s, rng):
    move, result = s.search(BLOCK, rng.choice([10000, 1000, 400]))
    assert move == (4, 0), move
    assert not s.args.capped or (result["passes"], result["depth"]) == (1, "2"), result


def block_stopped(s, rng):
    move, result = s.search(BLOCK, 10000, delay=rng.uniform(0, 0.003))
    assert move == (4, 0) and (not s.args.capped or result["passes"] <= 1), (move, result)


def resized(s, rng):
    threads = s.threads
    for count in (1, 4, threads):
        s.resize(count)
        s.search(OPEN, 300)
        block(s, rng)


def restarted(s, rng):
    s.sync(rng.choice(["RESTART", "START 15"]), "OK")
    planned(s, rng)


def rule_changed(s, rng):
    for rule in (rng.choice([0, 4]), 1):
        s.info(rule=rule)
        s.warm()
        planned(s, rng)


def pondered(s, rng):
    s.info(pondering=1)
    move, _ = s.search(OPEN, 800, check=False)
    time.sleep(rng.uniform(0, 0.05))
    if rng.random() < 0.5:
        s.search(BLOCK, 800, check=False)
    else:
        reply = rng.choice([p for p in ((1, 1), (2, 2), (13, 13)) if p != move])
        s.search([*OPEN, move, reply], 800, turn="TURN {},{}".format(*reply), check=False)
    s.info(pondering=0)
    s.sync("ABOUT", "name=")


def quiet(s, rng):
    s.info(show_detail=0)
    planned(s, rng)
    s.info(show_detail=2)


def fixed_nodes(s, rng):
    s.info(max_node=20000)
    s.search(OPEN, 10000)
    s.info(max_node=0)


ACTIONS = [
    planned,
    stopped,
    published,
    block,
    block_stopped,
    resized,
    restarted,
    rule_changed,
    pondered,
    quiet,
    fixed_nodes,
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine")
    parser.add_argument("--threads", type=int, default=8)
    parser.add_argument("--rounds", type=int, default=200)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--memory", type=int, default=64, help="MiB")
    parser.add_argument("--capped", action="store_true")
    parser.add_argument("--slow", action="store_true")
    args = parser.parse_args()

    fresh = Session(args, 1)
    expected = fresh.fixed()
    fresh.close()

    rng = random.Random(args.seed)
    actions = [*ACTIONS, *(rng.choice(ACTIONS) for _ in range(args.rounds - len(ACTIONS)))]
    s = Session(args, args.threads)
    for action in actions:
        action(s, rng)
    assert s.fixed() == expected, "state left behind by the stress run"
    s.close()
    assert args.slow or s.margin > 0, s.margin
    print(
        json.dumps(
            dict(
                threads=args.threads,
                rounds=len(actions),
                actions=Counter(a.__name__ for a in actions),
                requests=s.requests,
                replies=s.replies,
                unscored=s.unscored,
                max_stop_ms=round(1000 * s.latency, 1),
                min_margin_ms=round(s.margin, 1),
                fixed=expected[1].get("totalnodes"),
            )
        )
    )


if __name__ == "__main__":
    main()
