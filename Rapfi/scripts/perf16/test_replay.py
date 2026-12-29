import unittest

from replay import read_replay


class ReplayTests(unittest.TestCase):
    trials = [{"trial": trial, "mode": mode, "root": root, "cycles": 100 * root,
               "branches": 10, "misses": 1, "instructions": 90}
              for trial in range(1, 6) for mode in range(3) for root in (1, 2)]

    def test_readReplay_completePairs_sumsByRule(self):
        runs = read_replay(self.trials, ["freestyle", "renju"])
        self.assertEqual(runs["all", 2, "cycles"], [300] * 5)
        self.assertEqual(runs["renju", 0, "cycles"], [200] * 5)

    def test_readReplay_missingOrDuplicateRoot_rejectsPairs(self):
        for rows in (self.trials[:-1], self.trials + self.trials[:1]):
            with self.assertRaises(ValueError):
                read_replay(rows, ["standard", "renju"])

    def test_readReplay_zeroCycles_rejectsPairs(self):
        rows = [dict(self.trials[0], cycles=0), *self.trials[1:]]
        with self.assertRaises(ValueError):
            read_replay(rows, ["standard", "renju"])


if __name__ == "__main__":
    unittest.main()
