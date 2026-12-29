#!/usr/bin/env python3
"""PERF-17. Run check first with rapfi_tests, then rss or cycles with the matching PGO engine.

Usage from Rapfi: python3 scripts/perf17.py check /absolute/path/to/rapfi_tests OUT
Use a new OUT for each invocation. Linux, 15x15, shipped Mix9SVQ files, no DB.
"""

import argparse
import csv
import os
import re
import select
import shlex
import subprocess
from pathlib import Path

from piskvork import MOVE, Rapfi, private_config

MIB = 1 << 20
STONES = [(7, 7), (6, 8), (9, 8)]
MEMORY = re.compile(r"ab-memory workers=(\d+) tt_kb=(\d+) slots=(\d+) entry_bytes=(\d+)")
HITS = re.compile(r"cache slots=\d+ bytes=\d+ probes=(\d+) hits=(\d+)")


def config(net, folder, reserve, enable):
    folder.mkdir()
    for model in [*net.glob("*.bin"), *net.glob("*.lz4")]:
        (folder / model.name).symlink_to(model.resolve())
    text = private_config(net / "config.toml")
    text = re.sub(r"(?m)^memory_reserved_mb = .*", f"memory_reserved_mb = {reserve}", text)
    text = text.replace("[search]\n", f"[search]\nbudgeted_policy_cache = {str(enable).lower()}\n")
    path = folder / "config.toml"
    path.write_text(text)
    return path


def setup(engine, workers, budget=128 * MIB):
    engine.send(f"INFO THREAD_NUM {workers}")
    engine.send(f"INFO MAX_MEMORY {budget}")
    engine.send("INFO SHOW_DETAIL 2")
    engine.send("INFO MAX_DEPTH 15")
    engine.synchronize(30)


def search(engine):
    move, lines = engine.search(STONES)
    assert move not in STONES and all(0 <= x < 15 for x in move)
    result = [
        line
        for line in lines
        if line.startswith(("INFO DEPTH ", "INFO TOTALNODES ", "INFO EVAL ", "INFO BESTLINE "))
    ]
    assert any(line.startswith("INFO BESTLINE ") for line in result)
    return result + [lines[-1]]


def plans(lines):
    return [tuple(map(int, m)) for m in MEMORY.findall("\n".join(lines))]


def benchmark_afterMaxMemory_usesSameBudget(engine):
    setup(engine, 3)
    engine.send("BENCH")
    lines = engine.read_reply(lambda s: "Hash:" in s, 300)
    layout = plans(lines)
    assert len(layout) == 10 and all(n == 1 for n, *_ in layout)
    assert [kb for _, kb, *_ in layout] == [62 * 1024] * 2 + [66 * 1024] * 2 + [62 * 1024] * 3 + [
        44 * 1024
    ] * 3
    assert [slots for _, _, slots, _ in layout] == [16384] * 2 + [0, 0] + [16384] * 6
    search(engine)
    assert [v[:3] for v in plans(engine.last_reply)] == [(3, 46 * 1024, 4096)] * 3


def benchmark_noLimit_preservesExistingCache(engine):
    engine.send("BENCH")
    lines = engine.read_reply(lambda s: "Hash:" in s, 300)
    assert any("Nodes: 3678521" in s for s in lines) and "6c2f3346" in lines[-1]
    assert [v[:3] for v in plans(lines)] == [(1, 16384, 16384)] * 10


def reloadConfig_capped_replansWithoutDefaultResize(engine, path):
    setup(engine, 1)
    engine.send("RELOADCONFIG config.toml")
    search(engine)
    assert [v[:3] for v in plans(engine.last_reply)] == [(1, 62 * 1024, 16384)]
    other = path.read_text().replace("memory_reserved_mb = 0", "memory_reserved_mb = 80")
    (path.parent / "changed.toml").write_text(other)
    engine.send("RELOADCONFIG changed.toml")
    search(engine)
    assert [v[:3] for v in plans(engine.last_reply)] == [(1, 34 * 1024, 16384)]


