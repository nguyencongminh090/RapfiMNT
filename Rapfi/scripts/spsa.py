# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# perturb(), sample_openings() and update_parameters() adapted 2026-12-27 for Rapfi from
# cmd_spsa in Momoku's scripts/momoku_tune.py (ec762459). The manifest, log, resume, replay and
# validation code is new. GPL v3, without warranty. See ../../Copying.txt.
"""Tune alpha-beta parameters with SPSA on paired games, then hand one frozen candidate to
paired_match.py. Needs an engine built with AB_TUNING=ON. Protocol and results: docs/todo/TUNE-01-spsa.md.

  sweep     fixed-depth node counts at default and default +- step, to pick parameters
  plan      freeze engine, config, weights, book, parameters, schedule and budget in a new directory
  run       play the plan, or continue it after an interruption
  replay    rejudge every logged game and rebuild the final vector from the log alone
  validate  independent LTC match of the final vector against the defaults

The log pairs.jsonl is the only source of state: run and replay rebuild the center and the random
generator from the manifest and the logged results, so each update is applied exactly once.
checkpoint.json repeats that state, and a difference between the two stops the run.
"""

import argparse
import json
import os
import platform
import random
import subprocess
import tempfile
import tomllib
from collections import Counter
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from hashlib import sha256
from pathlib import Path

import paired_match
from match_game import COLORS, Referee, freeze_engine, play_opening_pair, verify_game
from opening_books import position_key, replay
from paired_match import encode, make_schedule, score_pair
from piskvork import RULES, Rapfi, private_config

SCHEMA = "rapfi-spsa-v1"
ALPHA, GAMMA = 0.602, 0.101
SETTINGS = ["threads", "nodes", "turn_ms", "grace_ms", "timeout_ms", "memory_mb", "draw_ply"]


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


# ---------------------------------------------------------------------------
# Parameters


def load_parameters(path, rule, evaluator, clock, group=None, names=None):
    """Select parameters for one rule, evaluator and clock. The order is part of the experiment."""
    entries = json.loads(path.read_text(encoding="utf-8"))["parameters"]
    by_name = {e["name"]: e for e in entries}
    if len(by_name) != len(entries):
        raise ValueError("duplicate parameter name")
    if (group is None) == (names is None):
        raise ValueError("select parameters by either group or names")
    if names is None:
        names = [e["name"] for e in entries if e["group"] == group]
    if not names or len(set(names)) != len(names):
        raise ValueError(f"empty or repeated parameter selection: {group or names}")
    selected = []
    for name in names:
        if name not in by_name:
            raise ValueError(f"unknown parameter {name}, expected one of {sorted(by_name)}")
        entry = by_name[name]
        for kind, value in (("rules", rule), ("evaluators", evaluator), ("clocks", clock)):
            if value not in entry[kind]:
                raise ValueError(f"{name} has no {kind} entry for {value}")
        spec = {k: v for k, v in entry.items() if k not in ("rules", "evaluators", "clocks")}
        spec |= entry["rules"][rule]
        default, low, high, step = (spec[k] for k in ("default", "min", "max", "step"))
        if any(type(v) is not int for v in (default, low, high, step)):
            raise ValueError(f"{name}: expected integers")
        if not (low <= default <= high and low < high and 1 <= step <= (high - low) / 2):
            raise ValueError(f"{name}: invalid range or step")
        # Optional first center of the run. The default stays the engine value and the baseline.
        if "start" in spec and not (type(spec["start"]) is int and low <= spec["start"] <= high):
            raise ValueError(f"{name}: start must be an integer within the range")
        selected.append(spec)
    return selected


def tuned_config(text, rule, params, vector):
    if "ab_tuning" in text:
        raise ValueError("the base config already sets search.ab_tuning")
    lines = [f"{p['name']} = {v}\n" for p, v in zip(params, vector, strict=True)]
    return text.rstrip("\n") + f"\n\n[search.ab_tuning.{rule}]\n" + "".join(lines)


