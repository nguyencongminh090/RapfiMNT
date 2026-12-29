#!/usr/bin/env python3
"""PERF-14 tables from the sessions of collect.py.

  scripts/perf14/report.py counts SESSION.jsonl     arms, paired changes and the 2 x 2 split
  scripts/perf14/report.py cost SESSION.jsonl...    cycles per miss from recovery, resteer and slots
  scripts/perf14/report.py layouts SESSION.jsonl    spread between layouts and between runs of one
  scripts/perf14/report.py csv OUT.csv SESSION...   one line per run
"""

import csv
import json
import sys
from pathlib import Path
from statistics import median

from analysis import COUNTERS, average_effect, ratio, spread, summarize
from collect import WORK, hot_loop

SCOPES = {"process": "process", "worker": "workerWindow", "caller": "callerWindow", "move bench": "moveBench"}
PAIRS = [
    ("lrg_on_", "fin_on_", "build gap, cache on"),
    ("lrg_off", "fin_off", "build gap, cache off"),
    ("lrg_off", "lrg_on_", "cache effect in large"),
    ("fin_off", "fin_on_", "cache effect in final"),
    ("fin_off", "fin_cap", "refused allocation vs MAX_MEMORY"),
    ("ref_on_", "ref_cap", "TT resize control"),
    ("ref_on_", "lrg_off", "other PERF-13 code, large"),
    ("ref_on_", "fin_off", "other PERF-13 code, final"),
    ("ref_on_", "lrg_on_", "PERF-13 comparison, large"),
    ("ref_on_", "fin_on_", "PERF-13 comparison, final"),
]


def load(path):
    return [json.loads(line) for line in Path(path).read_text().splitlines()]


def scope(rows, key):
    return [{"round": r["round"], "arm": r["arm"], **r[key]} for r in rows]


def span(values, unit=1e6, digits=2):
    return f"{median(values) / unit:.{digits}f} [{min(values) / unit:.{digits}f}, {max(values) / unit:.{digits}f}]"


def change(s, unit=1e6, digits=2):
    note = "" if s["shown"] else " (not shown)"
    return (f"{s['delta'] / unit:+.{digits}f} [{s['lowDelta'] / unit:+.{digits}f}, {s['highDelta'] / unit:+.{digits}f}]"
            f"  {s['pct']:+.2f}% [{s['low']:+.2f}, {s['high']:+.2f}]{note}")


def counts(rows):
    arms = list(dict.fromkeys(r["arm"] for r in rows))
    for title, key in SCOPES.items():
        print(f"\n## {title}: median [min, max] over {max(r['round'] for r in rows)} rounds")
        for arm in arms:
            runs = [r[key] for r in rows if r["arm"] == arm]
            print(f"  {arm}  Gcycles {span([r['cycles'] for r in runs], 1e9, 3)}  Ginstr"
                  f" {median(r['instructions'] for r in runs) / 1e9:.4f}  Gbranches"
                  f" {median(r['branches'] for r in runs) / 1e9:.5f}  Mmisses {span([r['misses'] for r in runs])}"
                  f"  /kI {median(1000 * r['misses'] / r['instructions'] for r in runs):.4f}"
                  f"  /branch {median(ratio(100 * r['misses'], r['branches']) for r in runs):.4f}%")
    present = set(arms)
    for title in ("process", "worker"):
        print(f"\n## {title}: paired changes, new minus base. Mmisses, Mcycles, Minstructions, Mbranches")
        for base, new, what in PAIRS:
            if {base, new} <= present:
                s = summarize(scope(rows, SCOPES[title]), base, new)
                print(f"  {what} ({new} - {base}, n={s['pairs']}, rejected {s['rejected']})")
                for k in ("misses", "cycles", "instructions", "branches"):
                    print(f"      {k:12s} {change(s[k])}")
    if {"lrg_on_", "lrg_off", "fin_on_", "fin_off"} <= present:
        interaction(rows)
    print("\nsibling busy", span([r["siblingBusy"] for r in rows], 1), " load1",
          span([r["load1"] for r in rows], 1), " search ms", span([r["searchMs"] for r in rows], 1, 0))


def interaction(rows):
    """(final - large) with the cache on minus the same gap with it off, per round, on the worker."""
    table = {(r["round"], r["arm"]): r["workerWindow"] for r in rows}
    rounds = sorted({r["round"] for r in rows})
    for k in ("misses", "cycles"):
        def gap(n, state):
            return table[n, "fin" + state][k] - table[n, "lrg" + state][k]
        on, off = [gap(n, "_on_") for n in rounds], [gap(n, "_off") for n in rounds]
        print(f"\n  worker {k}: gap on {span(on)} M, gap off {span(off)} M, on - off"
              f" {span([x - y for x, y in zip(on, off)])} M")


