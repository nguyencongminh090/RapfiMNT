# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Adapted 2026-12-26 from Momoku tests/test_momoku_tune.py for Rapfi.
import json
import os
import re
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock

from opening_books import build_manifest, position_key, read_book, replay, schedule
from piskvork import Rapfi, Score, parse_score

CHECKER = Path(os.environ["RAPFI_TESTS"])
ENGINE = Path(os.environ.get("RAPFI_ENGINE", CHECKER.with_name("pbrain-rapfi")))
SAMPLES = {
    "freestyle": (
        [(8, 3), (10, 1), (8, 1), (9, 4), (7, 2), (9, 5), (8, 2), (8, 0), (12, 7)],
        (9, ((1, 6), (2, 6), (2, 7), (3, 6), (7, 2)), ((0, 6), (1, 4), (4, 5), (5, 5))),
    ),
    "standard": ([(10, 14), (9, 9), (9, 10), (11, 11)], (4, ((0, 4), (4, 5)), ((3, 3), (5, 5)))),
    "renju": (
        [(12, 7), (11, 8), (12, 6), (13, 8), (9, 7), (12, 8)],
        (6, ((2, 6), (2, 7), (5, 7)), ((1, 8), (2, 8), (3, 8))),
    ),
}


def book(moves, rule="standard", name="stc-standard-0001-opengen-4ply"):
    return {
        "schema": "momoku-opening-book-v2",
        "board_size": 15,
        "rule": rule,
        "coordinate_system": "gomocup-zero-based",
        "count": 1,
        "openings": [{"id": name, "moves": [f"{x},{y}" for x, y in moves], "rapfi_eval": [42, 45]}],
    }