def check_effective(engine, config, rule, params, vector):
    """Ask the engine for its live values, through the same launcher as the games.

    A normal build or a dropped key would silently play plus against an identical minus.
    """
    try:
        with Rapfi(engine, config, rule) as proc:
            proc.send("YXTUNING")
            lines = proc.read_reply(lambda line: line == "TUNING END", 10)
    except (RuntimeError, OSError) as exc:
        raise ValueError(f"{engine} is not a working AB_TUNING build: {exc}") from exc
    live = {}
    for line in lines[:-1]:
        if line.startswith("TUNING "):
            _, name_rule, name, *numbers = line.split()
            live[name_rule, name] = tuple(map(int, numbers))
    wanted = {(rule, p["name"]): v for p, v in zip(params, vector, strict=True)}
    for p in params:
        value, default, low, high = live.get((rule, p["name"]), (None,) * 4)
        if default != p["default"] or not low <= p["min"] < p["max"] <= high:
            raise ValueError(f"{p['name']}: manifest and engine disagree on default or range")
    for key, (value, default, _, _) in live.items():
        if value != wanted.get(key, default):
            raise ValueError(
                f"{key[0]} {key[1]} is {value} in the engine, expected {wanted.get(key, default)}"
            )


# ---------------------------------------------------------------------------
# Optimizer


def perturb(theta, params, k, rng):
    """Draw one sign per parameter for update k (from 1). Return signs, plus and minus."""
    ck_scale = 1.0 / (k**GAMMA)
    delta = [rng.choice((-1.0, 1.0)) for _ in params]
    plus, minus = [], []
    for t, p, d in zip(theta, params, delta, strict=True):
        c = max(1.0, p["step"] * ck_scale)
        plus.append(round(min(max(t + c * d, p["min"]), p["max"])))
        minus.append(round(min(max(t - c * d, p["min"]), p["max"])))
        # With c >= 1 this needs min == max, where Momoku's one-unit fallback is no help either.
        if plus[-1] == minus[-1]:
            raise ValueError(f"collapsed perturbation of {p['name']} at {t}")
    return delta, plus, minus


def sample_openings(ids, count, rng):
    """Must follow perturb() on the same generator, as in Momoku."""
    return rng.sample(ids, k=count)


def update_parameters(theta, params, delta, k, updates, lr, pairs):
    """Move the center along the signs of update k by the net score of plus over minus.

    pairs holds (wins, draws, losses) of plus per opening pair. A missing pair (None) voids the
    whole batch: the center stays.
    """
    if not pairs or any(p is None for p in pairs):
        return list(theta)
    a = max(10.0, 0.1 * updates)
    ak_scale = ((a + 1.0) / (a + k)) ** ALPHA
    wins, draws, losses = (sum(p[i] for p in pairs) for i in range(3))
    diff = (wins - losses) / (wins + draws + losses)
    return [
        min(max(t + lr * p["step"] * ak_scale * diff / d, float(p["min"])), float(p["max"]))
        for t, p, d in zip(theta, params, delta, strict=True)
    ]