def cost(paths):
    """Cycles per miss on the worker. Width is slots / cycles.

    All three events also contain machine clears. The average of an arm is therefore an upper estimate.
    Clears differ between the builds, so the marginal figure is not the price of a miss."""
    rows = [r for p in paths for r in load(p)]
    for arm in dict.fromkeys(r["arm"] for r in rows):
        runs = [r["workerWindow"] for r in rows if r["arm"] == arm]
        width = median(r["slots"] / r["cycles"] for r in runs)
        front = [(r["recovery"] + r["resteer"]) / r["misses"] for r in runs]
        wasted = [(r["issued"] - r["retired"]) / width / r["misses"] for r in runs]
        print(f"  {arm} n={len(runs)}  Mmisses {span([r['misses'] for r in runs])}  clears/miss"
              f" {median(r['clears'] / r['misses'] for r in runs):.4f}  width {width:.4f}  recovery+resteer"
              f" cycles/miss {span(front, 1)}  wrong-path issue cycles/miss {span(wasted, 1)}")
    table = {(r["session"], r["round"], r["arm"]): r["workerWindow"] for r in rows}
    for state in ("_on_", "_off"):
        pairs = [(table[s, n, "lrg" + state], v) for (s, n, arm), v in table.items()
                 if arm == "fin" + state and (s, n, "lrg" + state) in table]
        if not pairs:
            continue
        def delta(f):
            return [f(b) - f(a) for a, b in pairs]
        misses = delta(lambda r: r["misses"])
        front = delta(lambda r: r["recovery"] + r["resteer"])
        wasted = delta(lambda r: (r["issued"] - r["retired"]) * r["cycles"] / r["slots"])
        total = [x + y for x, y in zip(front, wasted)]
        cycles = delta(lambda r: r["cycles"])
        print(f"\n  final - large, cache {state.strip('_')}, n={len(pairs)} pairs, M per run:"
              f" misses {span(misses)}, recovery+resteer {span(front)}, wrong-path issue {span(wasted)},"
              f" cycles {span(cycles)}")
        print("    marginal cycles/miss, ratio of medians:"
              f" recovery+resteer {median(front) / median(misses):.2f}"
              f" [{min(f / m for f, m in zip(front, misses)):.2f}, {max(f / m for f, m in zip(front, misses)):.2f}],"
              f" with wrong-path issue {median(total) / median(misses):.2f}"
              f" [{min(t / m for t, m in zip(total, misses)):.2f}, {max(t / m for t, m in zip(total, misses)):.2f}]"
              f", raw cycles {median(cycles) / median(misses):.1f}"
              f" [{min(c / m for c, m in zip(cycles, misses)):.1f}, {max(c / m for c, m in zip(cycles, misses)):.1f}]")


def layouts(rows):
    """The same code at several addresses. Worker windows, one run per layout, state and round."""
    flat = [dict(round=r["round"], layout=r["binary"], arm=r["binary"], cache=r["cache"], **r["workerWindow"])
            for r in rows]
    names = list(dict.fromkeys(r["layout"] for r in flat))
    states = {c: [r for r in flat if r["cache"] == c] for c in ("on", "off")}
    keys = [k for k in ("misses", "cycles", "clears") if all(k in r for r in flat)]  # clears: cost runs only
    print(f"worker window, median [min, max] of {max(r['round'] for r in flat)} rounds, cache on | off")
    for name in names:
        head = hot_loop(WORK / "bin" / name)[0]
        cells = []
        for key in keys:
            unit, digits = (1e9, 3) if key == "cycles" else (1e6, 2)
            cells.append(f"{key} " + " | ".join(
                span([r[key] for r in runs if r["layout"] == name], unit, digits) for runs in states.values()))
        print(f"  {name} loop head {head:#x}, offset {head % 64:2} of 64  " + "  ".join(cells))
    for key in keys:
        for state, runs in states.items():
            s = spread(runs, key)
            print(f"\n  {key}, cache {state}: medians span {s['range'] / 1e6:.2f} M, SD between layouts"
                  f" {s['between'] / 1e6:.2f} M, between runs {s['within'] / 1e6:.2f} M, F {s['f']:.1f}", end="")
        e = average_effect(flat, key)
        print(f"\n  {key}, cache on - off averaged over {len(names)} layouts: {e['mean'] / 1e6:+.2f} +- {e['error'] / 1e6:.2f} M,"
              " by layout " + ", ".join(f"{k} {v / 1e6:+.2f}" for k, v in e["layouts"].items()))
    print()
    for base, new in (("large", "final"), ("large", "pad03"), ("final", "pad04"), ("pad03", "pad04")):
        for state, runs in states.items():
            if {base, new} <= set(names):
                s = summarize(runs, base, new, ("misses", "cycles"))
                print(f"  {new} - {base}, cache {state}: Mmisses {change(s['misses'])}; Mcycles {change(s['cycles'])}")


def write_csv(out, paths):
    scopes = {"process": "process", "worker": "workerWindow", "caller": "callerWindow", "move": "moveBench"}
    fields = ["session", "mode", "round", "position", "arm", "binary", "cache", "capped", "signature",
              "searchMs", "requests", "refused", "began", "load1", "cpuBusy", "siblingBusy"]
    names = sorted({f"{s}.{k}" for p in paths for r in load(p) for s, key in scopes.items() for k in r.get(key, {})})
    order = [f"{s}.{k}" for s in scopes for k in (*COUNTERS, "recovery", "resteer", "clears", "issued", "retired", "slots")]
    names.sort(key=order.index)
    with open(out, "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(fields + names)
        for p in paths:
            for r in load(p):
                flat = {f"{s}.{k}": v for s, key in scopes.items() for k, v in r.get(key, {}).items()}
                w.writerow([r[k] for k in fields] + [flat.get(n, "") for n in names])


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "counts":
        counts(load(sys.argv[2]))
    elif len(sys.argv) >= 3 and sys.argv[1] == "cost":
        cost(sys.argv[2:])
    elif len(sys.argv) == 3 and sys.argv[1] == "layouts":
        layouts(load(sys.argv[2]))
    elif len(sys.argv) >= 4 and sys.argv[1] == "csv":
        write_csv(sys.argv[2], sys.argv[3:])
    else:
        sys.exit(__doc__)
