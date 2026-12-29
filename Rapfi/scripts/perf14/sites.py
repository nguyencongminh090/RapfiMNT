#!/usr/bin/env python3
"""PERF-14 attribution. Samples of the sampling sessions by branch site, worker windows only.

  scripts/perf14/sites.py SESSION.jsonl OUT.json     read the perf.data files once
  scripts/perf14/sites.py show OUT.json              build gap and cache effect by function and site
  scripts/perf14/sites.py layouts OUT.json           the pooling loop by layout, misses or cycles
  scripts/perf14/sites.py records SESSION.jsonl      way of the missed branches, from branch records
  scripts/perf14/sites.py csv OUT.csv OUT.json...    events per pass by site and arm
  scripts/perf14/sites.py loop OUT.csv OUT.json...   events of the pooling loop in every single pass

A site is an address in the main binary, relative to its load base, or a library name and offset.
Sites of every build are mapped back to the addresses of `large`, so equal code has equal keys, and
the two halves of a fused compare and jump count as one branch. Counts are samples x period per pass.
The standard error is period x sqrt(samples) / passes: samples of a fixed period behave like a Poisson
count when the site is hit many times per period. It does not cover differences between runs, which
the split into two halves of the passes shows.
"""

import csv
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from math import sqrt
from pathlib import Path
from statistics import mean

from analysis import attribute, contrast, map_site
from collect import PERIOD, WORK, hot_loop
from layout import SUFFIX, compare, functions

LINE = re.compile(r"\s*(\d+)\s+(\d+)\.(\d{9}):\s+([0-9a-f]+)\s+(.*?)\s*\(([^()]*)\)$")


def parse_sample(line, binary):
    """(tid, ns, site) of one perf script line. A sample without an address in a known file has no site."""
    m = LINE.match(line)
    if not m:
        raise ValueError(f"unexpected perf script line: {line!r}")
    tid, ns = int(m[1]), int(m[2]) * 10**9 + int(m[3])
    dso, _, offset = m[6].rpartition("+0x")
    if not dso or dso.startswith("["):
        return tid, ns, None
    name = re.sub(r"^(perf-vdso\.so)-\w+$", r"\1", Path(dso).name)  # perf names its copy at random
    return tid, ns, int(offset, 16) if dso == binary else f"{name}+0x{offset}"


def fold(site, code):
    """PEBS reports a mispredicted macro-fused pair at either instruction. Use the jump for both."""
    if site not in code or code[site].startswith("j"):
        return site
    following = next((a for a in range(site + 1, site + 16) if a in code), None)
    return following if following and re.match(r"j(?!mp)", code[following]) else site


def direction(address, records):
    """Way of the missed branch at `address`, from its branch records (from/to/flag..., newest first).

    Only taken branches are recorded. A missed branch that was taken is the newest record itself, with
    the flag M. Otherwise it fell through and the newest record belongs to an older branch."""
    if not records:
        return "unknown"
    source, _, flag = records.split()[0].split("/")[:3]
    return "taken" if int(source, 16) == address and flag == "M" else "notTaken"


def records(session):
    """Per build: missed branches by site and way, and the trips before the pooling loop's missed ones."""
    base, code = functions(WORK / "bin/large"), instructions(WORK / "bin/large")
    table, edge = symbols(WORK / "bin/large"), hot_loop(WORK / "bin/large")[1]
    ways, trips, repeated, runs = {}, {}, Counter(), Counter()
    for row in map(json.loads, session.read_text().splitlines()):
        name, folder = row["binary"], session.with_suffix("")
        segments = compare(base, functions(WORK / "bin" / name))["segments"]
        load = int((folder / f"{row['tag']}.log").read_text().split()[3], 16)
        spans = [dict(start=a, stop=b) for a, b in row["spans"]]
        runs[name] += 1
        cmd = ["perf", "script", "--ns", "-i", str(folder / f"{row['tag']}.data"), "-F", "tid,time,ip,brstack"]
        samples = []
        for line in subprocess.run(cmd, capture_output=True, text=True, check=True).stdout.splitlines():
            tid, time, ip, *stack = line.split()
            second, ns = time.rstrip(":").split(".")
            samples.append((int(tid), int(second) * 10**9 + int(ns), (int(ip, 16) - load, " ".join(stack))))
        for (ip, stack), n in attribute(samples, row["worker"], spans)["sites"].items():
            if not 0 <= ip < 1 << 32:
                continue
            site = fold(map_site(ip, segments), code)
            moved = site + next(s for a, s in reversed(segments) if a <= ip)
            way = direction(load + moved, stack)
            ways.setdefault((name, site), Counter())[way] += n
            if site == edge:
                own = [r.split("/") for r in stack.split()]
                k = next((i for i, r in enumerate(own) if int(r[0], 16) != load + moved), len(own))
                trips.setdefault((name, way), Counter())[k] += n
                repeated[name] += n * (way == "taken" and k > 1 and own[1][2] == "M")
    names = list(runs)
    print(f"M per pass, taken / not taken / no record, period {PERIOD['lbr']}, passes {dict(runs)}")
    size = Counter()
    for (name, site), c in ways.items():
        size[site] += sum(c.values())
    for site, _ in size.most_common(24):
        cells = []
        for name in names:
            c, scale = ways.get((name, site), Counter()), PERIOD["lbr"] / runs[name] / 1e6
            cells.append(f"{name} " + " / ".join(f"{c[w] * scale:.3f}" for w in ("taken", "notTaken", "unknown")))
        print("  " + "  ".join(cells) + f"  {locate(site, table)}  {code.get(site, '').split(' <')[0]}")
    print("pooling loop, own records on top of the stack: 32 means the stack holds nothing else")
    for (name, way), c in sorted(trips.items()):
        scale = PERIOD["lbr"] / runs[name] / 1e6
        print(f"  {name} {way:8} " + " ".join(f"{k}:{c[k] * scale:.2f}" for k in sorted(c)))
    print("  taken misses right after another miss of the same branch:", dict(repeated))


