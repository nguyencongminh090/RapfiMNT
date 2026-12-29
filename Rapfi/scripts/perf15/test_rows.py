import unittest

from rows import positions, read_rows


class RowTests(unittest.TestCase):
    pos = positions.Position("one", 0, 15, 19, "a1")
    header = "P11 one 0 15 19 a1 5 -7 2 5 "
    footer = "\nNodes: 5\nHash: abc\n"
    cache = "cache slots=16384 bytes=832 probes=10 hits=3"
    text = header + "rows 1 15" + " 1 2 0" * 5 + " 2 80" + " 8 8 0" * 5 + footer

    def test_read_run_currentSignature_acceptsOnlyExpectedTree(self):
        text = self.header + "core 1 10 20 100 101 2 5" + self.footer
        self.assertEqual(positions.read_run(text, [self.pos], signatures={1: (5, "abc")})[0]["nodes"], 5)
        with self.assertRaises(ValueError):
            positions.read_run(text, [self.pos], signatures={1: (5, "def")})

    def test_readRows_missingRoot_rejectsRun(self):
        with self.assertRaises(ValueError):
            read_rows(self.text, self.cache, [self.pos, self.pos])

    def test_readRows_skipsExceedEqualRows_rejectsRun(self):
        with self.assertRaises(ValueError):
            read_rows(self.text.replace(" 1 2 0", " 1 2 2"), self.cache, [self.pos])

    def test_readRows_zeroPoints_reportsUnavailableRate(self):
        text = self.header + "rows" + " 0" * 34 + self.footer
        rows = read_rows(text, self.cache, [self.pos])
        self.assertIsNone(rows[0]["rate"])

    def test_readRows_mixedDistances_preservesBothSides(self):
        rows = read_rows(self.text, self.cache, [self.pos])
        self.assertEqual(len(rows), 10)
        self.assertEqual([r["distance"] for r in rows], [1, 2, 3, 4, 5] * 2)
        self.assertEqual((rows[0]["side"], rows[0]["rate"]), ("black", 1 / 3))
        self.assertEqual((rows[9]["side"], rows[9]["rate"]), ("white", 0.5))

    def test_readRows_inconsistentPointTotal_rejectsRun(self):
        with self.assertRaises(ValueError):
            read_rows(self.text.replace(" 15 1 ", " 16 1 "), self.cache, [self.pos])

    def test_readRows_wrongSideOrDistance_rejectsRun(self):
        for text in [self.text.replace(" 2 80", ""), self.text.replace(" 1 2 0", "", 1)]:
            with self.assertRaises(ValueError):
                read_rows(text, self.cache, [self.pos])

    def test_readRows_nonzeroBaselineSkips_rejectsRun(self):
        with self.assertRaises(ValueError):
            read_rows(self.text.replace(" 1 2 0", " 1 2 1"), self.cache, [self.pos])

    def test_readRows_missingCacheHits_rejectsRun(self):
        for cache in ("", self.cache.replace("hits=3", "hits=0")):
            with self.assertRaises(ValueError):
                read_rows(self.text, cache, [self.pos])


if __name__ == "__main__":
    unittest.main()
