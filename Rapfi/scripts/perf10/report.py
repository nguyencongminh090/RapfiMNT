#!/usr/bin/env python3
"""Validate PERF-10 and write the comparison tables to the run directory."""

import csv
import json
import re
import subprocess
import sys
from collections import Counter
from math import sqrt
from pathlib import Path
from statistics import median

from analysis import (
    CACHE,
    CORE,
    ROOT,
    SIGNATURES,
    paired,
    parse,
    samples,
    split,
    summarize,
)

STAGES = ["main", "four", "five", "fourThree", "qvcf"]
UNSUPPORTED_A = ["counter", "veto", "replyWrites", "followWrites"]
# A leaf must correspond to a countable operation on both sides to enter the split.
# ThinLTO leaves radically different numbers of out-of-line TT probes. Retain their
# observed shares, but assigning all logical probes to those symbols would imply a
# spurious near-zero probe cost in C.
UNITS = ["moves", "undos", "stores", "value", "policy", "applied", "main.lists", "sorts"]


def validate(r):
    if not r["ttCut"] <= r["hits"] <= r["probes"] or r["moves"] != r["undos"]:
        raise ValueError("TT or make/unmake imbalance")
    for stage in STAGES:
        if r.get(stage + ".picks", 0) > r.get(stage + ".examined", 0):
            raise ValueError("pick without examination")
        if r.get(stage + ".sorts", 0) > r.get(stage + ".lists", 0):
            raise ValueError("repeated sort")
    if "historyReads" in r:
        if r["historyReads"] != sum(r[k + ".scored"] for k in ("main", "four", "fourThree")):
            raise ValueError("history candidate mismatch")
        if r["five.picks"] + r["five.tt"] != r["mainBlock"] + r["attackBlock"]:
            raise ValueError("forced picker mismatch")


def total(rows, process, ms):
    n = sum(r["nodes"] for r in rows)
    result = {k: summarize(rows, k) / 1000 for k in CORE}
    result["worker"] = result.pop("cycles")
    result["window"] = result["worker"] + summarize(rows, "caller.cycles") / 1000
    result["ms"] = ms
    result["workerG"] = result["worker"] * n / 1e9
    result["windowG"] = result["window"] * n / 1e9
    result["process"] = process["cycles:u"] / n
    result["outside"] = result["process"] - result["worker"]
    result.update({k: v / 1e9 for k, v in process.items() if k.endswith(":u")})
    return result


def compare(a, b, field="cycles"):
    """Position mix and within-position changes per node, summed over matched positions."""
    na = sum(r["nodes"] for r in a)
    nb = sum(r["nodes"] for r in b)
    parts = []
    for x, y in zip(a, b, strict=True):
        mix, within = split(x["nodes"] / na, y["nodes"] / nb, x[field] / na, y[field] / nb)
        parts.append(
            {
                "mix": mix,
                "within": within,
                "total": mix + within,
                "difference": y[field] - x[field],
            }
        )
    return parts


def profile(rows, counts):
    """Fixed-period coverage check against the independent per-thread cycle counter."""
    all_counts = Counter()
    for count in counts:
        all_counts.update(count)
    n = sum(all_counts.values())
    coverage = n * 300007 / sum(r["cycles"] for r in rows)
    if abs(coverage - 1) > 0.01:
        raise ValueError(f"bad sample coverage {coverage:.4f}")
    return {
        "samples": n,
        "coverage": coverage,
        "shares": {k: v / n for k, v in all_counts.items()},
        "cache": {k: summarize(rows, k) / 1000 for k in CACHE},
    }


def attribute(a, b):
    """Use pooled leaf shares and matched pair medians. Exclude groups lacking a denominator."""
    residual = b["worker"] - a["worker"]
    result = {}
    for k in UNITS:
        if k not in a["rates"] or k not in b["rates"]:
            continue
        x, y = a["rates"][k], b["rates"][k]
        ca = a["worker"] * a["shares"].get(k, 0)
        cb = b["worker"] * b["shares"].get(k, 0)
        if not ca or not cb or not x or not y:
            continue
        rate, unit = split(x, y, ca, cb)
        # Conditional, approximate 95% half width, not a confidence interval on run-to-run noise.
        var = sum(
            s["worker"] ** 2 * s["shares"][k] * (1 - s["shares"][k]) / s["samples"] for s in (a, b)
        )
        result[k] = {
            "base": ca,
            "new": cb,
            "per_a": ca / x,
            "per_b": cb / y,
            "rate": rate,
            "unit": unit,
            "delta": cb - ca,
            "noise": 1.96 * sqrt(var),
        }
        residual -= cb - ca
    result["residual"] = residual
    return result


def _work(d, b, w):
    rows = parse((d / f"{b}-{w}.work").read_text(), SIGNATURES[b][w])
    for r in rows:
        validate(r)
        if w == "classical" and any(r[k] for k in ("value", "policy", "cells", "black", "white")):
            raise ValueError("network work in classical control")
        r["applied"] = r["black"] + r["white"]
        r["sorts"] = sum(r[k + ".sorts"] for k in STAGES)
        r["scored"] = sum(r[k + ".scored"] for k in STAGES)
        # One logical read of each continuation row per history-scored candidate on B and C.
        r["replyReads"] = r["followReads"] = r["historyReads"]
        if b == "A":
            for k in (*UNSUPPORTED_A, "replyReads", "followReads"):
                r[k] = None
    return rows


