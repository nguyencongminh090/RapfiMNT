"""PERF-11. Filter perf script rows by the worker's TID and monotonic windows."""

import re
import subprocess
import sys
from bisect import bisect_right
from collections import Counter
from pathlib import Path

from positions import compare_positions, read_run, suites

# Half-open symbol offsets from objdump of the dated baseline. Leave setup,
# epilogues and mixed direct-feature work out of the subregions.
MOVE = [(0x109, 0x368, "mapping"), (0x6e0, 0x730, "mapping"),
        (0x533, 0x68f, "scatter"), (0x730, 0x885, "scatter"),
        (0x8ef, 0xa71, "pool"), (0xa76, 0xb87, "global")]
VALUE = [(0x88, 0x5ba, "lookup"), (0x5ba, 0x6bc, "quadrant setup"),
         (0x6bc, 0xbc0, "linear")]


def star_callers(rows, text):
    """Use only the immediate caller. perf reports the return address minus one."""
    groups = {0x124, 0x1b4, 0x244, 0x2d4, 0x370, 0x400, 0x490, 0x520, 0x5b2}
    quads = {0x682, 0x695, 0x6a8, 0x6bb}
    starts = [r["start"] for r in rows]
    counts = Counter()
    for sample in text.split("\n\n"):
        frames = sample.strip().splitlines()
        if len(frames) < 2 or "Evaluation::mix9svq::starBlock(" not in frames[1]:
            continue
        tid, time = frames[0].split()
        t = int(time.rstrip(":").replace(".", ""))
        i = bisect_right(starts, t) - 1
        if i < 0 or t >= rows[i]["stop"] or int(tid) != rows[i]["tid"]:
            continue
        parent = frames[2] if len(frames) > 2 else ""
        match = re.search(r"mix9svq::Accumulator::evaluateValue\(.*\)\+0x([a-f0-9]+)$", parent)
        offset = int(match[1], 16) if match else None
        counts["group" if offset in groups else "quadrant" if offset in quads else "unknown"] += 1
    return counts


def samples(rows, path, regions=False):
    starts = [r["start"] for r in rows]
    counts = Counter()
    cmd = ["perf", "script", "--ns", "-i", path, "-F", "tid,time,ip,sym,symoff"]
    with subprocess.Popen(cmd, text=True, stdout=subprocess.PIPE) as proc:
        for line in proc.stdout:
            if not line.strip() or line.startswith("#"):
                continue
            tid, time, _, *leaf = line.split(maxsplit=3)
            t = int(time.rstrip(":").replace(".", ""))
            i = bisect_right(starts, t) - 1
            if i < 0 or t >= rows[i]["stop"] or int(tid) != rows[i]["tid"]:
                continue
            counts["samples"] += 1
            name = leaf[0] if leaf else ""
            if name.startswith("void Evaluation::mix9svq::Accumulator::move<"):
                key, spans = "move", MOVE
            elif name.startswith("Evaluation::mix9svq::Accumulator::evaluateValue("):
                key, spans = "value", VALUE
            elif name.startswith("Evaluation::mix9svq::starBlock("):
                key, spans = "star", []
            else:
                continue
            counts[key] += 1
            offset = re.search(r"\+0x([a-f0-9]+)$", name)
            if regions and offset:
                for low, high, label in spans:
                    if low <= int(offset[1], 16) < high:
                        counts[label] += 1
    cycles = sum(r["cycles"] for r in rows)
    if proc.returncode or abs(counts["samples"] * 300007 / cycles - 1) > 0.01:
        raise ValueError(f"bad sample coverage: {path}")
    return counts


def profile(folder, label, work):
    combined = Counter()
    for p in (1, 2):
        tag = folder / f"{label}.{p}"
        rows = read_run(Path(f"{tag}.profile").read_text(), suites()["bench"])
        compare_positions(work, rows)
        counts = samples(rows, f"{tag}.data", label == "base")
        print(label, p, counts)
        combined.update(counts)
    return combined


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    for suite, positions in suites().items():
        work = read_run((folder / f"base.{suite}.counts").read_text(), positions, work=True)
        moves, values, hits, *lengths = map(sum, zip(*(r["work"] for r in work)))
        print(suite, moves, values, hits, lengths)
        if suite == "bench":
            for label in sys.argv[2:]:
                print(profile(folder, label, work))
            if (folder / "callers.data").exists():
                rows = read_run((folder / "callers.profile").read_text(), positions)
                compare_positions(work, rows)
                cmd = ["perf", "script", "--ns", "-i", folder / "callers.data",
                       "-F", "tid,time,ip,sym,symoff"]
                print("Baseline starBlock", star_callers(rows, subprocess.check_output(cmd, text=True)))
