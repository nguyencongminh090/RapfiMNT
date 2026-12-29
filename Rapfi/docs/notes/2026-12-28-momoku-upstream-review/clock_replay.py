#!/usr/bin/env python3
"""Let one engine think on every turn of one side of recorded games under a game clock.

All engines see the same positions, so the table shows how each one spends its time. It is not a
strength test. The engine must use untransformed coordinates (coord_conversion_mode = "none").

Example, from a directory that holds the engine's config.toml and weights:
  clock_replay.py --games build/momoku100/match/games.jsonl --pick 0,1,3,13 --rule 1 \
      --base 10 --inc 0.1 -- ./pbrain-rapfi
"""
import argparse, json, os, queue, re, subprocess, threading, time

MOVE = re.compile(r"\d+,\d+")
RANGES = [(5, 15), (15, 25), (25, 35), (35, 45), (45, 60), (60, 80), (80, 226)]


class Engine:
    def __init__(self, command):
        self.proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self.lines = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.proc.stdout:
            self.lines.put((time.monotonic(), line.strip()))

    def send(self, text):
        print(text, file=self.proc.stdin, flush=True)

    def wait(self, done):
        while True:
            when, line = self.lines.get(timeout=60)
            if done(line):
                return when

    def workers(self):
        """Search threads alive now, that is all but the protocol thread. Linux only."""
        return len(os.listdir(f"/proc/{self.proc.pid}/task")) - 1

    def peak_kb(self):
        """Largest resident set so far. Linux only."""
        with open(f"/proc/{self.proc.pid}/status", encoding="utf-8") as status:
            return int(re.search(r"VmHWM:\s+(\d+)", status.read())[1])

    def cpu_wait_ms(self):
        """Time the main search thread was ready to run but had no CPU. Linux only."""
        tasks = f"/proc/{self.proc.pid}/task"
        main = sorted(map(int, os.listdir(tasks)))[1]  # The pool starts it before the others.
        with open(f"{tasks}/{main}/schedstat", encoding="utf-8") as stat:
            return int(stat.read().split()[1]) / 1e6


def thread_options(threads):
    """Ask for a fixed pool. Zero sends nothing, so default_thread_num of the config decides."""
    return [("THREAD_NUM", threads)] if threads else []


def pool_size(engine, threads):
    """The live pool, which must match a fixed request."""
    found = engine.workers()
    if threads and found != threads:
        raise RuntimeError(f"requested {threads} search threads, found {found}")
    return found


def fives(stones, color, exact):
    """Empty 15x15 cells where `color` completes a five."""
    found = set()
    for x in range(15):
        for y in range(15):
            if (x, y) in stones:
                continue
            for dx, dy in ((1, 0), (0, 1), (1, 1), (1, -1)):
                run = 1
                for sign in (1, -1):
                    i = 1
                    while stones.get((x + sign * i * dx, y + sign * i * dy)) == color:
                        i += 1
                        run += 1
                if run == 5 or run > 5 and not exact:
                    found.add((x, y))
                    break
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--games", required=True, help="games.jsonl of scripts/paired_match.py")
    ap.add_argument("--pick", default="0,1,3,13", help="game indexes; odd ones replay White")
    ap.add_argument("--rule", type=int, default=1, help="Piskvork rule: 0 Freestyle, 1 Standard, 4 Renju")
    ap.add_argument("--base", type=float, default=10, help="seconds")
    ap.add_argument("--inc", type=float, default=0.1, help="seconds")
    ap.add_argument("--threads", type=int, default=1, help="search threads, 0 keeps the engine's own choice")
    ap.add_argument("engine", nargs="+")
    args = ap.parse_args()
    rows = [json.loads(line) for line in open(args.games, encoding="utf-8")]
    uses, left, flags, pool = [], [], 0, 0  # uses: (ply, forced, ms)
    for index in map(int, args.pick.split(",")):
        moves, side = rows[index]["moves"], index % 2
        engine = Engine(args.engine)
        engine.send("START 15")
        engine.wait(lambda line: line.startswith("OK"))
        clock, inc = int(args.base * 1000), int(args.inc * 1000)
        for key, value in (("RULE", args.rule), *thread_options(args.threads), ("PONDERING", 0),
                           ("MAX_MEMORY", 64 << 20), ("TIMEOUT_MATCH", clock),
                           ("TIMEOUT_TURN", clock), ("TIME_INCREMENT", inc)):
            engine.send(f"INFO {key} {value}")
        bank, stones = float(clock), {}
        for ply, (x, y) in enumerate(moves):
            if ply % 2 == side and ply >= 5:
                # Standard needs an exact five, Renju only for Black (color 0). Fouls are ignored.
                own, other = (fives(stones, color, args.rule == 1 or args.rule == 4 and color == 0)
                              for color in (side, 1 - side))
                forced = not own and len(other) == 1
                engine.send(f"INFO TIME_LEFT {int(bank)}")
                start = time.monotonic()
                board = [f"{a},{b},{1 if i % 2 == side else 2}" for i, (a, b) in enumerate(moves[:ply])]
                engine.send("\n".join(["BOARD", *board, "DONE"]))
                used = (engine.wait(MOVE.fullmatch) - start) * 1000
                pool = pool_size(engine, args.threads)
                uses.append((ply, forced, used))
                bank -= used
                if bank <= 0:
                    flags, bank = flags + 1, 0.0
                bank += inc
            stones[(x, y)] = ply % 2
        engine.send("END")
        engine.proc.wait(timeout=10)
        left.append(round(bank))
    total = sum(u[2] for u in uses)
    for lo, hi in RANGES:
        part = [u[2] for u in uses if lo <= u[0] < hi]
        if part:
            print(f"ply {lo:3d}-{hi - 1:3d}: {len(part):3d} moves, mean {sum(part) / len(part):6.0f} ms")
    for name, want in (("unique forced block", True), ("other", False)):
        part = [u[2] for u in uses if u[1] == want]
        if part:
            print(f"{name}: {len(part)} moves, mean {sum(part) / len(part):.0f} ms, {sum(part) / total:.1%} of the time")
    print(f"left at the end of each game: {left} ms, time losses: {flags}, search threads: {pool}")


if __name__ == "__main__":
    main()
