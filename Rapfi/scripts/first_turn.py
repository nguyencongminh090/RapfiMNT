"""CMD-07. Audit frozen fixed-turn games or probe BOARD latency with a fresh engine per leg."""

import argparse
import json
import math
import re
import statistics
import time
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path

from piskvork import Rapfi


def first_turn_report(plan, openings, game):
    limit = plan["turn_ms"] * 1000
    opener = ("black", "white")[len(openings[game["opening_id"]]) % 2]
    result = {}
    first = "candidate" if opener == game["candidate"] else "base"
    for side in ("base", "candidate"):
        index = int(side != first)
        failure = game.get("failure", {})
        if index < len(game["turns"]):
            us = game["turns"][index]["us"]
            status = "ok"
            if us > limit + plan["grace_ms"] * 1000:
                status = "over_grace"
            elif us > limit:
                status = "late"
            result[side] = {"us": us, "status": status}
        elif failure.get("engine") == side:
            result[side] = {"status": failure["phase"], "failure": failure}
        else:
            result[side] = {"status": "missing"}
    return result


def summary(rows):
    times = sorted(r["us"] for r in rows if "us" in r)
    statuses = Counter(r["status"] for r in rows)
    result = {
        "statuses": dict(statuses),
        "replies": len(times),
        "late": statuses["late"] + statuses["over_grace"],
        "failures": statuses["startup"] + statuses["move"] + statuses["failure"],
    }
    if times:
        result.update(
            median_us=statistics.median(times),
            p95_us=times[math.ceil(0.95 * len(times)) - 1],
            max_us=times[-1],
        )
    return result


def timing(lines, us):
    """Decode the optional diagnostic patch. Millisecond rounding can give a negative residual."""
    stamps = {
        key: int(value)
        for line in lines
        if line.startswith("MESSAGE CMD07 ")
        for key, value in re.findall(r"(\w+) (\d+)", line)
    }
    if "search" not in stamps:
        return {}
    result = {
        "setup_ms": stamps["search"] - stamps["receive"],
        "parse_ms": stamps["parsed"] - stamps["receive"],
        "board_ms": stamps["ready"] - stamps["board"],
        "elapsed_ms": stamps["elapsed"],
        "cap_ms": stamps["cap"],
        "output_ms": stamps["flushed"] - stamps["output"],
        "residual_us": us - 1000 * (stamps["flushed"] - stamps["receive"]),
    }
    if "finished" in stamps:
        result.update(
            search_ms=stamps["finished"] - stamps["search"],
            report_ms=stamps["output"] - stamps["finished"],
        )
    return result


def probe(exe, config, plan, rule, positions):
    """Replay recorded inputs independently. Warm rows measure reuse, not game outcomes."""
    start = time.monotonic_ns()
    phase = "startup"
    engine = Rapfi(exe, config, rule)
    try:
        with engine:
            started = time.monotonic_ns()
            startup = engine.last_reply
            for key, value in (
                ("THREAD_NUM", plan["threads"]),
                ("PONDERING", 0),
                ("MAX_MEMORY", plan["memory_mb"] << 20),
                ("TIMEOUT_MATCH", 0),
                ("TIMEOUT_TURN", plan["turn_ms"]),
                ("MAX_NODE", 0),
            ):
                engine.send(f"INFO {key} {value}")
            engine.synchronize(60)
            ready = time.monotonic_ns()
            setup = {
                "start_us": (started - start) // 1000,
                "rule_and_info_us": (ready - started) // 1000,
                "startup": startup + engine.last_reply,
            }
            for phase, moves in zip(("cold", "warm"), positions):
                start = time.monotonic_ns()
                move, lines = engine.search(moves)
                us = (time.monotonic_ns() - start) // 1000
                engine.synchronize(60)
                depth = re.search(r"\bDepth (\d+)", "\n".join(lines))
                if list(move) in moves or not all(0 <= v < 15 for v in move):
                    raise ValueError("occupied or out of range")
                yield dict(
                    **setup,
                    phase=phase,
                    rule=rule,
                    us=us,
                    moves=moves,
                    status="late" if us > plan["turn_ms"] * 1000 else "ok",
                    depth=int(depth[1]) if depth else None,
                    lines=lines,
                    tail=engine.last_reply,
                    **timing(lines + engine.last_reply, us),
                )
    except (RuntimeError, OSError, ValueError) as error:
        yield {
            "phase": phase,
            "status": "failure",
            "error": str(error),
            "lines": engine.last_reply,
        }


def probe_leg(exe, config, plan, rule, game, opening_size, warm):
    ply = opening_size + (("black", "white")[opening_size % 2] != game["candidate"])
    if len(game["moves"]) < ply + 2 * warm:
        raise ValueError("record too short for requested replay")
    positions = [game["moves"][:ply]]
    if warm:
        positions.append(game["moves"][: ply + 2])
    return [
        dict(pair=game["pair"], color=game["candidate"], **row)
        for row in probe(exe, config, plan, rule, positions)
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("match", type=Path)
    parser.add_argument("--engine", type=Path)
    parser.add_argument("--config", type=Path)
    parser.add_argument("--limit", type=int)
    parser.add_argument(
        "--rules",
        nargs="+",
        choices=["standard", "freestyle", "renju"],
        default=["standard"],
    )
    parser.add_argument("--workers", type=int, default=1)
    parser.add_argument("--warm", action="store_true")
    args = parser.parse_args()
    if bool(args.engine) != bool(args.config):
        parser.error("supply both engine and config")
    raw = (args.match / "plan.json").read_bytes()
    plan = json.loads(raw)
    if plan.get("clock_ms") or not plan["turn_ms"]:
        parser.error("expected a fixed-turn plan")
    if (
        sha256((args.match / "book.json").read_bytes()).hexdigest()
        != plan["book_sha256"]
    ):
        raise ValueError("book mismatch")
    openings = {
        o["id"]: o["moves"] for o in json.loads((args.match / "book.json").read_text())
    }
    games = [
        json.loads(line)
        for line in (args.match / "games.jsonl").read_text().splitlines()
    ]
    schedule = {
        (s["pair"], c): s["opening_id"] for s in plan["schedule"] for c in s["colors"]
    }
    reports = []
    jobs = []
    for game in games[: args.limit]:
        if game["plan_sha256"] != sha256(raw).hexdigest():
            raise ValueError("plan mismatch")
        if schedule.pop((game["pair"], game["candidate"])) != game["opening_id"]:
            raise ValueError("schedule mismatch")
        opening = openings[game["opening_id"]]
        if game["moves"][: len(opening)] != opening:
            raise ValueError("opening mismatch")
        if not args.engine:
            reports.append(first_turn_report(plan, openings, game))
            continue
        for rule in args.rules:
            jobs.append(
                (args.engine, args.config, plan, rule, game, len(opening), args.warm)
            )
    if jobs:
        with ThreadPoolExecutor(args.workers) as pool:
            for rows in pool.map(lambda job: probe_leg(*job), jobs):
                for row in rows:
                    print(json.dumps(row), flush=True)
    if not args.engine:
        for side in ("base", "candidate"):
            print(side, summary([r[side] for r in reports]))
        print("unread legs", len(schedule))


if __name__ == "__main__":
    main()
