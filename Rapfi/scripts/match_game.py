# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Pair handling adapted 2026-12-26 for Rapfi from Momoku's
# scripts/momoku_tune.py (ec762459). GPL v3, without warranty. See ../../Copying.txt.
# Game clock added 2026-12-28 (TEST-04), adapted from the clock branch of
# play_single_game and the clock replay of audit_match_dir in the same file.
"""Play one pair with fresh engines per leg. Adjudicate only by board and ply."""

import re
import shutil
import subprocess
import tempfile
import time
import tomllib
from contextlib import ExitStack
from hashlib import sha256
from pathlib import Path

from piskvork import MOVE, Rapfi, private_config

COLORS = ("black", "white")


def freeze_engine(exe, config, dest):
    """Run private copies so a rebuild or edit cannot change a match mid-run."""
    dest.mkdir()
    binary = dest / ("engine" + exe.suffix)
    settings = dest / "config.toml"
    shutil.copy(exe, binary)
    shutil.copyfile(config, settings)
    effective = private_config(settings)
    data = tomllib.loads(effective)
    if data.get("database", {}).get("enable_by_default"):
        raise ValueError("disable the database for isolated games")
    model = data.get("model", {})
    names = [model.get("binary_file")]
    for weights in model.get("evaluator", {}).get("weights", []):
        names.extend(
            weights.get(k) for k in ("weight_file", "weight_file_black", "weight_file_white")
        )
    models = {}
    for name in filter(None, names):
        if Path(name).is_absolute() or ".." in Path(name).parts:
            raise ValueError(f"expected a model under the config directory: {name}")
        if name in models:
            continue
        target = dest / name
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as out, (config.parent / name).open("rb") as src:
            shutil.copyfileobj(src, out)
        models[name] = sha256(target.read_bytes()).hexdigest()
    return {
        "binary": binary.name,
        "source": str(exe.resolve()),
        "config": str(config.resolve()),
        "binary_sha256": sha256(binary.read_bytes()).hexdigest(),
        "config_sha256": sha256(settings.read_bytes()).hexdigest(),
        "effective_sha256": sha256(effective.encode()).hexdigest(),
        "models": models,
    }


class Referee:
    """One long-lived test binary per worker request, never a playing engine."""

    def __init__(self, checker):
        self.checker = checker.resolve()

    def __enter__(self):
        self.stack = ExitStack()
        cwd = self.stack.enter_context(tempfile.TemporaryDirectory())
        try:
            self.proc = self.stack.enter_context(
                subprocess.Popen(
                    [self.checker, "--check-games"],
                    cwd=cwd,
                    text=True,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                )
            )
            return self
        except BaseException:
            self.stack.close()
            raise

    def check(self, rule, moves):
        payload = " ".join(f"{x} {y}" for x, y in moves)
        print(rule, payload, file=self.proc.stdin, flush=True)
        reply = self.proc.stdout.readline().strip()
        if not reply.startswith("OPENING "):
            raise RuntimeError(f"unexpected checker response: {reply!r}")
        return reply.removeprefix("OPENING ")

    def __exit__(self, *args):
        self.proc.stdin.close()
        self.stack.close()
        if self.proc.returncode and not args[0]:
            raise RuntimeError(f"checker exited {self.proc.returncode}")


def validate_moves(moves):
    if not isinstance(moves, list) or not 1 <= len(moves) <= 225:
        raise ValueError("invalid move count")
    for move in moves:
        if (
            not isinstance(move, list)
            or len(move) != 2
            or any(type(x) is not int or not 0 <= x < 15 for x in move)
        ):
            raise ValueError(f"invalid coordinate: {move}")


def outcome(ruling, ply, cap):
    if ply > cap:
        raise ValueError("continued past draw cap")
    if ruling == f"five at ply {ply}":
        return "five", COLORS[(ply - 1) % 2]
    if ruling == f"draw at ply {ply}" or ruling == "no legal black move":
        return "draw", None
    if ruling != "OK":
        raise ValueError(ruling)
    return ("draw", None) if ply == cap else (None, None)


def deadline_us(plan, bank_us=None):
    """Time allowed for one reply. Only game clocks have a bank."""
    if "clock_ms" in plan:
        return min(1000 * plan["clock_ms"], bank_us) + 1000 * plan["grace_ms"]
    return 1000 * (plan["turn_ms"] + plan["grace_ms"] if plan["turn_ms"] else plan["timeout_ms"])


