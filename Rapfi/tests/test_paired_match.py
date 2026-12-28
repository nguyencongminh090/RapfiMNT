# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Original SPRT tests are part of Momoku. Adapted for Rapfi on 2026-12-26
# from tests/test_momoku_tune.py and tests/test_match_integrity.py (ec762459).
# Game-clock tests added 2026-12-28 (TEST-04), partly adapted from the clock tests in
# Momoku's tests/test_momoku_tune.py and tests/test_match_integrity.py (ec762459).
# Distributed under GPL version 3 without any warranty. See ../../Copying.txt.
import contextlib
import hashlib
import io
import json
import math
import os
import re
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import patch

import match_game as mg
import paired_match as pm
from match_game import COLORS
from piskvork import RULES
from sprt import compute_pentanomial_sprt, logistic_score, score_to_elo

CHECKER = Path(os.environ["RAPFI_TESTS"]).resolve()
ENGINE = Path(os.environ["RAPFI_ENGINE"]).resolve()
CONFIG = '[general]\nmessage_mode="ucilike"\ncoord_conversion_mode="flipY_X"\n'


class Statistics(unittest.TestCase):
    def test_pentanomial_sprt_clear_gain(self):
        # Strong positive pair score over 128 pairs: accepts [0, +20]
        stats = compute_pentanomial_sprt(
            pentanomial=[12, 4, 60, 8, 44],
            wins=156,
            draws=12,
            losses=88,
            elo0=0.0,
            elo1=20.0,
        )
        self.assertAlmostEqual(stats.llr, 3.8412054963006312, places=11)
        self.assertGreater(stats.elo, 50.0)
        self.assertGreater(stats.llr, stats.upper_bound)
        self.assertEqual(stats.status, "H1")
        self.assertGreater(stats.los, 0.99)

    def test_pentanomial_sprt_clear_regression(self):
        stats = compute_pentanomial_sprt(
            pentanomial=[44, 8, 60, 4, 12],
            wins=88,
            draws=12,
            losses=156,
            elo0=0.0,
            elo1=20.0,
        )
        self.assertAlmostEqual(stats.llr, -4.607818955877065, places=11)
        self.assertLess(stats.elo, -50.0)
        self.assertLess(stats.llr, stats.lower_bound)
        self.assertEqual(stats.status, "H0")
        self.assertLess(stats.los, 0.01)

    def test_pentanomial_sprt_equal_simplification(self):
        # Perfectly equal engines with realistic low pair variance over 256 pairs accept non-regression [-15, +2]
        stats = compute_pentanomial_sprt(
            pentanomial=[6, 0, 244, 0, 6],
            wins=256,
            draws=0,
            losses=256,
            elo0=-15.0,
            elo1=2.0,
        )
        self.assertAlmostEqual(stats.llr, 3.9076920413730463, places=11)
        self.assertAlmostEqual(stats.elo, 0.0, places=5)
        self.assertGreater(stats.llr, stats.upper_bound)
        self.assertEqual(stats.status, "H1")
        self.assertTrue(math.isfinite(stats.nelo))

    def test_computeSprt_pinnedVectors_matchesMomokuLlrAndBounds(self):
        # Values obtained from unmodified ec762459, including its 0.1 per bin.
        for bins, wdl, llr in [
            ([0, 0, 0, 0, 0], (0, 0, 0), 0.0),
            ([0, 0, 0, 0, 1], (2, 0, 0), 0.06804836515317136),
            ([0, 0, 1, 0, 1], (3, 0, 1), 0.112075499946521),
            ([0, 1, 1, 0, 1], (3, 1, 2), 0.059949328525396695),
            ([0, 0, 0, 0, 2048], (4096, 0, 0), 114.51745316672577),
            ([2048, 0, 0, 0, 0], (0, 0, 4096), -121.30179424995686),
        ]:
            stats = compute_pentanomial_sprt(bins, *wdl, 0, 20, 0.02, 0.10)
            self.assertAlmostEqual(stats.llr, llr, places=10)
            self.assertAlmostEqual(stats.lower_bound, -2.2823823856765264, places=12)
            self.assertAlmostEqual(stats.upper_bound, 3.8066624897703196, places=12)

    def test_scoreToElo_logistic_roundTrips(self):
        self.assertAlmostEqual(score_to_elo(logistic_score(-75)), -75)

    def test_computeSprt_badHypothesesOrRates_rejects(self):
        for params in [(1, 1), (2, 1), (0, math.nan), (0, 1, 0), (0, 1, 0.6, 0.4)]:
            with self.assertRaises(ValueError):
                compute_pentanomial_sprt([0] * 5, 0, 0, 0, *params)

    def test_scorePair_allNineResults_mapsToFiveBins(self):
        for a in range(3):
            for b in range(3):
                games = [
                    {"candidate": color, "winner": winner, "end": "five" if winner else "draw"}
                    for color, winner in [
                        ("black", ["white", None, "black"][a]),
                        ("white", ["black", None, "white"][b]),
                    ]
                ]
                self.assertEqual(
                    pm.score_pair(games), (a + b, [a, b].count(2), [a, b].count(1), [a, b].count(0))
                )

    def test_scorePair_missingOrForfeit_excludesBothLegs(self):
        win = {"candidate": "black", "winner": "black", "end": "five"}
        for games in [[win], [win, win], [win, {"candidate": "white", "end": "failure"}]]:
            self.assertIsNone(pm.score_pair(games))


def openings(rule="standard", count=6):
    return [
        {
            "file": "tiny.json",
            "family": rule,
            "rule": rule,
            "split": "stc",
            "id": str(x),
            "moves": [[x, 10]],
        }
        for x in range(count)
    ]


class Schedule(unittest.TestCase):
    def test_makeSchedule_sameSeed_repeatsOrder(self):
        first = pm.make_schedule(openings(), 42, 5)
        self.assertEqual(first, pm.make_schedule(openings(), 42, 5))
        self.assertNotEqual(first, pm.make_schedule(openings(), 43, 5))
        self.assertEqual(len({p["opening_id"] for p in first}), 5)

    def test_makeSchedule_oneOpening_swapsColors(self):
        (pair,) = pm.make_schedule(openings(count=1), 42, 1)
        self.assertEqual(pair, {"pair": 1, "opening_id": "0", "colors": ["black", "white"]})

    def test_makeSchedule_duplicateOrMixedBook_rejectsBeforePlay(self):
        for key, value in [
            ("rule", "renju"),
            ("split", "ltc"),
            ("family", "freestyle"),
            ("id", "0"),
            ("moves", [[0, 10]]),
        ]:
            book = openings()
            book[-1][key] = value
            with self.assertRaises(ValueError):
                pm.make_schedule(book, 42, 1)

    def test_checkGames_fiveOrOverline_appliesRuleAndFirstPly(self):
        moves = [
            [i, 7] if j == 0 else [2 * k, 0]
            for k, i in enumerate([0, 1, 2, 4, 5, 3])
            for j in range(2)
        ]
        with pm.Referee(CHECKER) as judge:
            replies = [judge.check(rule, moves) for rule in ("freestyle", "standard", "renju")]
        self.assertEqual(replies, ["five at ply 11", "OK", "forbidden at ply 11"])

    def test_checkGames_renjuDoubleThree_illegal(self):
        moves = [[6, 7], [0, 0], [8, 7], [1, 0], [7, 6], [2, 0], [7, 8], [3, 0], [7, 7]]
        with pm.Referee(CHECKER) as judge:
            self.assertEqual(judge.check("renju", moves), "forbidden at ply 9")


