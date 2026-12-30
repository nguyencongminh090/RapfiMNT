"""Profile the original compact gate with SEARCH-29's private Linux observer."""

import argparse
import json
import os
from pathlib import Path

from search26 import roots
from worker import trial

FIELDS = "total overhead tt eligible rejected gate lists cells hits recovery masks mask policy picker"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("match", "observer", "net", "out"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    args.out.mkdir()
    boards = [m for _, m in roots(args.match) if len(m) in (5, 24)]
    assert len(boards) == 12
    for key in ("SEARCH26_TRACE", "SEARCH29_THREE", "SEARCH26_ACTIVE"):
        os.environ.pop(key, None)
    for mode in ("full", "compact", "cached"):
        if mode != "full":
            os.environ["SEARCH26_ACTIVE"] = "1"
        path = args.out / mode
        os.environ["SEARCH29_PROFILE"] = str(path.resolve())
        config = "cached.toml" if mode == "cached" else "on.toml"
        work = trial(args.observer, args.net / config, boards, 16)
        counts = dict(
            zip(FIELDS.split(), map(int, path.read_text().split()), strict=True)
        )
        assert counts["total"] > counts["picker"] > counts["policy"] > 0
        assert counts["eligible"] >= counts["lists"] > 0
        assert counts["masks"] == (0 if mode == "full" else counts["lists"])
        assert (counts["hits"] > 0) == (mode == "cached")
        print(
            json.dumps(
                dict(mode=mode, digest=work["digest"], nodes=work["nodes"], **counts)
            )
        )
