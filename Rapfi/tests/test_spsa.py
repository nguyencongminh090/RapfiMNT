# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Group selection cases adapted 2026-12-27 for Rapfi from Momoku's
# tests/test_match_integrity.py (ec762459). GPL v3, without warranty. See ../../Copying.txt.
"""TUNE-01 tests (docs/todo/TUNE-01-spsa.md). Real games are not needed here."""

import contextlib
import io
import itertools
import json
import os
import random
import re
import sys
import tempfile
import unittest
from pathlib import Path

import spsa
from match_game import COLORS
from piskvork import RULES

CHECKER = Path(os.environ["RAPFI_TESTS"]).resolve()
ENGINE = Path(os.environ["RAPFI_ENGINE"]).resolve()
TUNING_BUILD = os.environ.get("RAPFI_AB_TUNING", "").upper() in ("ON", "1", "TRUE", "YES")
ROOT = Path(__file__).resolve().parent.parent
PARAMS = ROOT / "scripts" / "spsa_params.json"
CONFIG = '[general]\nmessage_mode="ucilike"\ncoord_conversion_mode="flipY_X"\n'
NAMES = [
    "policy_reduction_scale",
    "policy_reduction_bias",
    "policy_prune_bias",
    "policy_prune_scale",
]


def load(path=PARAMS, rule="freestyle", evaluator="mix9svq", clock="turn", **select):
    return spsa.load_parameters(path, rule, evaluator, clock, **(select or {"group": "policy"}))


def param(name="x", default=100, lo=0, hi=200, step=10):
    return {"name": name, "default": default, "min": lo, "max": hi, "step": step}


class Fixture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def spec(self, **changes):
        """The committed manifest with the first parameter's Freestyle entry changed."""
        data = json.loads(PARAMS.read_text())
        data["parameters"][0]["rules"]["freestyle"].update(changes)
        path = self.root / "params.json"
        path.write_text(json.dumps(data))
        return path


class Parameters(Fixture):
    def test_loadParameters_invalidRange_rejectsSpec(self):
        for changes in [
            {"min": 361},
            {"max": 359},
            {"min": 360, "max": 360},
            {"step": 0},
            {"step": 181},
            {"default": 360.0},
            {"step": True},
        ]:
            with self.subTest(changes), self.assertRaises(ValueError):
                load(self.spec(**changes))
        self.assertEqual(load(self.spec(min=360))[0]["min"], 360)

    def test_loadParameters_startValue_keptBesideDefault(self):
        first = load(self.spec(start=300))[0]
        self.assertEqual((first["start"], first["default"]), (300, 360))
        self.assertNotIn("start", load()[0])

    def test_loadParameters_invalidStart_rejectsSpec(self):
        for start in (179, 541, 300.0, True, None):
            with self.subTest(start=start), self.assertRaises(ValueError):
                load(self.spec(start=start))

    def test_loadParameters_wrongRule_rejectsGroup(self):
        # Rule, evaluator, clock, unknown or empty selections and double selection all fail fast.
        for args in [
            {"rule": "renju", "group": "policy"},
            {"rule": "caro", "group": "policy"},
            {"evaluator": "classical", "group": "policy"},
            {"clock": "nodes-only", "group": "policy"},
            {"group": "time"},
            {"group": ""},
            {"names": ["policy_prune"]},
            {"names": []},
            {"names": [NAMES[0], NAMES[0]]},
            {"group": "policy", "names": [NAMES[0]]},
        ]:
            with self.subTest(args), self.assertRaises(ValueError):
                load(**args)
        self.assertEqual([p["name"] for p in load(names=NAMES[2:0:-1])], NAMES[2:0:-1])

    def test_loadParameters_currentValues_reproducesBaseline(self):
        source = (ROOT / "search" / "ab" / "parameter.h").read_text()
        for column, rule in enumerate(("freestyle", "standard")):
            params = load(rule=rule)
            self.assertEqual([p["name"] for p in params], NAMES)
            for p in params:
                table = re.search(rf"\b{p['engine']}\[RULE_NB\]\s*=\s*{{([^}}]+)}}", source)[1]
                value = table.split(",")[column].strip()
                scale = 100 if value.endswith("f") else 1
                with self.subTest(rule=rule, name=p["name"]):
                    self.assertEqual(round(float(value.rstrip("f")) * scale), p["default"])