# A subprocess exercises the real pipes, deadlines, color mapping and END.
# Both sides read a script name from the private config. A winning script
# extends a five, a losing one scatters stones, independent of color.
FAKE = r"""
import sys
from pathlib import Path
mode = Path(sys.argv[2]).read_text().splitlines()[-1][1:]
threads = None
for line in sys.stdin:
    cmd = line.strip()
    if cmd == "START 15":
        if mode=="start_timeout":
            print("MESSAGE waiting",flush=True)
            continue
        print("OK", flush=True)
    elif cmd.startswith("INFO THREAD_NUM "):
        threads = int(cmd.split()[-1])
    elif cmd == "ABOUT":
        print('name="Rapfi"', flush=True)
    elif cmd == "BOARD":
        if mode == "four":
            assert threads == 4
        board = []
    elif cmd == "DONE":
        for i, (x,y,owner) in enumerate(board):
            assert owner == (1 if i%2 == len(board)%2 else 2)
        print("MESSAGE raw diagnostic", flush=True)
        if mode == "crash" or mode == f"fail-{board[0][0]}":
            sys.exit(5)
        if mode == "timeout":
            continue
        if mode == "delay":
            import select
            assert not select.select([sys.stdin], [], [], 0.01)[0]
        n = (len(board)-1)//2
        if mode == "extra":
            print("9,9",flush=True)
        if mode == "illegal":
            print("15,0", flush=True)
        elif mode == "win" or mode.startswith("fail-"):
            print(f"{n},0", flush=True)
        else:
            print(f"{2*n},{13 + len(board)%2}", flush=True)
    elif cmd == "END":
        break
    elif "," in cmd:
        board.append(tuple(map(int, cmd.split(","))))
"""


class Fixture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.engine = self.root / "fake"
        self.engine.write_text("#!" + sys.executable + "\n" + FAKE)
        self.engine.chmod(0o755)
        self.default = self.root / "config.toml"
        self.default.write_text(CONFIG)
        self.out = self.root / "run"

    def match(
        self,
        cand="win",
        base="lose",
        rule="standard",
        pairs=1,
        workers=1,
        threads=1,
        minimum=1,
        cap=12,
        clock=("--nodes", "1000"),
        real=False,
    ):
        book = self.root / "book.json"
        book.write_text(json.dumps(openings(rule)))
        configs = [self.root / (name + ".toml") for name in ["base", "candidate"]]
        for path, mode in zip(configs, (base, cand)):
            path.write_text(CONFIG + "#" + mode + "\n")
        engine = ENGINE if real else self.engine
        args = [
            "run",
            "--checker",
            str(CHECKER),
            "--book",
            str(book),
            "--output",
            str(self.out),
            "--base",
            str(engine),
            "--candidate",
            str(engine),
            "--config",
            str(configs[0]),
            "--candidate-config",
            str(configs[1]),
            "--min-pairs",
            str(minimum),
            "--max-pairs",
            str(pairs),
            "--elo0",
            "-200",
            "--elo1",
            "200",
            "--draw-ply",
            str(cap),
            "--workers",
            str(workers),
            "--threads",
            str(threads),
            *clock,
        ]
        with contextlib.redirect_stdout(io.StringIO()):
            rc = pm.main(args)
        report = json.loads((self.out / "report.json").read_text())
        self.assertEqual(rc, 0 if report["valid"] else 1)
        return report

    def games(self, name="games.jsonl"):
        return [json.loads(line) for line in (self.out / name).read_text().splitlines()]

    def rewrite(self, games, name="games.jsonl"):
        (self.out / name).write_text("".join(json.dumps(g) + "\n" for g in games))


class Matches(Fixture):
    def test_freezeEngine_twoWeights_recordsEffectiveConfigAndDigests(self):
        self.default.write_text(
            CONFIG + '[[model.evaluator.weights]]\nweight_file_black="b"\nweight_file_white="w"\n'
        )
        for name in ["b", "w"]:
            (self.root / name).write_text(name)
        info = pm.freeze_engine(ENGINE, self.default, self.root / "copy")
        self.assertEqual(
            info["models"], {k: hashlib.sha256(k.encode()).hexdigest() for k in ["b", "w"]}
        )
        self.assertNotEqual(info["config_sha256"], info["effective_sha256"])

    def test_playOpeningPair_realEngine_replaysBothLegs(self):
        for rule in RULES:
            self.out = self.root / rule
            report = self.match(rule=rule, real=True, cap=5)
            self.assertTrue(report["valid"])
            self.assertEqual(report["stats"]["draws"], 2)
            self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    def test_playOpeningPair_realEngineGameClock_replays(self):
        report = self.match(real=True, cap=5, clock=("--clock-ms", "2000", "--inc-ms", "20"))
        self.assertTrue(report["valid"])
        self.assertEqual(report["mode"], "game-clock")
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    @unittest.skipIf(os.name == "nt", "POSIX executable fixture")
    def test_playOpeningPair_eachRule_reversesColors(self):
        for rule in RULES:
            self.out = self.root / rule
            self.match(rule=rule)
            games = self.games()
            self.assertEqual([g["winner"] for g in games], ["black", "white"])
            self.assertEqual(pm.replay_match(self.out, CHECKER)["stats"]["wins"], 2)


