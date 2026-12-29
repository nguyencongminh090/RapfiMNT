import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import MagicMock, patch

from search25_replay import check_blocks, completed, replay, review, trace

# White to move at ply 7, with one block at 4,0.
FORCED = [(0, 0), (2, 2), (1, 0), (3, 3), (2, 0), (5, 5), (3, 0), (4, 0)]


class ReplayTests(unittest.TestCase):
    def test_completed_multiplePasses_keepsLastComplete(self):
        lines = [
            "INFO DEPTH 2",
            "INFO PV DONE",
            "INFO DEPTH 2",
            "INFO TOTALNODES 37",
            "INFO PV DONE",
            "INFO DEPTH 3",
            "4,5",
        ]
        self.assertEqual(
            completed(lines), {"depth": "2", "totalnodes": "37", "passes": 2}
        )

    def test_completed_trivialMove_noInventedDepth(self):
        self.assertEqual(completed(["4,5"]), {"passes": 0})

    def test_trace_diagnosticEngine_decodesStamps(self):
        lines = [
            "INFO DEPTH 2",
            'MESSAGE SEARCH28 {"stop": 1200, "idle": 1450}',
            "INFO PV DONE",
        ]
        self.assertEqual(trace(lines), {"trace": {"stop": 1200, "idle": 1450}})

    def test_trace_ordinaryEngine_empty(self):
        self.assertEqual(trace(["MESSAGE Bestline H9", "INFO DEPTH 2"]), {})

    @patch("search25_replay.time.monotonic", return_value=1.0)
    @patch("search25_replay.Engine")
    def test_replay_forcedPosition_recordsBankAndMargin(self, engine, now):
        instance = engine.return_value
        instance.workers.return_value = 1
        instance.wait.return_value = 1
        instance.lines.get.side_effect = [
            (1.125, "INFO DEPTH 2"),
            (1.125, "INFO PV DONE"),
            (1.125, "4,0"),
        ]
        rows = list(replay("engine", FORCED, 1, 7, 1, 10000, 100))
        self.assertEqual(len(rows), 1)
        self.assertTrue(rows[0]["forced"])
        self.assertEqual(rows[0]["margin"], 9875)
        self.assertEqual(rows[0]["left"], 9975)


class ThreadTests(unittest.TestCase):
    """SEARCH-28: the requested pool reaches the engine, and the log keeps the real one."""

    def run_replay(self, workers, **options):
        with patch("search25_replay.Engine") as engine:
            instance = engine.return_value
            instance.workers.return_value = workers
            instance.peak_kb.return_value = 70000
            instance.lines.get.side_effect = [(1.0, "4,0")]
            rows = list(replay("engine", FORCED, 1, 7, 1, 10000, 100, **options))
            sent = [call.args[0] for call in instance.send.call_args_list]
        return rows, [line for line in sent if "THREAD_NUM" in line]

    def test_replay_defaultThreads_sendsOne(self):
        rows, sent = self.run_replay(1)
        self.assertEqual(sent, ["INFO THREAD_NUM 1"])
        self.assertEqual([row["threads"] for row in rows], [1])

    def test_replay_threadCount_sentAndRecorded(self):
        rows, sent = self.run_replay(8, threads=8)
        self.assertEqual(sent, ["INFO THREAD_NUM 8"])
        self.assertEqual([row["threads"] for row in rows], [8])

    def test_replay_automaticThreads_omitsCommand(self):
        rows, sent = self.run_replay(6, threads=0)
        self.assertEqual(sent, [])
        self.assertEqual([row["threads"] for row in rows], [6])

    def test_replay_row_recordsPeakMemory(self):
        rows, _ = self.run_replay(1)
        self.assertEqual([row["peak_kb"] for row in rows], [70000])

    @patch("search25_replay.Engine")
    def test_replay_row_recordsCpuWait(self, engine):
        instance = engine.return_value
        instance.workers.return_value = 1
        instance.cpu_wait_ms.side_effect = [5.0, 12.5]
        instance.lines.get.side_effect = [(1.0, "4,4"), (1.0, "4,0")]
        rows = list(replay("engine", FORCED, 1, 5, 1, 10000, 100))
        self.assertEqual([row["wait_ms"] for row in rows], [None, 7.5])

    def test_replay_wrongPoolSize_rejected(self):
        with self.assertRaisesRegex(
            RuntimeError, "requested 8 search threads, found 1"
        ):
            self.run_replay(1, threads=8)

    def test_clockReplay_threadOption_sentAndReported(self):
        for option, pool, expected in ((None, 1, 1), ("4", 4, 4), ("0", 8, None)):
            with self.subTest(option=option), tempfile.TemporaryDirectory() as tmp:
                games = Path(tmp) / "games.jsonl"
                games.write_text(
                    json.dumps({"moves": FORCED}) + "\n" + json.dumps({"moves": FORCED})
                )
                argv = ["clock_replay.py", "--games", str(games), "--pick", "1"]
                argv += ["--threads", option] if option else []
                client, output, main = MagicMock(), io.StringIO(), review["main"]
                client.workers.return_value = pool
                client.wait.return_value = 1.0
                with (
                    patch("sys.argv", [*argv, "engine"]),
                    patch.dict(main.__globals__, Engine=lambda command: client),
                    patch("time.monotonic", return_value=1.0 - 1 / 8),
                    redirect_stdout(output),
                ):
                    main()
                sent = [call.args[0] for call in client.send.call_args_list]
                sent = [line for line in sent if "THREAD_NUM" in line]
                self.assertEqual(
                    sent, [f"INFO THREAD_NUM {expected}"] if expected else []
                )
                self.assertIn(f"search threads: {pool}", output.getvalue())


