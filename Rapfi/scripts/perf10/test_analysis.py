import unittest

from analysis import classify, paired, parse, samples, split, summarize
from report import attribute, compare, profile, total, validate


def fixture():
    result = []
    for i in range(1, 11):
        rule = 0 if i <= 4 else 1 if i <= 7 else 2
        size = 20 if i in (3, 4) else 15
        result.append(f"P10 {i} {rule} {size} 19 9 22 1 4 work main=4 attack=3 defence=2")
    return "\n".join([*result, "MESSAGE Nodes: 90", "MESSAGE Hash: d00d"])


class AnalysisTest(unittest.TestCase):
    def test_summarize_unequalNodeCounts_usesRatioOfTotals(self):
        rows = [{"nodes": 1, "moves": 1}, {"nodes": 9, "moves": 2}]
        self.assertEqual(summarize(rows, "moves"), 300)

    def test_summarize_missingCounter_reportsUnavailable(self):
        rows = [{"nodes": 1, "moves": 1}, {"nodes": 9}]
        self.assertIsNone(summarize(rows, "moves"))

    def test_summarize_signatureMismatch_rejectsPair(self):
        with self.assertRaises(ValueError):
            parse(fixture(), "90 / ffff")

    def test_parse_missingPosition_rejectsRun(self):
        with self.assertRaises(ValueError):
            parse(fixture().split("\n", 1)[1], "90 / d00d")

    def test_parse_badNodeSum_rejectsRun(self):
        with self.assertRaises(ValueError):
            parse(fixture().replace("attack=3", "attack=2"), "90 / d00d")

    def test_parse_changedRoot_rejectsRun(self):
        reference = parse(fixture(), "90 / d00d")
        with self.assertRaises(ValueError):
            parse(fixture().replace("22 1 4", "22 2 4"), "90 / d00d", reference)

    def test_parse_valueCalls_preservesRootValue(self):
        text = fixture().replace("main=4", "value=5 main=4")
        row = parse(text, "90 / d00d")[0]
        self.assertEqual((row["rootValue"], row["value"]), (22, 5))

    def test_samples_callerOrOutside_excluded(self):
        rows = [{"tid": 12, "start": 100, "stop": 200}]
        data = [
            f"{tid} 0.{ns:09d}: 7f void Board::move<(Rule)1>()"
            for tid, ns in [(12, 99), (12, 100), (13, 120), (12, 200)]
        ]
        self.assertEqual(samples(rows, data), [{"moves": 1}])

    def test_classify_ambiguousLeaf_unassigned(self):
        self.assertEqual(classify("Value (anonymous namespace)::search<(Rule)2>"), "other")
        self.assertEqual(classify("void Evaluation::simd::detail::Affine<528, 64>"), "other")
        self.assertEqual(classify("Evaluation::mix9svq::starBlock(...)"), "value")

    def test_split_knownCosts_reconcilesDelta(self):
        # 2 calls at 3 each become 3 calls at 5 each.
        self.assertEqual(split(2, 3, 6, 15), (4, 5))

    def test_split_zeroCalls_keepsSeparate(self):
        self.assertIsNone(split(0, 2, 0, 6))

    def test_paired_alternating_usesMedianAndRange(self):
        p = paired([1, 2, 8], [2, 3, 10])
        self.assertEqual((p["pct"], p["low"], p["high"]), (50, 25, 100))

    def test_paired_crossesZero_gainNotShown(self):
        self.assertFalse(paired([1, 2], [2, 1])["shown"])

    def test_total_windowAndProcess_distinctScopes(self):
        rows = [
            dict(
                cycles=20,
                nodes=2,
                instructions=15,
                misses=2,
                branches=3,
                start=5,
                stop=10,
                **{"caller.cycles": 1},
            )
        ]
        data = total(rows, {"cycles:u": 26}, 1)
        self.assertEqual((data["process"], data["window"], data["worker"]), (13, 10.5, 10))

    def test_compare_shiftedMix_recoversGap(self):
        a = [{"nodes": 1, "cycles": 4}, {"nodes": 3, "cycles": 6}]
        b = [{"nodes": 2, "cycles": 8}, {"nodes": 2, "cycles": 4}]
        parts = compare(a, b)
        self.assertEqual(sum(r["mix"] for r in parts), 0.5)
        self.assertEqual(sum(r["within"] for r in parts), 0)

    def test_attribute_historyWithoutUnit_staysInResidual(self):
        a = {"worker": 10, "shares": {"history": 0.2}, "rates": {}}
        b = {"worker": 20, "shares": {"history": 0.2}, "rates": {}}
        self.assertEqual(attribute(a, b)["residual"], 10)

    def test_attribute_inlinedProbes_staysInResidual(self):
        a = {"worker": 10, "shares": {"probes": 0.2}, "rates": {"probes": 0.5}}
        b = {"worker": 20, "shares": {"probes": 0.001}, "rates": {"probes": 0.5}}
        self.assertEqual(attribute(a, b), {"residual": 10})

    def test_profile_mismatchedPeriod_rejectsRun(self):
        with self.assertRaises(ValueError):
            profile([{"cycles": 30000700}], [{"other": 3}])

    def test_validate_filteredPick_countsOneExamined(self):
        row = {
            "probes": 1,
            "hits": 1,
            "ttCut": 0,
            "moves": 0,
            "undos": 0,
            "main.examined": 1,
            "main.picks": 0,
        }
        validate(row)

    def test_validate_cutWithoutHit_rejectsRun(self):
        row = {"probes": 1, "hits": 0, "ttCut": 1, "moves": 0, "undos": 0}
        with self.assertRaises(ValueError):
            validate(row)


if __name__ == "__main__":
    unittest.main()
