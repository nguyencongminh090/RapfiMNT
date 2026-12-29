"""CMD-04. Run from Rapfi with PYTHONPATH=scripts python3 tests/winning_pv.py <binary>."""

import re
import sys
from pathlib import Path

from piskvork import Rapfi

P109 = "h8e9h10f9h12g9i6m9i7i4i8g8j9j11k9e12l9k5d9l5i12h6j13j4m7"
# C8 would make a Black overline. H8 is the only legal block after E8.
FORCED = "c5d8c6f8c7g8c9o1c10"


def check(engine, position, expected, score, prefix):
    moves = [(ord(x) - ord("a"), int(y) - 1) for x, y in re.findall(r"([a-o])(\d+)", position)]
    engine.send("YXHASHCLEAR")
    move, lines = engine.search(moves)
    best = [line.split()[2:] for line in lines if line.startswith("MESSAGE Bestline ")]
    print(lines[-3:])
    if move != expected or len(best) != 1 or best[0][:len(prefix)] != prefix:
        raise AssertionError(lines)
    if len(best[0]) > score or f" | Eval +M{score} | " not in lines[-3]:
        raise AssertionError(lines)


if __name__ == "__main__":
    for threads in (1, 4):
        with Rapfi(Path(sys.argv[1]), Path("build/yixin-net/config.toml"), "renju") as engine:
            engine.send(f"INFO THREAD_NUM {threads}")
            engine.send("INFO PONDERING 0")
            engine.send("INFO TIMEOUT_TURN 600000")
            engine.send("INFO MAX_DEPTH 12")
            check(engine, P109, (8, 4), 9, ["I5"])
            check(engine, FORCED, (4, 7), 3, ["E8", "H8", "C8"])
