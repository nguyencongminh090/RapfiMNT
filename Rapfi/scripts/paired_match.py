# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Scheduling and audit adapted 2026-12-26 for Rapfi from Momoku's
# scripts/momoku_tune.py (ec762459). GPL v3, without warranty. See ../../Copying.txt.
# Game clocks added 2026-12-28 (TEST-04).
"""Run or independently replay one TEST-01 book with paired pentanomial SPRT."""

import argparse
import json
import subprocess
import tempfile
from collections import Counter, deque
from concurrent.futures import ThreadPoolExecutor
from dataclasses import asdict
from hashlib import sha256
from pathlib import Path

from match_game import (
    COLORS,
    Referee,
    freeze_engine,
    play_opening_pair,
    validate_moves,
    verify_game,
)
from opening_books import FAMILIES, position_key, replay
from sprt import compute_pentanomial_sprt

POLICY = {
    "schema": "rapfi-paired-v1",
    "board_size": 15,
    "elo_model": "logistic",
    "pseudocount": 0.1,
    "adjudication": "first five, else draw at cap/full/no legal move",
    "failure_policy": "exclude pair, stop, invalidate even on late failures",
}
# Only plans with a game clock have these keys. Older plans must keep their bytes and digests.
CLOCK_POLICY = POLICY | {
    "schema": "rapfi-game-clock-v1",
    "clock_policy": "late at min(base, balance) + grace, before any credit; a flag voids the pair",
}
CLOCK_KEYS = {"clock_ms", "inc_ms", "clock_policy"}
UNLIMITED_MS = 2147483647  # TIME_LEFT with this value means no limit.


def encode(data):
    return (
        json.dumps(data, sort_keys=True, separators=(",", ":"), allow_nan=False) + "\n"
    ).encode()


def make_schedule(book, seed, count):
    if not isinstance(book, list) or not 1 <= count <= len(book):
        raise ValueError("expected enough openings for the declared cap")
    source = book[0]
    if (
        source["family"] not in FAMILIES
        or source["rule"] != source["family"].removeprefix("uho_")
        or source["split"] not in ("stc", "ltc")
        or not source["file"]
    ):
        raise ValueError("invalid TEST-01 book metadata")
    seen, positions = set(), set()
    for opening in book:
        if any(source[k] != opening[k] for k in ("file", "family", "rule", "split")):
            raise ValueError("mixed books")
        ident = opening["id"]
        validate_moves(opening["moves"])
        key = position_key(opening["rule"], opening["moves"])
        if not isinstance(ident, str) or not ident.strip() or ident in seen or key in positions:
            raise ValueError(f"invalid or duplicate opening: {ident}")
        seen.add(ident)
        positions.add(key)
    # Stable across Python versions and independent of input file order.
    order = sorted(seen, key=lambda ident: sha256(encode([seed, ident])).digest())
    return [
        {"pair": i, "opening_id": ident, "colors": list(COLORS if i % 2 else COLORS[::-1])}
        for i, ident in enumerate(order[:count], 1)
    ]


def score_pair(games):
    if len(games) != 2 or {g["candidate"] for g in games} != set(COLORS):
        return None
    points = []
    for game in games:
        if "failure" in game or game.get("forfeit"):
            return None
        if game["end"] == "draw" and game["winner"] is None:
            points.append(1)
        elif game["end"] == "five" and game["winner"] in COLORS:
            points.append(2 if game["candidate"] == game["winner"] else 0)
        else:
            return None
    return sum(points), points.count(2), points.count(1), points.count(0)


def statistics(plan, bins, wins, draws, losses):
    return compute_pentanomial_sprt(
        bins, wins, draws, losses, plan["elo0"], plan["elo1"], plan["alpha"], plan["beta"]
    )


