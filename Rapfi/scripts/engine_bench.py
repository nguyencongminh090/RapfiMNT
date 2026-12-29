#!/usr/bin/env python3
"""Compare two engine binaries: search identity (verify) and speed (ab).

Usage (from Rapfi/):
  scripts/engine_bench.py verify <base-bin> <new-bin> [case...]
  scripts/engine_bench.py ab <base-bin> <new-bin> <label> <workload:pairs>...

verify  BENCH with the built-in config (classical AB), BENCH with the network config (NN AB) and
        single-thread fixed-node MCTS searches (three rules, edge cut on and off, VCN VC3 and VC2).
        Time and speed fields are masked. Exit code 1 on any difference. Cases (default all):
        classical net free-099 free-100 std-099 std-100 ren-099 ren-100 vc3-std vc2-std.
ab      Interleaved pairs under `perf stat`, order swapped on every pair. Workloads: classical, mix,
        mcts1t, mcts1t_free, mcts1t_ren, mcts4t. Prints the ratio of medians and the pair range.
        Refuses to run while another engine, perf or ninja runs (override: --force).
        For AB, perf counts the whole process including Move Bench. Nodes and NPS cover only
        Search Bench. See docs/notes/2026-12-26-perf09-node-cost.md before comparing trees.

Both binaries must come from the same preset. How to read the output: docs/process/measurement.md.

Environment:
  NET_DIR    network directory with config.toml, config_mcts.toml and weights (build/yixin-net)
  BENCH_DIR  work directory for configs, binary copies and logs (build/engine-bench).
             Two runs at the same time need two directories.
"""
import glob
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NET = os.path.abspath(os.environ.get("NET_DIR", f"{ROOT}/build/yixin-net"))
WORK = os.path.abspath(os.environ.get("BENCH_DIR", f"{ROOT}/build/engine-bench"))
EVENTS = ["cycles:u", "instructions:u", "branch-misses:u"]

# name: (config dir, rule, max nodes, INFO VCTHREAD)
GOLDENS = {
    "free-099": ("mcts-099", 0, 200000, 0),
    "free-100": ("mcts-100", 0, 200000, 0),
    "std-099": ("mcts-099", 1, 200000, 0),
    "std-100": ("mcts-100", 1, 200000, 0),
    "ren-099": ("mcts-099", 4, 200000, 0),
    "ren-100": ("mcts-100", 4, 200000, 0),
    "vc3-std": ("mcts-099", 1, 50000, 2),
    "vc2-std": ("mcts-099", 1, 50000, 1),
}
# name: (config dir, rule, max nodes, threads); None = BENCH
WORKLOADS = {
    "classical": ("classical", None, None, 1),
    "mix": ("net", None, None, 1),
    "mcts1t": ("mcts-099", 1, 250000, 1),
    "mcts1t_free": ("mcts-099", 0, 250000, 1),
    "mcts1t_ren": ("mcts-099", 4, 250000, 1),
    "mcts4t": ("mcts-099", 1, 600000, 4),
}


def setup():
    """Create the config directories. The network directory is only read."""
    net_cfg = open(f"{NET}/config.toml", encoding="utf-8").read()
    mcts_cfg = open(f"{NET}/config_mcts.toml", encoding="utf-8").read()
    cfgs = {"classical": None, "net": net_cfg}
    for name, mass in (("mcts-099", "0.99"), ("mcts-100", "1.0")):
        # Root prints by node count, never by time, so that the output is repeatable.
        keys = (
            "[search]\ntime_to_print_mcts_rootmoves = 99999999\n"
            f"nodes_to_print_mcts_rootmoves = 100000\nmcts_edge_policy_mass = {mass}\n"
        )
        cfgs[name], n = re.subn(r"(?m)^\[search\][ \t]*\n", keys, mcts_cfg)
        assert n == 1, "config_mcts.toml must have exactly one [search] table"
    for d, text in cfgs.items():
        os.makedirs(f"{WORK}/{d}", exist_ok=True)
        if text is None:
            continue
        open(f"{WORK}/{d}/config.toml", "w", encoding="utf-8").write(text)
        for w in glob.glob(f"{NET}/*.lz4") + glob.glob(f"{NET}/model*.bin"):
            link = f"{WORK}/{d}/{os.path.basename(w)}"
            if not os.path.lexists(link):
                os.symlink(w, link)


def install(path, name):
    """Copy the binary: the engine also loads a config.toml that sits next to it."""
    os.makedirs(f"{WORK}/bin", exist_ok=True)
    dst = f"{WORK}/bin/{name}"
    shutil.copy2(path, dst)
    return dst


