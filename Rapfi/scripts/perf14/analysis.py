"""PERF-14. Read shim logs, perf stat and perf script output. Keep pairs and windows intact."""

import re
from bisect import bisect_right
from collections import Counter
from math import sqrt
from statistics import mean, median, stdev, variance

COUNTERS = ("cycles", "instructions", "branches", "misses")
STAT = {"cycles:u": "cycles", "instructions:u": "instructions",
        "branches:u": "branches", "branch-misses:u": "misses"}


def parse_stat(text):
    """perf stat -x, output of the whole process. A partly counted event rejects the run."""
    got = {}
    for line in text.splitlines():
        f = line.split(",")
        if len(f) < 5 or f[2] not in STAT:
            continue
        if not f[0].isdigit() or float(f[4]) != 100:
            raise ValueError(f"{f[2]} not fully counted: {line}")
        got[STAT[f[2]]] = int(f[0])
    if len(got) != len(STAT):
        raise ValueError(f"missing events, got {sorted(got)}")
    return got


def parse_log(text):
    """Shim log. reads maps a TID to its event values since the group was opened."""
    head, cache, *lines = text.splitlines()
    m = re.fullmatch(r"pid (\d+) base ([0-9a-f]+) events (\d+) lost (\d+)", head)
    c = re.fullmatch(r"cache (on|off) requests (\d+) refused (\d+)", cache)
    if not m or not c or int(m[4]):
        raise ValueError(f"bad shim log: {head} / {cache}")
    log = {"pid": int(m[1]), "requests": int(c[2]), "refused": int(c[3]), "calls": []}
    for line in lines:
        kind, *f = line.split()
        if kind == "call":
            ns, tid = map(int, f[:2])
            log["calls"].append(dict(ns=ns, tid=tid, ret=int(f[2], 16), outer=int(f[3], 16), reads={}))
        elif kind == "read":
            tid, enabled, running, *values = map(int, f)
            if enabled != running or len(values) != int(m[3]):
                raise ValueError(f"multiplexed group: {line}")
            log["calls"][-1]["reads"][tid] = values
        else:
            raise ValueError(f"unknown record: {line}")
    return log