class Optimizer(unittest.TestCase):
    def test_perturb_sameSeed_repeatsSigns(self):
        params = [param(str(i)) for i in range(4)]
        runs = []
        for seed in (7, 7, 8):
            rng = random.Random(seed)
            runs.append([spsa.perturb([100.0] * 4, params, k, rng) for k in range(1, 9)])
        self.assertEqual(runs[0], runs[1])
        self.assertNotEqual(runs[0], runs[2])
        self.assertEqual({s for delta, _, _ in runs[0] for s in delta}, {-1.0, 1.0})

    def test_perturb_nearBound_respectsLimits(self):
        params = [param(default=198), param(default=1), param(default=3, hi=3, step=1)]
        for k in range(1, 40):
            _, plus, minus = spsa.perturb([198.4, 0.0, 3.0], params, k, random.Random(k))
            for p, a, b in zip(params, plus, minus):
                self.assertTrue(p["min"] <= min(a, b) < max(a, b) <= p["max"])
                self.assertIs(type(a), int)

    def test_perturb_integerRounding_detectsCollapsedPair(self):
        # A step below one unit still moves both sides apart. Only an empty range collapses.
        for theta in (4.0, 4.5, 5.49, 5.5, 0.0, 200.0):
            _, plus, minus = spsa.perturb([theta], [param(step=1)], 1000, random.Random(1))
            self.assertNotEqual(plus, minus)
        with self.assertRaisesRegex(ValueError, "collapsed"):
            spsa.perturb([5.0], [param(default=5, lo=5, hi=5)], 1, random.Random(1))

    def test_updateParameters_knownOutcome_movesInExpectedDirection(self):
        # A = 10 at 5 updates, so the first gain is 1: 100 + 10 * 0.5 on +, 100 - 10 * 0.5 on -.
        params = [param("a"), param("b")]
        win_half = [(2, 0, 0), (0, 2, 0)]
        lose_half = [(0, 0, 2), (0, 2, 0)]
        start = [100.0, 100.0]
        self.assertEqual(
            spsa.update_parameters(start, params, [1.0, -1.0], 1, 5, 1.0, win_half), [105.0, 95.0]
        )
        self.assertEqual(
            spsa.update_parameters(start, params, [1.0, -1.0], 1, 5, 1.0, lose_half), [95.0, 105.0]
        )
        self.assertEqual(
            spsa.update_parameters([199.0], params[:1], [1.0], 1, 5, 1.0, win_half), [200.0]
        )
        self.assertEqual(start, [100.0, 100.0])

    def test_updateParameters_drawnPair_keepsCenter(self):
        center = [100.25]
        for pairs in ([(0, 2, 0)], [(1, 0, 1)], [(2, 0, 0), (0, 0, 2)]):
            self.assertEqual(
                spsa.update_parameters(center, [param()], [1.0], 3, 5, 1.0, pairs), center
            )

    def test_updateParameters_invalidPair_skipsUpdate(self):
        center = [100.25]
        for pairs in ([None], [(2, 0, 0), None], []):
            self.assertEqual(
                spsa.update_parameters(center, [param()], [1.0], 3, 5, 1.0, pairs), center
            )

    def test_updateParameters_pinnedSeedAndOutcomes_matchesMomokuStep(self):
        data = json.loads((Path(__file__).parent / "spsa_parity.json").read_text())
        params = data["parameters"]
        theta = [float(p["default"]) for p in params]
        rng = random.Random(data["seed"])
        clamped = 0
        for k, step in enumerate(data["steps"], 1):
            delta, plus, minus = spsa.perturb(theta, params, k, rng)
            ids = spsa.sample_openings(data["openings"], data["pairs"], rng)
            self.assertEqual((plus, minus, ids), (step["plus"], step["minus"], step["openings"]))
            theta = spsa.update_parameters(
                theta, params, delta, k, data["updates"], data["lr"], step["results"]
            )
            self.assertEqual(theta, step["center"])  # exact, not rounded
            clamped += any(t in (p["min"], p["max"]) for t, p in zip(theta, params))
        self.assertGreater(clamped, 0)
        self.assertNotEqual(theta, [round(t) for t in theta])


def book(rule="freestyle", split="stc", row=10, columns=range(8)):
    """One stone each. No two are equal under board symmetry within columns 0-7."""
    return [
        {"file": split, "family": rule, "rule": rule, "split": split, "id": f"{split}{x}"}
        | {"moves": [[x, row]]}
        for x in columns
    ]


