"""Run with python3 scripts/search22/test_compare.py PATH_TO_COMPARE."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
POSITIONS = HERE.parents[1] / "docs/notes/2026-12-28-momoku-upstream-review/positions.txt"
STONES = "5,7 4,7 6,7 3,4 8,7 9,9 7,6 3,9 7,8 9,3"


class CompareTests(unittest.TestCase):
    binary = None

    def setUp(self):
        if self.binary is None:
            self.skipTest(__doc__)
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.cwd = Path(temp.name)

    def compare(self, *args):
        return subprocess.run([self.binary, *args], cwd=self.cwd, text=True, capture_output=True, timeout=60)

    def distinct(self, *sizes):
        path = self.cwd / "boards.txt"
        path.write_text("".join(f"0 {size} {STONES}\n" for size in sizes))
        result = self.compare("search", "fallback", "3000", "full", path)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        total = sum(map(int, re.findall(r"distinct\s+(\d+)", result.stdout)))
        self.assertGreater(total, 0)
        return total

    def test_record_sameStonesDifferentSizes_countsBoth(self):
        self.assertEqual(self.distinct(15, 20), self.distinct(15) + self.distinct(20))

    def test_record_identicalBoards_countsOnce(self):
        self.assertEqual(self.distinct(15, 15), self.distinct(15))

    def test_mutate_missingPath_fails(self):
        result = self.compare("mutate", "5", HERE / "seeds.txt")
        self.assertIn("0 positions from 5000 tries", result.stdout)
        self.assertEqual(result.returncode, 1)
        self.assertIn("four-three against a double four only", result.stderr)

    def test_mutate_allPathsComplete_succeeds(self):
        result = self.compare("mutate", "5", POSITIONS, HERE / "seeds.txt")
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertEqual(re.findall(r"(\d+) positions from", result.stdout), ["5"] * 3)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    CompareTests.binary = Path(sys.argv.pop(1)).resolve()
    unittest.main()