class MemoryTests(unittest.TestCase):
    def test_replay_memoryOption_replacesRuleDefault(self):
        for rule, options, expected in (
            (1, {}, 64),
            (0, {}, 128),
            (1, {"memory": 1024}, 1024),
        ):
            with (
                self.subTest(rule=rule, **options),
                patch("search25_replay.Engine") as engine,
            ):
                instance = engine.return_value
                instance.workers.return_value = 1
                instance.lines.get.side_effect = [(1.0, "4,0")]
                list(replay("engine", FORCED, 1, 7, rule, 10000, 100, **options))
                sent = [call.args[0] for call in instance.send.call_args_list]
                self.assertEqual(
                    [line for line in sent if "MAX_MEMORY" in line],
                    [f"INFO MAX_MEMORY {expected << 20}"],
                )

    @patch("search25_replay.time.monotonic", return_value=1.0)
    @patch("search25_replay.Engine")
    def test_replay_fixedBank_reportedEveryTurn(self, engine, now):
        for options, banks, margins in (
            ({}, ["10000", "10000"], [9900, 9900]),
            ({"bank": 137}, ["137", "137"], [37, 37]),
        ):
            with self.subTest(**options):
                engine.reset_mock()
                instance = engine.return_value
                instance.workers.return_value = 1
                instance.lines.get.side_effect = [(1.1, "4,4"), (1.1, "4,0")]
                rows = list(replay("engine", FORCED, 1, 5, 1, 10000, 100, **options))
                sent = [call.args[0] for call in instance.send.call_args_list]
                self.assertEqual(
                    [line.split()[2] for line in sent if "TIME_LEFT" in line], banks
                )
                self.assertEqual([round(row["margin"]) for row in rows], margins)


class BlockTests(unittest.TestCase):
    def setUp(self):
        self.block = {
            "game": 1,
            "ply": 7,
            "forced": True,
            "used": 1,
            "margin": 99,
            "passes": 1,
            "depth": "2",
            "totalnodes": "7",
            "eval": "0",
            "move": "4,0",
            "bestline": "4,0 5,1",
        }
        self.other = {"game": 1, "ply": 9, "forced": False, "used": 199, "margin": 200}
        self.control = [dict(self.block, passes=3, used=50), self.other]

    def test_check_blocks_completePair_reportsShare(self):
        trial = [self.other, self.block]
        self.assertEqual(check_blocks(self.control, trial), 0.005)

    def test_check_blocks_missingOrDuplicateTurn_rejected(self):
        for trial in ([self.block], [self.block, self.other, self.other]):
            with self.assertRaises(ValueError):
                check_blocks(self.control, trial)

    def test_check_blocks_differentForcedSet_rejected(self):
        trial = [dict(self.block, forced=False), dict(self.other, forced=True)]
        with self.assertRaises(ValueError):
            check_blocks(self.control, trial)

    def test_check_blocks_placeholderScores_rejected(self):
        for score in ("VAL_NONE", "VAL_INF", "-VAL_INF"):
            trial = [dict(self.block, eval=score), self.other]
            with self.subTest(score=score), self.assertRaises(ValueError):
                check_blocks(self.control, trial)

    def test_check_blocks_badPass_rejected(self):
        for change in (
            {"passes": 0},
            {"passes": 2},
            {"depth": "3"},
            {"totalnodes": "0"},
            {"eval": ""},
            {"bestline": ""},
            {"move": "1,1"},
            {"move": "1,1", "bestline": "1,1"},
        ):
            trial = [self.block | change, self.other]
            with self.subTest(change=change), self.assertRaises(ValueError):
                check_blocks(self.control, trial)

    def test_check_blocks_deadlineOrShareAtLimit_rejected(self):
        for change in ({"margin": 0}, {"used": 99}):
            trial = [self.block, self.other | change]
            with self.subTest(change=change), self.assertRaises(ValueError):
                check_blocks(self.control, trial)


if __name__ == "__main__":
    unittest.main()
