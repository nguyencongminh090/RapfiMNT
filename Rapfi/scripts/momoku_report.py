#!/usr/bin/env python3
"""TEST-03 and TEST-04 reports for scripts/momoku_match.sh.

match <match-dir> [network files...]
                    W/D/L from Rapfi's side without excluded pairs, time per move and the
                    paired statistics. A game clock adds first turns, balances and time losses,
                    and checks that both engines said they loaded the named network files.
nps <work-dir> [threads...]
                    Speed of both engines on the same 8 Standard openings, 1000 ms, 128 MiB TT,
                    for each thread count (default 1).
                    Run it on an idle machine. The engines may count nodes differently.
"""

import json
import re
import statistics
import sys
import time
from collections import Counter
from pathlib import Path

from piskvork import MOVE, Rapfi

ROOT = Path(__file__).resolve().parent.parent


def check_networks(games, names):
    """Both engines must have reported every network. Returns the number of games checked."""
    checked = 0
    for game in games:
        if len(game["turns"]) < 2:
            continue  # Rapfi loads in its first search, which one side may not have reached.
        for color, lines in game["networks"].items():
            for name in names:
                if not any(name in line for line in lines):
                    engine = "rapfi" if color == game["candidate"] else "momoku"
                    raise ValueError(f"pair {game['pair']}: {engine} did not load {name}")
        checked += 1
    return checked


def spent(turns):
    times = [turn["us"] / 1000 for turn in turns]
    return f"mean {statistics.mean(times):.0f} ms, max {max(times):.0f} ms"


def match(out, networks=()):
    plan = json.loads((out / "plan.json").read_bytes())
    book = {o["id"]: o for o in json.loads((out / "book.json").read_bytes())}
    game_clock = "clock_ms" in plan
    turns = {"rapfi": [], "momoku": []}
    first_turns = {"rapfi": [], "momoku": []}
    results = Counter()
    with (out / "games.jsonl").open() as stream:
        games = [json.loads(line) for line in stream]
    excluded = {g["pair"] for g in games if "failure" in g or "forfeit" in g}
    for game in games:
        first = len(book[game["opening_id"]]["moves"])
        for ply, turn in enumerate(game["turns"], first):
            color = ("black", "white")[ply % 2]
            name = "rapfi" if color == game["candidate"] else "momoku"
            turns[name].append(turn)
            if ply < first + 2:
                first_turns[name].append(turn)
        if game["pair"] in excluded:
            continue
        winner = game["winner"]
        results["D" if winner is None else "W" if winner == game["candidate"] else "L"] += 1
    report = json.loads((out / "report.json").read_bytes())
    print(f"Rapfi W/D/L: {results['W']}/{results['D']}/{results['L']}")
    if excluded:
        print(f"{len(excluded)} excluded pairs in games.jsonl: {sorted(excluded)}")
    for name, made in turns.items():
        if not made:
            print(f"{name}: no moves")
            continue
        limit = "" if game_clock else f", limit {plan['turn_ms']} ms"
        print(f"{name}: {len(made)} moves, {spent(made)}{limit}")
        if game_clock:
            print(f"{name}: first turn {spent(first_turns[name])}")
            print(f"{name}: lowest balance sent {min(t['sent_ms'] for t in made)} ms, "
                  f"lowest after a move {min(t['after_us'] for t in made) / 1000:.0f} ms")
    if game_clock:
        clock = report["clock"]
        print(f"clock {plan['clock_ms'] / 1000:g}+{plan['inc_ms'] / 1000:g} s, "
              f"grace {plan['grace_ms']} ms, time losses {clock['time_losses']}")
        print(f"clock result with time losses, not a strength result: {clock['result']}")
        print(f"excluded pairs {report['excluded']}, late pairs {report['late_pairs']}")
        if networks:
            checked = check_networks(games, networks)
            print(f"{' and '.join(networks)} loaded by both engines in {checked} of {len(games)} games")
    stats = report["stats"]
    print(f"Elo {stats['elo']:+.1f} +/- {stats['elo_err95']:.1f}, pentanomial "
          f"{stats['pentanomial']}, valid {report['valid']}, failures {report['failures']}")


def speed(name, lines):
    """Nodes per millisecond (= kN/s) from the last search line."""
    for line in reversed(lines):
        if name == "momoku" and (found := re.search(r" n/ms (\d+) ", line)):
            return float(found[1])
        if name == "rapfi" and (found := re.search(r"Speed ([0-9.]+)([KM]?) ", line)):
            return float(found[1]) * {"": 0.001, "K": 1, "M": 1000}[found[2]]
    raise ValueError(f"no speed line from {name}")


def nps(work, thread_counts):
    book = json.loads((ROOT / "build/openings/ltc_standard.json").read_bytes())[:8]
    config = ROOT / "build/yixin-net/config.toml"
    # MAX_MEMORY is Rapfi's table size but Momoku's whole budget, from which it takes the
    # per-thread state first. Its wrapper's --hash 128 caps the table at the same 128 MiB.
    engines = {"rapfi": (work / "rapfi", 128), "momoku": (work / "momoku.sh", 512)}
    found = {(name, t): [] for t in thread_counts for name in engines}
    for index, opening in enumerate(book):
        for threads in thread_counts:
            # Alternate the order so neither engine always runs on the warmer machine.
            for name in sorted(engines, reverse=index % 2 == 0):
                binary, memory_mib = engines[name]
                with Rapfi(binary, config, "standard") as engine:
                    for info in (f"THREAD_NUM {threads}", f"MAX_MEMORY {memory_mib << 20}",
                                 "TIMEOUT_MATCH 0", "TIMEOUT_TURN 1000", "SHOW_DETAIL 1"):
                        engine.send(f"INFO {info}")
                    engine.send_board(opening["moves"])
                    found[name, threads].append(speed(name, engine.read_reply(MOVE.fullmatch)))
                time.sleep(3)
    for (name, threads), values in sorted(found.items()):
        print(f"{name} {threads}T: median {statistics.median(values):.0f} kN/s, "
              f"range {min(values):.0f}-{max(values):.0f}, {len(values)} positions")


if __name__ == "__main__":
    path = Path(sys.argv[2]).resolve()
    if sys.argv[1] == "match":
        match(path, sys.argv[3:])
    elif sys.argv[1] == "nps":
        nps(path, [int(n) for n in sys.argv[3:]] or [1])
    else:
        sys.exit(__doc__)
