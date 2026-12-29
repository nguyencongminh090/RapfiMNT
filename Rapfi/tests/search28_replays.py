"""SEARCH-28. Replay the same Standard boards at several thread counts, one run at a time.

  PYTHONPATH=scripts python3 tests/search28_replays.py run ENGINE GAMES ARMS OUT \
      --clock 10000 100 --threads 1 2 4 8 --arms off block plan half all
  PYTHONPATH=scripts python3 tests/search28_replays.py report OUT
  PYTHONPATH=scripts python3 tests/search28_replays.py tail OUT...

ARMS/<arm> is a private network directory with untransformed coordinates. Thread count 0 leaves the
choice to its config. Every run waits for an idle CPU and logs the load. `report` compares each run
with the `off` run of the same clock and thread count. It also splits the time of an engine that has
tests/experiments/search28-timing.patch. `tail` pools repeated runs with a fixed low balance
(`run --bank 137`) and shows how far late stops cut into the reserve.
"""

import argparse
import json
import math
import statistics
import subprocess
import sys
import time
from pathlib import Path

from search25_replay import check_blocks

REPLAY = Path(__file__).resolve().parents[1] / "scripts" / "search25_replay.py"


def busy():
    """Share of all logical CPUs in use during one second."""

    def sample():
        fields = [int(x) for x in Path("/proc/stat").read_text().splitlines()[0].split()[1:]]
        return sum(fields[:8]), fields[3] + fields[4]

    total, idle = sample()
    time.sleep(1)
    total, idle = (b - a for a, b in zip((total, idle), sample()))
    return 1 - idle / total


def run(args):
    args.out.mkdir(parents=True, exist_ok=True)
    base, inc = args.clock
    for threads in args.threads:
        for arm in args.arms:
            deadline = time.monotonic() + 300
            while (load := busy()) > args.max_load:
                if time.monotonic() > deadline:
                    raise SystemExit(f"the CPU stayed busy: {load:.0%}")
            name = f"{base}+{inc}-{threads}t-{arm}"
            command = [sys.executable, "-B", REPLAY, args.engine.resolve(), args.games.resolve()]
            command += [str(base), str(inc), "--threads", str(threads), "--pick", args.pick]
            command += ["--memory", str(args.memory)]
            command += ["--bank", str(args.bank)] if args.bank else []
            start = time.monotonic()
            with (args.out / f"{name}.jsonl").open("x") as log:
                subprocess.run(command, cwd=args.arms_dir / arm, stdout=log, check=True)
            row = dict(run=name, load=round(load, 3), seconds=round(time.monotonic() - start, 1))
            print(json.dumps(row), flush=True)
            with (args.out / "load.log").open("a") as log:
                print(json.dumps(row), file=log)


def quantiles(values):
    values = sorted(values)
    at = lambda p: values[min(len(values) - 1, math.ceil(p * len(values)) - 1)]  # noqa: E731
    return f"{at(0.5):7.2f} {at(0.95):7.2f} {values[-1]:7.2f}"


def split(rows):
    """Where the time goes. Loading the network in the first request of a game is left out."""
    seen, turns = set(), []
    for r in rows:
        if r["game"] in seen and r["trace"]["dispatch"] > 0:
            turns.append(r)
        seen.add(r["game"])
    for name, forced in (("blocks", True), ("others", False)):
        t = [(r, r["trace"]) for r in turns if r["forced"] == forced]
        if not t:
            continue
        ends = [x["stop"] if x["stop"] > 0 else x["main_end"] for _, x in t]
        scored = [x for _, x in t if x["first"] > 0]
        print(f"    {name}: n {len(t)}, active workers {sorted({x['active'] for _, x in t})}")
        for label, values in (
            ("setup", [x["dispatch"] for _, x in t]),
            ("search", [x["main_end"] - x["dispatch"] for _, x in t]),
            ("  first pass completed", [x["first"] - x["dispatch"] for x in scored]),
            ("  after the last full pass", [x["main_end"] - x["last"] for x in scored]),
            ("drain, stop to last idle", [max(0, x["idle"] - e) for (_, x), e in zip(t, ends)]),
            ("reply outside the engine", [1000 * r["used"] - x["output"] for r, x in t]),
        ):
            print(f"      {label:26} ms p50/p95/max {quantiles([v / 1000 for v in values])}")
        late = [x["stop"] / 1000 - x["max"] for _, x in t if x["cause"] == 2]
        if late:
            print(f"      {'hard stop after the cap':26} ms p50/p95/max {quantiles(late)}")
    checks = [r["trace"] for r in turns if r["trace"]["checks"]]
    if checks:
        n, mature, pool, main = (
            sum(x[k] for x in checks) for k in ("checks", "eligible", "dominant", "dominant_main")
        )
        shares = [statistics.median(x[k] for x in checks) for k in ("share", "share_main")]
        print(
            f"    stop checks {n}, mature {mature}, leader above 88%: {pool} as used, {main} by the "
            f"main thread alone; median last share {shares[0]:.3f} / {shares[1]:.3f}"
        )
        print(
            f"    accounting: rows {statistics.median(x['prepare_ns'] for x in checks) / 1000:.1f} us "
            f"per move, shares {sum(x['share_ns'] for x in checks) / n:.0f} ns per check"
        )


