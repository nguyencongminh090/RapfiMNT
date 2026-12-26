# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Original SPRT tests are part of Momoku. Adapted for Rapfi on 2026-12-26
# from tests/test_momoku_tune.py and tests/test_match_integrity.py (ec762459).
# Distributed under GPL version 3 without any warranty. See ../../Copying.txt.
import contextlib
import hashlib
import io
import json
import math
import os
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import patch

import paired_match as pm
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
for line in sys.stdin:
    cmd = line.strip()
    if cmd == "START 15":
        if mode=="start_timeout":
            print("MESSAGE waiting",flush=True)
            continue
        print("OK", flush=True)
    elif cmd == "ABOUT":
        print('name="Rapfi"', flush=True)
    elif cmd == "BOARD":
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


if __name__ == "__main__":
    unittest.main()
