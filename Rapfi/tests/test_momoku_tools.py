"""TEST-04: scripts/momoku_report.py and scripts/momoku_match.sh. Every tool the wrapper calls is a stub."""

import contextlib
import hashlib
import io
import itertools
import json
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import momoku_report

ROOT = Path(__file__).resolve().parent.parent
STATS = {"elo": 0.0, "elo_err95": 1.0, "pentanomial": [0, 0, 1, 0, 0]}
STATS |= {"wins": 1, "draws": 0, "losses": 1, "pairs": 1}


class Temporary(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)


class Report(Temporary):
    def run_dir(self, games, plan, report):
        book = [{"id": "o", "moves": [[7, 7]]}]  # White moves first.
        for name, data in [("plan", plan), ("book", book), ("report", report)]:
            (self.root / f"{name}.json").write_text(json.dumps(data))
        (self.root / "games.jsonl").write_text("".join(json.dumps(g) + "\n" for g in games))
        (self.root / "late.jsonl").write_text("")
        return self.root

    def text(self, *args):
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream):
            momoku_report.match(*args)
        return stream.getvalue()

    def game(self, candidate, winner, spent, pair=1, **extra):
        turns = [{"us": us} | t for us, t in spent]
        game = {"pair": pair, "opening_id": "o", "candidate": candidate, "winner": winner}
        return game | {"turns": turns, "end": "five" if winner else "draw"} | extra

    def test_match_fixedTurn_unchangedText(self):
        # Text from the TEST-03 version of the script.
        spent = [(1000, {}), (3000, {}), (2000, {})]
        games = [self.game("black", "black", spent), self.game("white", "black", spent)]
        report = {"stats": STATS, "valid": True, "failures": {}}
        self.assertEqual(
            self.text(self.run_dir(games, {"turn_ms": 1000}, report)),
            "Rapfi W/D/L: 1/0/1\n"
            "rapfi: 3 moves, mean 2 ms, max 3 ms, limit 1000 ms\n"
            "momoku: 3 moves, mean 2 ms, max 3 ms, limit 1000 ms\n"
            "Elo +0.0 +/- 1.0, pentanomial [0, 0, 1, 0, 0], valid True, failures {}\n",
        )

    def test_match_failedOrFlaggedPair_notCountedAsDraw(self):
        spent = [(1000, {})]
        failure = {"end": "failure", "failure": {"engine": "base"}}
        flag = {"end": "time_forfeit", "forfeit": {"engine": "base"}}
        games = [self.game("black", None, spent), self.game("white", "white", spent)]
        games += [self.game("black", None, spent, 2, **failure), self.game("white", None, spent, 2)]
        games += [self.game("black", "black", spent, 3, **flag), self.game("white", None, spent, 3)]
        report = {"stats": STATS, "valid": False, "failures": {"base/white": 1}}
        text = self.text(self.run_dir(games, {"turn_ms": 1000}, report))
        self.assertIn("Rapfi W/D/L: 1/1/0\n", text)
        self.assertIn("2 excluded pairs", text)

    def clock_run(self, networks):
        def turn(us, sent, after):
            return (us, {"sent_ms": sent, "bank_us": sent * 1000, "after_us": after})

        spent = [turn(400_000, 2000, 1_700_000), turn(300_000, 2000, 1_800_000)]
        spent += [turn(200_000, 1700, 1_600_000), turn(100_000, 1800, 1_800_000)]
        games = [self.game(c, None, spent, networks=networks) for c in ("black", "white")]
        plan = {"turn_ms": 0, "clock_ms": 2000, "inc_ms": 100, "grace_ms": 0}
        clock = {"time_losses": {"prefix": {"base/white": 1}, "late": {}}}
        clock["result"] = {"prefix": {"wins": 1, "draws": 0, "losses": 0}, "late": {}}
        report = {"stats": STATS, "valid": True, "failures": {}, "clock": clock}
        report |= {"excluded": [], "late_pairs": []}
        return self.run_dir(games, plan, report)

    def test_match_gameClock_reportsBalanceAndFlags(self):
        text = self.text(self.clock_run({"black": ["x a.lz4"], "white": ["x a.lz4"]}), ["a.lz4"])
        self.assertIn("clock 2+0.1 s, grace 0 ms", text)
        # Rapfi plays white once and black once, so both engines have the same four turns.
        for name in ("rapfi", "momoku"):
            self.assertIn(f"{name}: 4 moves, mean 250 ms, max 400 ms", text)
            self.assertIn(f"{name}: first turn mean 350 ms, max 400 ms", text)
            self.assertIn(f"{name}: lowest balance sent 1700 ms, lowest after a move 1600 ms", text)
        self.assertIn("time losses {'prefix': {'base/white': 1}, 'late': {}}", text)
        self.assertIn("a.lz4 loaded by both engines in 2 of 2 games", text)

    def test_checkNetworks_missingLoad_rejects(self):
        good = {"black": ["load a.lz4", "load b.lz4"], "white": ["load a.lz4 + b.lz4"]}
        games = [{"pair": 1, "candidate": "black", "networks": good, "turns": [{}, {}]}]
        self.assertEqual(momoku_report.check_networks(games, ["a.lz4", "b.lz4"]), 1)
        for color in good:
            bad = [{**games[0], "networks": good | {color: ["load a.lz4"]}}]
            with self.subTest(color), self.assertRaisesRegex(ValueError, "b.lz4"):
                momoku_report.check_networks(bad, ["a.lz4", "b.lz4"])

    def test_checkNetworks_engineWithoutTurn_isSkipped(self):
        # A failure or flag before Rapfi's first search leaves no load line.
        game = {"pair": 1, "candidate": "black", "networks": {"black": [], "white": ["a.lz4"]}}
        game |= {"turns": [{}], "end": "failure"}
        self.assertEqual(momoku_report.check_networks([game], ["a.lz4"]), 0)