def result(pair, points):
    """Two finished games worth `points` half-points to the candidate (plus)."""
    legs = {4: "WW", 3: "WD", 2: "WL", 1: "LD", 0: "LL"}[points]
    games = []
    for color, leg in zip(pair["colors"], legs):
        other = COLORS[color == "black"]
        winner = {"W": color, "L": other, "D": None}[leg]
        games.append(
            {"pair": pair["pair"], "candidate": color, "end": "five" if winner else "draw"}
            | {"winner": winner, "opening_id": pair["opening_id"]}
        )
    return games


class Pilot(Fixture):
    """Runs without engines: plays are scripted from the two vectors in the side configs."""

    def setUp(self):
        super().setUp()
        (self.root / "config.toml").write_text(
            CONFIG + '[model.evaluator]\ntype="mix9svq"\n[[model.evaluator.weights]]\n'
            'weight_file="w"\n'
        )
        (self.root / "w").write_text("weights")
        self.engine = self.root / "engine"
        self.engine.write_text("binary")
        self.book = self.root / "book.json"
        self.book.write_text(json.dumps(book()))
        self.played = []

    def plan(self, name="run", **changes):
        out = self.root / name
        options = {"updates": 6, "pairs": 4, "workers": 2, "max_attempts": 40, "seed": 5, "lr": 1.0}
        args = [
            *("plan", "--output", out, "--engine", self.engine, "--checker", CHECKER),
            *("--config", self.root / "config.toml", "--book", self.book, "--params", PARAMS),
            *("--group", "policy", "--rule", "freestyle", "--nodes", 100),
        ]
        for key, value in (options | changes).items():
            args += ["--" + key.replace("_", "-"), value]
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(spsa.main([str(a) for a in args]), 0)
        return out

    def vectors(self, root):
        found = []
        for side in ("candidate", "base"):
            text = (root / side / "config.toml").read_text()
            found.append([int(re.search(rf"(?m)^{n} = (\d+)$", text)[1]) for n in NAMES])
        return found

    def play(self, pair, opening, settings, root, checker):
        plus, minus = self.vectors(root)
        self.played.append((pair["pair"], opening["id"], plus, minus))
        # Any fixed function of the inputs, so a resumed run sees the same outcomes.
        return result(pair, (sum(plus) + 3 * pair["pair"]) % 5)

    def run_pilot(self, out, play=None):
        with contextlib.redirect_stdout(io.StringIO()):
            return spsa.run_pilot(out, CHECKER, play or self.play, probe=lambda *a: None)

    def interrupted(self, out, after, error=KeyboardInterrupt):
        calls = itertools.count(1)

        def play(*args):
            if next(calls) > after:
                raise error("stop")
            return self.play(*args)

        with self.assertRaises((error, RuntimeError)):
            self.run_pilot(out, play)

    def log(self, out, kind=None):
        rows = [json.loads(x) for x in (out / "pairs.jsonl").read_text().splitlines()]
        return [r for r in rows if kind in (None, r["type"])]


class Start(Fixture):
    def center(self, *specs):
        manifest = {"parameters": list(specs), "optimizer": {"seed": 1, "updates": 1, "pairs": 1}}
        return spsa.Pilot(manifest, [{"id": "a"}]).theta

    def test_pilot_startGiven_startsFromIt(self):
        self.assertEqual(self.center(param("a") | {"start": 150}, param("b")), [150.0, 100.0])

    def test_pilot_noStart_startsFromDefault(self):
        self.assertEqual(self.center(param("a"), param("b", default=40)), [100.0, 40.0])


