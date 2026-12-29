#!/usr/bin/env python3
"""The same engine build at other code addresses: N x 16 bytes of NOPs ahead of its hot code.

  scripts/perf14/pad.py [BUILD_DIR] N...      writes build/perf14/bin/padNN, NN = N in hex

BUILD_DIR is a finished PGO build, by default the integrated PERF-13 build. Use another PERF14_DIR
for another build. The script relinks the objects and the profile in a copy of BUILD_DIR. The link command
runs by hand, because the build files there hold absolute paths to the original. N = 0 has to
reproduce the engine byte for byte. Any other N has to give the same code at an address moved by
16 x N, with the data where it was.
"""

import subprocess
import sys
from pathlib import Path

from collect import ROOT, WORK, sha256
from layout import compare, functions, problems, sections

BUILD = ROOT / "build/perf13/final/build/x64-clang-AVX512VNNI-pgo-use"
# GNU ld's default script puts .text.startup.* right before .text.hot.*.
PAD = """
    .section .text.startup.pad,"ax",@progbits
    .p2align 4
    .fill {size}, 1, 0x90
    .section .note.GNU-stack,"",@progbits
"""


def relink(tree, n):
    command = subprocess.run("ninja -t commands pbrain-rapfi | tail -1", shell=True, cwd=tree,
                             capture_output=True, text=True, check=True).stdout
    out = tree.parent / f"pad{n:02x}"
    assert command.count(" -o pbrain-rapfi ") == 1
    pad = ""
    if n:
        subprocess.run(["clang", "-c", "-x", "assembler", "-", "-o", str(out) + ".o"],
                       input=PAD.format(size=16 * n), text=True, check=True)
        pad = f"{out}.o "
    subprocess.run(["bash", "-c", command.replace(" -o pbrain-rapfi ", f" -o {out} {pad}")], cwd=tree,
                   check=True, capture_output=True)
    return out


def main(build, counts):
    engine = build / "pbrain-rapfi"
    tree = WORK / "link" / sha256(engine)[:12] / "build"
    if not tree.exists():
        tree.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["cp", "-a", str(build), str(tree)], check=True)
    (WORK / "bin").mkdir(exist_ok=True)
    base, before = functions(engine), sections(engine)
    for n in counts:
        out = relink(tree, n)
        if n == 0:
            assert sha256(out) == sha256(engine), "the relinked engine differs from the original"
            print(f"pad00 {sha256(out)[:12]} equals {engine}")
            continue
        code = compare(base, functions(out))
        found = problems(code, before, sections(out), 16 * n)
        print(f"{out.name} {sha256(out)[:12]} same {code['same']} moved {code['moved']}"
              f" shifts {dict(code['shifts'])} from {hex(code['segments'][1][0])}: {found or 'only addresses changed'}")
        if not found:
            subprocess.run(["cp", str(out), str(WORK / "bin" / out.name)], check=True)


if __name__ == "__main__":
    args = sys.argv[1:]
    where = Path(args.pop(0)).resolve() if args and not args[0].isdigit() else BUILD
    if not args or not all(x.isdigit() for x in args) or not (where / "pbrain-rapfi").exists():
        sys.exit(__doc__)
    main(where, [int(x) for x in args])
