"""Read PERF-10 BENCH output. Keep whole runs intact when normalizing and pairing."""

import re
from bisect import bisect_right
from collections import Counter
from statistics import median

# ID, rule, size and depth are fixed by command/benchmark.cpp, x and y are zero-based.
ROOT = ["id", "rule", "size", "depth", "nodes", "rootValue", "x", "y"]
SIGNATURES = {
    "A": {"classical": "17621937 / 8c1f72e5", "mix": "4587838 / 4447fd06"},
    "B": {"classical": "13847260 / faff749a", "mix": "3640842 / d0c6a886"},
}
SIGNATURES["C"] = SIGNATURES["B"]
CORE = ["cycles", "instructions", "misses", "branches"]
CACHE = ["cycles", "l1", "l2", "l3"]


def parse(text, signature, reference=None):
    nodes = re.findall(r"Nodes: (\d+)", text)
    hashes = re.findall(r"Hash: (\w+)", text)
    if len(nodes) != 1 or len(hashes) != 1 or f"{nodes[0]} / {hashes[0]}" != signature:
        raise ValueError(f"expected {signature}, got {nodes} / {hashes}")
    rows = []
    for line in text.splitlines():
        if not line.startswith("P10 "):
            continue
        _, *parts = line.split()
        row = dict(zip(ROOT, map(int, parts[:8]), strict=True))
        kind, data = parts[8], parts[9:]
        if kind == "work":
            for item in data:
                key, val = item.split("=")
                row[key] = int(val)
            if row["main"] + row["attack"] + row["defence"] != row["nodes"]:
                raise ValueError(f"node mismatch at {row['id']}")
        elif kind in ("cache", "core"):
            events = CACHE if kind == "cache" else CORE
            keys = ["tid", "start", "stop", *events, *("caller." + e for e in events), "empty"]
            row.update(zip(keys, map(int, data), strict=True))
            if row["stop"] <= row["start"] or not row["cycles"]:
                raise ValueError("empty search interval")
        else:
            raise ValueError(f"unknown record {kind}")
        rows.append(row)

    if len(rows) != 10 or sum(r["nodes"] for r in rows) != int(nodes[0]):
        raise ValueError("incomplete suite")
    for i, row in enumerate(rows, 1):
        rule = 0 if i <= 4 else 1 if i <= 7 else 2
        if [row[k] for k in ROOT[:4]] != [i, rule, 20 if i in (3, 4) else 15, 19]:
            raise ValueError(f"unexpected position {i}")
        if reference and any(row[k] != reference[i - 1][k] for k in ROOT):
            raise ValueError(f"root mismatch at {i}")
    return rows


def summarize(rows, key):
    """Events per thousand nodes, never a mean of position rates."""
    if not rows or any(row.get(key) is None for row in rows):
        return None
    return 1000 * sum(row[key] for row in rows) / sum(row["nodes"] for row in rows)


def paired(base, new):
    """Pair by trial number even when the second binary ran first."""
    changes = [100 * (b / a - 1) for a, b in zip(base, new, strict=True)]
    a, b = median(base), median(new)
    return {
        "base": a,
        "new": b,
        "pct": 100 * (b / a - 1),
        "low": min(changes),
        "high": max(changes),
        "shown": min(changes) > 0 or max(changes) < 0,
    }


# One leaf per sample. No parent frames, shared SIMD helpers, memcpy or inferred inline work.
LEAVES = {
    "moves": ("void Board::move<",),
    "undos": ("void Board::undo<",),
    "probes": ("Search::HashTable::probe(",),
    "stores": ("Search::HashTable::store(",),
    "value": ("Evaluation::mix9svq::Accumulator::evaluateValue(", "Evaluation::mix9svq::starBlock("),
    "policy": ("Evaluation::mix9svq::Accumulator::evaluatePolicy(",),
    "applied": ("void Evaluation::mix9svq::Accumulator::move<",),
    "main.lists": (
        "Search::MovePicker::generateClassicalMain(",
        "Search::MovePicker::generateEvaluatorMain(",
    ),
    "sorts": ("Search::radixSortByScore(", "Search::insertionBranchByScore("),
    "history": ("Search::AB::HistoryTracker::", "Search::MainHistory::"),
    "picker": ("Search::MovePicker::", "void Search::MovePicker::"),
}


def classify(symbol):
    return next((k for k, prefixes in LEAVES.items() if symbol.startswith(prefixes)), "other")


def samples(rows, lines):
    """Input from perf script --ns -F tid,time,ip,sym, clockid mono."""
    starts = [r["start"] for r in rows]
    counts = [Counter() for _ in rows]
    for line in lines:
        if not line.strip() or line.startswith("#"):
            continue
        tid, time, _, *symbol = line.split(maxsplit=3)
        t = int(time.rstrip(":").replace(".", ""))
        i = bisect_right(starts, t) - 1
        if i >= 0 and t < rows[i]["stop"] and int(tid) == rows[i]["tid"]:
            counts[i][classify(symbol[0] if symbol else "")] += 1
    if not all(counts):
        raise ValueError("no worker samples inside a search window")
    return counts


def split(rate_a, rate_b, cost_a, cost_b):
    """Exact symmetric decomposition of a difference of products (costs per node)."""
    if not rate_a or not rate_b:
        return None
    unit_a, unit_b = cost_a / rate_a, cost_b / rate_b
    return ((rate_b - rate_a) * (unit_a + unit_b) / 2, (unit_b - unit_a) * (rate_a + rate_b) / 2)