def validate_clock(plan):
    """A game clock needs a base, and every balance the engine can be told must be finite."""
    if any(type(plan[k]) is not int for k in ("clock_ms", "inc_ms", "grace_ms", "timeout_ms")):
        raise ValueError("game clock times must be whole milliseconds")
    if plan["clock_ms"] <= 0 or min(plan["inc_ms"], plan["grace_ms"]) < 0:
        raise ValueError("expected a positive base with nonnegative increment and grace")
    if plan["turn_ms"] or plan["nodes"]:
        raise ValueError("a game clock excludes fixed turns and nodes")
    credits = (plan["draw_ply"] + 1) // 2  # Most moves of one color, whatever the opening.
    if plan["clock_ms"] + plan["inc_ms"] * credits >= UNLIMITED_MS:
        raise ValueError(f"balances could reach the unlimited value {UNLIMITED_MS}")
    if plan["timeout_ms"] <= plan["clock_ms"] + plan["grace_ms"]:
        raise ValueError("timeout-ms must be longer than base plus grace to see a late reply")


def validate_plan(plan, raw, checker, *, preparing=False):
    game_clock = "clock_ms" in plan
    policy = CLOCK_POLICY if game_clock else POLICY
    if any(plan[k] != v for k, v in policy.items()) or (not game_clock and CLOCK_KEYS & set(plan)):
        raise ValueError("unknown match policy")
    if (
        sha256(raw).hexdigest() != plan["book_sha256"]
        or sha256(checker.read_bytes()).hexdigest() != plan["checker_sha256"]
    ):
        raise ValueError("book or referee digest mismatch")
    if game_clock:
        validate_clock(plan)
    if (
        not 1 <= plan["min_pairs"] <= plan["max_pairs"]
        or plan["workers"] < 1
        or type(plan["threads"]) is not int
        or not 1 <= plan["threads"] <= 256
        or plan["timeout_ms"] <= 0
        or plan["memory_mb"] < 10
        or not 1 <= plan["draw_ply"] <= 225
        or min(plan["nodes"], plan["turn_ms"], plan["grace_ms"]) < 0
        or (not game_clock and bool(plan["turn_ms"]) == bool(plan["nodes"]))
    ):
        raise ValueError("invalid pair limits, resources or clock")
    statistics(plan, [0] * 5, 0, 0, 0)
    book = json.loads(raw)
    schedule = make_schedule(book, plan["seed"], plan["max_pairs"])
    source = {k: book[0][k] for k in ("rule", "family", "split", "file")}
    if preparing:
        plan.update(schedule=schedule, source=source)
    elif schedule != plan["schedule"] or source != plan["source"]:
        raise ValueError("changed schedule")
    # Check even unselected records before starting either playing engine.
    replies = replay(checker, [(o["rule"], o["moves"]) for o in book])
    for opening, reply in zip(book, replies, strict=True):
        if reply != "OK" or len(opening["moves"]) >= plan["draw_ply"]:
            raise ValueError(f"invalid opening or ply cap at {opening['id']}: {reply}")
    return {o["id"]: o for o in book}