@unittest.skipIf(os.name == "nt", "POSIX executable fixture")
class Evidence(Fixture):
    def test_runMatch_threads_freezesAndSendsToBothEngines(self):
        report = self.match(cand="four", base="four", threads=4, cap=4)
        self.assertTrue(report["valid"])
        self.assertEqual(json.loads((self.out / "plan.json").read_text())["threads"], 4)
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    def test_validatePlan_invalidThreads_rejects(self):
        for threads in (0, 257):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                self.match(threads=threads)
            self.assertFalse(self.out.exists())

    def test_playGame_whiteToMove_delayedMove_waitsBeforeEnd(self):
        report = self.match(cand="delay", cap=3, clock=("--turn-ms", "200"))
        self.assertTrue(report["valid"])
        self.assertEqual(self.games()[1]["moves"][1], [0, 14])

    def test_playGame_timeoutOrCrashOrIllegal_invalidatesRunAndKeepsDiagnostics(self):
        for mode in ("crash", "timeout", "illegal"):
            self.out = self.root / mode
            report = self.match(cand=mode, clock=("--turn-ms", "100", "--grace-ms", "50"))
            self.assertFalse(report["valid"])
            self.assertEqual(report["excluded"], [1])
            self.assertEqual(report["failures"], {"candidate/black": 1, "candidate/white": 1})
            self.assertEqual(report["stats"]["games"], 0)
            self.assertIn("raw diagnostic", str(self.games()[0]["failure"]))
            self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    def test_playGame_startTimeout_excludesPair(self):
        report = self.match(cand="start_timeout", clock=("--nodes", "100", "--timeout-ms", "500"))
        self.assertFalse(report["valid"])
        self.assertEqual(report["stats"]["pairs"], 0)
        self.assertEqual(self.games()[0]["failure"]["phase"], "startup")
        self.assertIn("MESSAGE waiting", self.games()[0]["failure"]["raw"])
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    def test_playGame_extraMove_invalidatesBothLegs(self):
        report = self.match(cand="extra", cap=3)
        self.assertFalse(report["valid"])
        self.assertEqual(report["stats"]["pairs"], 0)
        self.assertIn("extra", self.games()[0]["failure"]["reason"])
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    def test_validatePlan_badLimitsOrPlyCap_refusesBeforeSearch(self):
        for kwargs in [{"minimum": 2}, {"cap": 1}, {"clock": ("--nodes", "-1")}]:
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                self.match(**kwargs)
            self.assertFalse(self.out.exists())

    def test_main_scriptedGames_reproducesAllDecisions(self):
        for cand, base, status, stop, llr in [
            ("win", "lose", "H1", 3, 3.7598530176376252),
            ("lose", "win", "H0", 3, -3.759853017637624),
            ("lose", "lose", "INCONCLUSIVE", 4, 0.0),
        ]:
            self.out = self.root / status
            report = self.match(cand, base, pairs=4)
            stream = io.StringIO()
            with contextlib.redirect_stdout(stream):
                rc = pm.main(["replay", "--checker", str(CHECKER), "--output", str(self.out)])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(stream.getvalue()), report)
            self.assertEqual(report["stats"]["status"], status)
            self.assertEqual(report["stop_pair"], stop)
            self.assertAlmostEqual(report["stats"]["llr"], llr, places=11)

    def test_advanceSprt_earlyCrossing_waitsForMinimum(self):
        report = self.match(pairs=5, minimum=4)
        self.assertEqual((report["stop_pair"], report["stats"]["status"]), (4, "H1"))

    def test_runMatch_slowFirstPair_sameDecisionAsSerial(self):
        ready = threading.Event()
        play = pm.play_opening_pair

        def slow_first(pair, *args):
            if pair["pair"] == 1:
                self.assertTrue(ready.wait(10))
                return play(pair, *args)
            result = play(pair, *args)
            ready.set()
            return result

        self.out = self.root / "serial"
        serial = self.match(pairs=6)
        self.out = self.root / "parallel"
        with patch.object(pm, "play_opening_pair", side_effect=slow_first):
            parallel = self.match(pairs=6, workers=3)
        self.rewrite(reversed(self.games()))
        replayed = pm.replay_match(self.out, CHECKER)
        self.assertEqual(serial["stats"], parallel["stats"])
        self.assertEqual(parallel, replayed)
        self.assertEqual(replayed["late_pairs"], [4, 5])
        self.assertEqual([g["pair"] for g in self.games("late.jsonl")], [4, 4, 5, 5])

    def test_runMatch_workerError_keepsPrefixAndDiagnostic(self):
        play = pm.play_opening_pair

        def broken(pair, *args):
            if pair["pair"] == 2:
                raise RuntimeError("checker gone")
            return play(pair, *args)

        with (
            patch.object(pm, "play_opening_pair", side_effect=broken),
            contextlib.redirect_stderr(io.StringIO()),
            self.assertRaises(SystemExit),
        ):
            self.match(pairs=3)
        self.assertEqual(len(self.games()), 2)
        (error,) = self.games("errors.jsonl")
        self.assertEqual(error["pair"], 2)
        self.assertIn("checker gone", error["error"])
        with self.assertRaises(ValueError):
            pm.replay_match(self.out, CHECKER)

    def test_runMatch_lateFailure_invalidatesWithoutChangingPrefix(self):
        last = pm.make_schedule(openings(), 0, 4)[-1]["opening_id"]
        report = self.match(cand="fail-" + last, pairs=4, workers=2)
        self.assertFalse(report["valid"])
        self.assertEqual(report["late_pairs"], [4])
        self.assertEqual(report["excluded"], [4])
        self.assertEqual(report["stats"]["wins"], 6)
        self.assertEqual(report["stop_pair"], 3)
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)
        self.rewrite(self.games("late.jsonl")[:1], "late.jsonl")
        with self.assertRaisesRegex(ValueError, "missing leg"):
            pm.replay_match(self.out, CHECKER)

    def test_runMatch_existingDirectory_preservesEvidence(self):
        self.match()
        before = self.games()
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            self.match()
        self.assertEqual(before, self.games())

    def test_replayMatch_tamperedMove_rejectsGame(self):
        self.match()
        games = self.games()
        games[0]["moves"][-1] = games[0]["moves"][0]
        self.rewrite(games)
        with self.assertRaises(ValueError):
            pm.replay_match(self.out, CHECKER)

    def test_replayMatch_missingDuplicateOrChangedClock_rejectsEvidence(self):
        self.match()
        a, b = self.games()
        for games in [
            [a],
            [a, b, a],
            [a, a],
            [a, dict(b, winner="black")],
            [a, dict(b, turns=[])],
            [a, dict(b, opening_id="wrong")],
        ]:
            self.rewrite(games)
            with self.assertRaises(ValueError):
                pm.replay_match(self.out, CHECKER)

    def test_verifyGame_overBudget_rejectsClock(self):
        self.match(clock=("--turn-ms", "200", "--grace-ms", "10"))
        games = self.games()
        games[0]["turns"][0]["us"] = 210001
        self.rewrite(games)
        with self.assertRaisesRegex(ValueError, "clock"):
            pm.replay_match(self.out, CHECKER)

    def test_verifyGame_playAfterFive_rejectsContinuation(self):
        self.match()
        games = self.games()
        games[0]["moves"].append([12, 12])
        games[0]["turns"].append({"us": 1, "reply": "12,12"})
        self.rewrite(games)
        with self.assertRaisesRegex(ValueError, "five at ply"):
            pm.replay_match(self.out, CHECKER)

    def test_replayMatch_changedVerdict_flagsMismatch(self):
        report = self.match()
        report["stats"]["status"] = "H1"
        (self.out / "report.json").write_text(json.dumps(report))
        with self.assertRaisesRegex(ValueError, "report"):
            pm.replay_match(self.out, CHECKER)

    def test_replayMatch_changedPlan_rejectsRun(self):
        self.match()
        path = self.out / "plan.json"
        plan = json.loads(path.read_text())
        plan["elo1"] = 201
        path.write_text(json.dumps(plan))
        with self.assertRaises(ValueError):
            pm.replay_match(self.out, CHECKER)


# ---------------------------------------------------------------------------
# Game clock (TEST-04). Scripted engines on a fake monotonic clock, no waiting.


class FakeTime:
    """Replaces the time module inside match_game. One clock per worker thread."""

    def __init__(self):
        self.local = threading.local()

    def monotonic_ns(self):
        return getattr(self.local, "ns", 0)

    def advance(self, us):
        self.local.ns = self.monotonic_ns() + round(us * 1000)


SILENT = TimeoutError("Rapfi timed out")
CRASH = RuntimeError("Rapfi exited: []")


