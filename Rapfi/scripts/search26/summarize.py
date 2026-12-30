"""Audit every completed eligible node of the SEARCH-26 observer against a geometric oracle."""

import argparse
from collections import Counter
from pathlib import Path
from statistics import median

cells = {(y + 5) * 32 + x + 5 for x in range(15) for y in range(15)}


def contains(p, s, radius):
    dx, dy = abs(p % 32 - s % 32), abs(p // 32 - s // 32)
    d = max(dx, dy)
    return d <= radius or d == radius + 1 and (not dx or not dy or dx == dy)


def summarize(folder, radius, active=False, limit=225, upper_band=False):
    around = {s: {p for p in cells if contains(p, s, radius)} for s in cells}
    counts = Counter()
    times = []
    for path in sorted(folder.glob("*.trace")):
        for line in path.read_text().splitlines():
            (
                ply,
                depth,
                tt,
                full,
                wide,
                narrow,
                ns3,
                ns2,
                hit,
                history,
                scores,
                results,
            ) = line.split(" ")
            assert 0 < float(depth) <= (3 if upper_band else 2)
            if upper_band and float(depth) <= 2:
                continue
            stones = list(map(int, history[:-1].split(",")))
            if len(stones) > limit:
                continue
            allowed = set.union(*(around[p] for p in stones)).difference(stones)
            assert len(allowed) == int(wide if radius == 3 else narrow)
            assert int(full) == 225 - len(stones) and int(ply) > 0
            tt = int(tt)
            counts["nodes"] += 1
            if tt in cells and tt not in allowed:
                counts["tt_outside"] += 1
            usable = allowed | {tt}
            if scores:
                times.append(int(ns3 if radius == 3 else ns2))
                counts["generated"] += 1
                counts["hits"] += int(hit)
                counts["full"] += int(full)
                counts["kept"] += len(allowed)
                scored = [
                    tuple(map(int, row.split(":"))) for row in scores[:-1].split(",")
                ]
                empty = cells.difference(stones)
                if active:
                    # Only compare the scores available in the filtered pass.
                    positions = [p for p, _, _ in scored]
                    assert positions[: len(allowed)] == sorted(allowed)
                    if len(positions) > len(allowed):
                        assert positions[len(allowed) :] == sorted(empty - allowed)
                        counts["expanded"] += 1
                    counts["scored"] += len(positions)
                    continue
                assert [p for p, _, _ in scored] == sorted(empty)
                for index, key in enumerate(("raw", "adjusted"), 1):
                    order = sorted(scored, key=lambda m: -m[index])
                    for k in (1, 3, 5, 9):
                        counts[key + str(k)] += sum(
                            m[0] not in allowed for m in order[:k]
                        )
                        counts[key + "_net" + str(k)] += sum(
                            m[0] not in usable for m in order[:k]
                        )
                        if index == 1:
                            counts["top" + str(k)] += min(k, len(order))
            if active:
                continue
            searched = [
                tuple(map(int, row.split(":"))) for row in results[:-1].split(",")
            ]
            assert len({m[0] for m in searched}) == len(searched) and (
                scores or len(searched) == 1
            )
            for p, value, raised, cutoff in searched:
                for key, event in (
                    ("searched", True),
                    ("raise", raised),
                    ("cut", cutoff),
                ):
                    if event:
                        counts[key] += 1
                        counts["miss_" + key] += p not in usable
            escapes = [p for p, v, _, _ in searched if v > -29500]
            if len(searched) == int(full) and len(escapes) == 1:
                counts["sole"] += 1
                counts["miss_sole"] += escapes[0] not in usable
            if not escapes:
                counts["losing"] += 1
    if not counts["nodes"]:
        raise ValueError("no eligible nodes in requested depth band")
    print(
        radius,
        dict(sorted(counts.items())),
        "median ns",
        median(times) if times else None,
    )
    return counts


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("folder", type=Path)
    ap.add_argument(
        "--active", action="store_true", help="verify actual filtered lists"
    )
    ap.add_argument(
        "--upper-band", action="store_true", help="audit only (2, 3] in SEARCH-29"
    )
    ap.add_argument("--limit", type=int, default=225, help="maximum number of stones")
    ap.add_argument(
        "--control", type=Path, help="compare histories, results and retained scores"
    )
    args = ap.parse_args()
    if args.control:
        files = {p.name for p in args.folder.glob("*.trace")}
        assert files and files == {p.name for p in args.control.glob("*.trace")}
        for name in sorted(files):
            with (
                (args.control / name).open() as base,
                (args.folder / name).open() as trial,
            ):
                for full, filtered in zip(base, trial, strict=True):
                    a, b = full.split(" "), filtered.split(" ")
                    assert a[:6] == b[:6] and a[9] == b[9] and a[11] == b[11], name
                    assert set(b[10].split(",")) <= set(a[10].split(",")), name
    if args.upper_band:
        summarize(args.folder, 3, args.active, min(80, args.limit), upper_band=True)
    elif args.active:
        summarize(args.folder, 3, True, 80)
    else:
        for r in (3, 2):
            summarize(args.folder, r, limit=args.limit)