class Books(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.moves = SAMPLES["standard"][0]
        self.path = self.root / "stc.json"
        self.path.write_text(json.dumps(book(self.moves)))
        self.specs = [("stc.json", "standard", "stc", 1)]

    def test_readBook_pinnedFamily_preservesSourceIds(self):
        entries = read_book(self.path.read_bytes(), "standard", 1)
        self.assertEqual(entries[0]["id"], "stc-standard-0001-opengen-4ply")

    def test_readBook_invalidHeader_rejectsBook(self):
        for key, value in [
            ("rule", "unknown"),
            ("board_size", 20),
            ("schema", "v1"),
            ("coordinate_system", "one-based"),
            ("count", 2),
        ]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                read_book(json.dumps({**book(self.moves), key: value}), "standard", 1)

    def test_replayOpening_occupiedOrOffBoard_rejectsMove(self):
        results = replay(CHECKER, [("standard", [(1, 2), p]) for p in [(1, 2), (-1, 5), (15, 0)]])
        self.assertEqual(results, ["occupied at ply 2", "off board at ply 2", "off board at ply 2"])

    def test_replayOpening_forbiddenBlackMove_rejectsRenjuRecord(self):
        moves = [(6, 7), (0, 0), (8, 7), (1, 0), (7, 6), (2, 0), (7, 8), (3, 0), (7, 7)]
        self.assertEqual(
            replay(CHECKER, [("renju", moves), ("standard", moves)]), ["forbidden at ply 9", "OK"]
        )

    def test_replayOpening_winOrContinuation_rejectsBoth(self):
        moves = [(i // 2, i % 2) for i in range(10)]
        self.assertEqual(
            replay(CHECKER, [("freestyle", moves[:n]) for n in (9, 10)]), ["terminal at ply 9"] * 2
        )

    def test_replayOpening_overline_appliesRule(self):
        moves = [
            (0, 7),
            (0, 0),
            (1, 7),
            (2, 0),
            (2, 7),
            (4, 0),
            (4, 7),
            (6, 0),
            (5, 7),
            (8, 0),
            (3, 7),
        ]
        results = replay(CHECKER, [(rule, moves) for rule in SAMPLES])
        self.assertEqual(results, ["terminal at ply 11", "OK", "forbidden at ply 11"])

    def test_positionKey_pinnedSamples_matchesMomokuD4(self):
        for rule, (moves, expected) in SAMPLES.items():
            self.assertEqual(position_key(rule, moves), (15, rule, expected))

    def test_positionKey_reflectionAndReorderedStones_collide(self):
        a, b, c, d = self.moves
        other = [(14 - y, 14 - x) for x, y in [c, b, a, d]]
        self.assertEqual(position_key("standard", self.moves), position_key("standard", other))

    def test_positionKey_changedRuleOrColors_staysDistinct(self):
        keys = {
            position_key("standard", self.moves),
            position_key("renju", self.moves),
            position_key("standard", self.moves[::-1]),
            position_key("standard", self.moves, 16),
        }
        self.assertEqual(len(keys), 4)

    def test_buildManifest_trainValidationOverlap_reportsBothIds(self):
        other = book([(y, x) for x, y in self.moves], name="held")
        (self.root / "ltc.json").write_text(json.dumps(other))
        report = build_manifest(
            self.root, CHECKER, self.specs + [("ltc.json", "standard", "ltc", 1)]
        )
        (error,) = report["rejections"]
        self.assertEqual((error["file"], error["id"]), ("ltc.json", "held"))
        self.assertIn("stc.json:stc-standard-0001-opengen-4ply", error["reason"])
        self.assertEqual(schedule(report, "standard", "ltc"), [])

    def test_buildManifest_sameInput_isReproducible(self):
        first, second = [build_manifest(self.root, CHECKER, self.specs) for _ in range(2)]
        self.assertEqual(json.dumps(first), json.dumps(second))
        self.assertNotIn("rapfi_eval", json.dumps(first))
        (entry,) = schedule(first, "standard", "stc")
        self.assertEqual(entry["moves"], self.moves)
        self.assertEqual(schedule(first, "standard", "ltc"), [])

    def test_buildManifest_uhoOverlap_checksAcrossFamilies(self):
        (self.root / "renju.json").write_text(json.dumps(book(self.moves, "renju", "balanced")))
        (self.root / "uho.json").write_text(json.dumps(book(self.moves, "renju", "uho")))
        specs = [("renju.json", "renju", "stc", 1), ("uho.json", "uho_renju", "ltc", 1)]
        result = build_manifest(self.root, CHECKER, specs)
        (error,) = result["rejections"]
        self.assertEqual(error["id"], "uho")
        self.assertIn("renju.json:balanced", error["reason"])

    def test_buildManifest_badRecords_reportsEveryReason(self):
        data = book(self.moves)
        data["openings"] += [{"id": "bad", "moves": ["x"]}, {"id": "dup", "moves": ["1,1"] * 2}]
        data["count"] = 3
        self.path.write_text(json.dumps(data))
        result = build_manifest(self.root, CHECKER, [("stc.json", "standard", "stc", 3)])
        self.assertEqual({r["id"] for r in result["rejections"]}, {"bad", "dup"})


class Driver(unittest.TestCase):
    def test_sendBoard_oddAndEvenPly_mapsOwnersRelativeToTurn(self):
        driver = Mock()
        Rapfi.send_board(driver, [(3, 4)])
        Rapfi.send_board(driver, [(3, 4), (7, 8)])
        self.assertEqual(
            [c.args[0] for c in driver.send.call_args_list],
            ["BOARD", "3,4,2", "DONE", "BOARD", "3,4,1", "7,8,2", "DONE"],
        )

    def test_readReply_protocolError_reportsFailure(self):
        for line in ["ERROR illegal", "UNKNOWN command", None]:
            driver = Mock()
            driver.lines.get.return_value = line
            with self.assertRaises(RuntimeError):
                Rapfi.read_reply(driver, lambda s: True)

    def test_parseScore_whiteToMove_normalizesToBlack(self):
        self.assertEqual(parse_score(["MESSAGE Depth 2 | Eval -32 | Node 8"], 1), Score(32))

    def test_parseScore_missingEval_rejectsSample(self):
        for line in ["MESSAGE ev 5", "MESSAGE Eval VAL_NONE", "MESSAGE Eval 42xyz", "7,7"]:
            with self.assertRaises(ValueError):
                parse_score([line], 0)

    def test_parseScore_explicitMate_keepsMateDistance(self):
        self.assertEqual(parse_score(["MESSAGE Eval +M7"], 1), Score(None, -1, 7))
        self.assertEqual(parse_score(["MESSAGE Eval -M*"], 0), Score(None, -1, None))

    def test_replayOpening_asymmetricMoves_preservesCoordinatesAndTurn(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        config = Path(temp.name) / "config.toml"
        config.write_text('[general]\nmessage_mode="ucilike"\ncoord_conversion_mode="flipY_X"\n')
        config = Path(os.environ.get("RAPFI_CONFIG", config))
        original = config.read_bytes()
        for rule, (moves, _) in SAMPLES.items():
            with self.subTest(rule=rule), Rapfi(ENGINE, config, rule) as engine:
                engine.send("INFO THREAD_NUM 1")
                engine.send("INFO MAX_NODE 1500")
                for seq in (moves, moves[:-1]):
                    engine.send_board(seq, "YXBOARD")
                    engine.send("TRACEBOARD")
                    trace = engine.read_reply(lambda s: "Pattern4----Black" in s)
                    start = trace.index("MESSAGE ----------------Board----------------") + 1
                    rows = [line.split()[1:16] for line in trace[start : start + 15]]
                    best, lines = engine.search(seq)
                    raw = int(re.search(r"\bEval ([+-]?\d+)", "\n".join(lines))[1])
                    self.assertEqual(parse_score(lines, len(seq)), Score(raw * (-1) ** len(seq)))
                    self.assertNotIn(best, seq)
                    self.assertIn(
                        "MESSAGE SideToMove: " + ("White" if len(seq) % 2 else "Black"), trace
                    )
                    self.assertEqual([rows[y][x] for x, y in seq], list("XO" * 5)[: len(seq)])

        self.assertEqual(original, config.read_bytes())


if __name__ == "__main__":
    unittest.main()
