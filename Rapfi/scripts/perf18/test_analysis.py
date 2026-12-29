import unittest

from analysis import aggregate_samples, estimate_savings, read_counts, summarize_pairs, process_metrics
from perf11.positions import Position


class Profiles(unittest.TestCase):
    window = dict(start=100, stop=200, tid=12)

    def test_aggregate_samples_callerVsWorker_separated(self):
        lines = [f"11/{tid} 0.000000100: 10 Evaluation::mix9svq::starBlock(...)" for tid in (11, 12, 13)]
        outside, rows = aggregate_samples([self.window], lines)
        self.assertEqual((outside, rows), (0, [dict(caller=1, star=1, other_thread=1)]))

    def test_aggregate_samples_outsideWindow_excluded(self):
        windows = [self.window, dict(start=250, stop=300, tid=12)]
        lines = [f"11/12 0.{ns:09}: 10 [unknown]" for ns in (99, 100, 199, 200, 249, 250, 300)]
        outside, rows = aggregate_samples(windows, lines)
        self.assertEqual((outside, rows), (4, [dict(unassigned=2), dict(unassigned=1)]))

    def test_aggregate_samples_emptySample_noEstimate(self):
        outside, rows = aggregate_samples([self.window], ["# no samples", ""])
        self.assertEqual((outside, rows), (0, [{}]))

    def test_aggregate_samples_overlappingWindows_rejected(self):
        windows = [self.window, dict(start=199, stop=300, tid=12)]
        with self.assertRaises(ValueError):
            aggregate_samples(windows, [])

    def test_aggregate_samples_exclusiveLeaves_conserveSamples(self):
        names = ["void Evaluation::mix9svq::Accumulator::move<VQMapping>()",
                 "Evaluation::mix9svq::Accumulator::evaluateValue(...)",
                 "Evaluation::mix9svq::Accumulator::evaluatePolicy(...)",
                 "void Evaluation::simd::detail::Affine<528, 64, signed char, 64, ...>",
                 "Search::MovePicker::generateEvaluatorMain(...)",
                 "void Search::MovePicker::scoreAllMoves<...>()",
                 "Search::radixSortByScore(...)", "memcpy", ""]
        lines = [f"11/12 0.000000123: 10 {name}" for name in names]
        _, rows = aggregate_samples([self.window], lines)
        self.assertEqual(rows, [dict(accumulator=1, value=1, policy=1, policy_l2=1,
                                     selection=3, unassigned=2)])

    def test_estimate_savings_measuredShare_boundsGain(self):
        gain = estimate_savings(20, 100, 0.25)
        self.assertAlmostEqual(gain, 5.0)

    def test_estimate_savings_noSamples_unknown(self):
        self.assertIsNone(estimate_savings(0, 0, 1))

    def test_estimate_savings_invalidInputs_rejected(self):
        for case in [(1, 0, 0), (-1, 1, 0), (1, 2, -1), (1, 2, 1.1)]:
            with self.subTest(case=case), self.assertRaises(ValueError):
                estimate_savings(*case)


class Work(unittest.TestCase):
    pos = [Position("one", 0, 15, 16, "a1")]
    log = "P11 one 0 15 16 a1 20 4 1 2 counts 10 2 9 8 12 4 3 50 70 30\nNodes: 20\nHash: abcd"
    cache = "cache slots=16384 bytes=832 probes=4 hits=2\n"

    def test_read_counts_completeRoot_reconcilesCache(self):
        row, = read_counts(self.log, self.cache, self.pos)
        self.assertEqual((row["hits"], row["probes"], row["candidates"], row["cached"]), (2, 4, 70, 30))

    def test_read_counts_impossibleWork_rejected(self):
        for field in ("10 2 19 8", "10 2 9 7", "10 2 9 8 145", "10 2 9 8 12 129",
                      "10 2 9 8 12 4 1", "10 2 9 8 12 4 3 39"):
            values = self.log.split("counts ")[1].splitlines()[0].split()
            values[:len(field.split())] = field.split()
            bad = self.log.split("counts ")[0] + "counts " + " ".join(values) + "\nNodes: 20\nHash: abcd"
            with self.subTest(field=field), self.assertRaises(ValueError):
                read_counts(bad, self.cache, self.pos)

    def test_read_counts_missingCache_rejected(self):
        with self.assertRaises(ValueError):
            read_counts(self.log, "", self.pos)


class Pairs(unittest.TestCase):
    def test_summarize_pairs_swappedOrder_preservesSign(self):
        runs = [(1, "a", 100), (1, "b", 103), (2, "b", 98), (2, "a", 100)]
        stats = summarize_pairs(runs, 2)
        self.assertAlmostEqual(stats["low"], -2)
        self.assertAlmostEqual(stats["high"], 3)
        self.assertAlmostEqual(stats["median_abs"], 2.5)

    def test_summarize_pairs_missingOrDuplicateTrial_rejected(self):
        runs = [(1, "a", 100), (1, "b", 103)]
        for data in (runs, runs * 2, runs + [(2, "a", 98), (2, "b", 0)]):
            with self.assertRaises(ValueError):
                summarize_pairs(data, 2)


class Process(unittest.TestCase):
    group = "".join(f"{i},,{event}:u,500,100.00,,\n" for i, event in enumerate(
        ("cycles", "instructions", "branches", "branch-misses"), 1))

    def test_process_metrics_fullCoverage_readsGroup(self):
        self.assertEqual(process_metrics("# comment\n\n" + self.group),
                         dict(cycles=1, instructions=2, branches=3, misses=4))

    def test_process_metrics_incompleteOrMultiplexed_rejected(self):
        for text in (self.group.replace("100.00", "99.99"), self.group * 2,
                     self.group.splitlines()[0], self.group.replace("1,,", "0,,")):
            with self.assertRaises(ValueError):
                process_metrics(text)


if __name__ == "__main__":
    unittest.main()