def think_autoReload_keepsBudget(engine, path):
    auto = path.read_text().replace(
        "reload_config_each_move = false", "reload_config_each_move = true"
    )
    (path.parent / "auto.toml").write_text(auto)
    engine.send("RELOADCONFIG auto.toml")
    engine.send("INFO HASH_SIZE 10001")
    for _ in range(2):
        search(engine)
        assert [v[:3] for v in plans(engine.last_reply)] == [(1, 10001, 16384)]


def worker_stats(lines, workers, tt, entries):
    layout = plans(lines)
    assert len(layout) == workers and all(v[:3] == (workers, tt, entries) for v in layout), layout
    counts = [tuple(map(int, m)) for m in HITS.findall("\n".join(lines))]
    assert bool(counts) == bool(entries)
    return (
        sum(v[2] * v[3] for v in layout),
        sum(p for p, h in counts),
        sum(h for p, h in counts),
    )


def search_cappedMix_hitsMatchUncached(results, hits):
    assert hits > 0 and results["B"] == results["C"]


def memory(pid, field):
    text = Path(f"/proc/{pid}/status").read_text()
    return int(re.search(rf"{field}:\s+(\d+)", text)[1])


def matrix(args):
    with (args.out / "matrix.csv").open("w") as log:
        out = csv.writer(log, lineterminator="\n")
        out.writerow(
            [
                "rule",
                "workers",
                "arm",
                "budget_bytes",
                "tt_kib",
                "cache_bytes",
                "probes",
                "hits",
                "setup_kib",
                "cold_kib",
                "loaded_kib",
                "search_kib",
                "move",
            ]
        )
        for rule in ("standard", "renju"):
            for n in (1, 3, 8):
                reserve = 24 + (36 if rule == "renju" else 18) + 10 * n
                slots = 16384 if n == 1 else 4096 if n == 3 else 0
                reduced = 128 - reserve - (14 if n == 1 else 10 if n == 3 else 0)
                results = {}
                arms = ["legacy", "A", "B", "C"] if slots else ["legacy", "C"]
                if n == 1:
                    arms += ["edge"]
                for arm in arms:
                    folder = args.out / f"{rule}-{n}-{arm}"
                    # A funds the same non-TT costs as C. B adds C's TT reduction to that reserve.
                    mb = {"legacy": 0, "A": reserve, "B": 128 - reduced, "C": 0, "edge": 0}[arm]
                    path = config(args.net, folder, mb, arm in ("C", "edge"))
                    tt = max(1, (reduced if arm == "C" else 128 - mb) * 1024)
                    granted = slots if arm == "C" else 0
                    budget = 128 * MIB
                    if arm == "edge":
                        budget = (reserve + 8) * MIB + 832
                        tt, granted = 8192, 1
                    with Rapfi(args.binary, path, rule) as engine:
                        setup(engine, n, budget)
                        pid = engine.proc.pid
                        start = memory(pid, "VmRSS")
                        engine.send("BEGIN")
                        cold = engine.read_reply(MOVE.fullmatch)
                        assert cold[-1] == "7,7" and any("weight loaded" in s for s in cold)
                        load = memory(pid, "VmHWM")
                        resident = memory(pid, "VmRSS")
                        Path(f"/proc/{pid}/clear_refs").write_text("5")
                        results[arm] = search(engine)
                        steady = memory(pid, "VmHWM")
                        lines = engine.last_reply
                        (folder / "reply.txt").write_text("\n".join(cold + lines) + "\n")
                        stats = ("", "", "")
                        if args.mode == "check":
                            stats = worker_stats(lines, n, tt, granted)
                            if n == 1 and arm == "C":
                                search_cappedMix_hitsMatchUncached(results, stats[2])
                        elif arm != "legacy":
                            assert max(load, steady) * 1024 <= budget, (
                                folder,
                                load,
                                steady,
                            )
                        out.writerow(
                            [
                                rule,
                                n,
                                arm,
                                budget,
                                tt,
                                *stats,
                                start,
                                load,
                                resident,
                                steady,
                                lines[-1],
                            ]
                        )
                        log.flush()
                if n == 1:
                    assert results["B"] == results["C"]


