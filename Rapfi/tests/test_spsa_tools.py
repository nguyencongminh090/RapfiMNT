"""TUNE-03 tools (docs/todo/TUNE-03-standard-spsa.md) and TEST-04 pooling. No engine is started."""

import json
import os
import tempfile
import unittest
from pathlib import Path

import host_check
import make_book
import pool_matches
from opening_books import position_key
from paired_match import make_schedule

CHECKER = Path(os.environ["RAPFI_TESTS"]).resolve()


class Books(unittest.TestCase):
    def build(self, texts, known=(), shards=2, size=1):
        return make_book.build_shards(texts, "standard", "ltc", set(known), CHECKER, shards, size)

    def test_parsePosition_lettersAndNumbers_mapsToZeroBased(self):
        self.assertEqual(make_book.parse_position("a1o15h8"), [[0, 0], [14, 14], [7, 7]])

    def test_parsePosition_badText_rejects(self):
        for text in ("", "h", "h0", "h16", "p1", "h8--", "h8 i9", "H8"):
            with self.subTest(text), self.assertRaises(ValueError):
                make_book.parse_position(text)

    def test_buildShards_knownOrSymmetricPosition_skipsIt(self):
        known = {position_key("standard", [[7, 7], [8, 8]])}
        # h8g7 is the known position rotated, the third text mirrors the second.
        books, skipped = self.build(["h8g7", "h8i8j9", "h8h9i10", "h8i9j8"], known)
        self.assertEqual(
            [b[0]["moves"] for b in books], [[[7, 7], [8, 7], [9, 8]], [[7, 7], [8, 8], [9, 7]]]
        )
        self.assertEqual(skipped, {"known": 1, "repeated": 1})

    def test_buildShards_illegalOrFinished_skipsIt(self):
        five = "a1a3b1b3c1c3d1d3e1"
        books, skipped = self.build(["h8h8", five, "h8i9", "h8i8"])
        self.assertEqual([len(b) for b in books], [1, 1])
        self.assertEqual(skipped, {"rejected": 2})

    def test_buildShards_enoughPositions_makesDisjointValidBooks(self):
        texts = [f"h8{c}{r}" for c, r in ("i8", "i9", "j8", "j9", ("j", 10))]
        books, _ = self.build(texts, shards=2, size=2)
        for book in books:
            self.assertEqual(len(make_schedule(book, 1, 2)), 2)  # The match runner accepts it.
            self.assertEqual({(o["rule"], o["split"]) for o in book}, {("standard", "ltc")})
        self.assertNotEqual(books[0][0]["file"], books[1][0]["file"])
        keys = [position_key("standard", o["moves"]) for b in books for o in b]
        self.assertEqual(len(set(keys)), 4)
        self.assertEqual(len({o["id"] for b in books for o in b}), 4)

    def test_buildShards_tooFewPositions_refuses(self):
        with self.assertRaisesRegex(ValueError, "1 usable"):
            self.build(["h8i9"])


