# SPDX-License-Identifier: GPL-3.0-only
"""TEST-05. Read frozen paired matches or replay archived Standard divergences."""

import argparse
import json
import re
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path

from match_game import COLORS, freeze_engine, validate_moves
from paired_match import encode, replay_match
from piskvork import Rapfi

DIRECTIONS = ((1, 0), (0, 1), (1, 1), (1, -1))


def winning_cells(own, other, rule):
    if rule not in ("standard", "freestyle"):
        raise ValueError("unsupported winning-cell rule")
    wins = set()
    if len(own) < 4:
        return wins
    # A winning stone must extend at least one existing run.
    for x, y in own:
        for dx, dy in DIRECTIONS:
            for sign in (-1, 1):
                a, b = x + sign * dx, y + sign * dy
                if not (0 <= a < 15 and 0 <= b < 15) or (a, b) in own or (a, b) in other:
                    continue
                length = 1
                for step in (-1, 1):
                    i = step
                    while (a + i * dx, b + i * dy) in own:
                        length += 1
                        i += step
                if length == 5 or (length > 5 and rule == "freestyle"):
                    wins.add((a, b))
    return wins


def classify_turn(own, other):
    if own:
        return "win"
    if len(other) == 1:
        return "block"
    return "multiple" if other else "quiet"


def candidate_masks(stones):
    masks = []
    for radius in (2, 3):
        offsets = {(x, y) for x in range(-radius, radius + 1) for y in range(-radius, radius + 1)}
        offsets.update((dx * d, dy * d) for dx, dy in DIRECTIONS for d in (-radius - 1, radius + 1))
        masks.append(
            {
                (x + i, y + j)
                for x, y in stones
                for i, j in offsets
                if 0 <= x + i < 15 and 0 <= y + j < 15
            }
            - stones
        )
    return masks


def orient_score(score, child):
    if not score or not child:
        return score
    if re.fullmatch(r"[+-]M(\d+|\*)", score):
        return ("+" if score[0] == "-" else "-") + score[1:]
    return str(-int(score))


def completed_pv(lines, child):
    current = {}
    last = {}
    for line in lines:
        if line == "INFO PV DONE":
            last, current = current, {}
        elif line.startswith("INFO "):
            _, key, value = line.split(" ", 2)
            current[key] = value
    score = last.get("EVAL")
    bound = last.get("BOUND", "unknown").lower()
    if score and child:
        score = orient_score(score, child)
        bound = {"upper": "lower", "lower": "upper"}.get(bound, bound)
    return {
        "score": score,
        "bound": bound,
        "pv": last.get("BESTLINE"),
        "depth": int(last["DEPTH"]) if "DEPTH" in last else None,
        "nodes": int(last["TOTALNODES"]) if "TOTALNODES" in last else None,
    }


def replay_position(engine, config, rule, history, budget, child=False):
    with Rapfi(engine, config, rule) as client:
        for option in (
            "THREAD_NUM 1",
            "PONDERING 0",
            "MAX_MEMORY 134217728",
            "SHOW_DETAIL 2",
            "TIMEOUT_MATCH 0",
            "TIMEOUT_TURN 0",
            f"MAX_NODE {budget}",
        ):
            client.send("INFO " + option)
        move, lines = client.search(history, timeout=300)
        validate_moves([list(move)])
        if list(move) in history:
            raise ValueError("occupied reply")
        if any("load weight from" in line for line in lines) and not any(
            "weight loaded" in line for line in lines
        ):
            raise ValueError("network failed to load")
        info = completed_pv(lines, child)
        # A stopped iteration can still change the final reply.
        result = {
            "move": list(move),
            "budget": budget,
            "completed": info,
            "score": None,
            "bound": "unknown",
            "pv": None,
            "reported_nodes": None,
        }
        for line in lines:
            brief = re.search(r"\| Eval (\S+) \| Node (\S+)", line)
            if brief:
                result.update(score=orient_score(brief[1], child), reported_nodes=brief[2])
            if line.startswith("MESSAGE Bestline "):
                result["pv"] = line.removeprefix("MESSAGE Bestline ")
        return result


def validate_position(row):
    history = row["history"]
    n = len(history)
    a, c = row["A_move"], row["C_move"]
    validate_moves(history + [a])
    validate_moves([c])
    stones = list(map(tuple, history))
    actor = "rapfi" if COLORS[n % 2] == row["rapfi"] else "momoku"
    if (
        row["rapfi"] not in COLORS
        or row["actor"] != actor
        or row["ply_before"] != n
        or not 0 <= row["book_plies"] <= n
        or a == c
        or a in history
        or c in history
        or len(set(stones)) != n
    ):
        raise ValueError(f"invalid divergence: {row}")
    if row["A_result"] not in ("W", "D", "L") or row["C_result"] not in ("W", "D", "L"):
        raise ValueError("invalid outcome")
    own, opp = set(), set()
    for move in stones:
        if move in winning_cells(own, opp, "standard"):
            raise ValueError("history already ended")
        own.add(move)
        own, opp = opp, own
    wins = winning_cells(own, opp, "standard")
    return wins, classify_turn(wins, winning_cells(opp, own, "standard"))