# Stub tools. The python3 stub records its arguments and plays the part of paired_match.py.
CMAKE = r"""#!/bin/sh
if [ "$1" = "-S" ]; then
    mkdir -p "$4"
    cp "$STUBS/momoku" "$4/momoku-engine"
    echo "$4/momoku-engine" >"$4/engine-path-Release.txt"
fi
"""
MOMOKU = r"""#!/bin/sh
[ -n "$SILENT" ] || echo "MESSAGE Loaded Mix9SVQ NNUE: $*"
echo OK
"""
PYTHON = r"""#!/bin/sh
printf '%s\n' "$@" "--end--" >>"$STUBS/log"
case "$2" in
run)
    while [ $# -gt 0 ]; do [ "$1" = "--output" ] && out=$2; shift; done
    mkdir "$out" && echo '{}' >"$out/report.json"
    exit "${RUN_EXIT:-0}" ;;
replay) exit "${REPLAY_EXIT:-0}" ;;
esac
"""


@unittest.skipIf(os.name == "nt", "POSIX shell script")
class Wrapper(Temporary):
    def setUp(self):
        super().setUp()
        self.net, self.stubs = self.root / "net", self.root / "stubs"
        source = self.root / "momoku"
        for folder in (self.net, self.stubs, source):
            folder.mkdir()
        for name in (
            "config.toml",
            "mix9svqfreestyle_bsmix.bin.lz4",
            "mix9svqstandard_bs15.bin.lz4",
            "mix9svqrenju_bs15_black.bin.lz4",
            "mix9svqrenju_bs15_white.bin.lz4",
        ):
            (self.net / name).write_text(name)
        for name, text in [("cmake", CMAKE), ("momoku", MOMOKU), ("python3", PYTHON)]:
            (self.stubs / name).write_text(text)
            (self.stubs / name).chmod(0o755)
        (self.stubs / "git").write_text("#!/bin/sh\necho abc123\n")
        (self.stubs / "git").chmod(0o755)
        self.env = os.environ | {
            "PATH": f"{self.stubs}{os.pathsep}{os.environ['PATH']}",
            "STUBS": str(self.stubs),
            "MOMOKU_SRC": str(source),
            "NET_DIR": str(self.net),
            "RAPFI": os.path.realpath(shutil.which("true")),
            "CHECKER": os.path.realpath(shutil.which("true")),
        }

    def launch(self, *args, name="work", **env):
        self.work = self.root / name
        script = ROOT / "scripts" / "momoku_match.sh"
        options = [a for a in args if a is not None]
        split = options.index("DIR") if "DIR" in options else len(options)
        argv = [*options[:split], str(self.work), *options[split + 1 :]]
        return subprocess.run(
            ["bash", str(script), *argv],
            env=self.env | env,
            capture_output=True,
            text=True,
            check=False,
        )

    def calls(self):
        text = (self.stubs / "log").read_text()
        (self.stubs / "log").unlink()
        return [c.splitlines() for c in text.split("--end--\n") if c]

    def options(self, call):
        return {k: v for k, v in itertools.pairwise(call) if k.startswith("--")}

    def test_momokuMatch_default_keepsTest03Arguments(self):
        done = self.launch()
        self.assertEqual(done.returncode, 0, done.stderr)
        run, replay, report = self.calls()
        work = self.work
        self.assertEqual(
            run,
            f"scripts/paired_match.py run --checker {self.env['CHECKER']} --output {work}/match "
            f"--book build/openings/ltc_standard.json --base {work}/momoku.sh "
            f"--candidate {work}/rapfi --config {self.net}/config.toml --threads 1 "
            "--turn-ms 1000 --grace-ms 5000 --memory-mb 128 --draw-ply 225 --workers 4 "
            "--seed 100 --min-pairs 50 --max-pairs 50 --elo0 0 --elo1 10".split(),
        )
        self.assertEqual(replay[:2], ["scripts/paired_match.py", "replay"])
        self.assertEqual(report, ["scripts/momoku_report.py", "match", f"{work}/match"])
        self.assertEqual((work / "momoku-commit.txt").read_text(), "abc123\n")
        exec_line = (work / "momoku.sh").read_text().splitlines()[-1]
        self.assertEqual(
            exec_line,
            f'exec "{work}/momoku.bin" --piskvork --rule standard '
            f'--nnue "{work}/mix9svqstandard_bs15.bin.lz4" --threads 1 --hash 128',
        )

    def test_momokuMatch_eachRule_selectsMatchingBookAndWeights(self):
        for rule, names in [
            ("freestyle", ["mix9svqfreestyle_bsmix.bin.lz4"]),
            ("standard", ["mix9svqstandard_bs15.bin.lz4"]),
            ("renju", ["mix9svqrenju_bs15_black.bin.lz4", "mix9svqrenju_bs15_white.bin.lz4"]),
        ]:
            with self.subTest(rule):
                clock = ("--clock-ms", "10000", "--inc-ms", "100")
                done = self.launch("--rule", rule, *clock, name=rule)
                self.assertEqual(done.returncode, 0, done.stderr)
                run, _, report = self.calls()
                self.assertEqual(self.options(run)["--book"], f"build/openings/ltc_{rule}.json")
                self.assertEqual(report[3:], names)
                wrapper = (self.work / "momoku.sh").read_text()
                self.assertIn(f"--rule {rule} ", wrapper)
                flags = ["--nnue"] if len(names) == 1 else ["--nnue-black", "--nnue-white"]
                for flag, name in zip(flags, names, strict=True):
                    self.assertIn(f'{flag} "{self.work}/{name}"', wrapper)
                # The plan hashes the wrapper, and the wrapper holds the real digests.
                self.assertEqual(wrapper.count(".bin.lz4\n"), len(names))
                for name in ("momoku.bin", *names):
                    digest = hashlib.sha256((self.work / name).read_bytes()).hexdigest()
                    self.assertIn(f"# {digest}  {name}\n", wrapper)

    def test_momokuMatch_gameClock_zeroGraceByDefault(self):
        clock = ("--clock-ms", "10000", "--inc-ms", "100")
        done = self.launch(*clock, "--split", "stc", "DIR", "3", "77")
        self.assertEqual(done.returncode, 0, done.stderr)
        options = self.options(self.calls()[0])
        self.assertNotIn("--turn-ms", options)
        expected = {"--clock-ms": "10000", "--inc-ms": "100", "--grace-ms": "0", "--workers": "1"}
        expected |= {"--max-pairs": "3", "--seed": "77", "--timeout-ms": "70000"}
        expected |= {"--book": "build/openings/stc_standard.json"}
        self.assertEqual({k: options.get(k) for k in expected}, expected)
        self.launch(*clock, "--workers", "2", "--grace-ms", "5", name="other")
        options = self.options(self.calls()[0])
        self.assertEqual((options["--workers"], options["--grace-ms"]), ("2", "5"))

    def test_momokuMatch_noNetworkMessage_refuses(self):
        done = self.launch(SILENT="1")
        self.assertNotEqual(done.returncode, 0)
        self.assertIn("network", done.stderr)
        self.assertFalse((self.stubs / "log").exists())

    def test_momokuMatch_invalidRun_stillReplaysAndReports(self):
        done = self.launch(RUN_EXIT="1", REPLAY_EXIT="1")
        self.assertEqual(done.returncode, 1)
        self.assertEqual(len(self.calls()), 3)
        done = self.launch(name="broken", REPLAY_EXIT="2")
        self.assertEqual(done.returncode, 2)
        self.assertEqual(len(self.calls()), 2)

    def test_momokuMatch_prebuiltBinary_skipsBuild(self):
        done = self.launch(MOMOKU_BIN=str(self.stubs / "momoku"))
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertFalse((self.work / "momoku-build").exists())
        self.assertTrue((self.work / "momoku.bin").exists())

    def test_momokuMatch_badOptions_refusesBeforeWork(self):
        for args in (["--rule", "caro"], ["--inc-ms", "5"], ["--bogus"], ["--rule"]):
            with self.subTest(args):
                self.assertEqual(self.launch(*args).returncode, 2)
                self.assertFalse(self.work.exists())


if __name__ == "__main__":
    unittest.main()
