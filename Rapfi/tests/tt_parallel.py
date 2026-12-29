"""TT-02 protocol checks. Run from Rapfi with PYTHONPATH=scripts.

With one binary, stress AB and MCTS under TSAN_OPTIONS=halt_on_error=1.
With two, check cross-version dumps and interleave parallel speed trials.
"""

import argparse
import re
import tempfile
import time
from pathlib import Path
from statistics import median

from piskvork import MOVE, Rapfi

POSITION = [(7, 7), (6, 8), (9, 8)]
AB = Path("build/yixin-net/config.toml")
MCTS = AB.with_name("config_mcts.toml")


def search(engine, nodes, stop=False):
    engine.send(f"INFO MAX_NODE {nodes}")
    engine.send_board(POSITION)
    if stop:
        time.sleep(0.1)
        engine.send("STOP")
    lines = engine.read_reply(MOVE.fullmatch, 120)
    x, y = map(int, lines[-1].split(","))
    if not (0 <= x < 15 and 0 <= y < 15) or (x, y) in POSITION:
        raise RuntimeError(f"illegal move {(x, y)}")
    print(lines[-3:], flush=True)
    return lines


def configure(engine, threads):
    engine.send(f"INFO THREAD_NUM {threads}")
    engine.send("INFO PONDERING 0")
    engine.send("INFO TIMEOUT_TURN 600000")


def stress(binary, config):
    with Rapfi(binary, config, "standard") as engine:
        configure(engine, 4)
        for cycle in range(3):
            print(config.name, "VCTHREAD", cycle, flush=True)
            engine.send(f"INFO MAX_MEMORY {(64 + 32 * cycle) << 20}")
            if config == AB:
                engine.send(f"INFO HASH_SIZE {16 << cycle}")  # KiB, force AB replacements
            engine.send(f"INFO VCTHREAD {cycle}")
            for stop in (False, True):
                engine.send("YXHASHCLEAR")
                engine.synchronize(60)
                search(engine, 10_000_000 if stop else 12_000, stop)
    if engine.proc.returncode:
        raise RuntimeError(f"engine exit {engine.proc.returncode}")


def cross_dump(writer, reader):
    with tempfile.TemporaryDirectory() as tmp:
        original = Path(tmp) / "original"
        restored = Path(tmp) / "restored"
        with Rapfi(writer, AB, "standard") as engine:
            configure(engine, 1)
            engine.send("INFO HASH_SIZE 256")
            search(engine, 50_000)
            engine.send(f"YXHASHDUMP {original}")
            engine.synchronize(60)
        with Rapfi(reader, AB, "standard") as engine:
            configure(engine, 1)
            engine.send(f"YXHASHLOAD {original}")
            engine.synchronize(60)
            if not any("loaded successfully" in line for line in engine.last_reply):
                raise RuntimeError(engine.last_reply)
            engine.send(f"YXHASHDUMP {restored}")
            engine.synchronize(60)
        if original.read_bytes() != restored.read_bytes():
            raise RuntimeError("VER 001 round trip differs")
        print(writer, "->", reader, original.stat().st_size, "bytes identical")


def compare(binaries, config, pairs):
    # One fresh process per trial. Use the engine's own search NPS, rounded to K.
    speeds = [[], []]
    for i in range(pairs):
        for side in (0, 1) if i % 2 == 0 else (1, 0):
            print(config.name, i, binaries[side], end=" ")
            with Rapfi(binaries[side], config, "standard") as engine:
                configure(engine, 4)
                engine.send("INFO MAX_MEMORY 268435456")
                lines = search(engine, 800_000 if config == AB else 250_000)
                speed, unit = re.findall(r"MESSAGE Speed (\d+)([KM]?)", "\n".join(lines))[-1]
                speeds[side].append(int(speed) * {"": 1, "K": 1000, "M": 1000000}[unit])
    base, new = map(median, speeds)
    changes = [100 * (b / a - 1) for a, b in zip(*speeds)]
    print(
        f"{config.name} 4T NPS {base} -> {new} ({100 * (new / base - 1):+.2f}%), "
        f"range {min(changes):+.2f} to {max(changes):+.2f}%, n={pairs}"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--base", type=Path)
    parser.add_argument("--pairs", type=int, default=5)
    args = parser.parse_args()
    if args.base:
        cross_dump(args.base, args.binary)
        cross_dump(args.binary, args.base)
        for config in (AB, MCTS):
            compare((args.base, args.binary), config, args.pairs)
    else:
        for config in (AB, MCTS):
            stress(args.binary, config)