class ScriptedEngine:
    """`script(moves)` gives (microseconds, move or exception) for each request."""

    def __init__(self, label, clock, log, script, start_error=None, sync_error=None):
        self.label, self.clock, self.log, self.script = label, clock, log, script
        self.start_error, self.sync_error = start_error, sync_error
        self.last_reply = []

    def __enter__(self):
        self.clock.advance(5_000_000)  # Setup is never charged.
        if self.start_error:
            raise self.start_error
        self.last_reply = ["MESSAGE Loaded Mix9SVQ NNUE: start.bin", "OK"]
        return self

    def __exit__(self, *args):
        pass

    def send(self, command):
        self.log.append((self.label, command))

    def search(self, moves, timeout=60):
        self.log.append((self.label, "BOARD", len(moves), timeout))
        us, move = self.script(moves)
        self.clock.advance(us)
        if isinstance(move, Exception):
            self.last_reply = ["MESSAGE partial"]
            raise move
        self.last_reply = ["MESSAGE mix9svq nnue: weight loaded", f"{move[0]},{move[1]}"]
        return tuple(move), self.last_reply

    def synchronize(self, timeout):
        self.log.append((self.label, "ABOUT", timeout))
        self.clock.advance(3_000_000)  # The barrier is never charged.
        self.last_reply = ['name="fake"']
        if self.sync_error and any(e[:2] == (self.label, "BOARD") for e in self.log):
            raise self.sync_error


