"""Depth partition and integrity checks for the SEARCH-29 observer."""

import tempfile
import unittest
from pathlib import Path

from summarize import summarize


class BandTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)

    def write(self, depths):
        # One center stone, TT-only cutoff, no policy list.
        (self.folder / "root.trace").write_text(
            "".join(f"1 {d} 397 224 56 32 0 0 0 396,  397:1:1:1,\n" for d in depths)
        )

    def test_summarize_upperBand_excludesTwoIncludesThree(self):
        self.write([1.9, 2, 2.00000024, 3])
        counts = summarize(self.folder, 3, upper_band=True)
        self.assertEqual((counts["nodes"], counts["cut"]), (2, 2))

    def test_summarize_emptyBand_rejected(self):
        self.write([2])
        with self.assertRaises(ValueError):
            summarize(self.folder, 3, upper_band=True)

    def test_summarize_invalidDepth_rejected(self):
        self.write([3.00000024])
        with self.assertRaises(AssertionError):
            summarize(self.folder, 3, upper_band=True)


if __name__ == "__main__":
    unittest.main()
