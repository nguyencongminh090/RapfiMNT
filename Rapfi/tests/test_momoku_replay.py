import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import momoku_replay as m


def position():
    return {
        "opening": "a",
        "rapfi": "white",
        "actor": "rapfi",
        "book_plies": 1,
        "ply_before": 1,
        "history": [[0, 0]],
        "A_move": [1, 1],
        "C_move": [2, 2],
        "A_result": "W",
        "C_result": "D",
    }


class SearchTests(unittest.TestCase):
    def test_orient_score_child_negates(self):
        self.assertEqual(m.orient_score("+321", True), "-321")

    def test_replay_position_partialIteration_preservesBoth(self):
        result = self.search(
            (2, 2),
            [
                "INFO PV 0",
                "INFO BESTLINE 1,1",
                "INFO EVAL -8",
                "INFO PV DONE",
                "MESSAGE Speed 10K | Depth 2-3 | Eval -9 | Node 100 | Time 1ms",
                "MESSAGE Bestline C3",
                "2,2",
            ],
        )
        self.assertEqual((result["score"], result["completed"]["score"]), ("-9", "-8"))

    def test_completed_pv_partial_ignored(self):
        lines = [
            "INFO PV 0",
            "INFO DEPTH 9",
            "INFO TOTALNODES 101",
            "INFO EVAL -21",
            "INFO BESTLINE 1,1",
            "INFO PV DONE",
            "INFO DEPTH 10",
        ]
        result = m.completed_pv(lines, False)
        self.assertEqual((result["depth"], result["nodes"], result["score"]), (9, 101, "-21"))

    def test_completed_pv_childMate_invertsBound(self):
        lines = [
            "INFO PV 0",
            "INFO EVAL -M5",
            "INFO BOUND lower",
            "INFO BESTLINE 1,1",
            "INFO PV DONE",
        ]
        result = m.completed_pv(lines, True)
        self.assertEqual((result["score"], result["bound"]), ("+M5", "upper"))

    def search(self, move, lines):
        with patch.object(m, "Rapfi") as engine:
            engine.return_value.__enter__.return_value.search.return_value = (move, lines)
            return m.replay_position(None, None, "standard", [[0, 0]], 100)

    def test_replay_position_missingPV_markedUnknown(self):
        self.assertIsNone(self.search((1, 1), [])["score"])

    def test_replay_position_illegalReply_fails(self):
        with self.assertRaises(ValueError):
            self.search((0, 0), [])

    def test_replay_position_sameBudget_repeatable(self):
        self.assertEqual(self.search((2, 2), []), self.search((2, 2), []))

    def test_pilot_unstable_stops(self):
        with (
            patch.object(m, "replay_position", side_effect=[{"move": [1, 1]}, {"move": [2, 2]}]),
            self.assertRaises(ValueError),
        ):
            m.pilot(position(), None, None)

    def test_validate_position_misattributed_rejected(self):
        with self.assertRaises(ValueError):
            m.validate_position(position() | {"actor": "momoku"})

    def test_validate_position_finishedHistory_rejected(self):
        history = [[0, 0], [0, 2], [1, 0], [1, 2], [2, 0], [2, 2], [3, 0], [3, 2], [4, 0]]
        with self.assertRaises(ValueError):
            m.validate_position(
                position() | {"history": history, "ply_before": 9, "C_move": [7, 7]}
            )

    def test_pilot_thirdChoice_matchedChildren(self):
        with patch.object(
            m,
            "replay_position",
            side_effect=lambda *args: {
                "move": [1, 1] if args[4] == 200000 else [3, 3],
                "budget": args[4],
            },
        ) as search:
            result = m.pilot(position(), None, None)
        self.assertEqual([c["played"] for c in result["children"]], [[1, 1], [2, 2], [3, 3]])
        self.assertEqual(search.call_count, 16)
        for child in result["children"]:
            self.assertEqual([s["budget"] for s in child["searches"]], [1000000, 6000000])

    def test_pilot_summary_changedAndUnchanged_separate(self):
        first = position() | {"roots": [{"move": [1, 1]}, {"move": [2, 2]}]}
        second = position() | {"A_result": "D", "roots": [{"move": [3, 3]}] * 2}
        summary = m.pilot_summary([first, second, position() | {"actor": "momoku"}])
        self.assertEqual(summary["changed"]["switches"], 1)
        self.assertEqual(summary["unchanged"]["switches"], 0)
        self.assertEqual(summary["all"]["1000000"], {"C": 1, "other": 1})

    def test_pilot_terminal_skipsSearch(self):
        history = [[0, 0], [0, 2], [1, 0], [1, 2], [2, 0], [2, 2], [3, 0], [3, 2]]
        row = position() | {
            "history": history,
            "ply_before": 8,
            "rapfi": "black",
            "A_move": [4, 0],
            "C_move": [4, 2],
        }
        with patch.object(
            m,
            "replay_position",
            side_effect=lambda *args, **kw: {
                "move": [4, 2] if args[4] == 200000 else [4, 0],
                "score": "1",
            },
        ):
            result = m.pilot(row, None, None)
        self.assertEqual(result["children"][0]["terminal"], "win")