class Resume(Pilot):
    def test_resumeRun_interruptedBatch_matchesUninterruptedRun(self):
        whole = self.run_pilot(self.plan("whole"))
        for after in (0, 1, 4, 5, 10, 23):
            with self.subTest(after=after):
                out = self.plan(f"cut{after}")
                self.interrupted(out, after)
                self.played.clear()
                report = self.run_pilot(out)
                self.assertEqual(report["center"], whole["center"])
                self.assertEqual(report["vector"], whole["vector"])
                self.assertEqual(report["trajectory"], whole["trajectory"])
                self.assertEqual(len(self.played), 24 - after)
                slots = [(r["update"], r["slot"]) for r in self.log(out, "pair")]
                self.assertEqual(sorted(slots), [(k, s) for k in range(1, 7) for s in range(4)])
                self.assertGreater(report["attempts"], 24)

    def test_resumeRun_fractionalCenter_preservesPrecision(self):
        out = self.plan(lr=0.37)
        self.interrupted(out, 9)
        saved = json.loads((out / "checkpoint.json").read_text())
        self.assertEqual(saved["completed"], 2)
        self.assertNotEqual(saved["center"], [round(x) for x in saved["center"]])
        report = self.run_pilot(out)
        self.assertEqual(report["trajectory"][1]["center"], saved["center"])

    def test_resumeRun_changedManifest_refusesResume(self):
        out = self.plan()
        self.interrupted(out, 9)
        raw = (out / "manifest.json").read_bytes()
        manifest = json.loads(raw)
        for path, value in [
            (("optimizer", "updates"), 7),
            (("optimizer", "seed"), 6),
            (("optimizer", "lr"), 2.0),
            (("settings", "nodes"), 200),
            (("max_attempts",), 41),
            (("parameters", 0, "step"), 51),
        ]:
            changed = json.loads(raw)
            node = changed
            for key in path[:-1]:
                node = node[key]
            self.assertNotEqual(node[path[-1]], value)
            node[path[-1]] = value
            (out / "manifest.json").write_text(json.dumps(changed))
            with self.subTest(path), self.assertRaises(ValueError):
                self.run_pilot(out)
        manifest["parameters"].reverse()
        (out / "manifest.json").write_text(json.dumps(manifest))
        with self.assertRaises(ValueError):
            self.run_pilot(out)
        (out / "manifest.json").write_bytes(raw)
        self.assertEqual(self.run_pilot(out)["status"], "COMPLETE")

    def test_resumeRun_tornLastRecord_replaysOnlyThatSlot(self):
        whole = self.run_pilot(self.plan("whole"))
        out = self.plan()
        self.interrupted(out, 6)
        log = out / "pairs.jsonl"
        lines = log.read_bytes().splitlines(keepends=True)
        last = max(i for i, x in enumerate(lines) if b'"type":"pair"' in x)
        log.write_bytes(b"".join(lines[:last]) + lines[last][:50])
        self.played.clear()
        report = self.run_pilot(out)
        self.assertEqual(report["center"], whole["center"])
        self.assertEqual(len(self.played), 24 - 5)
        # The same damage anywhere else is an error, not an interruption.
        log.write_bytes(lines[0][:20] + b"\n" + b"".join(lines[1:]))
        with self.assertRaises(ValueError):
            self.run_pilot(out)

    def test_resumeRun_checkpointAheadOfLog_refuses(self):
        out = self.plan()
        self.interrupted(out, 10)
        log = out / "pairs.jsonl"
        lines = log.read_bytes().splitlines(keepends=True)
        log.write_bytes(b"".join(lines[:4]))
        with self.assertRaisesRegex(ValueError, "checkpoint"):
            self.run_pilot(out)

    def test_resumeRun_completedRun_playsNothing(self):
        out = self.plan()
        report = self.run_pilot(out)
        before = (out / "pairs.jsonl").read_bytes()
        self.played.clear()
        self.assertEqual(self.run_pilot(out), report)
        self.assertEqual((self.played, (out / "pairs.jsonl").read_bytes()), ([], before))


