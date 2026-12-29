import os
import tempfile
import time
import unittest
from pathlib import Path

from first_turn import first_turn_report, probe, probe_leg, summary, timing
from piskvork import MOVE, Rapfi


class FirstTurn(unittest.TestCase):
    def test_timing_stamps_separateSetupAndResidual(self):
        lines = [
            "MESSAGE CMD07 receive 100 parsed 102",
            "MESSAGE CMD07 board 103 ready 178",
            "MESSAGE CMD07 search 180 cap 970 elapsed 80",
            "MESSAGE CMD07 finished 1070",
            "MESSAGE CMD07 output 1071 flushed 1072",
        ]
        row = timing(lines, 973234)
        self.assertEqual(row["setup_ms"], 80)
        self.assertEqual(row["search_ms"], 890)
        self.assertEqual(row["residual_us"], 1234)

    def test_summary_nearestRank_countsStrictMisses(self):
        rows = [{"us": i, "status": "ok" if i < 20 else "late"} for i in range(1, 21)]
        self.assertEqual(
            summary(rows),
            {
                "replies": 20,
                "median_us": 10.5,
                "p95_us": 19,
                "max_us": 20,
                "late": 1,
                "failures": 0,
                "statuses": {"ok": 19, "late": 1},
            },
        )

    def test_summary_startupAndMissing_separatesRefereeFailure(self):
        rows = [{"status": "startup"}, {"status": "missing"}, {"status": "move"}]
        result = summary(rows)
        self.assertEqual(result["statuses"], {"startup": 1, "missing": 1, "move": 1})
        self.assertEqual(result["failures"], 2)

    def report(self, **fields):
        game = {
            "candidate": "white",
            "opening_id": "odd",
            "pair": 1,
            "end": "five",
            "turns": [{"us": 1000001}, {"us": 900000}],
        }
        game.update(fields)
        return first_turn_report(
            {"turn_ms": 1000, "grace_ms": 5000}, {"odd": [[7, 7]]}, game
        )

    def test_first_turn_report_oddOpening_correctSide(self):
        self.assertEqual(self.report()["candidate"]["us"], 1000001)

    def test_first_turn_report_lateWithinGrace_reported(self):
        self.assertEqual(self.report()["candidate"]["status"], "late")

    def test_first_turn_report_secondPlayer_usesNextPly(self):
        self.assertEqual(self.report()["base"]["us"], 900000)

    def test_first_turn_report_failedStartup_distinctFailure(self):
        result = self.report(
            end="failure", turns=[], failure={"phase": "startup", "engine": "base"}
        )
        self.assertEqual(result["base"]["status"], "startup")
        self.assertEqual(result["candidate"]["status"], "missing")


@unittest.skipUnless(os.environ.get("RAPFI_ENGINE"), "requires a built engine")
class Protocol(unittest.TestCase):
    def setUp(self):
        self.engine = Path(os.environ["RAPFI_ENGINE"]).resolve()
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.config = Path(folder.name) / "config.toml"
        self.config.write_text(
            '[general]\nmessage_mode="brief"\ncoord_conversion_mode="none"\n'
            "default_thread_num=1\n[search.timectl]\ncharge_setup=true\n"
        )

    def test_runProtocol_stalledBoard_chargesReceiveTime(self):
        with Rapfi(self.engine, self.config, "standard") as engine:
            engine.send("INFO TIMEOUT_TURN 100")
            engine.synchronize(5)
            engine.send("BOARD")
            time.sleep(0.25)
            engine.send("7,7,2\n6,7,1\n8,7,2\nDONE")
            lines = engine.read_reply(MOVE.fullmatch, 5)
            engine.synchronize(5)
            self.assertNotIn("Depth ", " ".join(lines))
            self.assertNotIn(lines[-1], ("7,7", "6,7", "8,7"))

    def test_probe_leg_oddOpening_replaysCandidatePosition(self):
        plan = {"threads": 1, "memory_mb": 128, "turn_ms": 100}
        game = {"moves": [[7, 7], [6, 7], [8, 7]], "candidate": "black", "pair": 1}
        rows = probe_leg(self.engine, self.config, plan, "standard", game, 1, False)
        self.assertEqual(rows[0]["moves"], [[7, 7], [6, 7]])

    def test_probe_coldAndWarm_recordsBothReplies(self):
        plan = {"threads": 1, "memory_mb": 128, "turn_ms": 100}
        rows = list(
            probe(
                self.engine,
                self.config,
                plan,
                "standard",
                [[[7, 7]], [[7, 7], [6, 7], [8, 7]]],
            )
        )
        self.assertEqual([r["phase"] for r in rows], ["cold", "warm"])
        self.assertTrue(all("us" in r for r in rows))


if __name__ == "__main__":
    unittest.main()