def scattered(color, moves):
    """Five scattered stones for black, a five for white, from the turn number."""
    n = len(moves) // 2
    return [2 * n % 15, 13 + n // 8] if color == "black" else [n, 0]


def turns(color, replies):
    """Reply list for one color: a duration in us, or (duration, move or exception)."""
    queue = iter(replies)

    def script(moves):
        reply = next(queue)
        return reply if isinstance(reply, tuple) else (reply, scattered(color, moves))

    return script


def clock_plan(clock=1000, inc=10, grace=0, cap=225, **changes):
    side = {"binary": "engine"}
    return pm.CLOCK_POLICY | {
        "base": side,
        "candidate": side,
        "threads": 1,
        "memory_mb": 128,
        "nodes": 0,
        "turn_ms": 0,
        "clock_ms": clock,
        "inc_ms": inc,
        "grace_ms": grace,
        "timeout_ms": 60000,
        "draw_ply": cap,
        **changes,
    }


OPENING = {"id": "0", "rule": "standard", "moves": [[0, 10]]}  # White is to move.


class Accounting(unittest.TestCase):
    def test_elapsedUs_fraction_roundsUp(self):
        self.assertEqual([mg.elapsed_us(ns) for ns in (0, 1, 999, 1000, 1001)], [0, 1, 1, 1, 2])

    def test_deadlineUs_aboveBase_capsAtTurnLimit(self):
        plan = clock_plan(clock=1000, grace=7)
        self.assertEqual(mg.deadline_us(plan, 5_000_000), 1_007_000)
        self.assertEqual(mg.deadline_us(plan, 400_000), 407_000)

    def test_deadlineUs_subMillisecond_noFreeTime(self):
        # 1.5 ms left is sent as 1 ms, and the last half millisecond is still the engine's own.
        plan = clock_plan()
        self.assertEqual(mg.deadline_us(plan, 1_500), 1_500)
        self.assertEqual(mg.update_balance(plan, 1_500, 1_499)["sent_ms"], 1)
        self.assertEqual(mg.update_balance(plan, 1_500, 1_500)["event"], "late")

    def test_deadlineUs_oldPlans_unchanged(self):
        old = {"turn_ms": 100, "grace_ms": 50, "timeout_ms": 7000}
        self.assertEqual(mg.deadline_us(old), 150_000)
        self.assertEqual(mg.deadline_us(old | {"turn_ms": 0}), 7_000_000)

    def test_updateBalance_exactDeadline_late(self):
        plan = clock_plan()
        events = [
            mg.update_balance(plan, 200_000, us)["event"] for us in (199_999, 200_000, 200_001)
        ]
        self.assertEqual(events, ["move", "late", "late"])

    def test_updateBalance_flagBeforeIncrement_noRescue(self):
        turn = mg.update_balance(clock_plan(inc=1000), 200_000, 200_001)
        self.assertEqual((turn["event"], turn["credit_us"], turn["after_us"]), ("late", 0, -1))

    def test_updateBalance_lateWithinTurnCap_noCredit(self):
        turn = mg.update_balance(clock_plan(), 3_000_000, 1_000_000)
        self.assertEqual(
            (turn["event"], turn["credit_us"], turn["after_us"]), ("late", 0, 2_000_000)
        )

    def test_updateBalance_withinGrace_chargesActualTime(self):
        turn = mg.update_balance(clock_plan(grace=50), 200_000, 249_999)
        self.assertEqual(
            turn,
            {
                "event": "move",
                "bank_us": 200_000,
                "sent_ms": 200,
                "us": 249_999,
                "credit_us": 10_000,
                "after_us": -39_999,
            },
        )

    def test_updateBalance_noBalance_flagsWithoutTurn(self):
        for bank in (0, -39_999):
            turn = mg.update_balance(clock_plan(grace=50), bank, None)
            self.assertEqual((turn["event"], turn["after_us"]), ("no balance", bank))
            self.assertIsNone(turn["sent_ms"])
        self.assertEqual(mg.update_balance(clock_plan(), 1, 0)["event"], "move")

    def test_updateBalance_repeatedTurns_matchesMomokuClock(self):
        # Momoku play_single_game: clock -= spent, flag below zero, then clock += inc.
        # The runners differ only at exactly zero, which is late here.
        plan, bank, reference, events = clock_plan(), 1_000_000, 1000.0, []
        for spent in (400_000, 300_000, 250_000, 79_999, 10_002):
            reference -= spent / 1000
            turn = mg.update_balance(plan, bank, spent)
            events.append(turn["event"])
            self.assertEqual(turn["event"], "late" if reference < 0 else "move")
            reference += 0 if reference < 0 else 10
            bank = turn["after_us"]
            self.assertAlmostEqual(bank / 1000, reference, places=6)
        self.assertEqual(events, ["move"] * 4 + ["late"])

    def test_loadedNetworks_bothEngines_keepsLoadLinesOnly(self):
        momoku = "MESSAGE Loaded Mix9SVQ NNUE: a.bin.lz4"
        rapfi = "MESSAGE mix9svq nnue: load weight from /x/b.bin.lz4"
        lines = [momoku, "OK", "MESSAGE Speed 1K | Depth 1-1 | Eval 3", rapfi, "7,7"]
        self.assertEqual(mg.loaded_networks(lines), [momoku, rapfi])


class ClockGames(unittest.TestCase):
    def setUp(self):
        self.log = []

    def play(self, white, black=(1000,) * 20, plan=None, candidate="white", **engine):
        """One game after a single black stone. White makes a five on its fifth move."""
        clock, plan = FakeTime(), plan or clock_plan()
        colors = iter(["black", "white"])
        scripts = {"black": turns("black", black), "white": turns("white", white)}

        def start(binary, config, rule, timeout):
            color = next(colors)
            return ScriptedEngine(color, clock, self.log, scripts[color], **engine)

        with (
            patch.object(mg, "Rapfi", start),
            patch.object(mg, "time", clock),
            pm.Referee(CHECKER) as judge,
        ):
            pair = {"pair": 1}
            game = mg.play_game(pair, candidate, OPENING, plan, Path("x"), judge)
        return json.loads(json.dumps(game))

    def verify(self, game, plan=None):
        with pm.Referee(CHECKER) as judge:
            mg.verify_game(game, OPENING, plan or clock_plan(), judge)

    def sent(self, color):
        return [
            int(e[1].split()[-1]) for e in self.log if e[0] == color and "TIME_LEFT" in str(e[1])
        ]

    def test_playGame_clock_commandOrder(self):
        self.play([1000] * 5, plan=clock_plan(clock=2000, inc=30))
        black = [e[1] for e in self.log if e[0] == "black"]
        self.assertEqual(
            black[:11],
            [
                "INFO THREAD_NUM 1",
                "INFO PONDERING 0",
                "INFO MAX_MEMORY 134217728",
                "INFO TIMEOUT_MATCH 2000",
                "INFO TIMEOUT_TURN 2000",
                "INFO TIME_INCREMENT 30",
                "INFO MAX_NODE 0",
                "ABOUT",
                "INFO TIME_LEFT 2000",
                "BOARD",
                "ABOUT",
            ],
        )
        self.assertEqual(sum("TIME_INCREMENT" in str(c) for c in black), 1)

    def test_playGame_clock_sendsBalanceBeforeEachMove(self):
        game = self.play([100_000] * 5)
        self.assertEqual((game["end"], game["winner"]), ("five", "white"))
        self.assertEqual(self.sent("white"), [1000, 910, 820, 730, 640])
        boards = [i for i, e in enumerate(self.log) if e[1] == "BOARD"]
        self.assertEqual(len(boards), 9)
        for i in boards:
            self.assertEqual(self.log[i - 1][0], self.log[i][0])
            self.assertIn("INFO TIME_LEFT", self.log[i - 1][1])
        self.verify(game)

    def test_playGame_oppositeColors_separateBanks(self):
        self.play([100_000] * 5, [1_000] * 4)
        self.assertEqual(self.sent("white"), [1000, 910, 820, 730, 640])
        self.assertEqual(self.sent("black"), [1000, 1009, 1018, 1027])

    def test_playGame_firstReply_includesLazyLoad(self):
        # The fake start and barrier take 5 s and 3 s, more than the whole bank.
        game = self.play([700_000] + [1000] * 4)
        self.assertEqual(game["turns"][0]["us"], 700_000)
        self.assertEqual(game["turns"][0]["after_us"], 310_000)
        self.assertEqual(game["end"], "five")

    def test_playGame_exactDeadline_flags(self):
        for us, end in [
            (999_999, "five"),
            (1_000_000, "time_forfeit"),
            (999_999.1, "time_forfeit"),
        ]:
            with self.subTest(us=us):
                game = self.play([us] + [1000] * 4)
                self.assertEqual(game["end"], end)
                self.verify(game)

    def test_playGame_lateReply_keptApartFromMoves(self):
        game = self.play([1000, 1_500_000])
        self.assertEqual(game["winner"], "black")
        self.assertEqual(len(game["moves"]), 3)
        self.assertEqual(len(game["turns"]), 2)
        flag = game["forfeit"]
        self.assertEqual((flag["engine"], flag["color"]), ("candidate", "white"))
        self.assertEqual(
            (flag["event"], flag["bank_us"], flag["sent_ms"]), ("late", 1_009_000, 1009)
        )
        self.assertEqual(
            (flag["us"], flag["credit_us"], flag["after_us"]), (1_500_000, 0, -491_000)
        )
        self.assertEqual(flag["raw"][-1], "1,0")
        self.assertNotIn("failure", game)

    def test_playGame_zeroIncrement_stillSendsClock(self):
        plan = clock_plan(inc=0)
        game = self.play([100_000] * 5, plan=plan)
        self.assertEqual(self.sent("white"), [1000, 900, 800, 700, 600])
        self.assertIn(("white", "INFO TIME_INCREMENT 0"), self.log)
        self.verify(game, plan)

    def test_playGame_turnCapBelowBalance_flagsBeforeCredit(self):
        plan = clock_plan(clock=100, inc=500)
        game = self.play([1000, 100_000], plan=plan)
        flag = game["forfeit"]
        self.assertEqual((flag["event"], flag["bank_us"]), ("late", 599_000))
        self.assertEqual((flag["credit_us"], flag["after_us"]), (0, 499_000))
        self.verify(game, plan)

    def test_playGame_noBalance_flagsBeforeRequest(self):
        plan = clock_plan(grace=50)
        game = self.play([1_040_000], plan=plan)
        self.assertEqual(game["turns"][0]["after_us"], -30_000)
        flag = game["forfeit"]
        self.assertEqual((flag["event"], flag["us"], flag["raw"]), ("no balance", None, []))
        self.assertEqual((flag["color"], game["winner"]), ("white", "black"))
        self.assertEqual(sum(e[:2] == ("white", "BOARD") for e in self.log), 1)
        self.assertEqual(self.sent("white"), [1000])
        self.verify(game, plan)

    def test_playGame_subMillisecondBalance_sendsZero(self):
        plan = clock_plan(inc=0)
        game = self.play([999_500, 499, 1], plan=plan)
        self.assertEqual(self.sent("white"), [1000, 0, 0])
        self.assertEqual((game["forfeit"]["bank_us"], game["forfeit"]["us"]), (1, 1))
        self.verify(game, plan)

    def test_playGame_missingReply_infrastructureFailure(self):
        for error, us in [(SILENT, 60_000_000), (CRASH, 10), (CRASH, 5_000_000)]:
            game = self.play([1000, (us, error)])
            self.assertEqual((game["end"], game["winner"]), ("failure", None))
            self.assertNotIn("forfeit", game)
            self.assertEqual(game["failure"]["bank_us"], 1_009_000)
            self.verify(game)
        self.assertEqual(next(e[3] for e in self.log if e[1] == "BOARD"), 60.0)

    def test_playGame_startFailure_isNotFlag(self):
        game = self.play([], start_error=SILENT)
        self.assertEqual((game["end"], game["failure"]["phase"]), ("failure", "startup"))
        self.verify(game)

    def test_playGame_lateIllegalMove_isFailure(self):
        for us in (10, 2_000_000):
            game = self.play([(us, [0, 10])])
            self.assertEqual((game["end"], game["winner"]), ("failure", None))
            self.assertIn("occupied", game["failure"]["reason"])
            self.verify(game)

    def test_playGame_lateExtraMove_isFailure(self):
        error = RuntimeError("extra move before ABOUT reply")
        game = self.play([2_000_000], sync_error=error)
        self.assertEqual((game["end"], game["failure"]["phase"]), ("failure", "sync"))
        self.verify(game)

    def test_playGame_lateFive_isFlag(self):
        game = self.play([1000] * 4 + [2_000_000])
        self.assertEqual((game["end"], game["winner"]), ("time_forfeit", "black"))
        self.assertEqual(game["forfeit"]["raw"][-1], "4,0")
        self.verify(game)

    def test_playGame_clock_recordsNetworks(self):
        game = self.play([1000] * 5)
        for color, count in [("black", 5), ("white", 6)]:  # START plus every reply here.
            lines = game["networks"][color]
            self.assertEqual(lines[0], "MESSAGE Loaded Mix9SVQ NNUE: start.bin")
            self.assertEqual(len(lines), count)

    def test_playGame_oldModes_unchanged(self):
        setup = [
            "INFO THREAD_NUM 1",
            "INFO PONDERING 0",
            "INFO MAX_MEMORY 134217728",
            "INFO TIMEOUT_MATCH 0",
        ]
        for turn, nodes, wait in [(100, 0, 0.15), (0, 500, 60.0)]:
            with self.subTest(turn=turn):
                self.log.clear()
                plan = {k: v for k, v in OLD_PLAN.items() if k != "schedule"}
                plan |= {"turn_ms": turn, "nodes": nodes, "draw_ply": 3}
                game = self.play([1000.9], [2000], plan=plan)
                start = [*setup, f"INFO TIMEOUT_TURN {turn}", f"INFO MAX_NODE {nodes}"]
                log = [(c, i) for c in ("black", "white") for i in [*start, ("ABOUT", 60.0)]]
                log += [("white", ("BOARD", 1, wait)), ("white", ("ABOUT", 60.0))]
                log += [("black", ("BOARD", 2, wait)), ("black", ("ABOUT", 60.0))]
                self.assertEqual([(e[0], e[1] if len(e) == 2 else e[1:]) for e in self.log], log)
                self.assertEqual(
                    game,
                    {
                        "pair": 1,
                        "opening_id": "0",
                        "candidate": "white",
                        "moves": [[0, 10], [0, 0], [2, 13]],
                        "turns": [{"us": 1000, "reply": "0,0"}, {"us": 2000, "reply": "2,13"}],
                        "end": "draw",
                        "winner": None,
                    },
                )
                self.verify(game, plan)

    def test_verifyGame_clockBalances_recomputed(self):
        game = self.play([100_000] * 5)
        self.verify(game)
        self.assertEqual(
            game["turns"][2],
            {
                "event": "move",
                "bank_us": 910_000,
                "sent_ms": 910,
                "us": 100_000,
                "credit_us": 10_000,
                "after_us": 820_000,
                "reply": "1,0",
            },
        )

    def test_verifyGame_alteredDurationOrBalance_rejects(self):
        for key in ("us", "bank_us", "sent_ms", "credit_us", "after_us"):
            for value in (1, None, -1, 100_000.0):
                game = self.play([100_000] * 5)
                game["turns"][2][key] = value
                with (
                    self.subTest(key=key, value=value),
                    self.assertRaisesRegex(ValueError, "clock"),
                ):
                    self.verify(game)

    def test_verifyGame_falseFlagOrMoveAfterFlag_rejects(self):
        flagged = self.play([1000, 1_500_000])
        early = json.loads(json.dumps(flagged))
        early["forfeit"] |= {"us": 5000, "after_us": 1_004_000}
        with self.assertRaisesRegex(ValueError, "forfeit"):
            self.verify(early)
        wrong = json.loads(json.dumps(flagged)) | {"winner": "white"}
        with self.assertRaisesRegex(ValueError, "adjudication"):
            self.verify(wrong)
        other = json.loads(json.dumps(flagged))
        other["forfeit"] |= {"engine": "base"}
        with self.assertRaisesRegex(ValueError, "forfeit"):
            self.verify(other)
        # Play on after the late reply as if it had been accepted.
        more = json.loads(json.dumps(flagged))
        late = more.pop("forfeit")
        more["turns"].append({k: late[k] for k in mg.CLOCK_FIELDS} | {"reply": "1,0"})
        more["moves"].append([1, 0])
        more |= {"end": "draw", "winner": None}
        with self.assertRaisesRegex(ValueError, "clock"):
            self.verify(more)

    def test_verifyGame_unknownForfeitEvent_rejects(self):
        game = self.play([1000, 1_500_000])
        game["forfeit"]["event"] = "no balance"
        with self.assertRaisesRegex(ValueError, "forfeit"):
            self.verify(game)
        with self.assertRaises(ValueError):
            self.verify(game, OLD_PLAN)  # Old plans have no flags.

    def test_verifyGame_lateMoveClaimedAsFailure_rejects(self):
        game = self.play([1000, 1_500_000])
        flag = game.pop("forfeit")
        game |= {"end": "failure", "winner": None}
        game["failure"] = {
            "engine": "candidate",
            "color": "white",
            "reason": "deadline exceeded",
            "phase": "move",
            "elapsed_us": flag["us"],
            "raw": flag["raw"],
            "bank_us": flag["bank_us"],
            "sent_ms": flag["sent_ms"],
        }
        with self.assertRaisesRegex(ValueError, "illegal-move"):
            self.verify(game)

    def test_verifyGame_failureAfterEmptyBank_rejects(self):
        plan = clock_plan(grace=50)
        game = self.play([1_040_000], plan=plan)
        del game["forfeit"]
        game |= {"end": "failure", "winner": None}
        game["failure"] = {
            "engine": "candidate",
            "color": "white",
            "reason": "Rapfi timed out",
            "phase": "move",
            "elapsed_us": 60_000_000,
            "raw": [],
            "bank_us": -30_000,
            "sent_ms": -30,
        }
        with self.assertRaisesRegex(ValueError, "balance"):
            self.verify(game, plan)

    def test_verifyGame_flagOnFinishedGame_rejects(self):
        game = self.play([1000] * 5)
        flag = mg.update_balance(clock_plan(), 1_036_000, 2_000_000)
        flag |= {"engine": "base", "color": "black", "raw": ["9,9"]}
        game |= {"end": "time_forfeit", "winner": "white", "forfeit": flag}
        with self.assertRaisesRegex(ValueError, "forfeit"):
            self.verify(game)


# A plan written before TEST-04. Its bytes, hashes and report must never change.
OLD_PLAN = pm.POLICY | {
    "book_sha256": "b" * 64,
    "checker_sha256": "c" * 64,
    "base": {"binary": "engine"},
    "candidate": {"binary": "engine"},
    "seed": 7,
    "workers": 1,
    "threads": 1,
    "nodes": 0,
    "turn_ms": 100,
    "grace_ms": 50,
    "timeout_ms": 60000,
    "memory_mb": 128,
    "draw_ply": 3,
    "min_pairs": 1,
    "max_pairs": 1,
    "elo0": 0.0,
    "elo1": 10.0,
    "alpha": 0.05,
    "beta": 0.05,
    "schedule": [{"pair": 1, "opening_id": "0", "colors": ["white", "black"]}],
    "source": {"rule": "standard", "family": "standard", "split": "stc", "file": "tiny.json"},
}


def flag_game(candidate, color, **changes):
    """A minimal game lost on time by `color`."""
    engine = "candidate" if candidate == color else "base"
    winner = "white" if color == "black" else "black"
    flag = {"engine": engine, "color": color}
    return {
        "candidate": candidate,
        "end": "time_forfeit",
        "winner": winner,
        "forfeit": flag,
    } | changes


def won_game(candidate):
    return {"candidate": candidate, "end": "five", "winner": candidate}


class ClockReports(unittest.TestCase):
    def match(self, pairs=4, **changes):
        plan = clock_plan(**changes) | {k: OLD_PLAN[k] for k in ("alpha", "beta", "source")}
        plan |= {"elo0": -200.0, "elo1": 200.0, "min_pairs": 1, "max_pairs": pairs, "workers": 2}
        return pm.Match(plan)

    def test_scorePair_flag_excludesBothLegs(self):
        for color in ("black", "white"):
            pair = [flag_game("black", color), won_game("white")]
            self.assertIsNone(pm.score_pair(pair))

    def test_advance_flagInPrefix_invalidatesRun(self):
        match = self.match()
        match.advance(1, [won_game("black"), won_game("white")])
        match.advance(2, [flag_game("black", "white"), won_game("white")])
        report = match.report()
        self.assertFalse(report["valid"])
        self.assertEqual((report["stop_pair"], report["excluded"]), (2, [2]))
        self.assertEqual(report["stats"]["status"], "INVALID")
        self.assertEqual(report["stats"]["pentanomial"], [0, 0, 0, 0, 1])

    def test_advance_lateFlag_keepsEarlierDecision(self):
        match = self.match()
        for index in (1, 2, 3):
            match.advance(index, [won_game("black"), won_game("white")])
        before = json.dumps(match.report()["stats"])
        match.advance(4, [flag_game("black", "black"), won_game("white")])
        report = match.report()
        self.assertEqual(report["stats"]["status"], "H1")
        self.assertEqual(json.dumps(report["stats"]), before)
        self.assertEqual((report["stop_pair"], report["late_pairs"]), (3, [4]))
        self.assertEqual(report["excluded"], [4])
        self.assertFalse(report["valid"])

    def test_report_timeLossesByEngineAndColor_separateFromFailures(self):
        match = self.match()
        failed = {"candidate": "white", "end": "failure", "winner": None}
        failed["failure"] = {"engine": "base", "color": "black"}
        match.advance(1, [flag_game("black", "white"), failed])
        report = match.report()
        self.assertEqual(report["clock"]["time_losses"], {"prefix": {"base/white": 1}, "late": {}})
        self.assertEqual(report["failures"], {"base/black": 1})

    def test_report_clockResult_chargesFlagToLatePlayer(self):
        match = self.match()
        match.advance(1, [flag_game("black", "white"), flag_game("white", "white")])
        report = match.report()
        self.assertEqual(report["stats"]["games"], 0)
        self.assertEqual(report["clock"]["result"]["prefix"], {"wins": 1, "draws": 0, "losses": 1})

    def test_report_lateGames_outsideScoredPrefix(self):
        match = self.match()
        for index in (1, 2, 3):
            match.advance(index, [won_game("black"), won_game("white")])
        match.advance(4, [flag_game("black", "black"), won_game("white")])
        clock = match.report()["clock"]
        self.assertEqual(clock["result"]["prefix"], {"wins": 6, "draws": 0, "losses": 0})
        self.assertEqual(clock["result"]["late"], {"wins": 1, "draws": 0, "losses": 1})
        self.assertEqual(clock["time_losses"], {"prefix": {}, "late": {"candidate/black": 1}})

    def test_report_legacyModes_sameKeys(self):
        # Digests computed with the runner from before TEST-04.
        match = pm.Match(OLD_PLAN)
        draw = {"end": "draw", "winner": None, "turns": [{"us": 1, "reply": "0,0"}]}
        match.advance(1, [draw | {"candidate": c} for c in ("white", "black")])
        report = match.report()
        self.assertEqual(report["plan_sha256"], OLD_PLAN_SHA256)
        self.assertEqual(report["games_sha256"], OLD_GAMES_SHA256)
        self.assertEqual(hashlib.sha256(pm.encode(report)).hexdigest(), OLD_REPORT_SHA256)
        self.assertEqual(report["mode"], "clock")


OLD_PLAN_SHA256 = "2337644bdf87a23b42b5bb533f94b427e72240edd80caa2fa7169085208dc572"
OLD_GAMES_SHA256 = "08dd83725f7dfdf2638ba150904ca766b02547f43948e18df7b3c36e81a191df"
OLD_REPORT_SHA256 = "5a22999faad58351195c407a7c549add9493d02420c8f289fb2d5d22b315523e"


class ClockPlans(Fixture):
    """Validation, then complete runs with scripted engines and the real referee."""

    def refuse(self, *clock, **kwargs):
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors), self.assertRaises(SystemExit):
            self.match(clock=clock, **kwargs)
        self.assertFalse(self.out.exists())
        return errors.getvalue()

    def plan(self):
        return json.loads((self.out / "plan.json").read_text())

    def scripted(self, spend, clock=("--clock-ms", "1000", "--inc-ms", "10"), both=None, **kwargs):
        """`spend(side, moves)` gives the microseconds of a reply. The candidate makes fives.

        `both(color, moves)` replaces that by one script for the two sides.
        """
        timer = FakeTime()

        def start(binary, config, rule, timeout):
            side = binary.parent.name

            def script(moves):
                if both:
                    return both(COLORS[len(moves) % 2], moves)
                n = len(moves) // 2
                move = [n, 0] if side == "candidate" else [2 * n % 15, 12 + len(moves) % 2]
                return spend(side, moves), move

            return ScriptedEngine(side, timer, [], script)

        with patch.object(mg, "Rapfi", start), patch.object(mg, "time", timer):
            return self.match(clock=clock, **kwargs)

    def test_main_clockModes_mutuallyExclusive(self):
        for other in ("--turn-ms", "--nodes"):
            self.assertIn("not allowed with", self.refuse("--clock-ms", "1000", other, "100"))
        self.refuse("--turn-ms", "100", "--nodes", "100")
        self.refuse("--clock-ms", "0")

    def test_main_incrementWithFixedTurn_rejects(self):
        for mode in ("--turn-ms", "--nodes"):
            for inc in ("0", "10"):
                self.assertIn("increment", self.refuse(mode, "100", "--inc-ms", inc))

    def test_runMatch_gameClock_freezesBothLimitsAndGrace(self):
        clock = ("--clock-ms", "1500", "--inc-ms", "20", "--grace-ms", "30")
        report = self.scripted(lambda side, moves: 1000, clock=clock)
        plan = self.plan()
        self.assertEqual([plan[k] for k in ("clock_ms", "inc_ms", "grace_ms")], [1500, 20, 30])
        self.assertEqual((plan["turn_ms"], plan["nodes"]), (0, 0))
        self.assertEqual({k: plan[k] for k in pm.CLOCK_POLICY}, pm.CLOCK_POLICY)
        self.assertNotEqual(plan["schema"], pm.POLICY["schema"])
        self.assertEqual(report["mode"], "game-clock")
        self.assertEqual(
            [report["clock"][k] for k in ("clock_ms", "inc_ms", "grace_ms")], [1500, 20, 30]
        )
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    def test_runMatch_sameScriptBothSides_mirrorsLegs(self):
        # Two copies of one deterministic engine: the legs may differ only in who is who.
        def same(color, moves):
            return 1000 * (len(moves) * 7 % 50 + 1), scattered(color, moves)

        report = self.scripted(None, pairs=4, workers=2, both=same)
        games = self.games()
        self.assertEqual(report["stats"]["pentanomial"], [0, 0, 4, 0, 0])
        for first, second in zip(games[::2], games[1::2], strict=True):
            for key in ("moves", "turns", "winner", "end"):
                self.assertEqual(first[key], second[key])
            self.assertNotEqual(first["candidate"], second["candidate"])

    def test_runMatch_graceDefault_zeroOnlyForGameClock(self):
        keys = None
        for name, clock, grace in [
            ("clock", ("--clock-ms", "1000"), 0),
            ("turn", ("--turn-ms", "1000"), 100),
            ("nodes", ("--nodes", "1000"), 100),
        ]:
            self.out = self.root / name
            self.scripted(lambda side, moves: 1000, clock=clock)
            plan = self.plan()
            self.assertEqual(plan["grace_ms"], grace)
            if name == "clock":
                self.assertEqual(plan["inc_ms"], 0)
                keys = set(plan)
            else:
                self.assertEqual(keys - set(plan), {"clock_ms", "inc_ms", "clock_policy"})
                self.assertEqual(set(plan), set(OLD_PLAN))

    def test_validatePlan_incrementWithoutClock_rejects(self):
        self.scripted(lambda side, moves: 1000, clock=("--turn-ms", "1000"))
        self.reject(inc_ms=0)

    def reject(self, drop=(), **changes):
        plan = {k: v for k, v in self.plan().items() if k not in drop} | changes
        book = (self.out / "book.json").read_bytes()
        with self.assertRaises((ValueError, KeyError)):
            pm.validate_plan(plan, book, CHECKER)

    def test_validatePlan_negativeOrOverflow_rejects(self):
        self.refuse("--clock-ms", "-1")
        self.refuse("--clock-ms", "1000", "--inc-ms", "-1")
        self.refuse("--clock-ms", "1000", "--grace-ms", "-1")
        wait = ("--timeout-ms", "9000000000")
        self.refuse("--clock-ms", "2147483647", *wait)
        self.refuse("--clock-ms", "4294967297", *wait)

    def test_validatePlan_earnedCreditsReachSentinel_rejects(self):
        # Draw cap 12 allows six moves per color.
        wait = ("--timeout-ms", "9000000000")
        highest = 2147483647 - 1 - 6 * 100
        self.scripted(
            lambda side, moves: 1000, clock=("--clock-ms", str(highest), "--inc-ms", "100", *wait)
        )
        self.out = self.root / "over"
        self.refuse("--clock-ms", str(highest + 1), "--inc-ms", "100", *wait)

    def test_validatePlan_watchdogWithinDeadline_rejects(self):
        clock = ("--clock-ms", "60000", "--inc-ms", "600")
        self.assertIn("timeout", self.refuse(*clock))
        self.assertIn("timeout", self.refuse(*clock, "--grace-ms", "5", "--timeout-ms", "60005"))
        self.scripted(lambda side, moves: 1000, clock=(*clock, "--timeout-ms", "60001"))

    def test_validatePlan_oldPlanWithoutClock_accepts(self):
        report = self.scripted(lambda side, moves: 1000, clock=("--turn-ms", "1000"))
        book = (self.out / "book.json").read_bytes()
        self.assertEqual(len(pm.validate_plan(self.plan(), book, CHECKER)), 6)
        self.assertNotIn("clock", report)

    def test_validatePlan_clockWithTurnOrNodes_rejects(self):
        self.scripted(lambda side, moves: 1000)
        self.reject(turn_ms=100)
        self.reject(nodes=100)
        self.reject(clock_ms=0, turn_ms=100)

    def test_validatePlan_nonIntegerClock_rejects(self):
        self.scripted(lambda side, moves: 1000)
        for key in ("clock_ms", "inc_ms", "grace_ms", "timeout_ms"):
            for value in (True, 1000.5, "1000"):
                with self.subTest(key=key, value=value):
                    self.reject(**{key: value})

    def test_validatePlan_mixedPolicy_rejects(self):
        self.scripted(lambda side, moves: 1000)
        self.reject(schema=pm.POLICY["schema"])
        self.reject(clock_policy="none")
        self.reject(drop=["clock_policy"])
        self.reject(drop=["inc_ms"])
        self.reject(drop=["clock_ms"])
        self.out = self.root / "old"
        self.scripted(lambda side, moves: 1000, clock=("--turn-ms", "1000"))
        self.reject(schema=pm.CLOCK_POLICY["schema"])
        self.reject(clock_policy=pm.CLOCK_POLICY["clock_policy"])

    def test_replayMatch_flaggedRun_agrees(self):
        # Same three cases as Momoku's test_clock_audit_replays_clocks_and_flags_forfeits.
        clean = self.scripted(lambda side, moves: 50_000, pairs=2)
        self.assertTrue(clean["valid"])
        self.assertEqual(pm.replay_match(self.out, CHECKER), clean)

        overspent = self.games()
        for turn in overspent[0]["turns"]:
            turn["us"] = 400_000
        self.rewrite(overspent)
        with self.assertRaisesRegex(ValueError, "clock"):
            pm.replay_match(self.out, CHECKER)

        self.out = self.root / "flag"
        flagged = self.scripted(
            lambda side, moves: 2_000_000 if side == "base" and len(moves) == 4 else 50_000, pairs=2
        )
        self.assertFalse(flagged["valid"])
        self.assertEqual(flagged["excluded"], [1])
        self.assertEqual(flagged["clock"]["time_losses"]["prefix"], {"base/black": 1})
        self.assertEqual(pm.replay_match(self.out, CHECKER), flagged)

    def test_replayMatch_lateFlag_agrees(self):
        last = int(pm.make_schedule(openings(), 0, 4)[-1]["opening_id"])
        report = self.scripted(
            lambda side, moves: 2_000_000 if side == "base" and moves[0][0] == last else 50_000,
            pairs=4,
            workers=2,
        )
        self.assertEqual((report["stop_pair"], report["stats"]["status"]), (3, "H1"))
        self.assertEqual((report["late_pairs"], report["excluded"]), ([4], [4]))
        self.assertEqual(report["clock"]["time_losses"]["prefix"], {})
        self.assertEqual(sum(report["clock"]["time_losses"]["late"].values()), 2)
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)

    def test_replayMatch_legacyPlan_preservesDigest(self):
        report = self.scripted(lambda side, moves: 1000, clock=("--turn-ms", "1000"))
        records = b"".join(pm.encode(g) for g in self.games())
        self.assertEqual(report["games_sha256"], hashlib.sha256(records).hexdigest())
        plan = (self.out / "plan.json").read_bytes()
        self.assertEqual(report["plan_sha256"], hashlib.sha256(plan).hexdigest())
        self.assertIsNone(re.search(rb"clock_ms|inc_ms|clock_policy", plan))
        self.assertIsNone(re.search(rb"bank_us|sent_ms|networks|forfeit", records))
        self.assertEqual(pm.replay_match(self.out, CHECKER), report)


if __name__ == "__main__":
    unittest.main()