def wait_for_ack(reply):
    # Some perf versions write "ack\n\0". readline leaves the NUL for the next reply.
    if not select.select([reply], [], [], 10)[0]:
        raise TimeoutError("perf stat did not acknowledge the control command")
    line = reply.readline()
    if line.removeprefix(b"\0") != b"ack\n":
        raise RuntimeError(f"unexpected perf stat acknowledgement {line!r}")


def cycles(args):
    """Measure user-mode work from BOARD through reply, excluding startup and cold load."""
    paths = {
        arm: config(args.net, args.out / arm, mb, arm == "C")
        for arm, mb in (("A", 52), ("B", 66), ("C", 0))
    }
    with (args.out / "cycles.csv").open("w") as log:
        out = csv.writer(log, lineterminator="\n")
        events = ["cycles:u", "instructions:u", "branch-misses:u"]
        out.writerow(["round", "arm", "nodes", "move", *events])
        results = {}
        for i, order in enumerate(("ABC", "CBA", "BCA", "ACB", "CAB", "BAC")):
            for arm in order:
                procs = subprocess.check_output(["ps", "-eo", "comm="], text=True)
                if any(
                    s.startswith(("pbrain", "perf", "ninja", "clang", "rapfi_tests"))
                    for s in procs.splitlines()
                ):
                    raise RuntimeError("another measurement or build is active")
                trial = (args.out / f"{i}-{arm}").resolve()
                trial.mkdir()
                ctl, ack = trial / "control", trial / "ack"
                os.mkfifo(ctl)
                os.mkfifo(ack)
                launcher = trial / "timed"
                command = [
                    "perf",
                    "stat",
                    "-D",
                    "-1",
                    f"--control=fifo:{ctl},{ack}",
                    "-x,",
                    "-e",
                    ",".join(events),
                    "-o",
                    str(trial / "perf.csv"),
                    "--",
                    str(args.binary.resolve()),
                ]
                launcher.write_text("#!/bin/sh\nexec " + shlex.join(command) + ' "$@"\n')
                launcher.chmod(0o700)
                with (
                    open(ctl, "r+b", buffering=0) as send,
                    open(ack, "r+b", buffering=0) as reply,
                    Rapfi(launcher, paths[arm], "standard") as engine,
                ):
                    setup(engine, 1)
                    engine.send("INFO MAX_DEPTH 18")
                    engine.send("BEGIN")
                    engine.read_reply(MOVE.fullmatch)
                    send.write(b"enable\n")
                    wait_for_ack(reply)
                    result = search(engine)
                    send.write(b"disable\n")
                    wait_for_ack(reply)
                    (trial / "reply.txt").write_text("\n".join(engine.last_reply))
                ctl.unlink()
                ack.unlink()
                assert engine.proc.returncode == 0
                assert results.setdefault(arm, result) == result
                nodes = [int(s.split()[-1]) for s in result if s.startswith("INFO TOTALNODES ")][-1]
                rows = list(csv.reader((trial / "perf.csv").read_text().splitlines()))
                counters = {
                    r[2]: int(r[0])
                    for r in rows
                    if len(r) > 4 and r[2] in events and float(r[4]) == 100
                }
                out.writerow([i, arm, nodes, result[-1], *(counters[e] for e in events)])
                log.flush()
            assert results["B"] == results["C"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["check", "rss", "cycles"])
    parser.add_argument("binary", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--net", type=Path, default=Path("build/yixin-net"))
    args = parser.parse_args()
    args.out.mkdir()
    if args.mode == "check":
        # The test executable's protocol entry point loads config.toml from cwd.
        launcher = args.out / "diagnostic"
        launcher.write_text(
            "#!/bin/sh\nexport RAPFI_CACHE_STATS=1\nexec "
            + shlex.quote(str(args.binary.resolve()))
            + " --cache-bench\n"
        )
        launcher.chmod(0o700)
        args.binary = launcher.resolve()
        cfg = config(args.net, args.out / "bench", 0, True)
        with Rapfi(args.binary, cfg, "standard") as session:
            benchmark_noLimit_preservesExistingCache(session)
            benchmark_afterMaxMemory_usesSameBudget(session)
            reloadConfig_capped_replansWithoutDefaultResize(session, cfg)
            think_autoReload_keepsBudget(session, cfg)
    if args.mode == "cycles":
        cycles(args)
    else:
        matrix(args)
