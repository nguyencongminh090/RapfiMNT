# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Adapted 2026-12-26 from Momoku scripts/openings/build_books.py (ec762459).
"""Rapfi Piskvork transport. Callers own clocks, memory and reset policy."""

import queue
import re
import subprocess
import tempfile
import threading
import time
from contextlib import suppress
from dataclasses import dataclass
from pathlib import Path

RULES = {"freestyle": 0, "standard": 1, "renju": 4}
MOVE = re.compile(r"([0-9]+),([0-9]+)")


@dataclass(frozen=True)
class Score:
    """Black perspective. Mate sign identifies the winner, * has unknown distance."""

    value: int | None
    mate_sign: int | None = None
    plies: int | None = None


def parse_score(lines, ply):
    sign = 1 if ply % 2 == 0 else -1
    for line in reversed(lines):
        if not line.startswith("MESSAGE "):
            continue
        match = re.search(r"\bEval\b\s*([^|\s]*)", line)
        if not match:
            continue
        token = match[1]
        if re.fullmatch(r"[+-]?[0-9]+", token):
            return Score(sign * int(token))
        mate = re.fullmatch(r"([+-])M([0-9]+|\*)", token)
        if mate:
            return Score(
                None, sign if mate[1] == "+" else -sign, None if mate[2] == "*" else int(mate[2])
            )
        raise ValueError(f"unreadable Eval: {line}")
    raise ValueError("missing brief Eval")


def private_config(config):
    text = config.read_text(encoding="utf-8")
    for key, value in [("coord_conversion_mode", "none"), ("message_mode", "brief")]:
        text, count = re.subn(rf"(?m)^[ \t]*{key}[ \t]*=.*$", f'{key} = "{value}"', text)
        if count != 1:
            raise ValueError(f"expected one {key} setting in {config}")
    return text


class Rapfi:
    def __init__(self, exe: Path, config: Path, rule: str, start_timeout=60):
        self.exe = exe.resolve()
        self.config = config.resolve()
        self.rule = RULES[rule]
        self.lines = queue.Queue()
        self.start_timeout = start_timeout
        self.last_reply = []

    def __enter__(self):
        self.temp = tempfile.TemporaryDirectory()
        try:
            copy = Path(self.temp.name) / "config.toml"
            copy.write_text(private_config(self.config), encoding="utf-8")
            self.proc = subprocess.Popen(
                [str(self.exe), "--config", str(copy)],
                cwd=self.config.parent,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                bufsize=1,
            )
            self.reader = threading.Thread(target=self._read, daemon=True)
            self.reader.start()
            self.send("START 15")
            self.read_reply(lambda line: line == "OK", self.start_timeout)
            self.send(f"INFO RULE {self.rule}")
            return self
        except BaseException:
            self.close()
            raise

    def _read(self):
        try:
            for line in self.proc.stdout:
                self.lines.put(line.strip())
        finally:
            self.lines.put(None)

    def send(self, command):
        print(command, file=self.proc.stdin, flush=True)

    def read_reply(self, done, timeout=60):
        deadline = time.monotonic() + timeout
        lines = self.last_reply = []  # Preserve partial diagnostics on timeout or crash.
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("Rapfi timed out")
            try:
                line = self.lines.get(timeout=remaining)
            except queue.Empty as exc:
                raise TimeoutError("Rapfi timed out") from exc
            if line is None:
                raise RuntimeError(f"Rapfi exited: {lines[-3:]}")
            lines.append(line)
            if line.upper().startswith(("ERROR", "UNKNOWN")):
                raise RuntimeError(f"Rapfi protocol error: {line}")
            if done(line):
                return lines

    def send_board(self, moves, head="BOARD"):
        self.send(head)
        for i, (x, y) in enumerate(moves):
            self.send(f"{x},{y},{1 if i % 2 == len(moves) % 2 else 2}")
        self.send("DONE")

    def search(self, moves, timeout=60):
        self.last_reply = []
        self.send_board(moves)
        lines = self.read_reply(MOVE.fullmatch, timeout)
        return tuple(map(int, lines[-1].split(","))), lines

    def synchronize(self, timeout):
        """Drain output through a known reply before starting another turn."""
        self.last_reply = []
        self.send("ABOUT")
        lines = self.read_reply(lambda s: s.startswith("name=") or MOVE.fullmatch(s), timeout)
        if MOVE.fullmatch(lines[-1]):
            raise RuntimeError("extra move before ABOUT reply")

    def close(self):
        try:
            if hasattr(self, "proc"):
                # Popen closes stdin and can flush END again after a crash.
                with suppress(BrokenPipeError), self.proc:
                    try:
                        self.send("END")
                        self.proc.wait(timeout=3)
                    except (BrokenPipeError, subprocess.TimeoutExpired):
                        self.proc.kill()
                        self.proc.wait()
                    self.reader.join()
        finally:
            self.temp.cleanup()

    def __exit__(self, *args):
        self.close()
