import unittest

from results import read_stat


class ResultTests(unittest.TestCase):
    data = "# comment\n" + "".join(f"{i},,{event}:u,10000,100.00,,\n"
                                  for i, event in enumerate(
                                      ["cycles", "instructions", "branches", "branch-misses"], 1))

    def test_readStat_fullCoverage_returnsAllEvents(self):
        self.assertEqual(read_stat(self.data),
                         {"cycles": 1, "instructions": 2, "branches": 3, "misses": 4})

    def test_readStat_partialOrMissing_rejectsRun(self):
        for text in (self.data.replace("100.00", "98.25"), self.data.replace("cycles", "other")):
            with self.assertRaises(ValueError):
                read_stat(text)


if __name__ == "__main__":
    unittest.main()
