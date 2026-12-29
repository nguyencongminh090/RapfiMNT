import unittest

from counts import count_writes, plan, read_centers, positions, verify_plan


class GeometryTests(unittest.TestCase):
    def test_movePlan_allSquaresAndSizes_firstWriterMatchesOracle(self):
        for size in range(1, 23):
            for cell in range(size * size):
                verify_plan(size, cell, *plan(size, cell))

    def test_movePlan_clippedRays_coversPaddedCorners(self):
        for cell, corner in [(0, 0), (14, 16), (210, 272), (224, 288)]:
            masks, outputs = plan(15, cell)
            self.assertEqual(masks[0][1], 511)
            self.assertNotIn(corner, outputs)
            self.assertIn(corner, [slot + dx + dy * 17 for slot, _ in masks
                                   for dx in range(3) for dy in range(3)])

    def test_movePlan_overlappingInputs_assignsOneFirstWriterPerSlot(self):
        masks, outputs = plan(15, 112)
        self.assertEqual(sum(bits.bit_count() for _, bits in masks), len(outputs))
        self.assertEqual(len(outputs), 145)

    def test_movePlan_wrongBit_failsOracle(self):
        inputs, outputs = plan(15, 112)
        slot, bits = inputs[1]
        inputs[1] = slot, bits ^ 1
        with self.assertRaises(ValueError):
            verify_plan(15, 112, inputs, outputs)

    def test_countWrites_borderExcludedFromClears_countsAllFirstWrites(self):
        self.assertEqual(count_writes(1, [2]), (0, 18, 0, 2))
        self.assertEqual(count_writes(15, [1] * 225), (6520, 22937, 37768, 20329))
        masks = {m for c in range(225) for _, m in plan(15, c)[0][1:]}
        self.assertEqual(len(masks), 18)

    def test_countWrites_incompletePlan_rejectsTotals(self):
        with self.assertRaises(ValueError):
            count_writes(15, [1] * 224)


class ReaderTests(unittest.TestCase):
    pos = positions.Position("one", 0, 2, 19, "a1")
    text = "P11 one 0 2 19 a1 5 -7 1 0 centers 3 1 0 0 2\nNodes: 5\nHash: abc\n"

    def test_readCenters_missingOrWrongSize_rejectsRun(self):
        for text in ("", self.text.replace("0 0 2", "0 2")):
            with self.assertRaises(ValueError):
                read_centers(text, [self.pos])

    def test_readCenters_wrongMoveTotal_rejectsRun(self):
        with self.assertRaises(ValueError):
            read_centers(self.text.replace("centers 3", "centers 4"), [self.pos])

    def test_readCenters_knownRoot_matchesReference(self):
        row, = read_centers(self.text, [self.pos])
        self.assertEqual(row["hist"], [1, 0, 0, 2])
        self.assertEqual(row["physical"], 3)


if __name__ == "__main__":
    unittest.main()