class Pilot:
    """State after `completed` updates plus the drawn batch of the next one."""

    def __init__(self, manifest, book):
        self.manifest = manifest
        self.params = manifest["parameters"]
        self.options = manifest["optimizer"]
        self.openings = {o["id"]: o for o in book}
        self.ids = [o["id"] for o in book]
        self.theta = [float(p.get("start", p["default"])) for p in self.params]
        self.rng = random.Random(self.options["seed"])
        self.completed = 0
        self.trajectory = []
        self.attempts = 0
        self.failed_pairs = 0
        self.failures = Counter()
        self.totals = [0, 0, 0]
        self.draw()

    def draw(self):
        self.state = self.rng.getstate()
        self.results = {}
        self.batch = None
        if self.completed < self.options["updates"]:
            k = self.completed + 1
            delta, plus, minus = perturb(self.theta, self.params, k, self.rng)
            ids = sample_openings(self.ids, self.options["pairs"], self.rng)
            self.batch = {"delta": delta, "plus": plus, "minus": minus, "ids": ids}

    def pair(self, slot):
        """Fixed by update and slot, so a retry repeats the opening and its color order."""
        index = self.completed * self.options["pairs"] + slot + 1
        colors = list(COLORS if index % 2 else COLORS[::-1])
        return {"pair": index, "opening_id": self.batch["ids"][slot], "colors": colors}

    def missing(self):
        slots = range(self.options["pairs"]) if self.batch else ()
        return [s for s in slots if s not in self.results]

    def record(self, row, judge=None):
        """Take one finished pair. Applies the update when it completes the batch."""
        slot = row["slot"]
        if (
            not self.batch
            or row["update"] != self.completed + 1
            or slot not in self.missing()
            or [row["plus"], row["minus"]] != [self.batch["plus"], self.batch["minus"]]
            or row["opening_id"] != self.batch["ids"][slot]
        ):
            raise ValueError(f"unexpected record: update {row['update']} slot {slot}")
        pair = self.pair(slot)
        if [(g["pair"], g["candidate"]) for g in row["games"]] != [
            (pair["pair"], c) for c in pair["colors"]
        ]:
            raise ValueError(f"wrong games: update {row['update']} slot {slot}")
        if judge:
            for game in row["games"]:
                verify_game(
                    game, self.openings[row["opening_id"]], self.manifest["settings"], judge
                )
        score = score_pair(row["games"])
        if score is None:
            self.failed_pairs += 1
            for game in row["games"]:
                if "failure" in game:
                    f = game["failure"]
                    side = "plus" if f["engine"] == "candidate" else "minus"
                    self.failures[f"{side}/{f['color']}"] += 1
            return
        self.results[slot] = score[1:]
        if self.missing():
            return
        k = self.completed + 1
        pairs = [self.results[s] for s in range(self.options["pairs"])]
        self.theta = update_parameters(
            self.theta,
            self.params,
            self.batch["delta"],
            k,
            self.options["updates"],
            self.options["lr"],
            pairs,
        )
        wdl = [sum(p[i] for p in pairs) for i in range(3)]
        self.totals = [a + b for a, b in zip(self.totals, wdl)]
        self.trajectory.append(
            {"update": k, "plus": self.batch["plus"], "minus": self.batch["minus"]}
            | {"wdl": wdl, "center": self.theta}
        )
        self.completed = k
        self.draw()

    def checkpoint(self, manifest_id):
        version, internal, gauss = self.state
        return {
            "manifest_sha256": manifest_id,
            "completed": self.completed,
            "center": self.theta,
            "rng_state": [version, list(internal), gauss],
        }

    def report(self, manifest_id):
        done = self.completed == self.options["updates"]
        return {
            "manifest_sha256": manifest_id,
            "status": "COMPLETE" if done else "BUDGET",
            "completed": self.completed,
            "attempts": self.attempts,
            "failed_pairs": self.failed_pairs,
            "failures": dict(self.failures),
            "wins": self.totals[0],
            "draws": self.totals[1],
            "losses": self.totals[2],
            "center": self.theta,
            "vector": [round(t) for t in self.theta] if done else None,
            "trajectory": self.trajectory,
        }


# ---------------------------------------------------------------------------
# Evidence


def read_log(path):
    """Return records and the length of the intact log. Only the last line may be torn."""
    raw = path.read_bytes()
    size = raw.rfind(b"\n") + 1
    return [json.loads(line) for line in raw[:size].splitlines()], size


def write_atomic(path, data):
    temp = path.with_suffix(".tmp")
    with temp.open("wb") as stream:
        stream.write(encode(data))
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temp, path)


def load_run(out, checker):
    """Check everything that the manifest binds."""
    raw = (out / "manifest.json").read_bytes()
    manifest = json.loads(raw)
    if manifest["schema"] != SCHEMA:
        raise ValueError("unknown manifest schema")
    engine = manifest["engine"]
    digests = {
        out / "book.json": manifest["book_sha256"],
        checker: manifest["checker_sha256"],
        out / "engine" / engine["binary"]: engine["binary_sha256"],
        out / "engine" / "config.toml": engine["config_sha256"],
    }
    digests |= {out / "engine" / name: value for name, value in engine["models"].items()}
    for path, expected in digests.items():
        if digest(path) != expected:
            raise ValueError(f"{path} differs from the manifest")
    return manifest, sha256(raw).hexdigest(), json.loads((out / "book.json").read_bytes())