def pilot(row, engine, config):
    wins, tactic = validate_position(row)
    history = row["history"]
    n = len(history)
    a, c = row["A_move"], row["C_move"]
    result = row | {"tactic": tactic}
    if row["actor"] != "rapfi":
        return result

    def twice(board, budget):
        runs = [
            replay_position(engine, config, "standard", board, budget, board != history)
            for _ in range(2)
        ]
        if runs[0] != runs[1]:
            raise ValueError(f"nonrepeatable {row}: {runs}")
        return runs[0]

    shallow, deep = result["roots"] = [twice(history, b) for b in (200000, 1000000)]
    if shallow["move"] != deep["move"]:
        choices = [a, c]
        if deep["move"] not in choices:
            choices.append(deep["move"])
        children = result["children"] = []
        for move in choices:
            if tuple(move) in wins or n == 224:
                children.append(
                    {"played": move, "terminal": "win" if tuple(move) in wins else "draw"}
                )
            else:
                children.append({"played": move, "searches": [twice(history + [move], 1000000)]})
        # Finite evaluations are estimates. Recheck all nonterminal alternatives.
        for child in children:
            if "searches" in child:
                child["searches"].append(twice(history + [child["played"]], 6000000))
    return result


def load_match(source, checker):
    """Use exactly the bytes audited by paired_match. Never read live tails for scoring."""
    names = ["plan.json", "book.json", "games.jsonl", "late.jsonl", "report.json"]
    with tempfile.TemporaryDirectory() as temp:
        frozen = Path(temp)
        hashes = {}
        for name in names:
            data = (source / name).read_bytes()
            hashes[name] = sha256(data).hexdigest()
            (frozen / name).write_bytes(data)
        report = replay_match(frozen, checker)
        if not report["valid"] or (source / "errors.jsonl").exists():
            raise ValueError("invalid match")
        for name, digest in hashes.items():
            if sha256((source / name).read_bytes()).hexdigest() != digest:
                raise ValueError("match changed during audit")
        book = {b["id"]: b for b in json.loads((frozen / "book.json").read_bytes())}
        games = list(map(json.loads, (frozen / "games.jsonl").read_bytes().splitlines()))
        return {
            "book": book,
            "games": games,
            "report": report,
            "hashes": hashes,
            "checker": json.loads((frozen / "plan.json").read_bytes())["checker_sha256"],
        }


def outcome(game):
    if game["winner"] is None:
        return "D"
    return "W" if game["winner"] == game["candidate"] else "L"


def decision_rows(game, opening):
    moves = game["moves"]
    start = len(opening["moves"])
    rule = opening["rule"]
    if moves[:start] != opening["moves"] or len(moves) - len(game["turns"]) != start:
        raise ValueError("book length or prefix mismatch")
    black, white = set(map(tuple, moves[:start:2])), set(map(tuple, moves[1:start:2]))
    masks = candidate_masks(black | white)
    for ply, turn in enumerate(game["turns"], start):
        side = COLORS[ply % 2]
        own, other = (white, black) if ply % 2 else (black, white)
        wins = winning_cells(own, other, rule)
        threats = winning_cells(other, own, rule)
        played = tuple(moves[ply])
        yield {
            "pair": game["pair"],
            "leg": game["candidate"],
            "opening": opening["id"],
            "rule": rule,
            "ply_before": ply,
            "side": side,
            "actor": "rapfi" if side == game["candidate"] else "momoku",
            "history": moves[:ply],
            "played": moves[ply],
            "result": outcome(game),
            "us": turn["us"],
            "first_turn": ply < start + 2,
            "bank_us": turn.get("bank_us"),
            "credit_us": turn.get("credit_us"),
            "after_us": turn.get("after_us"),
            "nodes": turn.get("nodes"),
            "wins": sorted(wins),
            "threats": sorted(threats),
            "tactic": classify_turn(wins, threats),
            "small": played in masks[0],
            "large": played in masks[1],
        }
        own.add(played)
        for mask, added in zip(masks, candidate_masks({played})):
            mask.update(added)
            mask.difference_update(black, white)


def summarize(rows):
    summary = {}
    for actor in ("rapfi", "momoku"):
        turns = [r for r in rows if r["actor"] == actor]
        elapsed = sum(r["us"] for r in turns)
        blocks = [r for r in turns if r["tactic"] == "block"]
        spent = sum(r["us"] for r in blocks)
        summary[actor] = {
            "turns": len(turns),
            "us": elapsed,
            "over_1s": sum(r["us"] > 1000000 for r in turns),
            "blocks": len(blocks),
            "block_us": spent,
            "block_share": spent / elapsed if elapsed else None,
            "by_result": dict(Counter(r["result"] for r in turns)),
            "nodes": sum(r["nodes"] for r in turns)
            if turns and all(r["nodes"] is not None for r in turns)
            else None,
            "small_misses": sum(not r["small"] for r in turns),
            "large_misses": sum(not r["large"] for r in turns),
        }
    return summary


