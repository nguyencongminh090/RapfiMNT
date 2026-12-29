"""PERF-14 tests. From Rapfi/: python3 scripts/perf14/test_analysis.py (needs clang and perf)."""

import os
import subprocess
import tempfile
import unittest
from pathlib import Path

from analysis import attribute, average_effect, contrast, map_site, parse_log, parse_stat, spread, summarize, windows
from collect import build_shim
from layout import compare, mask, problems
from sites import difference, direction, estimates, fold, merge, parse_sample

HERE = Path(__file__).resolve().parent
MAIN, WORKER, OTHER = 100, 107, 109
BENCH = (0x18D410, 0x18DB00)  # Command::benchmark in the integrated binary
MOVE_A, MOVE_B, SEARCH_A, SEARCH_B = 0x18D53A, 0x18D641, 0x18D935, 0x18D997
LOADER = 0x9F000  # clock call of the evaluator constructor, on the caller and inside a window


def run(round_, arm, cycles=100, instructions=1000, branches=100, misses=10):
    counters = dict(cycles=cycles, instructions=instructions, branches=branches, misses=misses)
    return {"round": round_, "arm": arm, **counters}


def clock_calls():
    """Two Move Bench pairs, then ten searches of 3 ms with a loader call in the first one."""
    calls, ns = [], 5_000_000
    for site in (MOVE_A, MOVE_B) * 2:
        calls.append(dict(ns=ns, tid=MAIN, outer=site, reads={}))
        ns += 40_000_000
    for i in range(10):
        calls.append(dict(ns=ns, tid=MAIN, outer=SEARCH_A, reads={WORKER: [i * 10]}))
        if i == 0:
            calls.append(dict(ns=ns + 500_000, tid=MAIN, outer=LOADER, reads={}))
        calls.append(dict(ns=ns + 1_000_000, tid=WORKER, outer=0x111, reads={}))
        calls.append(dict(ns=ns + 3_000_000, tid=MAIN, outer=SEARCH_B, reads={WORKER: [i * 10 + 7]}))
        ns += 4_000_000
    return calls


class SummarizeTest(unittest.TestCase):
    def test_summarize_zeroBranches_rateUnavailable(self):
        runs = [run(1, "a", branches=0), run(1, "b")]
        s = summarize(runs, "a", "b")
        self.assertIsNone(s["rates"]["a"]["missesPerBranch"])
        self.assertAlmostEqual(s["rates"]["b"]["missesPerBranch"], 0.1)
        self.assertAlmostEqual(s["rates"]["a"]["missesPerKiloInstruction"], 10)

    def test_summarize_missingCounter_rejectsPair(self):
        runs = [run(1, "a"), run(1, "b", misses=11), run(2, "a", misses=None), run(2, "b", misses=99)]
        s = summarize(runs, "a", "b")
        self.assertEqual((s["pairs"], s["rejected"]), (1, [2]))
        self.assertEqual((s["misses"]["base"], s["misses"]["new"]), (10, 11))

    def test_summarize_swappedOrder_pairsByRound(self):
        runs = [
            run(1, "a", cycles=100), run(1, "b", cycles=110),
            run(2, "b", cycles=220), run(2, "a", cycles=200),
        ]
        c = summarize(runs, "a", "b")["cycles"]
        self.assertAlmostEqual(c["low"], 10)
        self.assertAlmostEqual(c["high"], 10)
        self.assertEqual(c["delta"], (165 - 150))

    def test_summarize_rangeCrossesZero_changeNotShown(self):
        runs = [run(1, "a"), run(1, "b", cycles=99), run(2, "a"), run(2, "b", cycles=101)]
        self.assertFalse(summarize(runs, "a", "b")["cycles"]["shown"])


class AttributeTest(unittest.TestCase):
    windows = [dict(start=1000, stop=2000), dict(start=3000, stop=4000)]

    def test_attribute_sameTimeOtherThread_excludesCaller(self):
        got = attribute([(WORKER, 1500, 0x10), (MAIN, 1500, 0x10)], WORKER, self.windows)
        self.assertEqual((got["sites"][0x10], got["inside"], got["otherThreads"]), (1, 1, 1))

    def test_attribute_workerOutsideSearch_excludesSetup(self):
        times = (999, 1000, 1999, 2000, 2500, 3000)
        got = attribute([(WORKER, t, 0x10) for t in times], WORKER, self.windows)
        self.assertEqual((got["sites"][0x10], got["inside"], got["outside"]), (3, 3, 3))

    def test_attribute_unknownAddress_keepsUnattributedSamples(self):
        got = attribute([(WORKER, 1500, None), (WORKER, 1600, 0x20)], WORKER, self.windows)
        self.assertEqual((got["unattributed"], got["inside"], got["sites"][0x20]), (1, 2, 1))