def rebuild(out, manifest, manifest_id, book, judge=None):
    """Apply the log to a fresh optimizer. Return it and the intact log length."""
    pilot = Pilot(manifest, book)
    records, size = read_log(out / "pairs.jsonl")
    path = out / "checkpoint.json"
    saved = json.loads(path.read_bytes()) if path.exists() else None
    if saved and saved["manifest_sha256"] != manifest_id:
        raise ValueError("changed manifest: checkpoint belongs to another plan")
    states = {0: pilot.checkpoint(manifest_id)}
    open_attempts = {}
    for row in records:
        if row["manifest_sha256"] != manifest_id:
            raise ValueError("changed manifest: log belongs to another plan")
        if row["type"] == "start":
            pilot.attempts += 1
            if row["attempt"] != pilot.attempts or pilot.attempts > manifest["max_attempts"]:
                raise ValueError("attempts out of order or over budget")
            open_attempts[row["attempt"]] = (row["update"], row["slot"])
        elif open_attempts.pop(row["attempt"], None) != (row["update"], row["slot"]):
            raise ValueError(f"result without a start: attempt {row['attempt']}")
        else:
            pilot.record(row, judge)
            states[pilot.completed] = pilot.checkpoint(manifest_id) if saved else None
    if saved:
        expected = states.get(saved["completed"])
        if encode(expected) != encode(saved):
            raise ValueError("checkpoint differs from the log")
    return pilot, size


def make_plan(args):
    config = private_config(args.config)
    model = tomllib.loads(config).get("model", {})
    evaluator = model.get("evaluator", {}).get("type", "classical")
    params = load_parameters(
        args.params,
        args.rule,
        evaluator,
        "turn" if args.turn_ms else "nodes",
        group=args.group,
        names=args.names.split(",") if args.names is not None else None,
    )
    tuned_config(config, args.rule, params, [p["default"] for p in params])
    settings = {key: getattr(args, key) for key in [*SETTINGS, "workers"]}
    if min(args.updates, args.pairs, args.workers) < 1 or not 0 < args.lr < 100:
        raise ValueError("invalid updates, pairs, workers or learning rate")
    if args.max_attempts < args.updates * args.pairs:
        raise ValueError("the pair budget cannot cover every update")
    if bool(args.turn_ms) == bool(args.nodes) or not 1 <= args.draw_ply <= 225:
        raise ValueError("invalid clock or draw ply")
    raw = args.book.read_bytes()
    book = json.loads(raw)
    make_schedule(book, args.seed, args.pairs)  # Metadata, unique IDs and unique positions.
    if book[0]["split"] != "stc" or book[0]["rule"] != args.rule:
        raise ValueError("tune on the STC split of the same rule")
    replies = replay(args.checker, [(o["rule"], o["moves"]) for o in book])
    if any(r != "OK" for r in replies) or max(len(o["moves"]) for o in book) >= args.draw_ply:
        raise ValueError("invalid opening or draw ply")
    out = args.output
    out.mkdir(parents=True)
    engine = freeze_engine(args.engine, args.config, out / "engine")
    settings |= {side: {"binary": engine["binary"]} for side in ("base", "candidate")}
    manifest = {
        "schema": SCHEMA,
        "python": platform.python_version(),
        "rule": args.rule,
        "evaluator": evaluator,
        "parameters": params,
        "optimizer": {"seed": args.seed, "updates": args.updates, "pairs": args.pairs}
        | {"lr": args.lr, "alpha": ALPHA, "gamma": GAMMA, "A": max(10.0, 0.1 * args.updates)},
        "max_attempts": args.max_attempts,
        "settings": settings,
        "engine": engine,
        "checker_sha256": digest(args.checker),
        "params_sha256": digest(args.params),
        "book_sha256": sha256(raw).hexdigest(),
        "source": {k: book[0][k] for k in ("rule", "family", "split", "file")},
        "failure_policy": "retry the same opening, charge every started pair to max_attempts",
    }
    (out / "book.json").write_bytes(raw)
    (out / "manifest.json").write_bytes(encode(manifest))
    (out / "pairs.jsonl").touch()
    write_atomic(
        out / "checkpoint.json", Pilot(manifest, book).checkpoint(digest(out / "manifest.json"))
    )
    return manifest


def make_sides(out, manifest, root):
    """One directory per side. Links avoid copying 40 MB of weights for each update."""
    for side in ("base", "candidate"):
        (root / side).mkdir()
        for name in (manifest["engine"]["binary"], *manifest["engine"]["models"]):
            target = root / side / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.symlink_to((out / "engine" / name).resolve())