def read(row, folder):
    data = folder / f"{row['tag']}.data"
    binary = str(WORK / "bin" / row["binary"])
    cmd = ["perf", "script", "--ns", "--no-demangle", "-i", str(data), "-F", "tid,time,ip,sym,symoff,dso,dsoff"]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as p:
        spans = [dict(start=a, stop=b) for a, b in row["spans"]]
        got = attribute((parse_sample(l, binary) for l in p.stdout if l.strip()), row["worker"], spans)
        err = p.stderr.read()
    if p.returncode or "LOST" in err:
        raise RuntimeError(f"{data}: {err}")
    return got


def collect(session, out):
    folder = session.with_suffix("")
    base, code, segments, result = functions(WORK / "bin/large"), instructions(WORK / "bin/large"), {}, []
    for row in map(json.loads, session.read_text().splitlines()):
        name = row["binary"]
        if name not in segments:
            segments[name] = [(0, 0)] if name == "large" else \
                compare(base, functions(WORK / "bin" / name))["segments"]
        got = read(row, folder)
        sites = Counter()
        for site, n in got.pop("sites").items():
            if isinstance(site, int):
                site = map_site(site, segments[name])
                site = site if row["mode"] == "cycles" else fold(site, code)
            sites[str(site)] += n
        result.append(dict(tag=row["tag"], round=row["round"], arm=row["arm"], mode=row["mode"],
                           period=PERIOD[row["mode"]], counter=row["workerWindow"], **got, sites=sites))
        print(row["tag"], {k: v for k, v in got.items()},
              f"samples x period / counter {coverage(result[-1]):.4f}", flush=True)
    out.write_text(json.dumps(result))


def coverage(run):
    event = "cycles" if run["mode"] == "cycles" else "misses"
    return run["inside"] * run["period"] / run["counter"][event]


def estimates(runs):
    """site -> (events per pass, standard error) over the given passes of one arm."""
    total = Counter()
    for r in runs:
        total.update(r["sites"])
        total["unattributed"] += r["unattributed"]
    period, k = runs[0]["period"], len(runs)
    return defaultdict(lambda: (0.0, 0.0), {s: (n * period / k, period * sqrt(n) / k) for s, n in total.items()})


def difference(a, b):
    out = {}
    for s in {**a, **b}:
        (x, ex), (y, ey) = a[s], b[s]
        out[s] = (y - x, sqrt(ex * ex + ey * ey))
    return out


def symbols(binary):
    """(address, name without parameters) of the code symbols, in address order."""
    out = subprocess.run(["nm", "-n", str(binary)], capture_output=True, text=True, check=True).stdout
    rows = [f for f in (line.split() for line in out.splitlines()) if len(f) == 3 and f[1].lower() in "tw"]
    names = subprocess.run(["c++filt", "-p"], input="\n".join(SUFFIX.sub("", f[2]) for f in rows),
                           capture_output=True, text=True, check=True).stdout.splitlines()
    return [(int(f[0], 16), n) for f, n in zip(rows, names)]


def locate(site, table):
    site = str(site)
    if not site.isdigit():
        return site
    address = int(site)
    i = max((k for k, (start, _) in enumerate(table) if start <= address), default=None)
    return "?" if i is None else f"{table[i][1]}+0x{address - table[i][0]:x}"


GAPS = [("lrg_on_", "fin_on_"), ("lrg_off", "fin_off")]
EFFECTS = [("lrg_off", "lrg_on_"), ("fin_off", "fin_on_")]