class WindowsTest(unittest.TestCase):
    def test_windows_evaluatorClockCall_pairsBenchmarkCalls(self):
        got = windows(clock_calls(), MAIN, BENCH, printed_ms=30)
        self.assertEqual(len(got), 10)
        self.assertEqual({w["stop"] - w["start"] for w in got}, {3_000_000})
        self.assertEqual(sum(w["counters"][WORKER][0] for w in got), 70)

    def test_windows_moveBenchCalls_ignored(self):
        got = windows(clock_calls(), MAIN, BENCH, printed_ms=30)
        self.assertEqual(got[0]["start"], 5_000_000 + 4 * 40_000_000)

    def test_windows_printedTimeDiffers_rejectsRun(self):
        with self.assertRaises(ValueError):
            windows(clock_calls(), MAIN, BENCH, printed_ms=31)

    def test_windows_missingCall_rejectsRun(self):
        calls = [c for c in clock_calls() if c["ns"] != 5_000_000 + 4 * 40_000_000]
        with self.assertRaises(ValueError):
            windows(calls, MAIN, BENCH, printed_ms=27)


class ParseStatTest(unittest.TestCase):
    line = "{},,{}:u,9000,{},,\n"

    def text(self, value="10", running="100.00"):
        names = ("cycles", "instructions", "branches", "branch-misses")
        return "".join(self.line.format(value, n, running) for n in names)

    def test_parseStat_fullCoverage_readsCounts(self):
        got = parse_stat("# started\n" + self.text())
        self.assertEqual(got, dict(cycles=10, instructions=10, branches=10, misses=10))

    def test_parseStat_multiplexed_rejectsRun(self):
        with self.assertRaises(ValueError):
            parse_stat(self.text(running="99.98"))

    def test_parseStat_notCounted_rejectsRun(self):
        with self.assertRaises(ValueError):
            parse_stat(self.text(value="<not counted>", running="0.00"))


class MapSiteTest(unittest.TestCase):
    segments = [(0, 0), (0x2F2D0, 16), (0x18DE40, 0)]  # integrated address -> shift since `large`

    def test_mapSite_shiftedRange_removesShift(self):
        self.assertEqual(map_site(0x2F2D0, self.segments), 0x2F2C0)
        self.assertEqual(map_site(0x177150, self.segments), 0x177140)

    def test_mapSite_outsideRange_unchanged(self):
        self.assertEqual(map_site(0x2F2CF, self.segments), 0x2F2CF)
        self.assertEqual(map_site(0x18DE40, self.segments), 0x18DE40)


class ParseSampleTest(unittest.TestCase):
    head = "1389190 159328.946853301:      55fee91a0371 _ZN5Board4moveEv+0x9e1 "

    def parse(self, mapping):
        return parse_sample(self.head + f"({mapping})", "/x/bin/large")

    def test_parseSample_mainBinary_relativeAddress(self):
        self.assertEqual(self.parse("/x/bin/large+0x16a371"), (1389190, 159328946853301, 0x16A371))

    def test_parseSample_library_nameAndOffset(self):
        self.assertEqual(self.parse("/usr/lib/libc.so.6+0x1f0")[2], "libc.so.6+0x1f0")

    def test_parseSample_unknownMapping_noSite(self):
        self.assertIsNone(self.parse("[unknown]")[2])

    def test_parseSample_vdsoCopy_stableName(self):
        self.assertEqual(self.parse("/tmp/perf-vdso.so-Qv52Hx+0xdbc")[2], "perf-vdso.so+0xdbc")


class EstimatesTest(unittest.TestCase):
    def test_estimates_twoPasses_perPassAndError(self):
        runs = [dict(period=100, sites={"1": 4}, unattributed=0), dict(period=100, sites={"1": 12}, unattributed=9)]
        got = estimates(runs)
        self.assertEqual(got["1"], (800, 200))  # 16 samples in two passes, error of 4 samples
        self.assertEqual(got["unattributed"], (450, 150))

    def test_difference_siteOnlyInOne_keepsSign(self):
        a, b = [estimates([dict(period=1, sites=s, unattributed=0)]) for s in ({"1": 9}, {"1": 16, "2": 4})]
        got = difference(a, b)
        self.assertEqual((got["1"], got["2"]), ((7, 5), (4, 2)))
        self.assertEqual(difference(b, a)["2"], (-4, 2))

    def test_merge_twoDifferences_meanAndError(self):
        got = merge({"1": (10, 3), "2": (4, 2)}, {"1": (20, 4)})
        self.assertEqual((got["1"], got["2"]), ((15, 2.5), (2, 1)))