def set_sides(out, manifest, root, plus, minus, probe):
    text = (out / "engine" / "config.toml").read_text(encoding="utf-8")
    for side, vector in (("candidate", plus), ("base", minus)):
        config = root / side / "config.toml"
        config.write_text(
            tuned_config(text, manifest["rule"], manifest["parameters"], vector), encoding="utf-8"
        )
        engine = root / side / manifest["engine"]["binary"]
        probe(engine, config, manifest["rule"], manifest["parameters"], vector)


def run_pilot(out, checker, play=play_opening_pair, probe=check_effective):
    manifest, manifest_id, book = load_run(out, checker)
    pilot, size = rebuild(out, manifest, manifest_id, book)
    limit = manifest["max_attempts"]
    workers = manifest["settings"]["workers"]
    if pilot.attempts:
        print(f"resuming after update {pilot.completed}, {pilot.attempts} attempts", flush=True)
    with (
        (out / "pairs.jsonl").open("r+b") as log,
        tempfile.TemporaryDirectory() as tmp,
        ThreadPoolExecutor(workers) as pool,
    ):
        root = Path(tmp)
        log.truncate(size)
        log.seek(size)

        def append(row):
            log.write(encode(row | {"manifest_sha256": manifest_id}))
            log.flush()
            os.fsync(log.fileno())

        make_sides(out, manifest, root)
        while pilot.batch and pilot.attempts < limit:
            k, batch = pilot.completed + 1, pilot.batch
            set_sides(out, manifest, root, batch["plus"], batch["minus"], probe)
            queue = pilot.missing()
            active = {}
            error = None
            while active or (queue and not error and pilot.attempts < limit):
                while queue and not error and pilot.attempts < limit and len(active) < workers:
                    slot = queue.pop(0)
                    pilot.attempts += 1
                    row = {"type": "start", "update": k, "slot": slot, "attempt": pilot.attempts}
                    append(row)
                    pair = pilot.pair(slot)
                    opening = pilot.openings[pair["opening_id"]]
                    future = pool.submit(play, pair, opening, manifest["settings"], root, checker)
                    active[future] = row | {"type": "pair", "opening_id": pair["opening_id"]}
                for future in wait(active, return_when=FIRST_COMPLETED).done:
                    row = active.pop(future)
                    if future.exception():
                        # Not an engine forfeit. Keep the finished pairs, then stop.
                        error = future.exception()
                        continue
                    row |= {"plus": batch["plus"], "minus": batch["minus"]}
                    row["games"] = future.result()
                    append(row)
                    pilot.record(row)
                    if pilot.completed < k and row["slot"] in pilot.missing():
                        queue.append(row["slot"])
            if error:
                raise RuntimeError(f"stopped in update {k}: {error!r}") from error
            if pilot.completed == k:
                write_atomic(out / "checkpoint.json", pilot.checkpoint(manifest_id))
                last = pilot.trajectory[-1]
                print(
                    f"update {k}/{manifest['optimizer']['updates']} plus W/D/L "
                    f"{'/'.join(map(str, last['wdl']))} center "
                    + " ".join(f"{t:.2f}" for t in pilot.theta)
                    + f" attempts {pilot.attempts}",
                    flush=True,
                )
    # A crash after the last record leaves only these two files behind.
    write_atomic(out / "checkpoint.json", pilot.checkpoint(manifest_id))
    report = pilot.report(manifest_id)
    write_atomic(out / "report.json", report)
    return report


def replay_run(out, checker):
    manifest, manifest_id, book = load_run(out, checker)
    with Referee(checker) as judge:
        pilot, _ = rebuild(out, manifest, manifest_id, book, judge)
    report = pilot.report(manifest_id)
    if encode(json.loads((out / "report.json").read_bytes())) != encode(report):
        raise ValueError("saved report differs from replay")
    return report


# ---------------------------------------------------------------------------
# Validation