def report(args):
    print("clock threads arm: turns blocks losses | block share, ms p50/max, passes | min margin |")
    print("  first-20 ms, depth, passes | left | changed replies | peak MB")
    for path in sorted(args.out.glob("*.jsonl")):
        clock, threads, arm = path.stem.split("-", 2)
        rows = [json.loads(line) for line in path.read_text().splitlines()]
        blocks = [r for r in rows if r["forced"]]
        searched = [r for r in rows if r["passes"]]
        ends = {r["game"]: r["left"] for r in rows}
        early = {}
        for r in rows:
            early.setdefault(r["game"], []).append(r["used"])
        early = [used for turns in early.values() for used in turns[:5]]
        control = (
            args.out / f"{clock}-{threads}-off{'-auto' if arm.endswith('-auto') else ''}.jsonl"
        )
        changed, verdict = "", ""
        if control.exists() and control != path:
            base = [json.loads(line) for line in control.read_text().splitlines()]
            pairs = zip(base, rows, strict=True)
            changed = f"changed {sum(a['move'] != b['move'] for a, b in pairs)}"
            if all(r["passes"] == 1 for r in blocks):
                verdict = f", one scored pass each, share {check_blocks(base, rows):.3%} accepted"
        share = sum(r["used"] for r in blocks) / sum(r["used"] for r in rows)
        spent = [r["used"] for r in blocks]
        print(
            f"{clock} {threads} (pool {sorted({r['threads'] for r in rows})}) {arm}: {len(rows)} "
            f"{len(blocks)} {sum(r['margin'] <= 0 for r in rows)} | {share:.3%}, "
            f"{statistics.median(spent):.1f}/{max(spent):.1f}, "
            f"{sorted({r['passes'] for r in blocks})[:3]}{verdict} | "
            f"{min(r['margin'] for r in rows):.1f} | {statistics.mean(early):.0f}, "
            f"{statistics.mean(int(r['depth']) for r in searched):.2f}, "
            f"{statistics.mean(r['passes'] for r in searched):.2f} | "
            f"{min(ends.values()):.0f}..{max(ends.values()):.0f} | {changed} | "
            f"{max(r['peak_kb'] for r in rows) / 1024:.0f}"
        )
        if "trace" in rows[0]:
            split(rows)


def tail(args):
    """The first turn of a game also loads the network, so it is left out."""
    pools = {}
    for path in sorted(path for out in args.out for path in out.glob("*.jsonl")):
        warm = {}
        for line in path.read_text().splitlines():
            row = json.loads(line)
            warm.setdefault(row["game"], []).append(row)
        pools.setdefault(path.stem, []).extend(r for turns in warm.values() for r in turns[1:])
    print(
        "run: turns, unscored | ms left after the reply, min p0.1 p1 p5 p50 | turns below 20/10/0"
    )
    print("  main thread ready but without a CPU, ms p50/p95/max. Late means less than 25 ms left")
    for name, rows in sorted(pools.items()):
        left = sorted(r["margin"] for r in rows)
        points = [left[0], *(left[int(p * len(left))] for p in (0.001, 0.01, 0.05, 0.5))]
        print(
            f"{name}: {len(rows)}, {sum(not r['passes'] for r in rows)} | "
            f"{' '.join(f'{p:.1f}' for p in points)} | "
            f"{'/'.join(str(sum(m < limit for m in left)) for limit in (20, 10, 0))}"
        )
        for label, late in (("late", True), ("others", False)):
            waits = [r["wait_ms"] for r in rows if "wait_ms" in r and (r["margin"] < 25) == late]
            if waits:
                print(f"    {label}: {len(waits)} turns, waited {quantiles(waits)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    cmd = commands.add_parser("run")
    for name in ("engine", "games", "arms_dir", "out"):
        cmd.add_argument(name, type=Path)
    cmd.add_argument("--clock", type=int, nargs=2, required=True, metavar=("BASE", "INC"))
    cmd.add_argument("--threads", type=int, nargs="+", default=[1, 2, 4, 8])
    cmd.add_argument("--arms", nargs="+", required=True)
    cmd.add_argument("--pick", default="0,1,3,13")
    cmd.add_argument("--memory", type=int, default=64, help="MiB")
    cmd.add_argument("--bank", type=int, help="ms, reported on every turn")
    cmd.add_argument("--max-load", type=float, default=0.15)
    commands.add_parser("report").add_argument("out", type=Path)
    commands.add_parser("tail").add_argument("out", type=Path, nargs="+")
    args = parser.parse_args()
    {"run": run, "report": report, "tail": tail}[args.command](args)


if __name__ == "__main__":
    main()