def elapsed_us(ns):
    """Round up, so that no fraction of a microsecond is free on a game clock."""
    return -(-ns // 1000)


CLOCK_FIELDS = ("event", "bank_us", "sent_ms", "us", "credit_us", "after_us")


def update_balance(plan, bank_us, us):
    """Account for one turn. Play and replay both decide only from this result.

    event: "move" in time, "late" at or after the deadline, "no balance" when the turn
    cannot start (`us` is not used then). Only a move in time earns the increment. The
    actual time is charged, also inside the grace, so the balance can become negative.
    """
    if bank_us <= 0:
        fields = "no balance", bank_us, None, None, 0, bank_us
    else:
        late = us >= deadline_us(plan, bank_us)
        credit = 0 if late else 1000 * plan["inc_ms"]
        event = "late" if late else "move"
        fields = event, bank_us, bank_us // 1000, us, credit, bank_us - us + credit
    return dict(zip(CLOCK_FIELDS, fields, strict=True))


def loaded_networks(lines):
    """The engine's own words on the networks it loaded. Momoku says it at START, Rapfi in a search."""
    return [line for line in lines if re.search("nnue", line, re.IGNORECASE)]


def play_game(pair, candidate, opening, plan, root, judge):
    moves = opening["moves"].copy()
    game = {
        "pair": pair["pair"],
        "opening_id": opening["id"],
        "candidate": candidate,
        "moves": moves,
        "turns": [],
        "end": None,
        "winner": None,
    }
    engines = {}
    timeout = plan["timeout_ms"] / 1000
    game_clock = "clock_ms" in plan
    if game_clock:
        bank = dict.fromkeys(COLORS, 1000 * plan["clock_ms"])
        networks = game["networks"] = {color: [] for color in COLORS}
        wait = timeout  # Longer than any deadline, to tell a late move from a dead engine.
    else:
        limit = deadline_us(plan)
        wait = limit / 1e6

    def spent():
        ns = time.monotonic_ns() - start
        return elapsed_us(ns) if game_clock else ns // 1000

    def fail(reason, elapsed=None, raw=None):
        failure = {
            "engine": side,
            "color": color,
            "reason": reason,
            "phase": phase,
            "elapsed_us": spent() if elapsed is None else elapsed,
            "raw": engine.last_reply if raw is None else raw,
        }
        if game_clock and phase != "startup":
            failure |= {"bank_us": bank[color], "sent_ms": bank[color] // 1000}
        game.update(end="failure", failure=failure)
        return game

    def flag(turn, raw):
        winner = COLORS[color == "black"]
        game.update(
            end="time_forfeit",
            winner=winner,
            forfeit={"engine": side, "color": color, "raw": raw, **turn},
        )
        return game

    with ExitStack() as stack:
        for color in COLORS:
            side = "candidate" if color == candidate else "base"
            folder = root / side
            engine = Rapfi(
                folder / plan[side]["binary"], folder / "config.toml", opening["rule"], timeout
            )
            engines[color] = engine
            phase = "startup"
            start = time.monotonic_ns()
            try:
                stack.enter_context(engine)
                if game_clock:
                    networks[color] += loaded_networks(engine.last_reply)
                engine.send(f"INFO THREAD_NUM {plan['threads']}")
                engine.send("INFO PONDERING 0")
                engine.send(f"INFO MAX_MEMORY {plan['memory_mb'] << 20}")
                if game_clock:
                    # Both timeouts reset Rapfi's TIME_LEFT, so they are sent once, before it.
                    engine.send(f"INFO TIMEOUT_MATCH {plan['clock_ms']}")
                    engine.send(f"INFO TIMEOUT_TURN {plan['clock_ms']}")
                    engine.send(f"INFO TIME_INCREMENT {plan['inc_ms']}")
                else:
                    engine.send("INFO TIMEOUT_MATCH 0")
                    engine.send(f"INFO TIMEOUT_TURN {plan['turn_ms']}")
                engine.send(f"INFO MAX_NODE {plan['nodes']}")
                # Do not charge engine setup or TT allocation to the first turn.
                engine.synchronize(timeout)
                if game_clock:  # Momoku can load again when the rule changes.
                    networks[color] += loaded_networks(engine.last_reply)
            except (RuntimeError, OSError) as exc:
                return fail(str(exc))

        phase = "move"
        while game["end"] is None:
            color = COLORS[len(moves) % 2]
            side = "candidate" if color == candidate else "base"
            engine = engines[color]
            if game_clock and bank[color] <= 0:
                return flag(update_balance(plan, bank[color], None), [])
            start = time.monotonic_ns()
            try:
                if game_clock:
                    # Whole milliseconds, rounded down. Both engines take 0 as "move at once".
                    engine.send(f"INFO TIME_LEFT {bank[color] // 1000}")
                    start = time.monotonic_ns()
                move, lines = engine.search(moves, wait)
            except (RuntimeError, OSError, ValueError) as exc:
                return fail(str(exc))
            elapsed = spent()
            if not game_clock and elapsed > limit:
                return fail("deadline exceeded", elapsed)
            # Even a second *legal* move must not leak into the next turn.
            # Synchronization and adjudication are outside the measured turn.
            try:
                engine.synchronize(timeout)
            except (RuntimeError, OSError) as exc:
                phase = "sync"
                return fail(str(exc), raw=lines + engine.last_reply)
            moves.append(list(move))
            ruling = judge.check(opening["rule"], moves)
            try:
                end, winner = outcome(ruling, len(moves), plan["draw_ply"])
            except ValueError as exc:
                moves.pop()  # Rejected attempt is preserved in the raw response.
                return fail(str(exc), elapsed, lines)
            turn = {"us": elapsed, "reply": lines[-1]}
            if game_clock:
                networks[color] += loaded_networks(lines)
                turn |= update_balance(plan, bank[color], elapsed)
                if turn["event"] != "move":  # A legal late move, even one that makes five.
                    moves.pop()
                    del turn["reply"]
                    return flag(turn, lines)
                bank[color] = turn["after_us"]
            game["end"], game["winner"] = end, winner
            game["turns"].append(turn)
    return game


def play_opening_pair(pair, opening, plan, root, checker):
    with Referee(checker) as judge:
        return [play_game(pair, c, opening, plan, root, judge) for c in pair["colors"]]


def verify_flag(game, plan, bank, judge, rule):
    """Recompute a time forfeit from the balances of the accepted moves. Returns the winner."""
    flag, moves = game["forfeit"], game["moves"]
    color = COLORS[len(moves) % 2]
    us, raw = flag["us"], flag["raw"]
    if bank[color] > 0 and (type(us) is not int or us < 0):
        raise ValueError("invalid time forfeit telemetry")
    expected = update_balance(plan, bank[color], us)
    engine = "candidate" if game["candidate"] == color else "base"
    if expected["event"] == "move" or flag != expected | {
        "engine": engine,
        "color": color,
        "raw": raw,
    }:
        raise ValueError("false time forfeit")
    if expected["event"] == "late":  # The attempt must be a legal move, else it is a failure.
        reply = MOVE.fullmatch(raw[-1])
        if not reply:
            raise ValueError("time forfeit without a reply")
        attempt = moves + [list(map(int, reply.groups()))]
        outcome(judge.check(rule, attempt), len(attempt), plan["draw_ply"])
    elif raw:
        raise ValueError("time forfeit with a reply but no balance")
    return COLORS[color == "black"]


def verify_game(game, opening, plan, judge):
    """Rejudge a complete transcript without running either player."""
    moves = game["moves"]
    validate_moves(moves)
    n = len(opening["moves"])
    if moves[:n] != opening["moves"] or game["opening_id"] != opening["id"]:
        raise ValueError("opening mismatch")
    game_clock = "clock_ms" in plan
    if game_clock:
        bank = dict.fromkeys(COLORS, 1000 * plan["clock_ms"])
    for ply, (move, turn) in enumerate(zip(moves[n:], game["turns"], strict=True), n):
        if type(turn["us"]) is not int or turn["us"] < 0:
            raise ValueError("invalid turn clock")
        if game_clock:
            color = COLORS[ply % 2]
            expected = update_balance(plan, bank[color], turn["us"])
            if expected["event"] != "move" or turn != expected | {"reply": turn["reply"]}:
                raise ValueError(f"game clock differs at ply {ply + 1}")
            bank[color] = expected["after_us"]
        elif turn["us"] > deadline_us(plan):
            raise ValueError("invalid turn clock")
        reply = MOVE.fullmatch(turn["reply"])
        if not reply or list(map(int, reply.groups())) != move:
            raise ValueError("move differs from engine reply")
    rule = opening["rule"]
    end, winner = outcome(judge.check(rule, moves), len(moves), plan["draw_ply"])
    if "forfeit" in game:
        if not game_clock or end or "failure" in game:
            raise ValueError("impossible time forfeit")
        winner = verify_flag(game, plan, bank, judge, rule)
        end = "time_forfeit"
    if "failure" in game:
        failure = game["failure"]
        color = failure["color"]
        if color not in COLORS or end or not failure["reason"]:
            raise ValueError("invalid failure")
        if failure["engine"] != ("candidate" if game["candidate"] == color else "base"):
            raise ValueError("wrong failed engine")
        if failure["phase"] == "startup":
            if len(moves) != n:
                raise ValueError("moves after startup failure")
        elif failure["phase"] not in ("move", "sync") or color != COLORS[len(moves) % 2]:
            raise ValueError("wrong failed turn")
        raw = failure["raw"]
        elapsed = failure["elapsed_us"]
        if type(elapsed) is not int or elapsed < 0 or not isinstance(raw, list):
            raise ValueError("invalid failure telemetry")
        if game_clock and failure["phase"] != "startup":
            left = bank[color]
            if left <= 0 or (failure["bank_us"], failure["sent_ms"]) != (left, left // 1000):
                raise ValueError("wrong balance at the failure")
        if failure["phase"] == "move" and raw and MOVE.fullmatch(raw[-1]):
            attempt = list(map(int, raw[-1].split(",")))
            if not game_clock and elapsed > deadline_us(plan):
                if failure["reason"] != "deadline exceeded":
                    raise ValueError("missing forfeit")
            else:
                ruling = judge.check(rule, moves + [attempt])
                if ruling != failure["reason"] or not ruling.startswith(
                    ("occupied ", "off board ", "forbidden ")
                ):
                    raise ValueError("invalid illegal-move claim")
        end = "failure"
    if not end or (game["end"], game["winner"]) != (end, winner):
        raise ValueError("adjudication mismatch")