class FoldTest(unittest.TestCase):
    code = {0x10: "add $0x40,%r13", 0x14: "cmp %r12,%r11", 0x17: "jne 10 <f>", 0x19: "movzbl %r10b,%eax",
            0x1D: "test %al,%al", 0x1F: "cmove %ecx,%eax", 0x22: "jmp 10 <f>"}

    def test_fold_compareBeforeJump_usesJumpAddress(self):
        self.assertEqual(fold(0x14, self.code), 0x17)

    def test_fold_jumpItself_unchanged(self):
        self.assertEqual(fold(0x17, self.code), 0x17)

    def test_fold_noConditionalJumpNext_unchanged(self):
        self.assertEqual(fold(0x1D, self.code), 0x1D)
        self.assertEqual(fold(0x1F, self.code), 0x1F)  # followed by an unconditional jump


class LayoutTest(unittest.TestCase):
    def test_mask_targetsAndHashes_keepsSymbolOffset(self):
        line = "jne    16fa90 <_ZN5Board4undoEv.llvm.123456789+0x1d0>"
        self.assertEqual(mask(line), "jne _ZN5Board4undoEv+0x1d0")
        self.assertEqual(mask("lea    0x1a2b3(%rip),%rax        # 305210 <x>"), "lea REL(%rip),%rax")

    def test_compare_movedCode_countsShift(self):
        a = {"f": [(0x100, ["ret"])], "g": [(0x110, ["push %rax", "ret", "nop"])]}
        b = {"f": [(0x100, ["ret"])], "g": [(0x120, ["push %rax", "ret"])]}
        got = compare(a, b)
        self.assertEqual((got["same"], got["moved"], got["changed"]), (1, 1, []))
        self.assertEqual(got["segments"], [(0, 0), (0x120, 16)])

    def test_compare_changedOperand_listsFunction(self):
        a = {"f": [(0x100, ["mov $0x1,%eax", "ret"])]}
        b = {"f": [(0x100, ["mov $0x2,%eax", "ret"])]}
        self.assertEqual(compare(a, b)["changed"], ["f"])


    before = {".text": (0x1000, 0x500), ".fini": (0x1500, 0xD), ".rodata": (0x2000, 0x80), ".data": (0x5000, 8)}
    moved = {".text": (0x1000, 0x520), ".fini": (0x1520, 0xD), ".rodata": (0x2000, 0x80), ".data": (0x5000, 8)}

    def code(self, **change):
        return {"same": 3, "moved": 5, "changed": [], "shifts": {0: 3, 32: 5}, "segments": [(0, 0), (0x1100, 32)], **change}

    def test_problems_onlyShiftedCode_none(self):
        self.assertEqual(problems(self.code(), self.before, self.moved, 32), [])

    def test_problems_changedFunction_reported(self):
        self.assertIn("f", problems(self.code(changed=["f"]), self.before, self.moved, 32)[0])

    def test_problems_unevenShift_reported(self):
        got = self.code(shifts={0: 3, 32: 4, 16: 1}, segments=[(0, 0), (0x1100, 32), (0x1200, 16)])
        self.assertEqual(len(problems(got, self.before, self.moved, 32)), 1)

    def test_problems_movedData_reported(self):
        after = {**self.moved, ".rodata": (0x3000, 0x80)}
        self.assertIn(".rodata", problems(self.code(), self.before, after, 32)[0])


class SpreadTest(unittest.TestCase):
    """Rows are (round, layout, value). Every layout runs once per round."""

    def rows(self, offsets, noise, drift=(0, 0, 0, 0)):
        return [dict(round=n + 1, layout=name, misses=1000 + offset + noise[(i + n) % 4] + drift[n])
                for i, (name, offset) in enumerate(offsets.items()) for n in range(4)]

    def test_spread_runNoiseOnly_noLayoutComponent(self):
        got = spread(self.rows(dict(a=0, b=0, c=0, d=0), (-3, 1, 3, -1)), "misses")
        self.assertEqual(got["between"], 0)
        self.assertGreater(got["within"], 2)

    def test_spread_layoutOffset_exceedsNoise(self):
        got = spread(self.rows(dict(a=0, b=100, c=200, d=100), (-3, 1, 3, -1)), "misses")
        self.assertGreater(got["between"], 20 * got["within"])
        self.assertAlmostEqual(got["range"], 200)

    def test_spread_roundDrift_removed(self):
        noise = (-3, 1, 3, -1)
        still, drifting = [spread(self.rows(dict(a=0, b=100, c=200, d=100), noise, d), "misses")
                           for d in ((0, 0, 0, 0), (0, 500, 1000, 1500))]
        self.assertAlmostEqual(still["within"], drifting["within"])
        self.assertAlmostEqual(still["between"], drifting["between"])

    def test_spread_missingRun_rejected(self):
        with self.assertRaises(ValueError):
            spread(self.rows(dict(a=0, b=1), (0, 0, 0, 0))[:-1], "misses")