def run_bench(cmd, cfg):
    p = subprocess.run(cmd, cwd=f"{WORK}/{cfg}", input="BENCH\n", text=True, timeout=600,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.stdout.splitlines()


def run_search(cmd, cfg, rule, nodes, threads=1, vcthread=0):
    msgs = ["START 15", f"INFO rule {rule}", f"INFO thread_num {threads}", f"INFO max_node {nodes}",
            "INFO timeout_turn 600000", "INFO timeout_match 0", "INFO time_left 2147483647"]
    if vcthread:
        msgs.append(f"INFO VCTHREAD {vcthread}")
    msgs += ["BOARD", "7,7,2", "6,8,1", "9,8,2", "DONE"]
    p = subprocess.Popen(cmd, cwd=f"{WORK}/{cfg}", text=True, bufsize=1, stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    p.stdin.write("\n".join(msgs) + "\n")
    p.stdin.flush()
    lines = []
    for line in p.stdout:
        lines.append(line.rstrip())
        # END sent before the move line would abort the search after about 100 nodes.
        if re.fullmatch(r"\d+,\d+", lines[-1].strip()):
            break
    try:
        p.stdin.write("END\n")
        p.stdin.flush()
        lines += p.stdout.read().splitlines()
    except BrokenPipeError:
        lines.append("engine exited early")
    p.wait(60)
    return lines


def signature(lines):
    text = "\n".join(lines)
    nodes, hsh = re.findall(r"Nodes: (\d+)", text), re.findall(r"Hash: (\w+)", text)
    return f"{nodes[-1]} / {hsh[-1]}" if nodes and hsh else "no BENCH result"


def mask(lines):
    text = "\n".join(lines)
    for pat, rep in ((r"Time \d+ms", "Time X"), (r"Speed \d+", "Speed X"), (r"\b\d+ms\b", "Xms"),
                     (r"time \d+", "time X"), (r"nps \d+", "nps X"), (r"n/ms \S+", "n/ms X"),
                     (r"\btm \d+", "tm X"), (r"weight loaded in \S+", "weight loaded in X")):
        text = re.sub(pat, rep, text)
    return text


def verify(base, new, cases):
    bins = {"base": install(base, "verify-base"), "new": install(new, "verify-new")}
    os.makedirs(f"{WORK}/verify", exist_ok=True)

    def job(case, side):
        cmd = ["nice", "-n", "10", bins[side]]
        if case in GOLDENS:
            cfg, rule, nodes, vc = GOLDENS[case]
            lines = run_search(cmd, cfg, rule, nodes, vcthread=vc)
            moved = any(re.fullmatch(r"\d+,\d+", l.strip()) for l in lines)
            result = mask(lines) if moved else "no move"
        else:
            result = signature(run_bench(cmd, case))
        open(f"{WORK}/verify/{case}.{side}.txt", "w").write(result + "\n")
        return result

    ok = True
    # Every case is single-threaded with a fixed budget, so parallel runs do not change the output.
    with ThreadPoolExecutor(4) as pool:
        futures = {(c, s): pool.submit(job, c, s) for c in cases for s in bins}
        for c in cases:
            b, n = futures[c, "base"].result(), futures[c, "new"].result()
            same = b == n and not b.startswith("no ")
            ok &= same
            detail = "" if c in GOLDENS and not b.startswith("no ") else f"  base {b} | new {n}"
            print(f"{c:10s} {'same' if same else 'DIFFERENT'}{detail if len(detail) < 200 else ''}",
                  flush=True)
    print("identical" if ok else f"NOT identical: diff the files in {WORK}/verify")
    return ok


def busy():
    out = subprocess.run(["ps", "-eo", "pid=,comm="], capture_output=True, text=True).stdout
    names = ("pbrain-rapfi", "perf", "ninja", "verify-", "ab-")
    return [l.strip() for l in out.splitlines() if l.split()[1].startswith(names)]


def trial(binary, wl, tag):
    cfg, rule, nodes, threads = WORKLOADS[wl]
    out = f"{WORK}/raw/{tag}.perf"
    cmd = ["perf", "stat", "-x,", "-e", ",".join(EVENTS), "-o", out, binary]
    lines = run_bench(cmd, cfg) if rule is None else run_search(cmd, cfg, rule, nodes, threads)
    open(f"{WORK}/raw/{tag}.log", "w").write("\n".join(lines))
    fields = [l.split(",") for l in open(out)]
    r = {f[2]: float(f[0]) for f in fields if len(f) > 2 and f[2] in EVENTS}
    if rule is None:
        r["sig"] = signature(lines)
    return r


def ab(base, new, label, specs):
    bins = {"base": install(base, "ab-base"), "new": install(new, "ab-new")}
    os.makedirs(f"{WORK}/raw", exist_ok=True)
    result = {}
    for wl, pairs in (s.split(":") for s in specs):
        runs = {"base": [], "new": []}
        for i in range(int(pairs)):
            for side in ("base", "new") if i % 2 == 0 else ("new", "base"):
                r = trial(bins[side], wl, f"{label}-{wl}-{i}-{side}")
                runs[side].append(r)
                print(f"  {wl} #{i} {side:4s} " + " ".join(f"{e} {r[e]/1e9:.3f}G" for e in EVENTS),
                      r.get("sig", ""), flush=True)
        for e in EVENTS:
            med = {s: statistics.median(r[e] for r in runs[s]) for s in runs}
            d = [(n[e] / b[e] - 1) * 100 for b, n in zip(runs["base"], runs["new"])]
            print(f"{wl:11s} {e:16s} {(med['new'] / med['base'] - 1) * 100:+.2f}%"
                  f"  (pairs {min(d):+.2f} to {max(d):+.2f}, n={len(d)})")
        result[wl] = runs
    json.dump(result, open(f"{WORK}/{label}.json", "w"), indent=1)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--force"]
    all_cases = ["classical", "net", *GOLDENS]
    if len(args) >= 3 and args[0] == "verify" and set(args[3:]) <= set(all_cases):
        setup()
        sys.exit(0 if verify(args[1], args[2], args[3:] or all_cases) else 1)
    if len(args) >= 5 and args[0] == "ab":
        if busy() and "--force" not in sys.argv:
            sys.exit("other load is running, timings would be wrong: " + "; ".join(busy()))
        setup()
        ab(args[1], args[2], args[3], args[4:])
        sys.exit(0)
    sys.exit(__doc__)