class Runs(Pilot):
    def test_runPilot_failedPair_retriesSameOpeningAndChargesBudget(self):
        whole = self.run_pilot(self.plan("whole"))
        out = self.plan()
        failed = []

        def play(pair, opening, *rest):
            games = self.play(pair, opening, *rest)
            if pair["pair"] in (3, 6) and failed.count(pair["pair"]) < 2:
                failed.append(pair["pair"])
                games[1] |= {"end": "failure", "winner": None}
                games[1]["failure"] = {"engine": "base", "color": "white", "reason": "timeout"}
            return games

        report = self.run_pilot(out, play)
        self.assertEqual(report["center"], whole["center"])
        self.assertEqual((report["attempts"], report["failed_pairs"]), (28, 4))
        self.assertEqual(report["failures"], {"minus/white": 4})
        ids = {r["opening_id"] for r in self.log(out, "pair") if (r["update"], r["slot"]) == (1, 2)}
        self.assertEqual(len(ids), 1)

    def test_runPilot_budgetExhausted_stopsWithoutUpdate(self):
        out = self.plan(max_attempts=10, updates=2)
        fail = {"end": "failure", "winner": None}
        fail["failure"] = {"engine": "candidate", "color": "black", "reason": "x"}

        def play(pair, opening, *rest):
            games = self.play(pair, opening, *rest)
            if pair["pair"] > 6:
                games[0] |= fail
            return games

        report = self.run_pilot(out, play)
        self.assertEqual((report["status"], report["completed"]), ("BUDGET", 1))
        self.assertEqual((report["attempts"], len(self.log(out, "start"))), (10, 10))
        self.assertIsNone(report["vector"])
        # Asking again must not buy more games.
        self.played.clear()
        self.assertEqual(self.run_pilot(out, play), report)
        self.assertEqual(self.played, [])
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            self.plan("small", max_attempts=23)

    def test_runPilot_quadraticObjective_movesTowardOptimum(self):
        # Noise-free objective: fewer points the farther a side is from the optimum.
        optimum = [440, 190, 440, 32]
        steps = [50, 40, 40, 10]

        def distance(vector):
            return sum(((v - o) / s) ** 2 for v, o, s in zip(vector, optimum, steps))

        def play(pair, opening, settings, root, checker):
            plus, minus = self.vectors(root)
            edge = (distance(minus) - distance(plus)) / 4
            threshold = ((pair["pair"] - 1) % 4 + 0.5) / 4  # dithered to a proportional score
            points = 2 + (1 if edge > 0 else -1) * min(2, int(abs(edge) + threshold))
            return result(pair, points)

        report = self.run_pilot(self.plan(updates=60, max_attempts=240), play)
        start = [360, 253, 372, 48]
        self.assertLess(distance(report["center"]), 0.15 * distance(start))

    def test_runPilot_changedEngineCopy_refuses(self):
        for name in ("engine", "config.toml", "w"):
            out = self.plan("run-" + name)
            path = out / "engine" / name
            path.write_bytes(path.read_bytes() + b"\n")
            with self.subTest(name), self.assertRaises(ValueError):
                self.run_pilot(out)

    def test_tunedConfig_vector_appendsOneTable(self):
        text = spsa.tuned_config(CONFIG, "freestyle", load(), [1, 2, 3, 4])
        self.assertTrue(text.startswith(CONFIG))
        self.assertTrue(text.endswith("[search.ab_tuning.freestyle]\n" + "".join(
            f"{n} = {v}\n" for n, v in zip(NAMES, [1, 2, 3, 4]))))  # fmt: skip

    def test_tunedConfig_existingTable_refuses(self):
        text = spsa.tuned_config(CONFIG, "freestyle", load(), [1, 2, 3, 4])
        with self.assertRaises(ValueError):
            spsa.tuned_config(text, "freestyle", load(), [1, 2, 3, 4])


# Stands in for the engine process. It reports its config like a tuning build and wins by
# extending a row when policy_prune_bias is above the default, otherwise it scatters stones.
FAKE = r"""
import re, sys
from pathlib import Path
text = Path(sys.argv[2]).read_text()
defaults = dict(policy_reduction_scale=360, policy_reduction_bias=253,
                policy_prune_bias=372, policy_prune_scale=48)
values = {k: int(m[1]) if (m := re.search(rf"(?m)^{k} = (\d+)$", text)) else v
          for k, v in defaults.items()}
if "drop key" in text:
    values = defaults
for line in sys.stdin:
    cmd = line.strip()
    if cmd == "START 15":
        print("OK", flush=True)
    elif cmd == "YXTUNING":
        for k, v in values.items():
            print("TUNING freestyle", k, v, defaults[k], 0, 1000)
        print("TUNING END", flush=True)
    elif cmd == "ABOUT":
        print('name="Rapfi"', flush=True)
    elif cmd == "BOARD":
        board = []
    elif cmd == "DONE":
        n = (len(board) - 1) // 2
        win = values["policy_prune_bias"] > 372
        print(f"{n},{len(board) % 2}" if win else f"{2 * n},{13 + len(board) % 2}", flush=True)
    elif cmd == "END":
        break
    elif "," in cmd:
        board.append(tuple(map(int, cmd.split(","))))
"""


