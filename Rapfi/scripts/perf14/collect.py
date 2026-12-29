#!/usr/bin/env python3
"""PERF-14 runs. Linux, from Rapfi/. One engine at a time, pinned to CPU 2.

  scripts/perf14/collect.py freeze            copy the binaries, record digests and the host
  scripts/perf14/collect.py run NAME ROUNDS [core|cost|misses|cycles|lbr] ARM...
                                              interleaved rounds, order reversed on even rounds

The binaries stay untouched. shim.c switches the cache off at its allocation and reads one counter
group per thread at the clock calls around each search. Every run is kept in NAME.jsonl. A run with
a changed signature, an unexpected cache state or a partly counted event stops the session.
"""

import json
import os
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
WORK = Path(os.environ.get("PERF14_DIR", ROOT / "build/perf14")).resolve()
os.environ.setdefault("BENCH_DIR", str(WORK / "bench"))
sys.path[:0] = [str(HERE), str(ROOT / "scripts")]

import engine_bench  # noqa: E402
from analysis import COUNTERS, parse_log, parse_stat, windows  # noqa: E402

SIGNATURE = "3678521 / 6c2f3346"
CPU, SIBLING = 2, 6
# Arm: (binary, cache switch, INFO MAX_MEMORY before BENCH). Equal name lengths keep argv and the
# environment the same size in every arm.
ARMS = {
    "ref_on_": ("ref__", "on_", False),
    "lrg_on_": ("large", "on_", False),
    "lrg_off": ("large", "off", False),
    "fin_on_": ("final", "on_", False),
    "fin_off": ("final", "off", False),
    "fin_cap": ("final", "on_", True),
    "ref_cap": ("ref__", "on_", True),
}
# Layouts of pad.py, for example pad03 -> p03_on_ and p03_off.
for pad in sorted(p.name for p in (WORK / "bin").glob("pad??")):
    ARMS |= {f"p{pad[3:]}_on_": (pad, "on_", False), f"p{pad[3:]}_off": (pad, "off", False)}
SOURCES = {"ref__": "ref", "large": "large.bin", "final": "final.bin"}
# perf type:config of the shim's group. cost, in order: cycles, branch-misses, int_misc.recovery_cycles,
# int_misc.clear_resteer_cycles, machine_clears.count, uops_issued.any, uops_retired.slots,
# topdown.slots (fixed counter). Raw encodings are for Ice Lake and Tiger Lake, check perf list
# --details elsewhere. The cost group and the NMI watchdog fill the counters, so it runs alone.
GROUPS = {"core": "0:0,0:1,0:4,0:5", "cost": "0:0,0:5,4:10d,4:800d,4:10401c3,4:10e,4:2c2,4:400"}
COST = ("cycles", "misses", "recovery", "resteer", "clears", "issued", "retired", "slots")
PERIOD = {"misses": 1009, "cycles": 300007, "lbr": 1009}


def build_shim(out):
    subprocess.run(["clang", "-O2", "-Wall", "-Werror", "-fPIC", "-shared", "-fno-omit-frame-pointer",
                    str(HERE / "shim.c"), "-o", str(out)], check=True)


def sha256(path):
    return subprocess.run(["sha256sum", str(path)], capture_output=True, text=True, check=True).stdout.split()[0]


def symbols(binary):
    """now()'s return address and the span of Command::benchmark, as offsets from the load base."""
    span, ret = None, None
    for line in subprocess.run(["nm", "-S", str(binary)], capture_output=True, text=True, check=True).stdout.splitlines():
        f = line.split()
        if len(f) == 4 and f[3].startswith("_ZN7Command9benchmarkE"):
            span = (int(f[0], 16), int(f[0], 16) + int(f[1], 16))
        if len(f) == 4 and f[3] == "_Z3nowv":
            ret = int(f[0], 16) + 6  # push %rax (1 byte), call rel32 (5 bytes)
    assert span and ret, f"symbols missing in {binary}"
    return span, ret


def hot_loop(binary):
    """Head and back edge of the pooling loop in Accumulator::move<VQMapping>, relative to the load base.

    The offsets hold for the PERF-13 builds and their relinked layouts, whose code is identical."""
    for line in subprocess.run(["nm", str(binary)], capture_output=True, text=True, check=True).stdout.splitlines():
        if line.endswith("_ZN10Evaluation7mix9svq11Accumulator4moveINS0_9VQMappingEEEvRKNS0_6WeightIT_EE5Colorii"):
            start = int(line.split()[0], 16)
            return start + 0x970, start + 0x9E4


