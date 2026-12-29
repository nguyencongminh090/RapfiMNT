"""Select Standard openings for SEARCH-25 from the local TUNE-03/05 archives.

Run after matches have stopped. Include all prior paired logs, including pilots.
The paired referee checks legality before play. No game results enter selection.
"""

import argparse
import json
from hashlib import sha256
from pathlib import Path

from make_book import parse_position
from opening_books import position_key
from paired_match import encode, make_schedule


def played_positions(matches):
    """Match IDs within each book. Count a position once across legs and late pairs."""
    seen = set()
    for directory in matches:
        book = json.loads((directory / "book.json").read_bytes())
        if book[0]["rule"] != "standard":
            continue
        positions = {r["id"]: r["moves"] for r in book}
        for name in ("games.jsonl", "late.jsonl"):
            with (directory / name).open() as stream:
                for line in stream:
                    moves = positions[json.loads(line)["opening_id"]]
                    seen.add(position_key("standard", moves))
    return seen


def standard_books(build, played):
    """Reserve unplayed validation positions for LTC and unused generator output for STC."""
    archive = build / "tune05"
    validation = json.loads((archive / "valid.json").read_bytes())
    known = json.loads((archive / "known.json").read_bytes())["openings"]
    # known.json includes the original LTC inventory as well as the tuning set.
    # Exclude the latter from both splits, reserve the former for validation.
    seen = set(played)
    reserved = set()
    for row in known:
        if row["rule"] == "standard":
            target = reserved if row["split"] == "ltc" else seen
            target.add(position_key("standard", row["moves"]))
    ltc = []
    for row in validation:
        key = position_key("standard", row["moves"])
        if key not in seen:
            ltc.append(row)
            seen.add(key)

    seen.update(reserved)
    stc = []
    for path in sorted(build.glob("tune0[35]/openings-raw/*.txt")):
        for index, text in enumerate(path.read_text().split(), 1):
            moves = parse_position(text)
            key = position_key("standard", moves)
            if key in seen:
                continue
            seen.add(key)
            stc.append(
                {
                    "id": f"stc-standard-{path.parents[1].name}-{path.stem}-{index}",
                    "rule": "standard",
                    "family": "standard",
                    "split": "stc",
                    "file": "search25_surplus",
                    "moves": moves,
                }
            )
    return stc, ltc


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    logs = sorted(args.build.rglob("games.jsonl"))
    if not logs:
        parser.error("no prior matches under build")
    played = played_positions(path.parent for path in logs)
    books = standard_books(args.build, played)
    for book in books:
        make_schedule(book, 0, len(book))
    args.output.mkdir(parents=True)
    for split, book in zip(("stc", "ltc"), books):
        raw = encode(book)
        path = args.output / f"{split}.json"
        path.write_bytes(raw)
        print(len(book), sha256(raw).hexdigest(), path)
