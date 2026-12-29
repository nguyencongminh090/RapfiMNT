"""Make new opening shards for validation from `pbrain-rapfi opengen` output (TUNE-03).

opengen seeds itself from the system, so a book cannot be generated again. Keep the files and
their digests.
"""

import argparse
import json
import re
import subprocess
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path

from opening_books import position_key, replay
from piskvork import RULES


def parse_position(text):
    """Engine position string to zero-based moves, black first."""
    if not re.fullmatch(r"(?:[a-o](?:1[0-5]|[1-9]))+", text):
        raise ValueError(f"invalid 15x15 position: {text!r}")
    return [[ord(c) - ord("a"), int(n) - 1] for c, n in re.findall(r"([a-o])(\d+)", text)]


def build_shards(texts, rule, split, known, checker, shards, size):
    """Return disjoint books of new positions and the counts of skipped ones."""
    positions = [parse_position(t) for t in texts]
    replies = replay(checker, [(rule, moves) for moves in positions])
    skipped, fresh, seen = Counter(), [], set()
    for moves, reply in zip(positions, replies, strict=True):
        if reply != "OK":
            skipped["rejected"] += 1
            continue
        key = position_key(rule, moves)
        if key in known or key in seen:
            skipped["known" if key in known else "repeated"] += 1
            continue
        seen.add(key)
        fresh.append(moves)
    if len(fresh) < shards * size:
        raise ValueError(f"{len(fresh)} usable openings, expected {shards * size}")
    books = []
    for s in range(shards):
        meta = {
            "file": f"rapfi_{split}_{rule}_{s + 1}",
            "family": rule,
            "rule": rule,
            "split": split,
        }
        rows = fresh[s * size : (s + 1) * size]
        books.append(
            [
                meta | {"id": f"{split}-{rule}-new{s + 1}-{i:04}-{len(m)}ply", "moves": m}
                for i, m in enumerate(rows, 1)
            ]
        )
    return books, dict(skipped)


def generate(args):
    """One single-threaded generator per process. Each file is kept and may be extended later."""
    args.output.mkdir(parents=True, exist_ok=True)
    first = len(list(args.output.glob("*.txt")))

    def work(i):
        out = (args.output / f"{first + i:03}.txt").resolve()
        command = [args.engine.resolve(), "opengen", "--config", args.config.resolve()]
        command += ["-n", args.count, "-o", out, "-r", args.rule, "-t", 1, "-q", "--hashsize", 64]
        command += ["--min-move", args.min_move, "--max-move", args.max_move]
        command += ["--balance1-node", args.nodes, "--balance2-node", 2 * args.nodes]
        subprocess.run(
            [str(c) for c in command],
            cwd=args.config.parent,
            check=True,
            stdout=subprocess.DEVNULL,
        )

    with ThreadPoolExecutor(args.processes) as pool:
        list(pool.map(work, range(args.processes)))


def build(args):
    texts = [t for p in sorted(args.input.glob("*.txt")) for t in p.read_text().split()]
    imported = json.loads(args.manifest.read_bytes())["openings"]
    known = {position_key(o["rule"], o["moves"]) for o in imported}
    books, skipped = build_shards(
        texts, args.rule, "ltc", known, args.checker, args.shards, args.size
    )
    print(f"{len(texts)} positions, skipped {skipped}")
    args.output.mkdir(parents=True)
    for book in books:
        raw = (json.dumps(book, sort_keys=True, separators=(",", ":")) + "\n").encode()
        path = args.output / f"{book[0]['file']}.json"
        path.write_bytes(raw)
        print(sha256(raw).hexdigest(), path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(required=True)
    cmd = commands.add_parser("generate")
    cmd.set_defaults(run=generate)
    cmd.add_argument("--engine", required=True, type=Path)
    cmd.add_argument("--config", required=True, type=Path)
    cmd.add_argument("--output", required=True, type=Path, help="directory for position files")
    cmd.add_argument("--count", required=True, type=int, help="openings per process")
    cmd.add_argument("--processes", type=int, default=4)
    cmd.add_argument("--nodes", type=int, default=1_000_000, help="balance search nodes")
    cmd.add_argument("--min-move", type=int, default=3)
    cmd.add_argument("--max-move", type=int, default=8)
    cmd.add_argument("--rule", required=True, choices=RULES)
    cmd = commands.add_parser("build")
    cmd.set_defaults(run=build)
    cmd.add_argument("--input", required=True, type=Path, help="output directory of generate")
    cmd.add_argument("--manifest", required=True, type=Path, help="manifest.json of opening_books")
    cmd.add_argument("--checker", required=True, type=Path, help="rapfi_tests executable")
    cmd.add_argument("--output", required=True, type=Path, help="new directory for the shards")
    cmd.add_argument("--shards", required=True, type=int)
    cmd.add_argument("--size", required=True, type=int, help="openings per shard")
    cmd.add_argument("--rule", required=True, choices=RULES)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
