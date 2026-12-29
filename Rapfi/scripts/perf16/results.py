"""Validate all timed results and export process and worker counts. Run from Rapfi/."""

import csv
import re
import sys
from pathlib import Path

from counts import SIGNATURES, positions, read_centers
from replay import EVENTS
from perf10.analysis import paired
import engine_bench


def read_stat(text):
    result = {}
    for line in text.splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        count, _, name, duration, percent, *_ = line.split(",")
        key = name.removesuffix(":u").replace("branch-misses", "misses")
        if not name.endswith(":u") or key in result or int(duration) <= 0 or float(percent) != 100:
            raise ValueError(line)
        result[key] = int(count)
    if set(result) != set(EVENTS) or min(result.values()) <= 0:
        raise ValueError("incomplete counters")
    return result


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    suites = positions.suites()
    reference = {s: read_centers((folder / f"{s}.counts").read_text(), p)
                 for s, p in suites.items()}
    for side in ("worker", "other"):
        run = positions.read_run((folder / f"{side}.check").read_text(), suites["bench"],
                                 signatures=SIGNATURES)
        positions.compare_positions(reference["bench"], run)

    output, mcts = [], None
    for i in range(5):
        for side in (["base", "new"] if i % 2 == 0 else ["new", "base"]):
            for case in ("mix", "classical", "mcts1t"):
                tag = folder / "bench/raw" / f"perf16-{case}-{i}-{side}"
                text = tag.with_suffix(".log").read_text().splitlines()
                if case == "mcts1t":
                    masked = engine_bench.mask(text)
                    if not any(re.fullmatch(r"\d+,\d+", line) for line in text) or (
                            mcts is not None and masked != mcts):
                        raise ValueError(f"changed search {tag}")
                    mcts = masked
                elif engine_bench.signature(text) != {"mix": "3678521 / 6c2f3346",
                                                      "classical": "13849671 / b3f429d2"}[case]:
                    raise ValueError(f"changed tree {tag}")
                output.append(dict(case=case, rule="all", trial=i + 1, side=side,
                                   **read_stat(tag.with_suffix(".perf").read_text())))
            name = "worker" if side == "base" else "other"
            run = positions.read_run((folder / f"{name}.{i+1}.book").read_text(), suites["book"],
                                     signatures=SIGNATURES)
            positions.compare_positions(reference["book"], run)
            for rule in ("all", *positions.RULES):
                rows = [r for r in run if rule in ("all", positions.RULES[r["rule"]])]
                output.append(dict(case="book", rule=rule, trial=i + 1, side=side,
                                   **{k: sum(r[k] for r in rows) for k in EVENTS}))

    with (folder / "gates.csv").open("w", newline="") as dst:
        writer = csv.DictWriter(dst, fieldnames=list(output[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(output)
    for case, rule in dict.fromkeys((r["case"], r["rule"]) for r in output):
        for key in EVENTS:
            a, b = ([r[key] for r in output if (r["case"], r["rule"], r["side"]) ==
                     (case, rule, side)] for side in ("base", "new"))
            stat = paired(a, b)
            print(case, rule, key, stat["base"], stat["new"],
                  *(round(stat[k], 3) for k in ("pct", "low", "high")),
                  sum(y < x for x, y in zip(a, b)))
