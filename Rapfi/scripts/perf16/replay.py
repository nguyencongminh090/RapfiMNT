"""Read grouped worker counters and paired kernel measurements from collect.sh."""

import csv
import re
import sys
from collections import defaultdict
from pathlib import Path

from counts import positions, read_centers, SIGNATURES
import worker_samples
from perf10.analysis import paired

EVENTS = ("cycles", "instructions", "branches", "misses")
MODES = ("clear", "bits", "dispatch")


def read_replay(rows, rules):
    missing = {(trial, mode, i) for trial in range(1, 6) for mode in range(3)
               for i in range(1, len(rules) + 1)}
    totals = defaultdict(lambda: [0] * 5)
    for row in rows:
        trial, mode, i = key = tuple(int(row[k]) for k in ("trial", "mode", "root"))
        if key not in missing or int(row["cycles"]) <= 0:
            raise ValueError(f"invalid measurement {key}")
        missing.remove(key)
        for event in EVENTS:
            for label in (rules[i - 1], "all"):
                totals[label, mode, event][trial - 1] += int(row[event])
    if missing:
        raise ValueError("incomplete replay")
    return totals


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    # Half-open VQ offsets. Check objdump of the worker binary before using these.
    worker_samples.MOVE = [(0x533, 0x68f, "center"), (0x730, 0x885, "scatter"),
                           (0x885, 0x8dd, "tail"), (0x8ef, 0xa71, "pool")]
    with (folder / "runs.csv").open("w", newline="") as dst:
        writer = csv.writer(dst, lineterminator="\n")
        writer.writerow(["suite", "rule", "trial", "mode", *EVENTS])
        for suite, expected in positions.suites().items():
            diag = read_centers((folder / f"{suite}.counts").read_text(), expected)
            cache = re.findall(r"cache slots=16384 bytes=\d+ probes=(\d+) hits=(\d+)",
                               (folder / f"{suite}.cache").read_text())
            if len(cache) != len(diag) or not all(0 < int(h) <= int(p) for p, h in cache):
                raise ValueError("missing policy cache")
            if (folder / f"{suite}.profile").exists():
                profile = positions.read_run((folder / f"{suite}.profile").read_text(), expected,
                                             signatures=SIGNATURES)
                positions.compare_positions(diag, profile)
                samples = worker_samples.samples(profile, folder / f"{suite}.data", regions=True)
                print(suite, samples, {k: sum(r[k] for r in profile) for k in EVENTS})
            with (folder / f"{suite}.csv").open() as src:
                runs = read_replay(csv.DictReader(src), [positions.RULES[r["rule"]] for r in diag])
            for rule in ("all", *positions.RULES):
                for trial in range(5):
                    for mode in ([0, 1, 2] if trial % 2 == 0 else [2, 1, 0]):
                        writer.writerow([suite, rule, trial + 1, MODES[mode],
                                         *(runs[rule, mode, event][trial] for event in EVENTS)])
                for event in EVENTS if rule == "all" else ("cycles",):
                    base = runs[rule, 0, event]
                    for mode in (1, 2):
                        new = runs[rule, mode, event]
                        stats = paired(base, new)
                        print(suite, rule, MODES[mode], event, stats["base"], stats["new"],
                              *(round(stats[k], 2) for k in ("pct", "low", "high")),
                              sum(b < a for a, b in zip(base, new)))