def divergences(first, second):
    """Pair by full book ID and color even when the schedules differ."""
    others = {(g["opening_id"], g["candidate"]): g for g in second["games"]}
    for game in first["games"]:
        ident, color = game["opening_id"], game["candidate"]
        other = others.pop((ident, color), None)
        book = first["book"][ident]
        if (
            other is None
            or book["rule"] != "standard"
            or book["moves"] != second["book"][ident]["moves"]
            or second["book"][ident]["rule"] != "standard"
        ):
            raise ValueError("unmatched Standard opening or leg")
        for ply, (a, c) in enumerate(zip(game["moves"], other["moves"])):
            if a != c:
                yield {
                    "opening": ident,
                    "rapfi": color,
                    "book_plies": len(book["moves"]),
                    "ply_before": ply,
                    "actor": "rapfi" if COLORS[ply % 2] == color else "momoku",
                    "history": game["moves"][:ply],
                    "A_move": a,
                    "C_move": c,
                    "A_result": outcome(game),
                    "C_result": outcome(other),
                }
                break
    if others:
        raise ValueError("extra comparison games")


def pilot_summary(results):
    """Count final replies, including switches between two unlogged moves."""
    summary = {}
    played = [r for r in results if r["actor"] == "rapfi"]
    for key, changed in (("all", None), ("changed", True), ("unchanged", False)):
        rows = [r for r in played if changed is None or (r["A_result"] != r["C_result"]) == changed]
        group = summary[key] = {
            "positions": len(rows),
            "switches": sum(r["roots"][0]["move"] != r["roots"][1]["move"] for r in rows),
        }
        for i, budget in enumerate(("200000", "1000000")):
            choices = Counter()
            for row in rows:
                move = row["roots"][i]["move"]
                choices[
                    "A" if move == row["A_move"] else "C" if move == row["C_move"] else "other"
                ] += 1
            group[budget] = dict(choices)
    return summary


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--match", type=Path)
    mode.add_argument("--archive", type=Path, help="Standalone Standard JSONL, no match validation")
    parser.add_argument("--checker", type=Path)
    parser.add_argument("--compare", type=Path, help="Second frozen Standard match")
    parser.add_argument("--compare-checker", type=Path)
    parser.add_argument("--engine", type=Path)
    parser.add_argument("--config", type=Path)
    parser.add_argument("--workers", type=int, default=1)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    if (
        bool(args.match) != bool(args.checker)
        or bool(args.compare) != bool(args.compare_checker)
        or (args.compare and not args.match)
    ):
        parser.error("each match needs a checker")
    if bool(args.engine) != bool(args.config) or (
        args.engine and not (args.archive or args.compare)
    ):
        parser.error("use --engine and --config with --archive or --compare")
    if args.workers < 1:
        parser.error("workers must be positive")
    out = args.output.resolve()
    for source in (args.match, args.compare):
        if source and out.is_relative_to(source.resolve()):
            raise ValueError("output inside match")
    if out.exists():
        raise FileExistsError(out)
    summary = {}
    if args.archive:
        raw = args.archive.read_bytes()
        positions = list(map(json.loads, raw.splitlines()))
        summary.update(mode="standalone", archive_sha256=sha256(raw).hexdigest())
    else:
        match = load_match(args.match, args.checker)
        summary.update(mode="validated", **{k: match[k] for k in ("hashes", "checker", "report")})
        if args.compare:
            other = load_match(args.compare, args.compare_checker)
            positions = list(divergences(match, other))
            summary["comparison"] = {k: other[k] for k in ("hashes", "checker", "report")}
        else:
            rows = [
                r
                for game in match["games"]
                for r in decision_rows(game, match["book"][game["opening_id"]])
            ]
            summary["decisions"] = summarize(rows)
    if args.archive or args.compare:
        if len({(r["opening"], r["rapfi"]) for r in positions}) != len(positions):
            raise ValueError("duplicate position")
        for row in positions:
            validate_position(row)
        out.mkdir(parents=True)
        summary["actors"] = dict(Counter(r["actor"] for r in positions))
        with (out / "positions.jsonl").open("xb") as stream:
            for row in positions:
                stream.write(encode(row))
        if args.engine:
            with (
                tempfile.TemporaryDirectory() as temp,
                (out / "searches.jsonl").open("xb") as stream,
            ):
                directory = Path(temp) / "run"
                manifest = freeze_engine(args.engine, args.config, directory)
                summary.update(engine=manifest, repeats=2, workers=args.workers)
                with ThreadPoolExecutor(args.workers) as pool:
                    jobs = [
                        pool.submit(
                            pilot, row, directory / manifest["binary"], directory / "config.toml"
                        )
                        for row in positions
                    ]
                    results = []
                    for job in jobs:
                        results.append(job.result())
                        stream.write(encode(results[-1]))
                        stream.flush()
                    summary["pilot"] = pilot_summary(results)
    else:
        out.mkdir(parents=True)
        with (out / "decisions.jsonl").open("xb") as stream:
            for row in rows:
                stream.write(encode(row))
    (out / "summary.json").write_bytes(encode(summary))


if __name__ == "__main__":
    main()