def make_validation_run(out, dest, book_path, checker, options):
    """Freeze the rounded center against the defaults on openings the tuner never could draw."""
    manifest, manifest_id, stc = load_run(out, checker)
    pilot, _ = rebuild(out, manifest, manifest_id, stc)
    report = pilot.report(manifest_id)
    if report["status"] != "COMPLETE":
        raise ValueError("the pilot is not complete")
    params = manifest["parameters"]
    baseline = [p["default"] for p in params]
    if report["vector"] == baseline:
        raise ValueError("the candidate equals the baseline, nothing to validate")
    ltc = json.loads(book_path.read_bytes())
    make_schedule(ltc, options["seed"], options["max_pairs"])
    if ltc[0]["split"] != "ltc" or ltc[0]["rule"] != manifest["rule"]:
        raise ValueError("validate on the ltc split of the same rule")
    used = {position_key(o["rule"], o["moves"]) for o in stc}
    if any(position_key(o["rule"], o["moves"]) in used for o in ltc):
        raise ValueError("openings overlap with the tuning book")
    dest.mkdir(parents=True)
    make_sides(out, manifest, dest)
    set_sides(out, manifest, dest, report["vector"], baseline, check_effective)
    engine = str(dest / "base" / manifest["engine"]["binary"])
    argv = ["run", "--output", str(dest / "match"), "--checker", str(checker)]
    argv += ["--book", str(book_path), "--base", engine, "--candidate", engine]
    argv += ["--config", str(dest / "base" / "config.toml")]
    argv += ["--candidate-config", str(dest / "candidate" / "config.toml")]
    kept = {k: manifest["settings"][k] for k in ("threads", "memory_mb", "draw_ply")}
    for key, value in (options | kept).items():
        argv += ["--" + key.replace("_", "-"), str(value)]
    run = {
        "pilot_manifest_sha256": manifest_id,
        "rule": manifest["rule"],
        "parameters": [p["name"] for p in params],
        "baseline": baseline,
        "candidate": report["vector"],
        "engine": engine,
        "book_sha256": digest(book_path),
        "overlapping_openings": 0,
        "argv": argv,
    }
    write_atomic(dest / "validation.json", run)
    return run


def validate(args):
    options = {k: getattr(args, k) for k in ("seed", "workers", "turn_ms", "grace_ms", "min_pairs")}
    options |= {k: getattr(args, k) for k in ("max_pairs", "elo0", "elo1", "alpha", "beta")}
    dest = args.validation
    run = make_validation_run(args.output, dest, args.book, args.checker, options)
    print(json.dumps(run, indent=2), flush=True)
    if args.prepare_only:
        return 0
    code = paired_match.main(run["argv"])
    # The runner copied both sides. Its plan must describe exactly what was checked above.
    plan = json.loads((dest / "match" / "plan.json").read_bytes())
    for side in ("base", "candidate"):
        if plan[side]["config_sha256"] != digest(dest / side / "config.toml") or plan[side][
            "binary_sha256"
        ] != digest(Path(run["engine"])):
            raise ValueError(f"{side} changed between check and match")
    return code


# ---------------------------------------------------------------------------
# Parameter selection


def search_summary(engine, config, rule, moves, depth, memory_mb):
    with Rapfi(engine, config, rule) as proc:
        for command in (
            "YXSHOWINFO",  # with SHOW_DETAIL: exact node counts instead of rounded ones
            "INFO SHOW_DETAIL 2",
            "INFO THREAD_NUM 1",
            f"INFO MAX_MEMORY {memory_mb << 20}",
            "INFO TIMEOUT_MATCH 0",
            "INFO TIMEOUT_TURN 600000",
            f"INFO MAX_DEPTH {depth}",
        ):
            proc.send(command)
        move, lines = proc.search(moves, 600)
    nodes = [int(line.split()[-1]) for line in lines if "TOTALNODES" in line]
    values = [line.split()[-1] for line in lines if " EVAL " in line]
    return {"move": move, "nodes": nodes[-1], "eval": values[-1] if values else None}