class AverageEffectTest(unittest.TestCase):
    def rows(self, effects):
        return [dict(round=n, layout=name, cache=cache, misses=1000 * n + (e if cache == "on" else 0))
                for name, e in effects.items() for n in (1, 2) for cache in ("on", "off")]

    def test_averageEffect_oppositeLayouts_cancel(self):
        got = average_effect(self.rows(dict(a=-10, b=10)), "misses")
        self.assertEqual((got["mean"], got["layouts"]), (0, dict(a=-10, b=10)))
        self.assertAlmostEqual(got["error"], 10)

    def test_averageEffect_sameEffect_noSpread(self):
        got = average_effect(self.rows(dict(a=-7, b=-7, c=-7)), "misses")
        self.assertEqual((got["mean"], got["error"]), (-7, 0))


class ContrastTest(unittest.TestCase):
    def test_contrast_spreadPasses_errorFromSpread(self):
        difference, error = contrast([10, 14], [20, 20, 26])  # variances 8 and 12
        self.assertEqual(difference, 10)
        self.assertAlmostEqual(error, (8 / 2 + 12 / 3) ** 0.5)

    def test_contrast_singlePass_rejected(self):
        with self.assertRaises(ValueError):
            contrast([10], [20, 26])


class DirectionTest(unittest.TestCase):
    """Branch records hold taken branches only, newest first: from/to/M or P/..."""

    def test_direction_ownBranchFlagged_taken(self):
        self.assertEqual(direction(0x74, "0x74/0x00/M/-/-/3 0x74/0x00/P/-/-/9"), "taken")

    def test_direction_ownBranchPredicted_notTaken(self):
        self.assertEqual(direction(0x74, "0x74/0x00/P/-/-/3 0x74/0x00/P/-/-/9"), "notTaken")

    def test_direction_otherBranchOnTop_notTaken(self):
        self.assertEqual(direction(0x74, "0xe3/0x76/M/-/-/3 0x74/0x00/P/-/-/9"), "notTaken")

    def test_direction_noRecord_unknown(self):
        self.assertEqual(direction(0x74, ""), "unknown")


class ShimTest(unittest.TestCase):
    """The real shim against a small program. The engine is not involved."""

    CACHE = 16384 * 832
    PROBE = """
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>
int main(int n, char **v) {
    for (int i = 1; i < n; ++i) {
        void *p = ::operator new[](std::strtoull(v[i], nullptr, 10), std::nothrow);
        std::putchar(p ? '1' : '0');
        ::operator delete[](p);
    }
    auto t = std::chrono::steady_clock::now();
    return t.time_since_epoch().count() <= 0;
}
"""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        d = Path(cls.dir.name)
        (d / "probe.cpp").write_text(cls.PROBE)
        subprocess.run(["clang++", "-O1", "-fno-builtin", d / "probe.cpp", "-o", d / "probe"], check=True)
        build_shim(d / "shim.so")

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def probe(self, switch):
        d = Path(self.dir.name)
        env = dict(os.environ, LD_PRELOAD=str(d / "shim.so"), P14_CACHE=switch, P14_LOG=str(d / "log"),
                   P14_EVENTS="0:0,0:1,0:4,0:5")
        sizes = [self.CACHE, self.CACHE - 832, self.CACHE + 832, 64]
        p = subprocess.run([d / "probe", *map(str, sizes)], env=env, capture_output=True, text=True, check=True)
        return p.stdout, parse_log((d / "log").read_text())

    def test_shim_switchOff_refusesOnlyCacheSize(self):
        out, log = self.probe("off")
        self.assertEqual(out, "0111")
        self.assertEqual((log["requests"], log["refused"]), (1, 1))

    def test_shim_switchOn_passesThrough(self):
        out, log = self.probe("on_")
        self.assertEqual(out, "1111")
        self.assertEqual((log["requests"], log["refused"]), (1, 0))

    def test_shim_clockCall_logsMainThreadCounters(self):
        _, log = self.probe("on_")
        (call,) = log["calls"]
        self.assertEqual(call["tid"], log["pid"])
        self.assertGreater(call["reads"][log["pid"]][1], 0)  # instructions:u of the caller


if __name__ == "__main__":
    unittest.main()
