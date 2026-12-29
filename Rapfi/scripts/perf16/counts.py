"""Reconcile physical worker calls, expand geometry and prepare chronological kernel replay."""

import csv
import sys
from array import array
from collections import Counter
from functools import lru_cache
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "perf11"))
import positions

SIGNATURES = {10: (3678521, "6c2f3346"), 144: (7866727, "bb5a3c68")}


def plan(n, center):
    stride = n + 2
    seen, inputs = set(), []

    def mark(x, y):
        slot = y * stride + x
        mask = 0
        for bit in range(9):
            dest = slot + bit // 3 * stride + bit % 3
            if dest not in seen:
                mask |= 1 << bit
                seen.add(dest)
        inputs.append((slot, mask))

    x, y = center % n, center // n
    mark(x, y)
    for dx, dy in ((1, 0), (0, 1), (1, -1), (1, 1)):
        for distance in range(-5, 6):
            a, b = x + distance * dx, y + distance * dy
            if distance and 0 <= a < n and 0 <= b < n:
                mark(a, b)
    bounds = [1, 1 + (n + 1) // 3, 1 + (2 * n + 1) // 3, n + 1]
    outputs = [y * stride + x for j in range(3) for i in range(3)
               for y in range(bounds[j], bounds[j + 1]) for x in range(bounds[i], bounds[i + 1])
               if y * stride + x in seen]
    return inputs, outputs


def verify_plan(n, center, inputs, outputs):
    """Output-first oracle. Rank playable inputs by line and signed distance."""
    stride = n + 2
    order = []
    for cell in range(n * n):
        x, y = cell % n, cell // n
        dx, dy = x - center % n, y - center // n
        if max(abs(dx), abs(dy)) > 5:
            continue
        if cell == center:
            key = -1, 0
        elif not dy:
            key = 0, dx
        elif not dx:
            key = 1, dy
        elif dx == -dy:
            key = 2, dx
        elif dx == dy:
            key = 3, dx
        else:
            continue
        order.append((key, y * stride + x))

    first = dict.fromkeys([slot for _, slot in sorted(order)], 0)
    playable = []
    for output in range(stride * stride):
        x, y = output % stride, output // stride
        for slot in first:
            a, b = x - slot % stride, y - slot // stride
            if 0 <= a <= 2 and 0 <= b <= 2:
                first[slot] |= 1 << (3 * b + a)
                if 1 <= x <= n and 1 <= y <= n:
                    playable.append(output)
                break

    def group(cell):
        return (3 * (cell // stride - 1) + 1) // n, (3 * (cell % stride - 1) + 1) // n

    if inputs != list(first.items()) or outputs != sorted(playable, key=group):
        raise ValueError(f"invalid plan {n}/{center}")


@lru_cache(None)
def geometry(n):
    return [plan(n, cell) for cell in range(n * n)]


def count_writes(n, hist):
    lines = first = clears = 0
    for times, (inputs, outputs) in zip(hist, geometry(n), strict=True):
        lines += times * (len(inputs) - 1)
        first += times * sum(bits.bit_count() for _, bits in inputs)
        clears += times * len(outputs)
    return lines, first, 9 * (lines + sum(hist)) - first, clears


def read_centers(text, expected):
    rows = positions.read_run(text, expected, signatures=SIGNATURES, raw_kind="centers")
    for row in rows:
        total, *hist = map(int, row.pop("payload"))
        if len(hist) != row["size"] ** 2 or min(hist) < 0 or sum(hist) != total or total <= 0:
            raise ValueError(f"bad center counts at {row['id']}")
        row.update(physical=total, hist=hist)
    return rows


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    reference = Path("docs/notes/2026-12-28-perf15-roots.csv")
    with reference.open() as src:
        refs = {(r["suite"], r["id"]): r for r in csv.DictReader(src)}
    with (folder / "counts.csv").open("w", newline="") as dst:
        writer = csv.writer(dst, lineterminator="\n")
        writer.writerow(["suite", "id", "rule", "size", "physical", "lines", "first", "adds",
                         "clears", "histogram_row_major"])
        for suite, expected in positions.suites().items():
            roots = read_centers((folder / f"{suite}.counts").read_text(), expected)
            seq = array("H", (folder / f"{suite}.trace").read_bytes())
            start, totals = 0, Counter()
            for root in roots:
                name, n, count = root["id"], root["size"], root["physical"]
                rule = positions.RULES[root["rule"]]
                ref = refs.pop((suite, name))
                if (rule != ref["rule"] or count != int(ref["black_moves"]) + int(ref["white_moves"])
                        or any(str(root[k]) != ref[k] for k in ("size", "moves", "depth", "nodes",
                                                                "value", "x", "y"))):
                    raise ValueError(f"changed root {name}")
                hist = root["hist"]
                if Counter(seq[start:start + count]) != Counter(dict(enumerate(hist))):
                    raise ValueError(f"trace mismatch {name}")
                start += count
                values = count_writes(n, hist)
                writer.writerow([suite, name, rule, n, count, *values, " ".join(map(str, hist))])
                totals.update(dict(zip(("physical", "lines", "first", "adds", "clears"),
                                       (count, *values))))
            if start != len(seq):
                raise ValueError("trailing centers")
            print(suite, totals)
    if refs:
        raise ValueError("missing roots")
    with (folder / "plans.txt").open("w") as dst:
        for n in range(1, 23):
            for inputs, outputs in geometry(n):
                ends = [0] * 9
                for o in outputs:
                    y, x = divmod(o, n + 2)
                    ends[3 * ((3 * y - 2) // n) + (3 * x - 2) // n] += 1
                print(len(inputs) - 1, *(v for pair in inputs[1:] for v in pair),
                      *(sum(ends[:i + 1]) for i in range(9)), *outputs, file=dst)