def windows(calls, main, benchmark, printed_ms):
    """The ten searches lie between the last twenty clock calls made by Command::benchmark.

    Calls of the evaluator constructor on the same thread have another caller. The engine prints
    the sum of truncated milliseconds, so the windows have to reproduce that number exactly."""
    own = [c for c in calls if c["tid"] == main and benchmark[0] <= c["outer"] < benchmark[1]][-20:]
    starts, stops = own[::2], own[1::2]
    if len(own) != 20 or len({c["outer"] for c in starts}) != 1 or len({c["outer"] for c in stops}) != 1:
        raise ValueError("benchmark clock calls do not pair up")
    if sum(b["ns"] // 10**6 - a["ns"] // 10**6 for a, b in zip(starts, stops)) != printed_ms:
        raise ValueError("windows disagree with the printed search time")
    return [
        dict(start=a["ns"], stop=b["ns"],
             counters={t: [y - x for x, y in zip(a["reads"][t], v)]
                       for t, v in b["reads"].items() if t in a["reads"]})
        for a, b in zip(starts, stops)
    ]


def ratio(a, b, scale=1):
    return scale * a / b if b else None


def summarize(runs, base, new, keys=COUNTERS):
    """Pair two arms by round, whatever their order in time. Changes are new minus base."""
    rounds = {}
    for r in runs:
        rounds.setdefault(r["round"], {})[r["arm"]] = r
    pairs, rejected = [], []
    for n, arms in sorted(rounds.items()):
        if base not in arms and new not in arms:
            continue
        pair = (arms.get(base), arms.get(new))
        if any(r is None or r.get(k) is None for r in pair for k in keys):
            rejected.append(n)
        else:
            pairs.append(pair)
    out = {"pairs": len(pairs), "rejected": rejected, "rates": {}}
    if not pairs:
        return out
    for k in keys:
        a, b = [p[0][k] for p in pairs], [p[1][k] for p in pairs]
        deltas = [y - x for x, y in zip(a, b)]
        change = [ratio(100 * d, x) for d, x in zip(deltas, a)]
        known = None not in change
        out[k] = dict(
            base=median(a), new=median(b), delta=median(b) - median(a),
            pct=ratio(100 * (median(b) - median(a)), median(a)),
            low=min(change) if known else None, high=max(change) if known else None,
            lowDelta=min(deltas), highDelta=max(deltas),
            shown=min(deltas) > 0 or max(deltas) < 0,
        )
    for arm, side in ((base, 0), (new, 1)):
        out["rates"][arm] = {}
        for name, over, scale in (("missesPerKiloInstruction", "instructions", 1000),
                                  ("missesPerBranch", "branches", 1)):
            if "misses" in keys and over in keys:
                rates = [ratio(p[side]["misses"], p[side][over], scale) for p in pairs]
                out["rates"][arm][name] = None if None in rates else median(rates)
    return out


def attribute(samples, worker, spans):
    """Count worker samples (tid, ns, site) inside the windows. Unknown sites stay in the total."""
    starts = [w["start"] for w in spans]
    out = dict(sites=Counter(), inside=0, unattributed=0, outside=0, otherThreads=0)
    for tid, ns, site in samples:
        if tid != worker:
            out["otherThreads"] += 1
            continue
        i = bisect_right(starts, ns) - 1
        if i < 0 or ns >= spans[i]["stop"]:
            out["outside"] += 1
            continue
        out["inside"] += 1
        if site is None:
            out["unattributed"] += 1
        else:
            out["sites"][site] += 1
    return out


def map_site(address, segments):
    """Integrated address -> experiment address. segments holds (first address, shift) in order."""
    return address - segments[bisect_right([s[0] for s in segments], address) - 1][1]


def spread(rows, key):
    """Standard deviation between layouts against the one between runs. Every layout ran once per round.

    Two-way table without interaction: what a round adds to all layouts is drift and belongs to neither."""
    table = {(r["layout"], r["round"]): r[key] for r in rows}
    layouts, rounds = list(dict.fromkeys(r["layout"] for r in rows)), sorted({r["round"] for r in rows})
    if len(table) != len(layouts) * len(rounds) or len(rows) != len(table):
        raise ValueError("a layout is missing in a round")
    by_layout = {x: [table[x, n] for n in rounds] for x in layouts}
    center = mean(table.values())
    drift = {n: mean(table[x, n] for x in layouts) - center for n in rounds}
    residual = sum((v - mean(by_layout[x]) - drift[n]) ** 2 for (x, n), v in table.items())
    noise = residual / ((len(layouts) - 1) * (len(rounds) - 1))
    layer = len(rounds) * sum((mean(v) - center) ** 2 for v in by_layout.values()) / (len(layouts) - 1)
    medians = {x: median(v) for x, v in by_layout.items()}
    return dict(medians=medians, range=max(medians.values()) - min(medians.values()), within=sqrt(noise),
                between=sqrt(max(0, layer - noise) / len(rounds)), f=ratio(layer, noise))


def average_effect(rows, key):
    """Cache on minus off: median of the rounds in each layout, then the mean over the layouts.

    The error treats the layouts as a sample, so a layout that favours one state adds to it."""
    table = {(r["layout"], r["round"], r["cache"]): r[key] for r in rows}
    each = {}
    for layout, n, cache in table:
        if cache == "on":
            each.setdefault(layout, []).append(table[layout, n, "on"] - table[layout, n, "off"])
    layouts = {x: median(v) for x, v in each.items()}
    return dict(mean=mean(layouts.values()), layouts=layouts, error=stdev(layouts.values()) / sqrt(len(layouts)))


def contrast(base, new):
    """Difference of two group means. The error comes from the passes, which vary more than sampling alone."""
    if min(len(base), len(new)) < 2:
        raise ValueError("one pass shows no spread")
    return mean(new) - mean(base), sqrt(variance(base) / len(base) + variance(new) / len(new))