class Pool(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def shard(self, name, row, bins=(0, 1, 1, 1, 0), wdl=(2, 2, 2), valid=True, **plan):
        out = self.root / name
        out.mkdir()
        side = {"binary_sha256": "e", "config_sha256": "c", "models": {"w": "m"}}
        side |= {"config": str(out / "config.toml")}  # Every shard has its own copies.
        data = {"base": side, "candidate": side | {"config_sha256": "d"}, "checker_sha256": "k"}
        data |= {k: 1 for k in ("threads", "nodes", "turn_ms", "grace_ms", "timeout_ms")}
        data |= {"memory_mb": 1, "draw_ply": 225, "min_pairs": 3, "max_pairs": 3, "workers": 1}
        (out / "plan.json").write_text(json.dumps(data | plan))
        book = [{"rule": "standard", "moves": [[x, row]]} for x in range(3)]
        (out / "book.json").write_text(json.dumps(book))
        stats = {"pentanomial": bins, "wins": wdl[0], "draws": wdl[1], "losses": wdl[2]}
        (out / "report.json").write_text(
            json.dumps({"valid": valid, "stop_pair": 3, "stats": stats})
        )
        return out

    def test_pool_validShards_sumsPairs(self):
        shards = [self.shard("a", 7), self.shard("b", 6, (0, 0, 1, 1, 1), (4, 1, 1))]
        total = pool_matches.pool(shards)
        self.assertEqual((total["pairs"], total["pentanomial"]), (6, [0, 1, 2, 2, 1]))
        self.assertEqual((total["wins"], total["draws"], total["losses"]), (6, 3, 3))
        self.assertGreater(total["elo"], 0)
        self.assertEqual(total["invalid"], [])
        self.assertLess(total["elo_low"], total["elo"])
        self.assertLess(total["elo"], total["elo_high"])

    def test_pool_invalidShard_isExcludedAndReported(self):
        shards = [self.shard("a", 7), self.shard("b", 6, valid=False)]
        total = pool_matches.pool(shards)
        self.assertEqual((total["pairs"], len(total["invalid"])), (3, 1))
        with self.assertRaisesRegex(ValueError, "no valid"):
            pool_matches.pool(shards[1:])

    def test_pool_overlappingOpenings_refuses(self):
        # Row 8 is row 6 mirrored.
        with self.assertRaisesRegex(ValueError, "opening"):
            pool_matches.pool([self.shard("a", 6), self.shard("b", 8)])

    def test_pool_differentSettings_refuses(self):
        with self.assertRaisesRegex(ValueError, "settings"):
            pool_matches.pool([self.shard("a", 7), self.shard("b", 6, turn_ms=2)])

    def test_pool_sameGameClock_sumsPairs(self):
        clock = {"schema": "s", "clock_policy": "p", "clock_ms": 10000, "inc_ms": 100}
        total = pool_matches.pool([self.shard("a", 7, **clock), self.shard("b", 6, **clock)])
        self.assertEqual(total["pairs"], 6)

    def test_pool_differentGameClocks_rejects(self):
        clock = {"schema": "s", "clock_policy": "p", "clock_ms": 10000, "inc_ms": 100}
        for i, change in enumerate([{"clock_ms": 60000}, {"inc_ms": 0}, {"grace_ms": 5}]):
            shards = [
                self.shard(f"a{i}", 7, **clock),
                self.shard(f"b{i}", 6, **(clock | change)),
            ]
            with self.subTest(change), self.assertRaisesRegex(ValueError, "settings"):
                pool_matches.pool(shards)

    def test_pool_mixedClockPolicy_rejects(self):
        clock = {"schema": "s", "clock_policy": "p", "clock_ms": 10000, "inc_ms": 100}
        for i, other in enumerate([{}, clock | {"clock_policy": "q"}, clock | {"schema": "t"}]):
            shards = [self.shard(f"a{i}", 7, **clock), self.shard(f"b{i}", 6, **other)]
            with self.subTest(other), self.assertRaisesRegex(ValueError, "settings"):
                pool_matches.pool(shards)

    def test_pool_differentEngine_refuses(self):
        other = {"binary_sha256": "x", "config_sha256": "c", "models": {"w": "m"}}
        with self.assertRaisesRegex(ValueError, "engines"):
            pool_matches.pool([self.shard("a", 7), self.shard("b", 6, base=other)])

    def test_pool_sequentialMatch_refuses(self):
        # A match that may stop early overstates its score, so its pairs must not be pooled.
        with self.assertRaisesRegex(ValueError, "fixed"):
            pool_matches.pool([self.shard("a", 7, min_pairs=1)])


class Host(unittest.TestCase):
    def test_readNodes_lastTotal_isUsed(self):
        lines = ["MESSAGE x", "INFO TOTALNODES 10", "INFO TOTALNODES 250", "7,7"]
        self.assertEqual(host_check.read_nodes(lines), 250)

    def test_readNodes_missing_rejects(self):
        with self.assertRaisesRegex(ValueError, "TOTALNODES"):
            host_check.read_nodes(["7,7"])

    def test_concurrencyTable_slowerCores_reportsRatio(self):
        rows = host_check.concurrency_table({1: [100.0, 100.0], 4: [90.0, 80.0, 70.0, 80.0]})
        self.assertEqual([r["searches"] for r in rows], [1, 4])
        self.assertEqual([r["nps_vs_single_pct"] for r in rows], [100.0, 80.0])
        self.assertEqual(rows[1]["slowest_vs_single_pct"], 70.0)


if __name__ == "__main__":
    unittest.main()
