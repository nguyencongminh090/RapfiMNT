"""Check and export the PERF-16 gate logs against the PERF-18 diagnostic roots."""
import csv
import re
import sys
from pathlib import Path

from analysis import process_metrics, read_counts, summarize_pairs
from perf11.positions import compare_positions, read_run, suites
from engine_bench import mask, signature

if __name__ == "__main__":
    directory = Path(sys.argv[1])
    gates = directory / "gates"
    positions = suites()
    metrics = ("cycles", "instructions", "branches", "misses")
    reference = {}
    signatures = {}
    for name, roots in positions.items():
        text = (directory / f"{name}.counts").read_text()
        reference[name] = read_counts(text, (directory / f"{name}.cache").read_text(), roots)
        signatures[len(roots)] = (sum(row["nodes"] for row in reference[name]),
                                  re.search(r"Hash: (\w+)", text)[1])
    for side in ("worker", "other"):
        rows = read_run((gates / f"{side}.check").read_text(), positions["bench"],
                        signatures=signatures)
        compare_positions(reference["bench"], rows)

    output = []
    mcts = None
    for trial in range(1, 6):
        for arm, side, worker in (("a", "base", "worker"), ("b", "new", "other")):
            for case in ("mix", "classical", "mcts1t"):
                prefix = gates / "bench/raw" / f"perf16-{case}-{trial-1}-{side}"
                lines = prefix.with_suffix(".log").read_text().splitlines()
                if case == "mcts1t":
                    result = mask(lines)
                    if (not any(re.fullmatch(r"\d+,\d+", line) for line in lines)
                            or mcts is not None and mcts != result):
                        raise ValueError(f"changed MCTS: {prefix}")
                    mcts = result
                elif signature(lines) != {"mix": "3678521 / 6c2f3346",
                                          "classical": "13849671 / b3f429d2"}[case]:
                    raise ValueError(f"changed BENCH: {prefix}")
                output.append(dict(case=case, trial=trial, arm=arm,
                                   **process_metrics(prefix.with_suffix(".perf").read_text())))
            rows = read_run((gates / f"{worker}.{trial}.book").read_text(), positions["book"],
                            signatures=signatures)
            compare_positions(reference["book"], rows)
            output.append(dict(case="book", trial=trial, arm=arm,
                               **{k: sum(r[k] for r in rows) for k in metrics}))
    for case in ("mix", "book", "classical", "mcts1t"):
        for key in metrics:
            result = summarize_pairs([(r["trial"], r["arm"], r[key])
                                      for r in output if r["case"] == case])
            print(case, key, result["base"], result["new"],
                  *(round(result[k], 3) for k in ("pct", "low", "high")))
    with (directory / "gates.csv").open("w", newline="") as out:
        writer = csv.DictWriter(out, fieldnames=output[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(output)
