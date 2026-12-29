"""Pool fixed-size paired matches on disjoint openings into one estimate (TUNE-03).

One failed game voids a whole paired_match.py run. Several shards limit the loss to one shard.
Replay every shard first: this script trusts report.json.
"""

import argparse
import json
from pathlib import Path

from opening_books import position_key
from sprt import compute_pentanomial_sprt, score_to_elo

# Missing in plans without a game clock (TEST-04), which then never match one that has it.
CLOCK = ["schema", "clock_policy", "clock_ms", "inc_ms"]
SAME = ["threads", "nodes", "turn_ms", "grace_ms", "timeout_ms", "memory_mb", "draw_ply"]


def pool(paths):
    setup, seen = None, set()
    bins, wdl, used, invalid = [0] * 5, [0] * 3, [], []
    for path in paths:
        plan, book, report = (
            json.loads((path / f"{name}.json").read_bytes()) for name in ("plan", "book", "report")
        )
        if plan["min_pairs"] != plan["max_pairs"]:
            raise ValueError(f"{path}: not a fixed-size match")
        this = {k: plan[k] for k in [*SAME, "checker_sha256"]} | {k: plan.get(k) for k in CLOCK}
        for side in ("base", "candidate"):  # Digests only, the paths differ between shards.
            this |= {(side, k): plan[side][k] for k in ("binary_sha256", "config_sha256", "models")}
        if setup not in (None, this):
            raise ValueError(f"{path}: engines or settings differ")
        setup = this
        keys = {position_key(o["rule"], o["moves"]) for o in book}
        if keys & seen:
            raise ValueError(f"{path}: opening already used by another shard")
        seen |= keys
        if not report["valid"]:
            invalid.append(str(path))
            continue
        stats = report["stats"]
        if (
            report["stop_pair"] != plan["max_pairs"]
            or sum(stats["pentanomial"]) != plan["max_pairs"]
        ):
            raise ValueError(f"{path}: incomplete shard")
        bins = [a + b for a, b in zip(bins, stats["pentanomial"], strict=True)]
        wdl = [a + stats[k] for a, k in zip(wdl, ("wins", "draws", "losses"), strict=True)]
        used.append(str(path))
    if not used:
        raise ValueError("no valid shard")
    # The bounds do not matter here, only the score and its error.
    s = compute_pentanomial_sprt(bins, *wdl, 0.0, 1.0)
    points = [i / 4 for i in range(5)]
    error = 1.95996398454 * (
        sum(n * (x - s.score) ** 2 for n, x in zip(bins, points, strict=True)) ** 0.5 / s.pairs
    )
    low, high = (score_to_elo(s.score + d) for d in (-error, error))
    names = ("pairs", "wins", "draws", "losses", "pentanomial", "score", "elo")
    return {k: getattr(s, k) for k in names} | {
        "elo_low": low,
        "elo_high": high,
        "used": used,
        "invalid": invalid,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("matches", nargs="+", type=Path, help="paired_match.py output directories")
    print(json.dumps(pool(parser.parse_args().matches), indent=2))


if __name__ == "__main__":
    main()