class Match:
    """Consume exactly one scheduled prefix. Account for in-flight games separately."""

    def __init__(self, plan):
        self.plan = plan
        self.plan_id = sha256(encode(plan)).hexdigest()
        self.stats = statistics(plan, [0] * 5, 0, 0, 0)
        self.stop = None
        self.late = []
        self.failures = Counter()
        self.excluded = []
        self.digest = sha256()
        # Game clocks only. Never part of the strength statistics.
        self.time_losses = {"prefix": Counter(), "late": Counter()}
        self.clock_result = {
            k: dict.fromkeys(("wins", "draws", "losses"), 0) for k in self.time_losses
        }

    def advance(self, index, games):
        part = "late" if self.stop else "prefix"
        for game in games:
            self.digest.update(encode(game))
            if "failure" in game:
                f = game["failure"]
                self.failures[f"{f['engine']}/{f['color']}"] += 1
                continue
            if "forfeit" in game:
                f = game["forfeit"]
                self.time_losses[part][f"{f['engine']}/{f['color']}"] += 1
            points = "draws" if game["winner"] is None else "wins"
            if points == "wins" and game["winner"] != game["candidate"]:
                points = "losses"
            self.clock_result[part][points] += 1
        score = score_pair(games)
        if score is None:
            self.excluded.append(index)
        if self.stop:
            self.late.append(index)
            return
        if score is None:
            self.stop = index
            self.stats.status = "INVALID"
            return
        i, w, d, l = score
        prev = self.stats
        bins = prev.pentanomial.copy()
        bins[i] += 1
        self.stats = statistics(self.plan, bins, prev.wins + w, prev.draws + d, prev.losses + l)
        if index < self.plan["min_pairs"]:
            self.stats.status = "running"
        if self.stats.status != "running":
            self.stop = index
        elif index == self.plan["max_pairs"]:
            self.stop = index
            self.stats.status = "INCONCLUSIVE"

    def report(self):
        if not self.stop:
            raise ValueError("missing scheduled results")
        source = self.plan["source"]
        report = {
            "plan_sha256": self.plan_id,
            "games_sha256": self.digest.hexdigest(),
            "rule": source["rule"],
            "family": source["family"],
            "split": source["split"],
            "mode": "clock" if self.plan["turn_ms"] else "diagnostic",
            "valid": not self.excluded,
            "stats": asdict(self.stats),
            "stop_pair": self.stop,
            "late_pairs": self.late,
            "excluded": self.excluded,
            "failures": dict(self.failures),
        }
        if "clock_ms" in self.plan:
            report["mode"] = "game-clock"
            report["clock"] = {k: self.plan[k] for k in ("clock_ms", "inc_ms", "grace_ms")} | {
                "time_losses": {k: dict(v) for k, v in self.time_losses.items()},
                "result": self.clock_result,
            }
        return report


def run_match(args, root):
    raw = args.book.read_bytes()
    game_clock = args.clock_ms is not None
    if args.inc_ms is not None and not game_clock:
        raise ValueError("an increment needs a game clock")
    if args.grace_ms is None:
        args.grace_ms = 0 if game_clock else 100
    plan = dict(
        CLOCK_POLICY if game_clock else POLICY,
        book_sha256=sha256(raw).hexdigest(),
        checker_sha256=sha256(args.checker.read_bytes()).hexdigest(),
        base=freeze_engine(args.base, args.config, root / "base"),
        candidate=freeze_engine(
            args.candidate, args.candidate_config or args.config, root / "candidate"
        ),
    )
    for key in (
        "seed",
        "workers",
        "threads",
        "nodes",
        "turn_ms",
        "grace_ms",
        "timeout_ms",
        "memory_mb",
        "draw_ply",
        "min_pairs",
        "max_pairs",
        "elo0",
        "elo1",
        "alpha",
        "beta",
    ):
        plan[key] = getattr(args, key)
    if game_clock:
        plan |= {"clock_ms": args.clock_ms, "inc_ms": args.inc_ms or 0}
    openings = validate_plan(plan, raw, args.checker, preparing=True)
    match = Match(plan)
    out = args.output
    out.mkdir(parents=True)
    (out / "book.json").write_bytes(raw)
    (out / "plan.json").write_bytes(encode(plan))
    # Keep a bounded window. Refill only after consuming its head, so the
    # number of late pairs also does not depend on worker completion order.
    pending = deque()
    todo = iter(plan["schedule"])
    aborted = False
    with (
        (out / "games.jsonl").open("xb") as log,
        (out / "late.jsonl").open("xb") as late,
        ThreadPoolExecutor(args.workers) as pool,
    ):
        while True:
            while not aborted and not match.stop and len(pending) < args.workers:
                pair = next(todo, None)
                if pair is None:
                    break
                op = openings[pair["opening_id"]]
                pending.append(
                    (pair, pool.submit(play_opening_pair, pair, op, plan, root, args.checker))
                )
            if not pending:
                break
            pair, future = pending.popleft()
            exc = future.exception()
            if exc is not None:
                # Infrastructure failure, distinct from an engine forfeit.
                # Drain in-flight work but never publish a partial result.
                with (out / "errors.jsonl").open("ab") as errors:
                    errors.write(encode({**pair, "plan_sha256": match.plan_id, "error": repr(exc)}))
                aborted = True
                continue
            games = future.result()
            target = late if match.stop or aborted else log
            for game in games:
                game["plan_sha256"] = match.plan_id
                target.write(encode(game))
            target.flush()
            if not aborted:
                match.advance(pair["pair"], games)
    if aborted:
        raise RuntimeError(f"worker failure, see {out / 'errors.jsonl'}")
    report = match.report()
    (out / "report.json").write_bytes(encode(report))
    return report