def instructions(binary):
    out = subprocess.run(["objdump", "-d", "--no-show-raw-insn", "-w", "-j", ".text", "-C", str(binary)],
                         capture_output=True, text=True, check=True).stdout
    return {int(m[1], 16): " ".join(m[2].split()) for m in re.finditer(r"^\s+([0-9a-f]+):\t(.+)$", out, re.M)}


def total(difference):
    """Sum of all sites with the error of the sum."""
    return sum(d for d, _ in difference.values()), sqrt(sum(e * e for _, e in difference.values()))


def merge(first, second):
    """Mean of two independent differences."""
    zero = (0.0, 0.0)
    return {s: ((first.get(s, zero)[0] + second.get(s, zero)[0]) / 2,
                sqrt(first.get(s, zero)[1] ** 2 + second.get(s, zero)[1] ** 2) / 2) for s in {**first, **second}}


def by_function(difference, table):
    out = {}
    for site, (d, e) in difference.items():
        name = locate(site, table).rsplit("+0x", 1)[0]
        x, y = out.get(name, (0.0, 0.0))
        out[name] = (x + d, sqrt(y * y + e * e))
    return out


def show(path):
    runs = json.loads(Path(path).read_text())
    table, code = symbols(WORK / "bin/large"), instructions(WORK / "bin/large")
    for mode in dict.fromkeys(r["mode"] for r in runs):
        event = "cycles" if mode == "cycles" else "misses"
        arms = {a: sorted((r for r in runs if r["mode"] == mode and r["arm"] == a), key=lambda r: r["round"])
                for a in dict.fromkeys(r["arm"] for r in runs if r["mode"] == mode)}
        print(f"\n# {mode}, period {PERIOD[mode]}, {len(next(iter(arms.values())))} passes per arm")
        for a, rs in arms.items():
            print(f"  {a} samples {[r['inside'] for r in rs]} coverage {[round(coverage(r), 4) for r in rs]}"
                  f" unattributed {[r['unattributed'] for r in rs]} worker outside {[r['outside'] for r in rs]}"
                  f" counter M {[round(r['counter'][event] / 1e6, 2) for r in rs]}")
        full = {a: estimates(rs) for a, rs in arms.items()}
        half = [{a: estimates(rs[i::2]) for a, rs in arms.items()} for i in (0, 1)]

        def pairs(source, which):
            return [difference(source[a], source[b]) for a, b in which if a in source and b in source]
        for which, title in ((GAPS, "final - large"), (EFFECTS, "cache on - off")):
            parts = pairs(full, which)
            if not parts:
                continue
            both = parts[0] if len(parts) == 1 else merge(*parts)
            for (a, b), d in zip(which, parts):
                t, e = total(d)
                counted = [y["counter"][event] - x["counter"][event] for x, y in zip(arms[a], arms[b])]
                print(f"\n## {title}: {b} - {a}  sampled {t / 1e6:+.3f} +- {e / 1e6:.3f} M per pass,"
                      f" counted {sum(counted) / len(counted) / 1e6:+.3f} M")
            print(f"  by function, mean of both, M per pass: {'on':>8} {'off':>8}")
            parts_f = [by_function(d, table) for d in parts]
            functions_ = by_function(both, table)
            for name in sorted(functions_, key=lambda n: -abs(functions_[n][0]))[:18]:
                d, e = functions_[name]
                each = " ".join(f"{f.get(name, (0, 0))[0] / 1e6:+8.3f}" for f in parts_f)
                print(f"    {d / 1e6:+8.3f} +- {e / 1e6:.3f}  [{each}]  {name}")
            # Selection on the odd passes, size on the even passes: free of selection bias.
            first, second = [merge(*pairs(h, which)) if len(parts) > 1 else pairs(h, which)[0] for h in half]
            order = sorted(first, key=lambda s: -first[s][0])
            whole = total(second)[0]
            print(f"  concentration on the even passes, sites ranked by the odd passes, total {whole / 1e6:+.3f} M:")
            for sign, ranked in (("largest increases", order), ("largest decreases", order[::-1])):
                line = [f"top {k}: {sum(second.get(s, (0, 0))[0] for s in ranked[:k]) / 1e6:+.3f}"
                        for k in (1, 5, 10, 20, 50, 100)]
                print(f"    {sign}: " + ", ".join(line))
            print("  sites by |change|, all passes (odd | even passes):")
            for site in sorted(both, key=lambda s: -abs(both[s][0]))[:30]:
                d, e = both[site]
                base = (full[which[0][0]][site][0] + full[which[-1][0]][site][0]) / 2
                print(f"    {d / 1e6:+7.3f} +- {e / 1e6:.3f} ({first.get(site, (0, 0))[0] / 1e6:+.3f} |"
                      f" {second.get(site, (0, 0))[0] / 1e6:+.3f}) of {base / 1e6:6.3f}  {locate(site, table)}"
                      f"  {code.get(int(site), '').split(' <')[0] if site.isdigit() else ''}")