def busy(cpu):
    for line in open("/proc/stat"):
        if line.startswith(f"cpu{cpu} "):
            t = list(map(int, line.split()[1:9]))
            return sum(t) - t[3] - t[4], sum(t)


def launch(name, tag, arm, mode):
    """One BENCH process. mode picks the shim group and the perf tool."""
    binary, cache, capped = ARMS[arm]
    path = WORK / "bin" / binary
    out = WORK / name
    log = out / f"{tag}.log"
    engine = ["taskset", "-c", str(CPU), "env", f"LD_PRELOAD={WORK / 'shim.so'}", f"P14_CACHE={cache}",
              f"P14_LOG={log}", f"P14_EVENTS={GROUPS['cost' if mode == 'cost' else 'core']}", str(path)]
    perf = []
    if mode == "core":
        perf = ["perf", "stat", "-x,", "-e", "cycles:u,instructions:u,branches:u,branch-misses:u",
                "-o", str(out / f"{tag}.stat"), "--"]
    elif mode != "cost":
        event = "cycles:u" if mode == "cycles" else "br_misp_retired.all_branches:upp"
        perf = ["perf", "record", "--clockid", "mono", "-e", event, "-c", str(PERIOD[mode]),
                "-o", str(out / f"{tag}.data"), *(["-j", "any,u"] if mode == "lbr" else []), "--"]
    text = ("INFO MAX_MEMORY 67108864\n" if capped else "") + "BENCH\n"
    before = {c: busy(c) for c in (CPU, SIBLING)}
    load, began = os.getloadavg()[0], datetime.now().isoformat(timespec="seconds")
    p = subprocess.run(perf + engine, cwd=WORK / "bench/net", input=text, text=True, timeout=300,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    after = {c: busy(c) for c in (CPU, SIBLING)}
    (out / f"{tag}.out").write_text(p.stdout)
    (out / f"{tag}.err").write_text(p.stderr)
    if p.returncode:
        raise RuntimeError(f"{tag}: exit {p.returncode}\n{p.stderr[-2000:]}")
    row = dict(session=name, tag=tag, arm=arm, binary=binary, cache=cache.rstrip("_"), capped=capped,
               mode=mode, began=began, load1=round(load, 2))
    for c, key in ((CPU, "cpuBusy"), (SIBLING, "siblingBusy")):
        row[key] = round((after[c][0] - before[c][0]) / (after[c][1] - before[c][1]), 4)
    row.update(check(path, p.stdout, parse_log(log.read_text()), cache, capped, mode))
    if mode == "core":
        row["process"] = parse_stat((out / f"{tag}.stat").read_text())
    return row


def check(path, stdout, log, cache, capped, mode):
    """Signature, cache state and windows of one run, then worker and caller counts inside them."""
    signature = engine_bench.signature(stdout.splitlines())
    if signature != SIGNATURE:
        raise RuntimeError(f"signature {signature}")
    expected = 0 if path.name == "ref__" or capped else 10
    refused = expected if cache == "off" else 0
    if (log["requests"], log["refused"]) != (expected, refused):
        raise RuntimeError(f"cache requests {log['requests']}, refused {log['refused']}")
    ms = int(re.findall(r"Total Time \(ms\): (\d+)", stdout)[-1])
    span, ret = symbols(path)
    own = [c for c in log["calls"] if c["tid"] == log["pid"] and span[0] <= c["outer"] < span[1]]
    if len(own) != 40 or any(c["ret"] != ret for c in own):
        raise RuntimeError(f"{len(own)} benchmark clock calls")
    spans = windows(log["calls"], log["pid"], span, ms)
    names = COST if mode == "cost" else COUNTERS
    total = {t: [sum(w["counters"][t][i] for w in spans) for i in range(len(names))]
             for t in spans[0]["counters"]}
    others = {t: v for t, v in total.items() if t != log["pid"]}
    worker = max(others, key=lambda t: others[t][0])
    if any(v[0] for t, v in others.items() if t != worker):
        raise RuntimeError("a second thread ran inside the windows")
    move = [sum(b["reads"][log["pid"]][i] - a["reads"][log["pid"]][i]
                for a, b in zip(own[:20:2], own[1:20:2])) for i in range(len(names))]
    return dict(signature=signature, searchMs=ms, requests=log["requests"], refused=log["refused"],
                worker=worker, caller=log["pid"],
                spans=[[w["start"], w["stop"]] for w in spans],
                workerWindow=dict(zip(names, total[worker])),
                callerWindow=dict(zip(names, total[log["pid"]])),
                moveBench=dict(zip(names, move)))


def freeze():
    (WORK / "bin").mkdir(parents=True, exist_ok=True)
    build_shim(WORK / "shim.so")
    engine_bench.setup()
    lines = [f"date {datetime.now().isoformat(timespec='seconds')}"]
    for name, source in SOURCES.items():
        src = ROOT / "build/perf13" / source
        subprocess.run(["cp", "--preserve=mode,timestamps", str(src), str(WORK / "bin" / name)], check=True)
        assert sha256(src) == sha256(WORK / "bin" / name)
        lines.append(f"binary {name} {sha256(src)} build/perf13/{source}")
    tracked = subprocess.run(
        "git ls-files -z -- . ':!docs' ':!TODO.md' ':!instruction.md' ':!scripts/perf14'"
        " | sort -z | xargs -0 sha256sum | sha256sum",
        shell=True, cwd=ROOT, capture_output=True, text=True, check=True).stdout.split()[0]
    lines.append(f"sources (tracked files, working tree) {tracked}")
    snapshot = ROOT / "build/perf13/final"
    differ = subprocess.run(
        ["diff", "-rq", *(f"--exclude={x}" for x in ("build", "docs", ".codegraph", ".ruff_cache", "__pycache__",
                                                     "perf14", "TODO.md", "instruction.md")), ".", str(snapshot)],
        cwd=ROOT, capture_output=True, text=True).stdout.strip()
    lines.append(f"difference to build/perf13/final: {differ or 'none'}")
    net = Path(engine_bench.NET)
    for f in ["config.toml", *sorted(p.name for p in [*net.glob("*.lz4"), *net.glob("model*.bin")])]:
        lines.append(f"network {f} {sha256(net / f)}")
    for title, cmd in {
        "clang": "clang++ --version | head -1", "ld": "ld --version | head -1", "perf": "perf --version",
        "kernel": "uname -r", "cpu": "grep -m1 'model name' /proc/cpuinfo", "microcode": "grep -m1 microcode /proc/cpuinfo",
        "power limits uW": "cat /sys/class/powercap/intel-rapl:0/constraint_*_power_limit_uw | xargs",
        "governor": f"cat /sys/devices/system/cpu/cpu{CPU}/cpufreq/scaling_governor",
        "siblings": f"cat /sys/devices/system/cpu/cpu{CPU}/topology/thread_siblings_list",
        "aslr": "cat /proc/sys/kernel/randomize_va_space", "nmi_watchdog": "cat /proc/sys/kernel/nmi_watchdog",
        "uptime": "uptime",
    }.items():
        out = subprocess.run(cmd, shell=True, capture_output=True, text=True).stdout.strip()
        lines.append(f"{title}: {out}")
    text = "\n".join(lines) + "\n"
    (WORK / "freeze.txt").write_text(text)
    print(text, end="")


def session(name, rounds, mode, arms):
    if engine_bench.busy():
        sys.exit("other load is running: " + "; ".join(engine_bench.busy()))
    (WORK / name).mkdir(parents=True, exist_ok=True)
    path = WORK / f"{name}.jsonl"
    if path.exists():
        sys.exit(f"{path} exists, choose a new session name")
    with path.open("w") as f:
        for r in range(1, rounds + 1):
            order = list(arms) if r % 2 else list(reversed(arms))
            for position, arm in enumerate(order, 1):
                row = launch(name, f"{r:02d}-{arm}", arm, mode)
                row.update(round=r, position=position)
                f.write(json.dumps(row) + "\n")
                f.flush()
                shown = row.get("process", {}) | {"worker." + k: v for k, v in row["workerWindow"].items()}
                print(row["began"], row["tag"], row["signature"], f"{row['searchMs']} ms",
                      *(f"{k} {v / 1e6:.2f}M" for k, v in shown.items()),
                      f"sibling {row['siblingBusy']:.2f}", flush=True)
                time.sleep(1)
    print(f"done {datetime.now().isoformat(timespec='seconds')}")


if __name__ == "__main__":
    if sys.argv[1:2] == ["freeze"]:
        freeze()
    elif len(sys.argv) >= 6 and sys.argv[1] == "run" and set(sys.argv[5:]) <= set(ARMS):
        session(sys.argv[2], int(sys.argv[3]), sys.argv[4], sys.argv[5:])
    else:
        sys.exit(__doc__)