class BoardTests(unittest.TestCase):
    def test_outcome_candidateLoses_loss(self):
        self.assertEqual(m.outcome({"candidate": "white", "winner": "black"}), "L")

    overline = frozenset((x, 0) for x in [0, 1, 2, 4, 5])

    def test_winning_cells_standardOverline_excluded(self):
        self.assertNotIn((3, 0), m.winning_cells(self.overline, set(), "standard"))

    def test_winning_cells_freestyleOverline_included(self):
        self.assertIn((3, 0), m.winning_cells(self.overline, set(), "freestyle"))

    def test_winning_cells_twoLinesSameCell_deduplicated(self):
        pieces = {(i, 0) for i in range(1, 5)} | {(0, i) for i in range(1, 5)}
        self.assertEqual(m.winning_cells(pieces, {(5, 0), (0, 5)}, "standard"), {(0, 0)})

    def test_winning_cells_renjuWithoutChecker_rejected(self):
        with self.assertRaises(ValueError):
            m.winning_cells(set(), set(), "renju")

    def test_classify_turn_ownWin_precedesBlock(self):
        self.assertEqual(m.classify_turn({(1, 1)}, {(0, 0)}), "win")

    def test_classify_turn_doubleThreat_notUnique(self):
        self.assertEqual(m.classify_turn(set(), {(1, 1), (0, 0)}), "multiple")

    def test_classify_turn_singleCounter_block(self):
        self.assertEqual(m.classify_turn(set(), {(1, 1)}), "block")

    def test_candidate_masks_knightAndDiagonal_correct(self):
        small, large = m.candidate_masks({(0, 0)})
        self.assertTrue({(1, 2), (3, 3)} <= small)
        self.assertEqual(large & {(4, 3), (4, 4), (3, 2)}, {(4, 4), (3, 2)})
        self.assertNotIn((3, 2), small)

    def test_candidate_masks_clippedCorner_inBounds(self):
        self.assertEqual(list(map(len, m.candidate_masks({(0, 0)}))), [11, 18])

    def test_candidate_masks_occupiedCells_excluded(self):
        for mask in m.candidate_masks({(2, 3), (3, 3)}):
            self.assertFalse(mask & {(2, 3), (3, 3)})