@unittest.skipIf(os.name == "nt", "POSIX executable fixture")
class Evidence(Pilot):
    def setUp(self):
        super().setUp()
        self.engine.write_text("#!" + sys.executable + "\n" + FAKE)
        self.engine.chmod(0o755)

    def cli(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                return spsa.main([str(a) for a in args]), out.getvalue()
            except SystemExit as exc:
                return exc.code, out.getvalue()

    def finished(self, **changes):
        out = self.plan(updates=2, pairs=2, draw_ply=14, **changes)
        code, text = self.cli("run", "--output", out, "--checker", CHECKER)
        self.assertEqual(code, 0, text)
        return out

    def test_replayRun_loggedOutcomes_rebuildsVector(self):
        out = self.finished()
        report = json.loads((out / "report.json").read_text())
        # Update 1: only minus is above the default, so it wins 4-0. Update 2: both are, 2-2.
        self.assertEqual([report[k] for k in ("wins", "draws", "losses")], [2, 0, 6])
        (out / "checkpoint.json").unlink()  # the log alone is enough
        code, text = self.cli("replay", "--output", out, "--checker", CHECKER)
        self.assertEqual(code, 0, text)
        self.assertEqual(json.loads(text)["center"], report["center"])
        self.assertGreater(report["center"][2], 372)

    def test_replayRun_editedResult_rejects(self):
        out = self.finished()
        log = out / "pairs.jsonl"
        rows = self.log(out)
        game = next(r for r in rows if r["type"] == "pair")["games"][0]
        game["winner"] = COLORS[game["winner"] == "black"]
        log.write_text("".join(json.dumps(r) + "\n" for r in rows))
        code, text = self.cli("replay", "--output", out, "--checker", CHECKER)
        self.assertEqual(code, 2)
        self.assertIn("adjudication", text)

    def test_replayRun_editedVector_rejects(self):
        out = self.finished()
        rows = self.log(out)
        next(r for r in rows if r["type"] == "pair")["plus"][0] += 1
        (out / "pairs.jsonl").write_text("".join(json.dumps(r) + "\n" for r in rows))
        self.assertEqual(self.cli("replay", "--output", out, "--checker", CHECKER)[0], 2)

    def test_checkEffective_differentValue_refuses(self):
        config = self.root / "config.toml"
        params = load()
        vector = [361, 253, 372, 48]
        side = self.root / "side.toml"
        side.write_text(spsa.tuned_config(config.read_text(), "freestyle", params, vector))
        spsa.check_effective(self.engine, side, "freestyle", params, vector)
        side.write_text(side.read_text() + "# drop key\n")
        with self.assertRaisesRegex(ValueError, "policy_reduction_scale"):
            spsa.check_effective(self.engine, side, "freestyle", params, vector)
        changed = [dict(params[0], default=350), *params[1:]]
        with self.assertRaises(ValueError):
            spsa.check_effective(self.engine, config, "freestyle", changed, [360, 253, 372, 48])

    def ltc(self, openings):
        path = self.root / "ltc.json"
        path.write_text(json.dumps(openings))
        return path

    def validation(self, out, openings, name="ltc"):
        options = {"seed": 9, "turn_ms": 150, "grace_ms": 5000, "workers": 2}
        options |= {"min_pairs": 1, "max_pairs": 3, "elo0": 0.0, "elo1": 30.0}
        options |= {"alpha": 0.05, "beta": 0.05}
        return spsa.make_validation_run(out, self.root / name, self.ltc(openings), CHECKER, options)

    def test_makeValidationRun_tuningOpening_rejectsOverlap(self):
        out = self.finished()
        # Row 4 is row 10 mirrored: other IDs and coordinates, same position.
        with self.assertRaisesRegex(ValueError, "overlap"):
            self.validation(out, book(split="ltc", row=4))
        with self.assertRaisesRegex(ValueError, "ltc"):
            self.validation(out, book(split="stc", row=14, columns=range(5, 8)))
        with self.assertRaises(ValueError):
            self.validation(out, book(rule="standard", split="ltc", row=14, columns=range(5, 8)))
        self.assertFalse((self.root / "ltc").exists())

    def test_makeValidationRun_frozenCandidate_preservesSettings(self):
        out = self.finished()
        report = json.loads((out / "report.json").read_text())
        manifest = json.loads((out / "manifest.json").read_text())
        run = self.validation(out, book(split="ltc", row=14, columns=range(5, 8)))
        args = dict(zip(run["argv"][1::2], run["argv"][2::2]))
        self.assertEqual((args["--base"], args["--base"]), (args["--candidate"], run["engine"]))
        for option, key in [
            ("--threads", "threads"),
            ("--memory-mb", "memory_mb"),
            ("--draw-ply", "draw_ply"),
        ]:
            self.assertEqual(int(args[option]), manifest["settings"][key])
        texts = [Path(args[k]).read_text() for k in ("--config", "--candidate-config")]
        self.assertEqual(run["baseline"], [360, 253, 372, 48])
        self.assertEqual(run["candidate"], report["vector"])
        for text, vector in zip(texts, (run["baseline"], run["candidate"])):
            self.assertIn(f"policy_prune_bias = {vector[2]}\n", text)
        strip = [re.sub(r"(?m)^policy_\w+ = \d+$", "", t) for t in texts]
        self.assertEqual(strip[0], strip[1])
        self.assertEqual(args["--turn-ms"], "150")

    def test_makeValidationRun_unfinishedPilot_refuses(self):
        out = self.plan(updates=2, pairs=2)
        with self.assertRaisesRegex(ValueError, "complete"):
            self.validation(out, book(split="ltc", row=14, columns=range(5, 8)))

    def test_makeValidationRun_candidateEqualsBaseline_refuses(self):
        out = self.finished(lr=0.001)
        with self.assertRaisesRegex(ValueError, "baseline"):
            self.validation(out, book(split="ltc", row=14, columns=range(5, 8)))


class RealEngine(Fixture):
    def setUp(self):
        super().setUp()
        self.config = self.root / "config.toml"
        self.config.write_text(CONFIG)

    @unittest.skipIf(TUNING_BUILD, "needs a normal build")
    def test_checkEffective_normalBuild_refuses(self):
        with self.assertRaisesRegex(ValueError, "AB_TUNING"):
            spsa.check_effective(ENGINE, self.config, "freestyle", load(), [360, 253, 372, 48])

    @unittest.skipUnless(TUNING_BUILD, "needs AB_TUNING=ON")
    def test_checkEffective_tuningBuild_reportsVector(self):
        params = load()
        defaults = [p["default"] for p in params]
        spsa.check_effective(ENGINE, self.config, "freestyle", params, defaults)
        vector = [410, 213, 332, 58]
        side = self.root / "side.toml"
        side.write_text(spsa.tuned_config(CONFIG, "freestyle", params, vector))
        spsa.check_effective(ENGINE, side, "freestyle", params, vector)
        with self.assertRaisesRegex(ValueError, "policy_reduction_scale"):
            spsa.check_effective(ENGINE, side, "freestyle", params, defaults)

    @unittest.skipUnless(TUNING_BUILD, "needs AB_TUNING=ON")
    def test_checkEffective_standardVector_reportsOnlyStandard(self):
        params = load(rule="standard")
        vector = [p["default"] + p["step"] for p in params]
        side = self.root / "side.toml"
        side.write_text(spsa.tuned_config(CONFIG, "standard", params, vector))
        spsa.check_effective(ENGINE, side, "standard", params, vector)
        # The Freestyle values must still be the defaults, and Standard must not be.
        with self.assertRaisesRegex(ValueError, "standard policy_reduction_scale"):
            spsa.check_effective(ENGINE, side, "freestyle", load(), [360, 253, 372, 48])

    @unittest.skipUnless(TUNING_BUILD, "needs AB_TUNING=ON")
    def test_sweep_smallBooks_reportsNodesAndLeavesOtherRulesUnchanged(self):
        for rule in RULES:
            moves = [[7, 7], [6, 8], [9, 8]]
            books = [{"moves": moves}, {"moves": [[7, 7], [8, 8], [5, 9], [6, 6]]}]
            (self.root / f"stc_{rule}.json").write_text(json.dumps(books))
        args = ["sweep", "--engine", ENGINE, "--config", self.config, "--books", self.root]
        args += ["--rule", "freestyle", "--depth", 6, "--positions", 2, "--workers", 2]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(spsa.main([str(a) for a in args]), 0)
        rows = [json.loads(line) for line in out.getvalue().splitlines()]
        self.assertEqual(len(rows), 3 * (1 + 2 * len(NAMES)))
        for row in rows:
            self.assertGreater(row["nodes"], 0)
            self.assertEqual(row["positions"], 2)
            if row["vector"] == "default" or row["rule"] != "freestyle":
                self.assertEqual((row["changed_searches"], row["nodes_vs_default_pct"]), (0, 0))


if __name__ == "__main__":
    unittest.main()