def replay_match(out, checker):
    """Recover by pair ID and candidate color, never from the reported stopping point."""
    if (out / "errors.jsonl").exists():
        raise ValueError("worker failure")
    plan = json.loads((out / "plan.json").read_bytes())
    openings = validate_plan(plan, (out / "book.json").read_bytes(), checker)
    audit = Match(plan)
    records = {}
    for name in ("games.jsonl", "late.jsonl"):
        with (out / name).open("rb") as stream:
            for line in stream:
                game = json.loads(line)
                key = (game["pair"], game["candidate"])
                if key in records or game["plan_sha256"] != audit.plan_id:
                    raise ValueError(f"duplicate game or wrong plan: {key}")
                records[key] = (name, game)
    with Referee(checker) as judge:
        for pair in plan["schedule"]:
            index = pair["pair"]
            if audit.stop and index >= audit.stop + plan["workers"]:
                break
            games = []
            for color in pair["colors"]:
                key = (index, color)
                if key not in records:
                    raise ValueError(f"missing leg: {key}")
                name, game = records.pop(key)
                if name != ("late.jsonl" if audit.stop else "games.jsonl"):
                    raise ValueError(f"wrong side of stopping boundary: {key}")
                verify_game(game, openings[pair["opening_id"]], plan, judge)
                games.append(game)
            audit.advance(index, games)
    if records:
        raise ValueError("unscheduled games")
    actual = audit.report()
    if encode(json.loads((out / "report.json").read_bytes())) != encode(actual):
        raise ValueError("saved report differs from replay")
    return actual


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("run")
    for cmd in (run, commands.add_parser("replay")):
        cmd.add_argument("--checker", required=True, type=Path, help="rapfi_tests executable")
        cmd.add_argument("--output", required=True, type=Path, help="match directory")
    for option in ("book", "base", "candidate", "config", "candidate-config"):
        run.add_argument("--" + option, type=Path, required=option != "candidate-config")
    run.add_argument("--threads", type=int, default=1, help="search threads per engine (1–256)")
    clock = run.add_mutually_exclusive_group(required=True)
    clock.add_argument("--turn-ms", type=int, default=0, help="real time per move")
    clock.add_argument("--nodes", type=int, default=0, help="fixed nodes, diagnostics only")
    clock.add_argument("--clock-ms", type=int, help="base time of a game clock per player")
    run.add_argument("--inc-ms", type=int, help="game clock increment per move (default 0)")
    run.add_argument("--grace-ms", type=int, help="default 100 per turn, 0 on a game clock")
    for option, default in [
        ("seed", 0),
        ("workers", 1),
        ("memory-mb", 128),
        ("timeout-ms", 60000),
        ("draw-ply", 225),
        ("min-pairs", 1),
        ("max-pairs", None),
    ]:
        run.add_argument("--" + option, type=int, default=default, required=default is None)
    for option in ("elo0", "elo1"):
        run.add_argument("--" + option, type=float, required=True)
    for option in ("alpha", "beta"):
        run.add_argument("--" + option, type=float, default=0.05)
    args = parser.parse_args(argv)
    try:
        if args.command == "run":
            with tempfile.TemporaryDirectory() as tmp:
                result = run_match(args, Path(tmp))
        else:
            result = replay_match(args.output, args.checker)
        print(json.dumps(result, indent=2, allow_nan=False))
        return 0 if result["valid"] else 1
    except (
        ValueError,
        OSError,
        RuntimeError,
        subprocess.SubprocessError,
        KeyError,
        TypeError,
        IndexError,
    ) as exc:
        parser.error(f"INVALID: {exc}")


if __name__ == "__main__":
    raise SystemExit(main())