class MatchTests(unittest.TestCase):
    def setUp(self):
        from hashlib import sha256

        import paired_match as pm

        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.source = Path(self.temp.name) / "match"
        self.source.mkdir()
        self.checker = self.source.parent / "checker"
        self.checker.write_text("#!/bin/sh\nwhile read -r line; do echo 'OPENING OK'; done\n")
        self.checker.chmod(0o700)
        self.book = {
            "id": "a",
            "moves": [[0, 0]],
            "family": "standard",
            "rule": "standard",
            "file": "test",
            "split": "ltc",
        }
        raw = pm.encode([self.book])
        plan = dict(
            pm.POLICY,
            book_sha256=sha256(raw).hexdigest(),
            checker_sha256=sha256(self.checker.read_bytes()).hexdigest(),
            workers=1,
            threads=1,
            timeout_ms=1000,
            memory_mb=128,
            draw_ply=3,
            nodes=0,
            turn_ms=100,
            grace_ms=0,
            min_pairs=1,
            max_pairs=1,
            elo0=0,
            elo1=5,
            alpha=0.05,
            beta=0.05,
            seed=5,
        )
        pm.validate_plan(plan, raw, self.checker, preparing=True)
        audit = pm.Match(plan)
        self.games = [
            {
                "pair": 1,
                "candidate": color,
                "opening_id": "a",
                "plan_sha256": audit.plan_id,
                "moves": [[0, 0], [1, 2], [3, 4]],
                "turns": [{"us": 1, "reply": "1,2"}, {"us": 9, "reply": "3,4"}],
                "end": "draw",
                "winner": None,
            }
            for color in pm.COLORS
        ]
        audit.advance(1, self.games)
        for name, data in [
            ("plan.json", pm.encode(plan)),
            ("book.json", raw),
            ("games.jsonl", b"".join(map(pm.encode, self.games))),
            ("late.jsonl", b""),
            ("report.json", pm.encode(audit.report())),
        ]:
            (self.source / name).write_bytes(data)

    def test_load_match_missingReport_rejectsAcceptance(self):
        (self.source / "report.json").unlink()
        with self.assertRaises(FileNotFoundError):
            m.load_match(self.source, self.checker)

    def test_load_match_truncatedTail_rejected(self):
        path = self.source / "games.jsonl"
        path.write_bytes(path.read_bytes()[:-4])
        with self.assertRaises(ValueError):
            m.load_match(self.source, self.checker)

    def test_load_match_invalidDigest_fails(self):
        self.checker.write_text("bad")
        with self.assertRaisesRegex(ValueError, "digest"):
            m.load_match(self.source, self.checker)

    def test_load_match_duplicateLeg_rejected(self):
        path = self.source / "games.jsonl"
        path.write_bytes(path.read_bytes() * 2)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            m.load_match(self.source, self.checker)

    def test_decision_rows_oddAndEvenBooks_preserveActor(self):
        odd = list(m.decision_rows(self.games[0], self.book))
        even = list(
            m.decision_rows(
                self.games[0] | {"turns": self.games[0]["turns"][1:]},
                self.book | {"moves": [[0, 0], [1, 2]]},
            )
        )
        self.assertEqual([odd[0]["actor"], even[0]["actor"]], ["momoku", "rapfi"])

    def test_decision_rows_swappedColors_keepCoordinates(self):
        rows = [next(m.decision_rows(g, self.book)) for g in self.games]
        self.assertEqual(
            [(r["actor"], r["played"]) for r in rows], [("momoku", [1, 2]), ("rapfi", [1, 2])]
        )

    def test_decision_rows_finalPly_excludesFutureMoves(self):
        rows = list(m.decision_rows(self.games[0], self.book))
        self.assertEqual(rows[-1]["history"], [[0, 0], [1, 2]])

    def test_divergences_firstDifference_stops(self):
        first = m.load_match(self.source, self.checker)
        second = m.load_match(self.source, self.checker)
        second["games"][1]["moves"][1:] = [[2, 1], [4, 3]]
        rows = list(m.divergences(first, second))
        self.assertEqual(rows, [position() | {"A_move": [1, 2], "C_move": [2, 1], "A_result": "D"}])

    def test_divergences_changedBook_rejected(self):
        first = m.load_match(self.source, self.checker)
        second = m.load_match(self.source, self.checker)
        second["book"]["a"]["moves"] = [[1, 1]]
        with self.assertRaises(ValueError):
            list(m.divergences(first, second))

    def test_summarize_unequalTurns_weightedByTime(self):
        rows = list(m.decision_rows(self.games[0], self.book))
        rows[0].update(actor="rapfi", tactic="block")
        self.assertEqual(m.summarize(rows)["rapfi"]["block_share"], 0.1)

    def test_summarize_drawsAndWins_retained(self):
        rows = list(m.decision_rows(self.games[0], self.book))
        rows.append(rows[1] | {"result": "W"})
        self.assertEqual(m.summarize(rows)["rapfi"]["by_result"], {"D": 1, "W": 1})

    def test_summarize_missingNodes_noImputation(self):
        rows = list(m.decision_rows(self.games[0], self.book))
        self.assertIsNone(m.summarize(rows)["rapfi"]["nodes"])

    def test_main_valid_writesOnlyScoredRows(self):
        out = self.source.parent / "out"
        m.main(["--match", str(self.source), "--checker", str(self.checker), "--output", str(out)])
        self.assertEqual(len((out / "decisions.jsonl").read_text().splitlines()), 4)
        self.assertEqual(json.loads((out / "summary.json").read_text())["mode"], "validated")

    def test_main_archive_standalone(self):
        out = self.source.parent / "out"
        archive = self.source.parent / "archive"
        archive.write_text(json.dumps(position()))
        m.main(["--archive", str(archive), "--output", str(out)])
        self.assertEqual(json.loads((out / "summary.json").read_text())["mode"], "standalone")

    def test_main_duplicateArchive_rejected(self):
        out = self.source.parent / "out"
        archive = self.source.parent / "archive"
        archive.write_text((json.dumps(position()) + "\n") * 2)
        with self.assertRaises(ValueError):
            m.main(["--archive", str(archive), "--output", str(out)])
        self.assertFalse(out.exists())

    def test_main_existing_rejected(self):
        with self.assertRaises(FileExistsError):
            m.main(
                [
                    "--match",
                    str(self.source),
                    "--checker",
                    str(self.checker),
                    "--output",
                    self.temp.name,
                ]
            )

    def test_main_nested_rejected(self):
        with self.assertRaises(ValueError):
            m.main(
                [
                    "--match",
                    str(self.source),
                    "--checker",
                    str(self.checker),
                    "--output",
                    str(self.source / "nested"),
                ]
            )


if __name__ == "__main__":
    unittest.main()
