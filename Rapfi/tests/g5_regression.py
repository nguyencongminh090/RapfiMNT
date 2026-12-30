"""Opt-in Standard 15x15 Mix9SVQ regression for h8j9f6i10, Black to move."""

import argparse
import tomllib
from pathlib import Path

from piskvork import Rapfi


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("config", type=Path, help="Yixin full-board alpha-beta config")
    args = parser.parse_args()

    config = tomllib.loads(args.config.read_text(encoding="utf-8"))
    if config["search"].get("budgeted_policy_cache") is not True:
        parser.error("Use the Yixin config.toml with budgeted_policy_cache = true")

    if (
        config["general"]["default_candidate_range"] != "full_board"
        or config["search"]["default_searcher"] != "alphabeta"
        or config["model"]["evaluator"]["type"] != "mix9svq"
    ):
        parser.error("Expected full-board Mix9SVQ alpha-beta search")

    # Start cold. Searching the G5 branch first makes this much easier.
    with Rapfi(args.engine, args.config, "standard") as engine:
        for command in (
            "YXSHOWINFO",
            "INFO SHOW_DETAIL 2",
            "INFO THREAD_NUM 1",
            "INFO MAX_MEMORY 268435456",
            "INFO MAX_DEPTH 36",
            "INFO MAX_NODE 100000000",
        ):
            engine.send(command)
        move, lines = engine.search([(7, 7), (9, 8), (5, 5), (8, 9)], timeout=1800)

    for line in lines:
        if line.startswith(("MESSAGE Depth ", "MESSAGE Speed ")):
            print(line)
    # Reflection across the main diagonal leaves both colours unchanged.
    if move not in ((6, 4), (4, 6)):
        raise AssertionError(f"Expected G5 or its reflection E7, got {move}")
    print("Selected", "G5" if move == (6, 4) else "E7")


if __name__ == "__main__":
    main()
