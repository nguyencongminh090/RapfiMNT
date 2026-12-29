"""Reconcile worker-only PERF-15 counters with PERF-11 search records."""

import csv
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "perf11"))
import positions
import worker_samples

SIGNATURES = {10: (3678521, "6c2f3346"), 144: (7866727, "bb5a3c68")}


def read_rows(text, cache, expected):
    roots = positions.read_run(text, expected, signatures=SIGNATURES, raw_kind="rows")
    stats = re.findall(r"cache slots=16384 bytes=\d+ probes=(\d+) hits=(\d+)", cache)
    rows = []
    for root, (probes, hits) in zip(roots, stats, strict=True):
        data = list(map(int, root.pop("payload")))
        if len(data) != 34 or min(data) < 0 or not 0 < int(hits) <= int(probes):
            raise ValueError(f"bad counters at {root['id']}")
        for side, start in (("black", 0), ("white", 17)):
            moves, total = data[start:start + 2]
            counted = 0
            for distance in range(1, 6):
                i = start + 2 + 3 * (distance - 1)
                equal, changed, skipped = data[i:i + 3]
                points = equal + changed
                if skipped > equal or points > 8 * moves:
                    raise ValueError(f"impossible counts at {root['id']}")
                if skipped:
                    raise ValueError(f"unexpected baseline skips at {root['id']}")
                counted += points
                rows.append(dict(**root, probes=int(probes), hits=int(hits), side=side,
                                 physical=moves, distance=distance, equal=equal, changed=changed,
                                 skipped=skipped, rate=equal / points if points else None))
            if counted != total:
                raise ValueError(f"point total mismatch at {root['id']}")
    return rows


if __name__ == "__main__":
    check_only = sys.argv[2:] == ["--counts-only"]
    folder = Path(sys.argv[1])
    # Half-open VQ move offsets, checked in the frozen PGO binary. Recheck after relinking.
    worker_samples.MOVE = [
        (0x109, 0x270, "center_and_setup"), (0x270, 0x368, "line_lookup"),
        (0x533, 0x68f, "center_scatter"), (0x6e0, 0x730, "line_sum"),
        (0x730, 0x885, "line_scatter"), (0x885, 0x8dd, "mixed_tail"),
        (0x8ef, 0xa71, "pool"), (0xa76, 0xb92, "global"),
    ]
    buckets, roots, profiles = [], [], []
    for name, expected in positions.suites().items():
        rows = read_rows((folder / f"{name}.counts").read_text(),
                         (folder / f"{name}.cache").read_text(), expected)
        if check_only:
            print(name, len(expected), "roots verified,", sum(r["hits"] for r in rows[::10]), "cache hits")
            continue
        for i in range(0, len(rows), 10):
            row = rows[i]
            root = {"suite": name, "id": row["id"], "rule": positions.RULES[row["rule"]]}
            for key in ("size", "depth", "moves", "nodes", "value", "x", "y", "probes", "hits"):
                root[key] = row[key]
            root["black_moves"] = row["physical"]
            root["white_moves"] = rows[i + 5]["physical"]
            roots.append(root)
            for entry in rows[i:i + 10]:
                buckets.append(dict(suite=name, id=row["id"], rule=root["rule"],
                                    **{k: entry[k] for k in ("side", "distance", "equal",
                                                             "changed", "skipped")}))
        if name == "bench":
            log = (folder / "pbrain-rapfi.bench").read_text()
            bench = positions.read_run(log, expected, signatures=SIGNATURES)
            positions.compare_positions(rows[::10], bench)
            print("BENCH worker cycles without sampling", sum(r["cycles"] for r in bench))
        for trial in (1, 2):
            tag = folder / f"{name}.{trial}"
            run = positions.read_run(Path(f"{tag}.profile").read_text(), expected, signatures=SIGNATURES)
            positions.compare_positions(rows[::10], run)
            counts = worker_samples.samples(run, f"{tag}.data", regions=True)
            profile = {"suite": name, "trial": trial}
            for key in ("cycles", "instructions", "branches", "misses"):
                profile[key] = sum(r[key] for r in run)
            for key in ["samples", "move", *(label for _, _, label in worker_samples.MOVE)]:
                profile[key] = counts[key]
            profiles.append(profile)

        equal = sum(r["equal"] for r in rows)
        total = equal + sum(r["changed"] for r in rows)
        samples = sum(p["samples"] for p in profiles[-2:])
        affected = sum(p[k] for p in profiles[-2:] for k in ("line_sum", "line_scatter", "mixed_tail"))
        estimate = f"{affected / samples * equal / total:.6%}" if total else "unavailable"
        print(name, equal, "equal of", total, "points, optimistic worker saving", estimate)
    if check_only:
        sys.exit(0)
    for name, output in (("rows", buckets), ("roots", roots), ("profile", profiles)):
        with (folder / f"{name}.csv").open("w", newline="") as out:
            writer = csv.DictWriter(out, fieldnames=output[0], lineterminator="\n")
            writer.writeheader()
            writer.writerows(output)