def _profiles(d, b, w, work):
    passes = []
    rows = []
    pooled = Counter()
    for i in (1, 2):
        tag = d / f"{b}-{w}-{i}"
        run = parse(tag.with_suffix(".cache").read_text(), SIGNATURES[b][w], work)
        cmd = ["perf", "script", "--ns", "-i", tag.with_suffix(".data"), "-F", "tid,time,ip,sym"]
        with subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True) as perf:
            obs = samples(run, perf.stdout)
        if perf.returncode:
            raise ValueError(f"perf script failed for {tag}")
        pooled.update(sum(obs, Counter()))
        passes.append(profile(run, obs))
        rows.append(run)
    rates = {}
    for k in UNITS:
        # Include worker work outside node scopes when scaling the worker's leaf samples.
        fields = {"applied": ["black", "white"], "sorts": [s + ".sorts" for s in STAGES]}
        rates[k] = (
            sum(
                summarize(work, field) + summarize(work, "outside." + field)
                for field in fields.get(k, [k])
            )
            / 1000
        )
    n = sum(pooled.values())
    return {
        "passes": passes,
        "samples": n,
        "rates": rates,
        "shares": {k: v / n for k, v in pooled.items()},
    }, rows


def _trials(d, p, w, b, work):
    raw = d / "bench/raw"
    side = "base" if b == p[0] else "new"
    runs = json.loads((d / f"bench/{p}.json").read_text())[w][side]
    if len(runs) < 5:
        raise ValueError("need at least five pairs")
    trials = []
    for i, run in enumerate(runs):
        tag = raw / f"{p}-{w}-{i}-{side}"
        text = tag.with_suffix(".log").read_text()
        if run["sig"] != SIGNATURES[b][w]:
            raise ValueError(f"bad signature at {tag}")
        rows = parse(text, run["sig"], work)
        stat = [line.split(",") for line in tag.with_suffix(".perf").read_text().splitlines()]
        events = [f for f in stat if len(f) > 4 and f[2].endswith(":u")]
        if len(events) != 3 or any(float(f[4]) != 100 for f in events):
            raise ValueError(f"unavailable or multiplexed process counters at {tag}")
        ms = int(re.findall(r"Total Time \(ms\): (\d+)", text)[-1])
        trials.append((total(rows, run, ms), rows))
    midpoint = sorted(trials, key=lambda t: t[0]["worker"])[len(trials) // 2][1]
    return [t[0] for t in trials], midpoint, [t[1] for t in trials]


def _report(d, w, positions):
    work = {b: _work(d, b, w) for b in "ABC"}
    parse((d / f"C-{w}.work").read_text(), SIGNATURES["C"][w], work["B"])
    # Decompose work frequencies as well as cycles. These need no sample attribution.
    results = {
        "workChanges": {
            key: compare(work["A"], work["B"], key)
            for key in ("value", "applied", "cells", "policy", "ttCut", "main.lists")
        }
    }
    profiles = {}
    cache = {}
    for b, rows in work.items():
        profiles[b], cache[b] = _profiles(d, b, w, rows)
        results[b] = {
            "per1000": {k: summarize(rows, k) for k in rows[0] if k not in ROOT},
            "profile": profiles[b],
        }
    for pair in ("AB", "BC", "AC"):
        a, b = pair
        ta, ma, runs_a = _trials(d, pair, w, a, work[a])
        tb, mb, runs_b = _trials(d, pair, w, b, work[b])
        metrics = {k: paired([t[k] for t in ta], [t[k] for t in tb]) for k in ta[0]}
        shifts = [compare(x, y) for x, y in zip(runs_a, runs_b, strict=True)]
        results[pair] = {
            "positionEffectsByPair": [
                {k: sum(r[k] for r in shift) for k in ("mix", "within")} for shift in shifts
            ],
            # Descriptive leave-one-out check. No position is dropped from the main comparison.
            "omitPosition": {
                i: paired(
                    [summarize([r for r in run if r["id"] != i], "cycles") / 1000 for run in runs_a],
                    [summarize([r for r in run if r["id"] != i], "cycles") / 1000 for run in runs_b],
                )
                for i in range(1, 11)
            },
            "metrics": metrics,
            "positions": compare(ma, mb),
            "groups": attribute(
                dict(profiles[a], worker=metrics["worker"]["base"]),
                dict(profiles[b], worker=metrics["worker"]["new"]),
            ),
        }
        for name, mid in ((a, ma), (b, mb)):
            for i, row in enumerate(work[name]):
                counts = {k: v for k, v in row.items() if not k.startswith(("outside.", "setup."))}
                events = {k: mid[i][k] for k in CORE + ["caller.cycles"]}
                events["interval_ns"] = mid[i]["stop"] - mid[i]["start"]
                misses = {k: median(run[i][k] for run in cache[name]) for k in CACHE[1:]}
                positions.append(dict(workload=w, build=name, pair=pair, **counts, **events, **misses))
    return results


if __name__ == "__main__":
    root = Path(sys.argv[1])
    table = []
    report = {w: _report(root, w, table) for w in ("classical", "mix")}
    (root / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    with (root / "positions.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=table[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(table)
    print("Verified all work and timing records. Wrote report.json and positions.csv.")
