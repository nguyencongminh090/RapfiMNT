"""PERF-11 position identity and paired worker metrics. Run from Rapfi/."""

import hashlib
import json
import re
import sys
from pathlib import Path
from statistics import median
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from perf10.analysis import paired

RULES = ("freestyle", "standard", "renju")
SHA = ("d553fe4590afdf53779bb742e5735d5409cdb5f0f43e5f0c11b44a0b4311841c",
       "887c334ab866392bc5e715e853fbd41fc3ba6d3f4aac07c2465f6ebc0a94fc60",
       "292a90beba05d95ba5c11fa1345981e7db8ae8ec76a7c0ba8ed08fb14b068570")


class Position(NamedTuple):
    id: str
    rule: int
    size: int
    depth: int
    moves: str


def load_positions(books):
    result = []
    ids = set()
    for rule, book in enumerate(books):
        if rule >= len(RULES) or len(book) < 48:
            raise ValueError("unexpected book count or size")
        for entry in book[:48]:
            name = entry.get("id")
            if (not isinstance(name, str) or not re.fullmatch(r"\S+", name) or name in ids
                    or entry["rule"] != RULES[rule]):
                raise ValueError(f"invalid opening {name}")
            ids.add(name)
            moves = entry["moves"]
            if (not moves or len(set(map(tuple, moves))) != len(moves)
                    or any(not (0 <= x < 15 and 0 <= y < 15) for x, y in moves)):
                raise ValueError(f"bad coordinates in {name}")
            # parsePositionString decodes a1 as (0, 0). There is no Y flip.
            string = "".join(f"{chr(97 + x)}{y + 1}" for x, y in moves)
            result.append(Position(name, rule, 15, 16, string))
    if len(result) != 144:
        raise ValueError("incomplete books")
    return result


def suites():
    books = []
    for name, digest in zip(RULES, SHA, strict=True):
        data = Path(f"build/openings/stc_{name}.json").read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f"changed {name} book")
        books.append(json.loads(data))
    src = Path("command/benchmark.cpp").read_text()
    entries = re.findall(r'\{(FREESTYLE|STANDARD|RENJU), (\d+), 19, "(\w+)"\}', src)
    if len(entries) != 10:
        raise ValueError("changed BENCH")
    bench = [Position(str(i), RULES.index(rule.lower()), int(size), 19, moves)
             for i, (rule, size, moves) in enumerate(entries, 1)]
    return {"bench": bench, "book": load_positions(books)}


def read_run(text, positions, work=False, *, signatures=None, raw_kind=None):
    lines = [line.split()[1:] for line in text.splitlines() if line.startswith("P11 ")]
    rows = []
    for fields, pos in zip(lines, positions, strict=True):
        name, rule, size, depth, moves, nodes, value, x, y, kind, *rest = fields
        if Position(name, int(rule), int(size), int(depth), moves) != pos:
            raise ValueError(f"expected {pos}, got {fields[:5]}")
        row = dict(pos._asdict(), nodes=int(nodes), value=int(value), x=int(x), y=int(y))
        if row["nodes"] <= 0 or not (0 <= row["x"] < pos.size and 0 <= row["y"] < pos.size):
            raise ValueError(f"invalid search result at {name}")
        if raw_kind is not None:
            if kind != raw_kind:
                raise ValueError(f"expected {raw_kind} at {name}")
            row["payload"] = rest
        elif work and kind == "work":
            moves, values, hits, lengths = rest
            histogram = tuple(map(int, lengths.split(",")))
            if (len(histogram) != 65 or min(histogram) < 0 or sum(histogram) != int(moves) * 9
                    or not 0 <= int(hits) <= int(values) * 9):
                raise ValueError(f"invalid counters at {name}")
            row["work"] = (int(moves), int(values), int(hits), *histogram)
        elif not work and kind == "core":
            keys = ("tid", "start", "stop", "cycles", "instructions", "misses", "branches")
            row.update(zip(keys, map(int, rest), strict=True))
            if row["stop"] <= row["start"] or min(row["cycles"], row["instructions"]) <= 0:
                raise ValueError(f"empty worker interval at {name}")
        else:
            raise ValueError(f"wrong run type at {name}")
        rows.append(row)
    nodes = sum(r["nodes"] for r in rows)
    hashes = re.findall(r"Hash: (\w+)", text)
    if not rows or re.findall(r"Nodes: (\d+)", text) != [str(nodes)] or len(hashes) != 1:
        raise ValueError("missing or inconsistent totals")
    if signatures is None:
        signatures = {10: (3640842, "d0c6a886"), 144: (7822290, "aab4b3de")}
    if len(rows) in signatures and (nodes, hashes[0]) != signatures[len(rows)]:
        raise ValueError("unexpected network signature")
    return rows


def compare_positions(base, new):
    for a, b in zip(base, new, strict=True):
        for key in (*Position._fields, "nodes", "value", "x", "y", "work"):
            if key == "work" and (key not in a or key not in b):
                continue  # The timed runs do not count work.
            if a[key] != b[key]:
                raise ValueError(f"{a['id']} {key}: {a[key]} vs {b[key]}")


def summarize_positions(base, new):
    """Ratio of medians over runs. Give each position equal weight only in median_position."""
    for a, b in zip(base, new, strict=True):
        compare_positions(base[0], a)
        compare_positions(a, b)

    def rates(runs, key, omit=None):
        return [sum(r[key] for r in run if r["id"] != omit)
                / sum(r["nodes"] for r in run if r["id"] != omit) for run in runs]

    result = {k: paired(rates(base, k), rates(new, k)) for k in ("cycles", "instructions", "misses")}
    changes, differences = {}, {}
    for i, row in enumerate(base[0]):
        trials = [(a[i]["cycles"], b[i]["cycles"]) for a, b in zip(base, new)]
        changes[row["id"]] = median(100 * (b / a - 1) for a, b in trials)
        differences[row["id"]] = median(b - a for a, b in trials)
    result["median_position"] = median(changes.values())
    result["positions"] = changes
    largest = max(differences, key=lambda k: abs(differences[k]))
    result["largest"] = largest
    if len(changes) > 1:
        result["without"] = paired(rates(base, "cycles", largest), rates(new, "cycles", largest))
    return result


if __name__ == "__main__":
    for pos in suites()["book"]:
        print(pos.id, pos.rule, pos.moves)
