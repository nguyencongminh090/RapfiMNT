"""PERF-18. Exclusive cycle samples, worker diagnostics and paired noise."""

import re
import sys
from bisect import bisect_right
from collections import Counter
from pathlib import Path
from statistics import median

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from perf10.analysis import classify, paired
from perf11.positions import read_run

# Disassemble the measured build before counting the 528x64 policy projection.
# Other shared helpers, unknown IPs and code inlined into search stay unassigned.
GROUPS = {"applied": "accumulator", "value": "value", "policy": "policy",
          "picker": "selection", "main.lists": "selection", "sorts": "selection"}
LEAVES = ("accumulator", "star", "value", "policy", "policy_l2", "selection", "unassigned")
WORK = ("physical", "values", "groups", "quads", "group_zeros", "quad_zeros",
        "policies", "cells", "candidates", "cached")


def aggregate_samples(windows, lines):
    """Partition perf script --ns -F pid,tid,time,ip,sym rows using [start, stop)."""
    starts = [w["start"] for w in windows]
    for i, w in enumerate(windows):
        if w["start"] >= w["stop"] or (i and windows[i - 1]["stop"] > w["start"]):
            raise ValueError("invalid or overlapping search windows")
    counts = [Counter() for _ in windows]
    outside = 0
    for line in lines:
        if not line.strip() or line.startswith("#"):
            continue
        process, rest = line.split("/", 1)
        tid, stamp, _, *symbol = rest.split(maxsplit=3)
        seconds, nanos = stamp.rstrip(":").split(".")
        t = int(seconds) * 10**9 + int(nanos.ljust(9, "0"))
        i = bisect_right(starts, t) - 1
        if i < 0 or t >= windows[i]["stop"]:
            outside += 1
            continue
        if int(tid) != windows[i]["tid"]:
            key = "caller" if int(tid) == int(process) else "other_thread"
        else:
            name = symbol[0] if symbol else ""
            if name.startswith("Evaluation::mix9svq::starBlock("):
                key = "star"
            elif name.startswith("void Evaluation::simd::detail::Affine<528, 64, signed char,"):
                key = "policy_l2"
            else:
                key = GROUPS.get(classify(name), "unassigned")
        counts[i][key] += 1
    return outside, counts


def estimate_savings(hot, total, avoidable):
    """Optimistic percentage of cycles saved at zero overhead, or unknown."""
    if not 0 <= hot <= total or not 0 <= avoidable <= 1:
        raise ValueError("invalid sample counts or avoidable fraction")
    return 100 * hot / total * avoidable if total else None


def read_counts(text, cache, expected):
    """Join the test-only worker counters and the per-search PERF-13 cache log."""
    rows = read_run(text, expected, signatures={}, raw_kind="counts")
    stats = re.findall(r"^cache slots=16384 bytes=\d+ probes=(\d+) hits=(\d+)$", cache, re.M)
    for row, (probes, hits) in zip(rows, stats, strict=True):
        work = dict(zip(WORK, map(int, row.pop("payload")), strict=True))
        probes, hits = int(probes), int(hits)
        if (min(work.values()) < 0 or not 0 <= hits <= probes or not probes
                or work["groups"] > 9 * work["values"] or work["quads"] != 4 * work["values"]
                or work["group_zeros"] > 16 * work["groups"]
                or work["quad_zeros"] > 16 * work["quads"]
                or work["policies"] < probes - hits
                or not hits <= work["cached"] <= hits * 256
                or not probes - hits <= work["candidates"] - work["cached"] <= work["cells"]
                or work["cells"] > work["policies"] * row["size"] ** 2):
            raise ValueError(f"inconsistent diagnostic counts at {row['id']}")
        row.update(work, probes=probes, hits=hits)
    return rows


def summarize_pairs(runs, count=5):
    """Pair by trial and arm, independently of execution order."""
    values = {(i, arm): n for i, arm, n in runs}
    trials = range(1, count + 1)
    if (len(runs) != 2 * count or set(values) != {(i, side) for i in trials for side in "ab"}
            or min(values.values()) <= 0):
        raise ValueError("incomplete, duplicate or invalid pairs")
    a, b = ([values[i, side] for i in trials] for side in "ab")
    return dict(paired(a, b), median_abs=median(100 * abs(y / x - 1) for x, y in zip(a, b)))


def process_metrics(text):
    """Read a single, fully scheduled perf stat -x, event group."""
    events = {"cycles:u": "cycles", "instructions:u": "instructions",
              "branches:u": "branches", "branch-misses:u": "misses"}
    result = {}
    for line in text.splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        value, _, event, elapsed, coverage, *_ = line.split(",")
        key = events.get(event)
        if (not key or key in result or int(value) <= 0 or int(elapsed) <= 0
                or float(coverage) != 100):
            raise ValueError(f"invalid or multiplexed counter: {line}")
        result[key] = int(value)
    if len(result) != len(events):
        raise ValueError("incomplete perf group")
    return result
