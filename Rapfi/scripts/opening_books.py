# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Adapted 2026-12-26 from Momoku scripts/momoku_tune.py (ec762459).
"""Import frozen Momoku positions without their evaluation labels."""

import argparse
import json
import re
import subprocess
import tempfile
from hashlib import sha256
from pathlib import Path

from piskvork import RULES

REVISION = "ec762459468a8b76e6039a806317c781e4e791c3"
BUILD = Path(__file__).resolve().parents[1] / "build"
FAMILIES = ("freestyle", "standard", "renju", "uho_freestyle", "uho_renju")


def inventory():
    for split, count in [("stc", 2048), ("ltc", 1024)]:
        for family in FAMILIES:
            stem = family
            if family == "freestyle":
                stem = "tune" if split == "stc" else "validate"
            suffix = "" if family.startswith("uho_") else "_256"
            yield f"{split}_{stem}{suffix}.json", family, split, count


def read_book(raw, rule, count):
    data = json.loads(raw)
    expected = {
        "schema": "momoku-opening-book-v2",
        "board_size": 15,
        "coordinate_system": "gomocup-zero-based",
        "rule": rule,
        "count": count,
    }
    if rule not in RULES or not isinstance(data, dict):
        raise ValueError("unknown rule or invalid book")
    for key, value in expected.items():
        if type(data.get(key)) is not type(value) or data[key] != value:
            raise ValueError(f"expected {key}={value}")
    records = data.get("openings")
    if not isinstance(records, list) or len(records) != count:
        raise ValueError("count differs from openings length")
    return records


def decode_moves(tokens):
    if not isinstance(tokens, list) or not tokens:
        raise ValueError("missing moves")
    moves = []
    for ply, token in enumerate(tokens, 1):
        if not isinstance(token, str) or not re.fullmatch(r"-?[0-9]+,-?[0-9]+", token):
            raise ValueError(f"invalid coordinate at ply {ply}")
        x, y = map(int, token.split(","))
        if not (0 <= x < 15 and 0 <= y < 15):
            raise ValueError(f"off board at ply {ply}")
        moves.append((x, y))
    return moves


def position_key(rule, moves, size=15):
    """Momoku's D4 key. Ply count encodes the turn since passes are excluded."""
    last = size - 1

    def transforms(x, y):
        return (
            (x, y),
            (y, x),
            (last - x, y),
            (x, last - y),
            (last - x, last - y),
            (last - y, x),
            (y, last - x),
            (last - y, last - x),
        )

    images = zip(*(transforms(x, y) for x, y in moves))
    best = min((len(moves), tuple(sorted(img[::2])), tuple(sorted(img[1::2]))) for img in images)
    return size, rule, best


def replay(checker, positions):
    payload = "".join(
        rule + "".join(f" {x} {y}" for x, y in moves) + "\n" for rule, moves in positions
    )
    with tempfile.TemporaryDirectory() as cwd:
        result = subprocess.run(
            [checker.resolve(), "--check-openings"],
            input=payload,
            cwd=cwd,
            capture_output=True,
            text=True,
            check=True,
            timeout=120,
        )
    replies = [
        line.removeprefix("OPENING ")
        for line in result.stdout.splitlines()
        if line.startswith("OPENING ")
    ]
    if len(replies) != len(positions):
        raise RuntimeError(f"expected {len(positions)} legality replies, got {len(replies)}")
    return replies


def build_manifest(root, checker, specs, revision=None):
    report = {
        "revision": revision,
        "board_size": 15,
        "coordinate_system": "gomocup-zero-based",
        "files": [],
        "openings": [],
        "rejections": [],
    }
    seen = {}
    for filename, family, split, count in specs:
        raw = (root / filename).read_bytes()
        if revision:
            pinned = subprocess.check_output(
                ["git", "-C", root, "show", f"{revision}:bench/openings/{filename}"]
            )
            if raw != pinned:
                raise ValueError(f"{filename}: differs from {revision}")
        rule = family.removeprefix("uho_")
        meta = {"file": filename, "family": family, "rule": rule, "split": split}
        stats = dict(**meta, sha256=sha256(raw).hexdigest(), count=count, usable=0)
        report["files"].append(stats)
        try:
            records = read_book(raw, rule, count)
        except ValueError as exc:
            raise ValueError(f"{filename}: {exc}") from exc
        ids = set()
        pending = []
        for index, item in enumerate(records, 1):
            ident = item.get("id") if isinstance(item, dict) else None
            try:
                if not isinstance(ident, str) or not ident.strip():
                    ident = f"#{index}"
                    raise ValueError("missing ID")
                if ident in ids:
                    raise ValueError("duplicate ID")
                ids.add(ident)
                moves = decode_moves(item.get("moves"))
                pending.append(dict(**meta, id=ident, moves=moves))
            except ValueError as exc:
                report["rejections"].append({"file": filename, "id": ident, "reason": str(exc)})
        replies = replay(checker, [(rule, item["moves"]) for item in pending])
        for entry, reason in zip(pending, replies, strict=True):
            if reason == "OK":
                key = position_key(rule, entry["moves"])
                if key not in seen:
                    seen[key] = f"{filename}:{entry['id']}"
                    report["openings"].append(entry)
                    stats["usable"] += 1
                    continue
                reason = f"duplicate of {seen[key]}"
            report["rejections"].append({"file": filename, "id": entry["id"], "reason": reason})
        stats["rejected"] = count - stats["usable"]
    return report


def schedule(report, family, split):
    return [
        entry
        for entry in report["openings"]
        if entry["family"] == family and entry["split"] == split
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--source", required=True, type=Path, help="Momoku bench/openings directory"
    )
    parser.add_argument("--checker", required=True, type=Path, help="rapfi_tests executable")
    parser.add_argument("--family", required=True, choices=FAMILIES)
    parser.add_argument("--split", required=True, choices=["stc", "ltc"])
    args = parser.parse_args()
    report = build_manifest(args.source, args.checker, inventory(), REVISION)
    out = BUILD / "openings"
    out.mkdir(parents=True, exist_ok=True)

    def save(name, data):
        raw = (json.dumps(data, sort_keys=True, separators=(",", ":")) + "\n").encode()
        (out / name).write_bytes(raw)
        print(name, sha256(raw).hexdigest())

    for row in report["files"]:
        print(row["file"], row["usable"], "/", row["count"], row["sha256"])
    for error in report["rejections"]:
        print(error["file"], error["id"], error["reason"])
    save("manifest.json", report)
    save(f"{args.split}_{args.family}.json", schedule(report, args.family, args.split))
    return int(bool(report["rejections"]))


if __name__ == "__main__":
    raise SystemExit(main())