def sweep(args):
    """Fixed depth, one thread, so any difference comes from the parameter."""
    params = json.loads(args.params.read_text(encoding="utf-8"))["parameters"]
    params = [p | p["rules"][args.rule] for p in params if args.rule in p["rules"]]
    source = private_config(args.config)
    defaults = [p["default"] for p in params]
    vectors = {"default": defaults}
    for i, p in enumerate(params):
        for sign in (-1, 1):
            vector = defaults.copy()
            vector[i] += sign * p["step"]
            vectors[f"{p['name']} {sign * p['step']:+d}"] = vector
    books = {rule: json.loads((args.books / f"stc_{rule}.json").read_bytes()) for rule in RULES}
    results = {}
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(args.workers) as pool:
        for label, vector in vectors.items():
            root = Path(tmp) / label.replace(" ", "_")
            root.mkdir()
            for path in args.config.parent.iterdir():
                if path.suffix in (".lz4", ".bin"):
                    (root / path.name).symlink_to(path.resolve())
            config = root / "config.toml"
            config.write_text(tuned_config(source, args.rule, params, vector), encoding="utf-8")
            check_effective(args.engine, config, args.rule, params, vector)
            for rule, book in books.items():
                jobs = [
                    pool.submit(
                        *(search_summary, args.engine, config, rule),
                        *(opening["moves"], args.depth, args.memory_mb),
                    )
                    for opening in book[: args.positions]
                ]
                results[label, rule] = [job.result() for job in jobs]
    for (label, rule), rows in results.items():
        base = results["default", rule]
        nodes, base_nodes = (sum(r["nodes"] for r in x) for x in (rows, base))
        line = {
            "rule": rule,
            "vector": label,
            "nodes": nodes,
            "nodes_vs_default_pct": round(100 * nodes / base_nodes - 100, 2),
            "changed_searches": sum(a != b for a, b in zip(rows, base)),
            "changed_moves": sum(a["move"] != b["move"] for a, b in zip(rows, base)),
            "positions": len(rows),
        }
        print(json.dumps(line))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    commands = parser.add_subparsers(dest="command", required=True)
    here = Path(__file__).resolve().parent
    names = ("sweep", "plan", "run", "replay", "validate")
    sub = {name: commands.add_parser(name) for name in names}
    for name in ("plan", "run", "replay", "validate"):
        sub[name].add_argument("--output", required=True, type=Path, help="pilot directory")
        sub[name].add_argument("--checker", required=True, type=Path, help="rapfi_tests executable")
    for name in ("sweep", "plan"):
        sub[name].add_argument("--engine", required=True, type=Path, help="AB_TUNING build")
        sub[name].add_argument("--config", required=True, type=Path)
        sub[name].add_argument("--params", type=Path, default=here / "spsa_params.json")
        sub[name].add_argument("--rule", required=True, choices=RULES)
    cmd = sub["sweep"]
    cmd.add_argument("--books", required=True, type=Path, help="directory with stc_<rule>.json")
    for option, default in (("depth", 16), ("positions", 24), ("workers", 4), ("memory-mb", 128)):
        cmd.add_argument("--" + option, type=int, default=default)
    cmd = sub["plan"]
    cmd.add_argument("--book", required=True, type=Path, help="STC schedule from opening_books.py")
    cmd.add_argument("--group")
    cmd.add_argument("--names", help="comma-separated parameter names instead of --group")
    cmd.add_argument("--lr", type=float, default=1.0)
    for option in ("seed", "updates", "pairs", "max-attempts"):
        cmd.add_argument("--" + option, type=int, required=True)
    clock = cmd.add_mutually_exclusive_group(required=True)
    clock.add_argument("--turn-ms", type=int, default=0)
    clock.add_argument("--nodes", type=int, default=0, help="diagnostics only")
    for option, default in [
        ("threads", 1),
        ("workers", 1),
        ("memory-mb", 128),
        ("grace-ms", 500),
        ("timeout-ms", 60000),
        ("draw-ply", 225),
    ]:
        cmd.add_argument("--" + option, type=int, default=default)
    cmd = sub["validate"]
    cmd.add_argument("--validation", required=True, type=Path, help="new validation directory")
    cmd.add_argument("--book", required=True, type=Path, help="LTC schedule from opening_books.py")
    cmd.add_argument("--prepare-only", action="store_true", help="check and write, do not play")
    for option in ("seed", "turn-ms", "grace-ms", "min-pairs", "max-pairs"):
        cmd.add_argument("--" + option, type=int, required=True)
    cmd.add_argument("--workers", type=int, default=1)
    for option in ("elo0", "elo1"):
        cmd.add_argument("--" + option, type=float, required=True)
    for option in ("alpha", "beta"):
        cmd.add_argument("--" + option, type=float, default=0.05)
    args = parser.parse_args(argv)
    try:
        if args.command == "sweep":
            return sweep(args)
        if args.command == "validate":
            return validate(args)
        if args.command == "plan":
            result = make_plan(args)
        elif args.command == "run":
            result = run_pilot(args.output, args.checker)
        else:
            result = replay_run(args.output, args.checker)
        print(json.dumps(result, indent=2, allow_nan=False))
        return 0 if result.get("status", "COMPLETE") == "COMPLETE" else 1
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
