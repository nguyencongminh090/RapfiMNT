#!/usr/bin/env python3
"""SEARCH-22. Renju search cost of several engine builds that carry the PERF-11 worker window.

Usage (from Rapfi/, on an idle machine):
  scripts/search22/cost.py run OUT NET_DIR ROUNDS NAME=BINARY...
  scripts/search22/cost.py report OUT NAME:NAME...

run     Searches the first 144 STC Renju openings to depth 16 with the network of NET_DIR and with the
        built-in evaluator. Every round runs all builds, in an order that rotates and reverses.
report  Compares two builds per NAME:NAME. Pairs are the two runs of one round. Prints the ratio of
        medians per search node and the range over the pairs, first for all roots, then for the roots
        where both builds search the same tree. NAME,NAME,... stands for one build at several code
        addresses (scripts/perf14/pad.py) and takes their mean in every round.
"""
import json
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from perf10.analysis import paired  # noqa: E402

ROOTS = 144
EVENTS = ("cycles", "instructions", "misses")


def busy():
    names = subprocess.run(["ps", "-eo", "comm="], capture_output=True, text=True, check=True).stdout.split()
    return sorted({n for n in names if n.startswith(("pbrain", "rapfi", "compare", "ninja", "clang", "perf"))})


def run(out, net, rounds, builds):
    out.mkdir(parents=True)
    book = json.loads(Path("build/openings/stc_renju.json").read_text())[:ROOTS]
    lines = [f"{o['id']} 2 " + "".join(f"{chr(97 + x)}{y + 1}" for x, y in o["moves"]) for o in book]
    (out / "book.txt").write_text("\n".join(lines) + "\n")
    # The same openings for `DEPTH=16 compare search`
    lines = ["2 15 " + " ".join(f"{x},{y}" for x, y in o["moves"]) for o in book]
    (out / "positions.txt").write_text("\n".join(lines) + "\n")
    (out / "builtin").mkdir()
    env = dict(os.environ, PERF11_BOOK=str((out / "book.txt").resolve()))
    names = list(builds)
    for number in range(rounds):
        order = names[number % len(names):] + names[:number % len(names)]
        for config, folder in (("net", net), ("builtin", out / "builtin")):
            for name in order if number % 2 else order[::-1]:
                if others := busy():
                    raise SystemExit(f"not idle: {others}")
                text = subprocess.run(["taskset", "-c", os.environ.get("CPU", "2"), builds[name]],
                                      input="BENCH\n", cwd=folder, env=env, capture_output=True,
                                      text=True, check=True).stdout
                (out / f"{config}.{number}.{name}").write_text(text)
        print("round", number + 1, "done", flush=True)


def read(path):
    rows = []
    for line in path.read_text().splitlines():
        if line.startswith("P11 "):
            _, root, rule, _, depth, _, nodes, value, x, y, kind, _, _, _, *counts = line.split()
            assert (rule, depth, kind) == ("2", "16", "core"), line
            row = dict(zip(EVENTS, map(int, counts)))
            rows.append(dict(row, root=root, nodes=int(nodes), result=(value, x, y)))
    assert len(rows) == ROOTS, path
    return rows


def tree(rows):
    return [(r["nodes"], r["result"]) for r in rows]


def rounds(out, config, names):
    """The roots of every round, with the counts averaged over `names`."""
    files = [sorted(out.glob(f"{config}.*.{name}"), key=lambda p: int(p.name.split(".")[1])) for name in names]
    assert files[0] and len({len(f) for f in files}) == 1
    result = []
    for paths in zip(*files):
        runs = [read(p) for p in paths]
        assert all(tree(r) == tree(runs[0]) for r in runs), "one build at several addresses, but other trees"
        result.append([dict(rows[0], **{e: sum(r[e] for r in rows) / len(rows) for e in EVENTS}) for rows in zip(*runs)])
    assert all(tree(r) == tree(result[0]) for r in result), "not repeatable"
    return result


def report(out, pairs):
    for config in ("net", "builtin"):
        for pair in pairs:
            runs = [rounds(out, config, side.split(",")) for side in pair.split(":")]
            assert len(runs[0]) == len(runs[1])
            trees = [tree(side[0]) for side in runs]
            same = [i for i in range(ROOTS) if trees[0][i] == trees[1][i]]
            nodes = [sum(n for n, _ in t) for t in trees]
            print(f"{config} {pair}: {len(runs[0])} pairs, nodes {nodes[0]} and {nodes[1]}, "
                  f"{ROOTS - len(same)} of {ROOTS} roots differ")
            for label, roots in (("all roots", range(ROOTS)), ("same trees", same)):
                for event in EVENTS:
                    rates = [[sum(r[i][event] for i in roots) / sum(r[i]["nodes"] for i in roots) for r in side]
                             for side in runs]
                    p = paired(*rates)
                    print(f"  {label:10} {event:12} per node {p['base']:9.1f} {p['new']:9.1f}  {p['pct']:+.2f}%  "
                          f"pairs {p['low']:+.2f}% to {p['high']:+.2f}%")


if __name__ == "__main__":
    mode, out, *rest = sys.argv[1:]
    if mode == "run":
        run(Path(out).resolve(), Path(rest[0]).resolve(), int(rest[1]),
            {name: str(Path(path).resolve()) for name, path in (a.split("=", 1) for a in rest[2:])})
    else:
        report(Path(out), rest)