def write_csv(out, paths):
    """Events per pass. With n samples the error is period x sqrt(n) / passes, so sqrt(value x period / passes)."""
    table, code, columns = symbols(WORK / "bin/large"), instructions(WORK / "bin/large"), {}
    for path in paths:
        runs = json.loads(Path(path).read_text())
        for arm in dict.fromkeys(r["arm"] for r in runs):
            own = [r for r in runs if r["arm"] == arm]
            columns[f"{Path(path).stem}.{arm}.x{len(own)}"] = estimates(own)
    period = runs[0]["period"]
    level = {s: max(c[s][0] for c in columns.values()) for s in {s for c in columns.values() for s in c}}
    with open(out, "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["site_in_large", "function", "instruction", *columns])
        rest = {s for s, v in level.items() if v < 20 * period}
        for site in sorted(set(level) - rest, key=lambda s: (-level[s], s)):
            w.writerow([hex(int(site)) if site.isdigit() else site, locate(site, table),
                        code.get(int(site), "").split(" <")[0] if site.isdigit() else "",
                        *(round(c[site][0]) for c in columns.values())])
        w.writerow([f"{len(rest)} sites below {20 * period}", "", "",
                    *(round(sum(c[s][0] for s in rest)) for c in columns.values())])


def loop_events(run):
    """(events of the pooling loop, all others, offset of its head in a 64-byte line) of one pass, in M.

    Misses count at the back edge. Cycles count in the whole loop over the nine groups, the region
    8ef-a71 of the PERF-11 note, because a cycle sample lands some instructions late."""
    head, edge = hot_loop(WORK / "bin/large")
    nest = range(head - 0x970 + 0x8EF, head - 0x970 + 0xA71)
    own = sum(n for s, n in run["sites"].items()
              if s.isdigit() and (int(s) in nest if run["mode"] == "cycles" else int(s) == edge))
    arm, period = run["arm"], run["period"] / 1e6
    binary = {"lrg": "large", "fin": "final"}.get(arm[:3], "pad" + arm[1:3])
    return own * period, (run["inside"] - own) * period, hot_loop(WORK / "bin" / binary)[0] % 64


def layouts(path):
    """Misses or cycles of the pooling loop by layout, and offset 0 against the other offsets."""
    runs, groups = json.loads(Path(path).read_text()), {}
    print(f"M {runs[0]['mode']} of the pooling loop per pass")
    for arm in dict.fromkeys(r["arm"] for r in runs):
        own, rest, offsets = zip(*(loop_events(r) for r in runs if r["arm"] == arm))
        print(f"  {arm} offset {offsets[0]:2}  mean {mean(own):.3f}, sampling error"
              f" {sqrt(runs[0]['period'] / 1e6 * mean(own) / len(own)):.3f}, passes {[round(x, 3) for x in own]},"
              f" everything else {mean(rest):.3f}")
        groups.setdefault(arm[-3:].strip("_"), {True: [], False: []})[offsets[0] == 0].extend(own)
    parts = [contrast(g[True], g[False]) for g in groups.values()]
    for state, (d, e) in zip(groups, parts):
        print(f"  cache {state}: other offsets minus offset 0: {d:+.3f} +- {e:.3f}")
    print(f"  mean of the cache states: {mean(d for d, _ in parts):+.3f} +- {sqrt(sum(e * e for _, e in parts)) / len(parts):.3f}")


def write_loop(out, paths):
    with open(out, "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["session", "round", "arm", "loop_offset", "event", "loop_M", "everything_else_M"])
        for path in paths:
            for r in json.loads(Path(path).read_text()):
                own, rest, offset = loop_events(r)
                w.writerow([Path(path).stem, r["round"], r["arm"], offset, r["mode"], f"{own:.3f}", f"{rest:.3f}"])


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "show":
        show(sys.argv[2])
    elif len(sys.argv) >= 4 and sys.argv[1] == "csv":
        write_csv(sys.argv[2], sys.argv[3:])
    elif len(sys.argv) >= 4 and sys.argv[1] == "loop":
        write_loop(sys.argv[2], sys.argv[3:])
    elif len(sys.argv) == 3 and sys.argv[1] == "layouts":
        layouts(sys.argv[2])
    elif len(sys.argv) == 3 and sys.argv[1] == "records":
        records(Path(sys.argv[2]))
    elif len(sys.argv) == 3:
        collect(Path(sys.argv[1]), Path(sys.argv[2]))
    else:
        sys.exit(__doc__)
