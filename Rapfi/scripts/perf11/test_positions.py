import unittest

from positions import Position, compare_positions, load_positions, read_run, summarize_positions
from report import compare_mcts, position_rows, read_process, run_rows
from worker_samples import star_callers


def books():
    return [[dict(id=f"{rule}-{i}", rule=rule, moves=[[0, 14], [14, 0]])
             for i in range(50)] for rule in ("freestyle", "standard", "renju")]


def row(id, nodes, cycles):
    return dict(id=id, rule=0, size=15, depth=16, moves="a15o1", nodes=nodes,
                value=-7, x=2, y=5, cycles=cycles, instructions=cycles, misses=nodes)


class Positions(unittest.TestCase):
    def test_loadPositions_missingOrDuplicateId_rejectsSet(self):
        for replacement in ("", "freestyle-0", None):
            parts = books()
            parts[2][47]["id"] = replacement
            with self.assertRaises(ValueError):
                load_positions(parts)
        parts = books()
        parts[1] = parts[1][:47]
        with self.assertRaises(ValueError):
            load_positions(parts)

    def test_loadPositions_bookBoundaries_preservesFileOrderAndCoordinates(self):
        result = load_positions(books())
        self.assertEqual(len(result), 144)
        self.assertEqual(result[47], Position("freestyle-47", 0, 15, 16, "a15o1"))
        self.assertEqual(result[48].id, "standard-0")
        self.assertEqual(result[-1].rule, 2)

    def test_comparePositions_changedRootOrNodes_rejectsPair(self):
        r = row("one", 5, 50)
        for key in ("value", "x", "y", "nodes"):
            with self.assertRaises(ValueError):
                compare_positions([r], [dict(r, **{key: 9})])

    def test_comparePositions_changedRuleMovesDepthOrCounts_rejectsPair(self):
        r = dict(row("one", 5, 50), work=(1, 2, 3))
        for key in ("rule", "id", "size", "moves", "depth", "work"):
            with self.assertRaises(ValueError):
                compare_positions([r], [dict(r, **{key: 9})])
        with self.assertRaises(ValueError):
            compare_positions([r], [])

    def test_summarizePositions_unequalPositionSizes_usesTotalsAndReportsMedian(self):
        a = [row("one", 1, 10), row("two", 9, 90)]
        b = [row("one", 1, 20), row("two", 9, 90)]
        stats = summarize_positions([a], [b])
        self.assertEqual(stats["cycles"]["new"], 11)
        self.assertAlmostEqual(stats["cycles"]["pct"], 10)
        self.assertEqual(stats["median_position"], 50)

    def test_summarizePositions_singleOutlier_reportsInfluence(self):
        a = [row("one", 1, 10), row("two", 9, 90)]
        b = [row("one", 1, 11), row("two", 9, 80)]
        stats = summarize_positions([a], [b])
        self.assertEqual(stats["largest"], "two")
        self.assertAlmostEqual(stats["without"]["pct"], 10)

    def test_readProcess_partialOrWrongControl_rejectsRun(self):
        trial = dict.fromkeys(("cycles:u", "instructions:u", "branch-misses:u"), 123)
        trial["sig"] = "3640842 / d0c6a886"
        with self.assertRaises(ValueError):
            read_process("mix", dict(base=[trial] * 4, new=[trial] * 5))
        with self.assertRaises(ValueError):
            read_process("classical", dict(base=[trial] * 5, new=[trial] * 5))

    def test_compareMcts_timeOnly_acceptsPair(self):
        search = "MESSAGE ev -27 n 250K n/ms 114 tm 2180\n7,6"
        compare_mcts([search, search.replace("114 tm 2180", "116 tm 2111")])

    def test_compareMcts_missingMoveOrChangedSearch_rejectsPair(self):
        search = "MESSAGE ev -27 n 250K\n7,6"
        for modified in (search[:-3], search.replace("-27", "-26"), search.replace("7,6", "6,7")):
            with self.assertRaises(ValueError):
                compare_mcts([search, modified])

    def test_positionRows_swappedOrder_keepsPairsTogether(self):
        a, b = row("one", 5, 50), row("one", 5, 40)
        work = [dict(a, work=(7, 8, 9))]
        rows = list(position_rows(work, [[a], [b]], [[b], [a]]))
        self.assertEqual(rows[0]["base1"], 50)
        self.assertEqual(rows[0]["new2"], 50)
        self.assertAlmostEqual(rows[0]["paired_pct"], 2.5)

    def test_runRows_workerSums_countsEveryNodeOnce(self):
        a, b = row("one", 1, 10), row("two", 9, 80)
        rows = list(run_rows("pair", "book", [[a, b]], [[a, dict(b, cycles=70)]], "all"))
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["nodes"], 10)
        self.assertEqual(rows[0]["base_cycles"], 90)
        self.assertEqual(rows[0]["new_cycles"], 80)
        self.assertEqual(rows[0]["new_misses"], 10)

    def test_runRows_wholeProcess_leavesWorkerFieldsEmpty(self):
        x = {"cycles:u": 30., "instructions:u": 45., "branch-misses:u": 5.}
        rows = list(run_rows("pair", "mix", [x, x], [x, x]))
        self.assertEqual(rows[1]["pair"], 2)
        self.assertIsNone(rows[1]["rule"])
        self.assertIsNone(rows[1]["nodes"])
        self.assertEqual(rows[1]["new_instructions"], 45)
        self.assertEqual(rows[1]["base_misses"], 5)

    pos = [Position("one", 0, 15, 16, "a15o1")]
    prefix = "P11 one 0 15 16 a15o1 5 -7 2 5 "
    timing = prefix + "core 22 100 101 50 40 1 15\n"
    footer = "Nodes: 5\nHash: abcd\n"

    def test_readRun_changedOrMissingRecord_rejectsRun(self):
        for line in ("", self.timing * 2, self.timing.replace("a15", "a14"),
                     self.timing.replace("one", "extra")):
            with self.assertRaises(ValueError):
                read_run(line + self.footer, self.pos)
        self.assertEqual(read_run(self.timing + self.footer, self.pos)[0]["x"], 2)

    def test_readRun_invalidGroupHistogram_rejectsRun(self):
        with self.assertRaises(ValueError):
            read_run(self.prefix + "work 1 1 8 2,6" + ",0" * 63 + "\n" + self.footer, self.pos, work=True)

    def test_readRun_emptyWindow_rejectsRun(self):
        with self.assertRaises(ValueError):
            read_run(self.timing.replace("101", "100") + self.footer, self.pos)

    def test_starCallers_otherThreadsAndAmbiguousOffsets_excludesOrLeavesUnassigned(self):
        rows = read_run(self.timing + self.footer, self.pos)
        sample = ("22 0.000000100: \n  0 Evaluation::mix9svq::starBlock(...)+0x4\n"
                  "  1 Evaluation::mix9svq::Accumulator::evaluateValue(...)+0x124\n\n")
        data = (sample + sample.replace("124", "682") + sample.replace("124", "125")
                + sample.replace("22 ", "20 ") + sample.replace("100:", "101:"))
        self.assertEqual(star_callers(rows, data), {"group": 1, "quadrant": 1, "unknown": 1})


if __name__ == "__main__":
    unittest.main()
