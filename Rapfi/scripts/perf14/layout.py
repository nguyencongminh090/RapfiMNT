#!/usr/bin/env python3
"""Compare the machine code of two builds: identical, moved or changed functions.

  scripts/perf14/layout.py BINARY_A BINARY_B

Two functions count as identical when their instructions match after RIP-relative operands, jump
and call targets (kept as symbol + offset) and LLVM's .llvm.<hash> name suffixes are masked. The
address shift between the builds is reported as segments, so that a site in B maps back to A.
Section addresses are compared too. A pure code move leaves every data section in place.
"""

import re
import subprocess
import sys
from collections import Counter

SUFFIX = re.compile(r"\.llvm\.\d+")
TARGET = re.compile(r"\b[0-9a-f]+ <([^>+]+)(\+0x[0-9a-f]+)?>")


def mask(instruction):
    text = TARGET.sub(lambda m: SUFFIX.sub("", m[1]) + (m[2] or ""), instruction.split("#")[0])
    return " ".join(re.sub(r"-?0x[0-9a-f]+\(%rip\)", "REL(%rip)", text).split())


def functions(binary):
    """name -> [(address, [masked instructions])], in address order. Local names can repeat."""
    out, body = {}, None
    text = subprocess.run(["objdump", "-d", "--no-show-raw-insn", "-w", "-j", ".text", str(binary)],
                          capture_output=True, text=True, check=True).stdout
    for line in text.splitlines():
        head = re.match(r"^([0-9a-f]+) <(.+)>:$", line)
        if head:
            body = []
            out.setdefault(SUFFIX.sub("", head[2]), []).append((int(head[1], 16), body))
        elif body is not None and "\t" in line:
            body.append(mask(line.split("\t", 1)[1]))
    return out


def sections(binary):
    text = subprocess.run(["readelf", "-SW", str(binary)], capture_output=True, text=True, check=True).stdout
    return {m[1]: (int(m[2], 16), int(m[3], 16))
            for m in re.finditer(r"\] (\S+)\s+\S+\s+([0-9a-f]{16}) [0-9a-f]+ ([0-9a-f]+)", text)}


def compare(a, b):
    """a and b from functions(). Trailing padding (nop, int3) is part of neither body."""
    def code(body):
        end = len(body)
        while end and re.match(r"(nop|int3|cs nop|data16|xchg %ax,%ax)", body[end - 1]):
            end -= 1
        return body[:end]

    out = {"same": 0, "moved": 0, "changed": [], "shifts": Counter(), "segments": [(0, 0)]}
    unique = []
    for name in {**a, **b}:
        left, right = a.get(name, []), b.get(name, [])
        if len(left) != len(right):
            out["changed"].append(name)
            continue
        for (x, p), (y, q) in zip(left, right):
            if code(p) != code(q):
                out["changed"].append(name)
                continue
            out["same" if x == y else "moved"] += 1
            out["shifts"][y - x] += 1
            if len(left) == 1:
                unique.append((y, y - x))
    for address, shift in sorted(unique):
        if shift != out["segments"][-1][1]:
            out["segments"].append((address, shift))
    return out


def problems(code, before, after, shift):
    """Why the second build is not the first one with code moved by `shift` bytes. Empty when it is.

    code comes from compare(), before and after from sections(). .text grows by the pad and .fini
    follows it. Sections without an address (symbol and string tables) do not matter at run time."""
    out = []
    if code["changed"]:
        out.append(f"changed functions: {', '.join(code['changed'])}")
    if set(code["shifts"]) - {0, shift}:
        out.append(f"other shifts: {dict(code['shifts'])}")
    for name in {**before, **after}:
        a, b = before.get(name, (0, 0)), after.get(name, (0, 0))
        if a != b and (a[0] or b[0]) and name not in (".text", ".fini"):
            out.append(f"section {name} moved or resized: {a} -> {b}")
    return out


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    left, right = sys.argv[1:]
    result = compare(functions(left), functions(right))
    print(f"identical code, same address {result['same']} | moved {result['moved']}"
          f" | changed {len(result['changed'])}")
    print("shifts", dict(result["shifts"].most_common(8)))
    print("segments", [(hex(x), s) for x, s in result["segments"]])
    for name in result["changed"]:
        print("changed", subprocess.run(["c++filt", name], capture_output=True, text=True).stdout.strip()[:140])
    a, b = sections(left), sections(right)
    print("sections moved or resized", {k: (a.get(k), b.get(k)) for k in {**a, **b} if a.get(k) != b.get(k)} or "none")
