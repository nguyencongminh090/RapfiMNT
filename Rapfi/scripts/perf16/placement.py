"""PERF-14 local placement control for the two measured releases only.

After gates.sh time, run on CPU 2 from Rapfi/. Swap each loop's leading
NOP to its end, leaving every other instruction at the original address.
"""

import csv
import hashlib
import os
import subprocess
import sys
from pathlib import Path

from results import read_stat, engine_bench

if __name__ == "__main__":
    folder = Path(sys.argv[1]).resolve()
    exe = "build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi"
    for side, digest, head, size, nop, tail in (
        ("base", "005e5e6f1031", 0x16a310, 118, "660f1f840000000000", "4d39e3758a"),
        ("candidate", "3be5736f8e62", 0x16ba00, 121, "662e0f1f840000000000", "4939da7587"),
    ):
        src = (folder / side / exe).read_bytes()
        if not hashlib.sha256(src).hexdigest().startswith(digest):
            raise ValueError("recheck addresses and instructions for this binary")
        pad = bytes.fromhex(nop)
        start, stop = head - len(pad), head + size
        assert src[start:head] == pad and src[stop - 5:stop] == bytes.fromhex(tail)
        assert stop + int.from_bytes(src[stop - 1:stop], "little", signed=True) == head
        copy = src[:start] + src[head:stop] + pad + src[stop:]
        assert copy[start:start + size] == src[head:stop] and copy[stop:] == src[stop:]
        dst = folder / f"{side}.shifted"
        dst.write_bytes(copy)
        dst.chmod(0o755)

    if sys.argv[2:] == ["--check"]:
        sys.exit(0)
    work = folder / "placement"
    env = dict(os.environ, NET_DIR=str(folder / "net"), BENCH_DIR=str(work))
    subprocess.run([sys.executable, folder / "ab.py", "ab", folder / "base.shifted",
                    folder / "candidate.shifted", "shift", "mix:2"], env=env, check=True)
    with (folder / "placement.csv").open("w", newline="") as dst:
        writer = csv.writer(dst, lineterminator="\n")
        writer.writerow(["trial", "side", "cycles", "instructions", "branches", "misses"])
        for trial, order in enumerate([("base", "new"), ("new", "base")]):
            for side in order:
                tag = work / "raw" / f"shift-mix-{trial}-{side}"
                text = tag.with_suffix(".log").read_text().splitlines()
                if engine_bench.signature(text) != "3678521 / 6c2f3346":
                    raise ValueError("changed BENCH")
                stats = read_stat(tag.with_suffix(".perf").read_text())
                writer.writerow([trial + 1, side, *(stats[k] for k in
                                 ("cycles", "instructions", "branches", "misses"))])
