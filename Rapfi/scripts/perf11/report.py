"""Reconcile diagnostics, raw logs, process counters and worker windows."""

import argparse
import csv
import json
import re
from pathlib import Path
from statistics import median

from positions import RULES, compare_positions, paired, read_run, suites, summarize_positions
from worker_samples import profile
from engine_bench import mask


def read_process(name, trials):
    signatures = {"classical": "13847260 / faff749a", "mix": "3640842 / d0c6a886"}
    for side in ("base", "new"):
        if len(trials[side]) != 5:
            raise ValueError(f"incomplete {name} pairs")
        if any(r.get("sig") != signatures.get(name) for r in trials[side]):
            raise ValueError(f"unexpected {name} signature")
    return {k: paired([r[k] for r in trials["base"]], [r[k] for r in trials["new"]])
            for k in ("cycles:u", "instructions:u", "branch-misses:u")}


def compare_mcts(logs):
    signatures = set()
    for log in logs:
        if not re.search(r"(?m)^\d+,\d+$", log):
            raise ValueError("missing MCTS move")
        signatures.add(mask(log.splitlines()))
    if len(signatures) != 1:
        raise ValueError("MCTS output differs across timed trials")


def position_rows(work, base, new):
    """One row per position. Columns baseN and newN are worker cycles for pair N."""
    for i, ref in enumerate(work):
        row = {k: ref[k] for k in ("id", "rule", "size", "depth", "moves", "nodes", "value", "x", "y")}
        row["rule"] = RULES[row["rule"]]
        row["updates"], row["values"], row["hits"] = ref["work"][:3]
        changes = []
        for p, (a, b) in enumerate(zip(base, new, strict=True), 1):
            row[f"base{p}"], row[f"new{p}"] = a[i]["cycles"], b[i]["cycles"]
            changes.append(100 * (b[i]["cycles"] / a[i]["cycles"] - 1))
        for side, runs in (("base", base), ("new", new)):
            for event in ("instructions", "misses"):
                row[f"{side}_{event}"] = median(r[i][event] for r in runs)
        row["paired_pct"] = round(median(changes), 4)
        yield row


def run_rows(variant, suite, base, new, rule=None):
    """Keep process counters separate from worker totals for each paired run."""
    events = {"cycles": "cycles:u", "instructions": "instructions:u", "misses": "branch-misses:u"}
    for p, (a, b) in enumerate(zip(base, new, strict=True), 1):
        nodes = sum(r["nodes"] for r in a) if rule else None
        row = dict(variant=variant, suite=suite, rule=rule, pair=p, nodes=nodes)
        for side, trial in (("base", a), ("new", b)):
            for key, event in events.items():
                row[f"{side}_{key}"] = sum(r[key] for r in trial) if rule else int(trial[event])
        yield row


def counts(folder, variant):
    result = {}
    for suite, positions in suites().items():
        def work(label):
            text = (folder / f"{label}.{suite}.counts").read_text()
            return read_run(text, positions, work=True)
        result[suite] = work("base")
        compare_positions(result[suite], work(variant))
        print(variant, suite, len(positions), "roots and counts match")
    return result


def report(folder, variant, work):
    bench = folder / "bench"
    raw = bench / "raw"
    process = json.loads((bench / f"{variant}.json").read_text())
    stats = {}
    runs, positions_out, mcts = [], [], []
    for name in ("mix", "mcts1t", "classical"):
        stats[name] = read_process(name, process[name])
        runs.extend(run_rows(variant, name, process[name]["base"], process[name]["new"]))
        for side in ("base", "new"):
            for i in range(5):
                tag = raw / f"{variant}-{name}-{i}-{side}"
                events = [s.split(",") for s in tag.with_suffix(".perf").read_text().splitlines()
                          if ",," in s]
                if len(events) != 3 or any(float(e[4]) != 100 for e in events):
                    raise ValueError(f"missing or multiplexed perf events in {tag}")
                if name == "mcts1t":
                    mcts.append(tag.with_suffix(".log").read_text())

    compare_mcts(mcts)
    result = {"process": stats}
    for suite, positions in suites().items():
        def trials(side):
            runs = []
            for p in range(5):
                label = "base" if side == "base" else variant
                path = (raw / f"{variant}-mix-{p}-{side}.log" if suite == "bench" else
                        folder / f"{variant}.book.{p}.{label}.log")
                rows = read_run(path.read_text(), positions)
                compare_positions(work[suite], rows)
                runs.append(rows)
            return runs

        a, b = trials("base"), trials("new")
        totals = summarize_positions(a, b)
        runs.extend(run_rows(variant, suite, a, b, "all"))
        for rule, name in enumerate(RULES):
            def subset(trials):
                return [[r for r in run if r["rule"] == rule] for run in trials]
            group_a, group_b = subset(a), subset(b)
            totals[name] = summarize_positions(group_a, group_b)
            runs.extend(run_rows(variant, suite, group_a, group_b, name))
        for section in [totals, *(totals[name] for name in RULES)]:
            print(variant, suite, len(section["positions"]), section["cycles"],
                  "median position", section["median_position"])
        if suite == "bench":
            moves, values, *_ = map(sum, zip(*(r["work"] for r in work[suite])))
            nodes = sum(r["nodes"] for r in work[suite])
            for label, side in (("base", "base"), (variant, "new")):
                sample = profile(folder, label, work[suite])
                scale = totals["cycles"][side] * nodes / sample["samples"]
                totals[side] = dict(samples=sample, per_move=scale * sample["move"] / moves,
                                    per_value=scale * (sample["value"] + sample["star"]) / values)
        result[suite] = totals
        positions_out.extend(dict(variant=variant, suite=suite, **row)
                             for row in position_rows(work[suite], a, b))
    (folder / f"{variant}.report.json").write_text(json.dumps(result, indent=2) + "\n")
    return runs, positions_out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--counts", action="store_true")
    parser.add_argument("variants", nargs="+")
    args = parser.parse_args()
    tables = {"runs": [], "positions": []}
    for label in args.variants:
        records = counts(args.folder, label)
        if not args.counts:
            runs, rows = report(args.folder, label, records)
            tables["runs"].extend(runs)
            tables["positions"].extend(rows)
    if not args.counts:
        for table, rows in tables.items():
            with (args.folder / f"{table}.csv").open("w", newline="") as f:
                writer = csv.DictWriter(f, fieldnames=list(rows[0]), lineterminator="\n")
                writer.writeheader()
                writer.writerows(rows)
