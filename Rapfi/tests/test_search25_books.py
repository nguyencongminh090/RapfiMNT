import json
import tempfile
import unittest
from pathlib import Path

from opening_books import position_key
from search25_books import played_positions, standard_books


class StandardBooksTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.archive = self.root / "tune05"
        self.raw = self.archive / "openings-raw"
        self.raw.mkdir(parents=True)
        self.first = {"rule": "standard", "id": "one", "moves": [[1, 2]]}
        self.second = {"rule": "standard", "id": "two", "moves": [[7, 7]]}
        self.rows = [self.first, self.second]
        (self.root / "book.json").write_text(json.dumps(self.rows))
        (self.archive / "valid.json").write_text(json.dumps(self.rows))
        (self.archive / "known.json").write_text(json.dumps({"openings": []}))

    def test_played_positions_bothLegsAndLate_deduplicatesByBoard(self):
        (self.root / "games.jsonl").write_text('{"opening_id":"one"}\n' * 2)
        (self.root / "late.jsonl").write_text('{"opening_id":"two"}\n')
        seen = played_positions([self.root])
        self.assertEqual(
            seen, {position_key("standard", r["moves"]) for r in self.rows}
        )

    def test_played_positions_unknownId_failsClosed(self):
        (self.root / "games.jsonl").write_text('{"opening_id":"missing"}\n')
        (self.root / "late.jsonl").write_text("")
        with self.assertRaises(KeyError):
            played_positions([self.root])

    def test_standard_books_usedOrReflected_excludedAcrossSplits(self):
        # n3 reflects b3. h8 is held out. o1 reflects a1.
        (self.raw / "000.txt").write_text("n3 h8 a1 o1 b2 c3")
        known = {"openings": [self.first | {"split": "stc", "moves": [[1, 1]]}]}
        (self.archive / "known.json").write_text(json.dumps(known))
        seen = {position_key("standard", [[13, 2]]), position_key("standard", [[2, 2]])}
        stc, ltc = standard_books(self.root, seen)
        self.assertEqual([r["moves"] for r in stc], [[[0, 0]]])
        self.assertEqual(ltc, [self.second])

    def test_standard_books_knownUnplayedLtc_keptOnlyForValidation(self):
        known = {
            "openings": [self.first | {"split": "ltc"}, self.second | {"split": "stc"}]
        }
        (self.archive / "known.json").write_text(json.dumps(known))
        (self.raw / "000.txt").write_text("b3 h8")
        stc, ltc = standard_books(self.root, set())
        self.assertEqual(stc, [])
        self.assertEqual(ltc, [self.first])

    def test_standard_books_unusedRows_preserveIdsAndOrder(self):
        (self.raw / "001.txt").write_text("b2")
        (self.raw / "000.txt").write_text("h8 c3")
        stc, ltc = standard_books(self.root, set())
        self.assertEqual(
            [r["id"] for r in stc],
            ["stc-standard-tune05-000-2", "stc-standard-tune05-001-1"],
        )
        self.assertEqual(ltc, self.rows)


if __name__ == "__main__":
    unittest.main()
