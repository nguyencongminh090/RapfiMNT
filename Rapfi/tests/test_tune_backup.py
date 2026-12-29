"""TUNE-03 backup (docs/todo/TUNE-03-standard-spsa.md). A local shell stands in for ssh."""

import contextlib
import io
import os
import tempfile
import unittest
from pathlib import Path

import tune_backup


@unittest.skipIf(os.name == "nt", "POSIX shell fixture")
class Fixture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.remote = Path(temp.name) / "tune03"
        self.local = Path(temp.name) / "backup"
        self.log = self.put("spsa/pairs.jsonl", "one\ntwo\n")
        self.put("spsa/manifest.json", "plan")
        self.backup = tune_backup.Backup(["bash", "-c"], str(self.remote), self.local)

    def put(self, name, text):
        path = self.remote / "runs" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def got(self, name):
        return (self.local / "runs" / name).read_text()


class Remote(Fixture):
    def test_remote_loginNoise_isIgnored(self):
        shell = ["bash", "-c", 'echo Welcome; eval "$0"']
        self.assertEqual(tune_backup.remote(shell, "printf 'a\\nb'"), b"a\nb")

    def test_remote_failure_raises(self):
        with self.assertRaisesRegex(ConnectionError, "no route"):
            tune_backup.remote(["bash", "-c"], "echo no route >&2; exit 255")


class Sync(Fixture):
    def test_sync_growingLog_appendsOnlyWholeLines(self):
        self.log.write_text("one\ntwo\nthr")
        self.backup.sync()
        self.assertEqual(self.got("spsa/pairs.jsonl"), "one\ntwo\n")
        self.log.write_text("one\ntwo\nthree\nfo")
        self.assertEqual(self.backup.sync(), len("three\n"))
        self.assertEqual(self.got("spsa/pairs.jsonl"), "one\ntwo\nthree\n")

    def test_sync_restartedLog_keepsOldCopy(self):
        games = self.put("shard1/match/games.jsonl", "a\nb\n")
        self.backup.sync()
        for text in ("x\ny\nz\n", "w\n"):  # Longer and shorter than the copy.
            games.write_text(text)
            self.backup.sync()
            self.assertEqual(self.got("shard1/match/games.jsonl"), text)
        kept = sorted(p.read_text() for p in self.local.rglob("games.jsonl.old*"))
        self.assertEqual(kept, ["a\nb\n", "x\ny\nz\n"])

    def test_sync_otherPlan_refuses(self):
        self.backup.sync()
        self.put("spsa/manifest.json", "another plan")
        self.log.write_text("new\n")
        with self.assertRaisesRegex(ValueError, "another plan"):
            self.backup.sync()
        self.assertEqual(self.got("spsa/manifest.json"), "plan")
        self.assertEqual(self.got("spsa/pairs.jsonl"), "one\ntwo\n")

    def test_sync_changedSmallFile_isReplacedAndKeepsMode(self):
        self.put("spsa/engine/engine", "binary").chmod(0o755)
        self.put("spsa/checkpoint.json", "1")
        self.put("lock", "")
        self.backup.sync()
        self.assertTrue(os.access(self.local / "runs/spsa/engine/engine", os.X_OK))
        self.assertFalse((self.local / "runs/lock").exists())
        self.assertEqual(self.backup.sync(), 0)  # Nothing changed, nothing is sent.
        self.put("spsa/checkpoint.json", "22")
        self.assertEqual(self.backup.sync(), 2)
        self.assertEqual(self.got("spsa/checkpoint.json"), "22")

    def test_sync_vanishedFile_isKept(self):
        self.put("replay.json", "r")
        self.backup.sync()
        (self.remote / "runs/replay.json").unlink()
        self.backup.sync()
        self.assertEqual(self.got("replay.json"), "r")


class Watch(Fixture):
    def watch(self, naps, **options):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            tune_backup.watch(self.backup, 1, sleep=naps, **options)
        return out.getvalue()

    def test_watch_connectionLost_retries(self):
        self.backup.shell = ["false"]

        def reconnect(_):
            self.backup.shell = ["bash", "-c"]
            self.put("tune.log", "DONE now\n")

        self.assertIn("FAILED", self.watch(reconnect))
        self.assertEqual(self.got("spsa/pairs.jsonl"), "one\ntwo\n")

    def test_watch_failedCheck_warnsAndContinues(self):
        def check():
            raise ValueError("checkpoint differs")

        done = self.watch(lambda _: self.put("tune.log", "DONE now\n"), check=check)
        self.assertEqual(done.count("WARNING"), 3)
        self.assertEqual(self.got("spsa/pairs.jsonl"), "one\ntwo\n")

    def test_watch_doneRun_syncsOnceMoreAndStops(self):
        self.put("tune.log", "step pack\nDONE now\n")
        sync, calls = self.backup.sync, []

        def counted():
            calls.append(1)
            if len(calls) == 2:
                self.put("pooled.json", "late")
            return sync()

        self.backup.sync = counted
        self.watch(lambda _: self.fail("must not wait after DONE"))
        self.assertEqual((len(calls), self.got("pooled.json")), (2, "late"))


if __name__ == "__main__":
    unittest.main()
