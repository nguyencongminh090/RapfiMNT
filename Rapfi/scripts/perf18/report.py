"""From Rapfi/, run python3 scripts/perf18/report.py "$PERF18_DIR"."""
import csv
import re
import subprocess
import sys
from collections import Counter
from pathlib import Path

from analysis import (LEAVES, WORK, aggregate_samples, estimate_savings, process_metrics,
                      read_counts, summarize_pairs)
from perf11.positions import RULES, compare_positions, read_run, suites

if __name__ == "__main__":
    directory = Path(sys.argv[1])
    roots, profiles, pairs = [], [], []
    for suite, positions in suites().items():
        log = (directory / f"{suite}.counts").read_text()
        cache = (directory / f"{suite}.cache").read_text()
        rows = read_counts(log, cache, positions)
        memory = re.findall(r"^ab-memory workers=1 tt_kb=16384 slots=16384 entry_bytes=(\d+)$",
                            cache, re.M)
        if len(memory) != len(rows) or len(set(memory)) != 1:
            raise ValueError("unexpected TT, workers or cache")
        signature = (sum(r["nodes"] for r in rows), re.search(r"Hash: (\w+)", log)[1])
        print(suite, signature, "entry bytes", memory[0])
        roots.extend(dict(suite=suite, **row) for row in rows)
        for trial in (1, 2):
            prefix = directory / "profile" / f"{suite}.{trial}.sample"
            windows = read_run(Path(f"{prefix}.log").read_text(), positions,
                               signatures={len(rows): signature})
            compare_positions(rows, windows)
            lines = subprocess.check_output(
                ["perf", "script", "--ns", "-F", "pid,tid,time,ip,sym", "-i", f"{prefix}.data"],
                text=True).splitlines()
            outside, samples = aggregate_samples(windows, lines)
            total = outside + sum(c.total() for c in samples)
            if total != len(lines) or not all(samples):
                raise ValueError("missing samples")
            for rule, name in enumerate((*RULES, "all")):
                indices = [i for i, r in enumerate(rows) if name == "all" or r["rule"] == rule]
                counts = sum((samples[i] for i in indices), Counter())
                worker = sum(counts[k] for k in LEAVES)
                if not worker or not counts["star"]:
                    raise ValueError("missing worker or star samples")
                work = {k: sum(rows[i][k] for i in indices)
                        for k in (*WORK, "nodes", "probes", "hits")}
                fraction = ((work["group_zeros"] + work["quad_zeros"])
                            / (16 * (work["groups"] + work["quads"])))
                denominator = total if name == "all" and suite == "bench" else worker
                saving = estimate_savings(counts["star"], denominator, fraction)
                summary = dict(suite=suite, trial=trial, rule=name,
                               outside=outside if name == "all" else "", worker=worker,
                               **{k: counts[k] for k in ("caller", "other_thread", *LEAVES)},
                               **work, zero_pct=100 * fraction, denominator=denominator,
                               saving_pct=saving)
                profiles.append(summary)
                if name == "all":
                    print(summary)

        for path in sorted((directory / "pairs").glob(f"{suite}.*.log")):
            _, trial, arm, _ = path.name.split(".")
            text = path.read_text()
            if suite == "bench":
                if (re.findall(r"Nodes: (\d+)", text) != [str(signature[0])]
                        or re.findall(r"Hash: (\w+)", text) != [signature[1]]):
                    raise ValueError(f"changed BENCH: {path}")
                metrics = process_metrics(path.with_suffix(".stat").read_text())
            else:
                run = read_run(text, positions, signatures={len(rows): signature})
                compare_positions(rows, run)
                metrics = {k: sum(r[k] for r in run)
                           for k in ("cycles", "instructions", "branches", "misses")}
            pairs.append(dict(suite=suite, trial=int(trial), arm=arm, **metrics))
        for key in ("cycles", "instructions", "branches", "misses"):
            print(key, summarize_pairs([(p["trial"], p["arm"], p[key])
                                        for p in pairs if p["suite"] == suite]))

    for name, data in (("roots", roots), ("profiles", profiles), ("pairs", pairs)):
        with (directory / f"{name}.csv").open("w", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=data[0], lineterminator="\n")
            writer.writeheader()
            writer.writerows(data)
