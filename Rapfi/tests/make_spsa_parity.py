# Copyright (C) 2026 Rapfi developers. GPL v3, without warranty. See ../../Copying.txt.
"""Regenerate tests/spsa_parity.json from Momoku's own cmd_spsa (TUNE-01).

  python3 tests/make_spsa_parity.py ../../momoku > tests/spsa_parity.json

Runs scripts/momoku_tune.py of the pinned revision unmodified. Only its engine query and its game
player are replaced, by a fixed catalog and a scripted W/D/L sequence. History rows round the
center, so the full-precision one is read from cmd_spsa's own frame when it writes a row.
The unit tests read the saved fixture and need no Momoku checkout.
"""

import contextlib
import importlib.util
import io
import json
import platform
import subprocess
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

REVISION = "ec762459468a8b76e6039a806317c781e4e791c3"
SEED, UPDATES, PAIRS, LR = 4242, 14, 3, 1.5
# default, min, max, step: free, close to max, step 1 (floor of c), close to min.
CATALOG = {
    "a": (360, 180, 540, 50),
    "b": (253, 100, 260, 40),
    "c": (5, 0, 20, 1),
    "d": (48, 45, 90, 10),
}
# (wins, draws, losses) of plus per pair. Update 3 is all draws, update 6 sums to zero.
SCRIPT = [
    [(2, 0, 0), (1, 1, 0), (1, 0, 1)], [(0, 0, 2), (0, 1, 1), (1, 0, 1)],
    [(0, 2, 0), (0, 2, 0), (0, 2, 0)], [(2, 0, 0), (2, 0, 0), (2, 0, 0)],
    [(0, 1, 1), (1, 1, 0), (1, 1, 0)], [(2, 0, 0), (0, 0, 2), (1, 0, 1)],
    [(0, 0, 2), (0, 0, 2), (0, 0, 2)],
]  # fmt: skip


def main(checkout):
    source = subprocess.check_output(
        ["git", "-C", checkout, "show", f"{REVISION}:scripts/momoku_tune.py"]
    )
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "scripts").mkdir()
        path = root / "scripts" / "momoku_tune.py"
        path.write_bytes(source)
        spec = importlib.util.spec_from_file_location("momoku_tune", path)
        mt = importlib.util.module_from_spec(spec)
        sys.modules["momoku_tune"] = mt
        spec.loader.exec_module(mt)

        openings = [{"id": f"o{i}", "moves": [f"{i},7", f"{i},9"]} for i in range(9)]
        book = root / "book.json"
        book.write_text(json.dumps({"openings": openings}))
        catalog = [
            {"name": n, "default": d, "min": lo, "max": hi, "step": s}
            | {"category": "pruning", "group": "g", "scope": "shared"}
            for n, (d, lo, hi, s) in CATALOG.items()
        ]
        updates = []
        calls = []

        def play(idx, opening, base_bin, cand_bin, minus, plus, *args, **kwargs):
            wins, draws, losses = SCRIPT[len(updates) % len(SCRIPT)][idx]
            calls.append((opening["id"], minus, plus))
            clean = {"end": "five", "forfeit": None}
            return {
                "opening_id": opening["id"],
                "cand_wins": wins,
                "draws": draws,
                "cand_losses": losses,
                "game_cand_black": clean,
                "game_cand_white": clean,
            }

        real_dumps = json.dumps

        def dumps(data, *args, **kwargs):
            if isinstance(data, dict) and "diff" in data:
                theta = sys._getframe(1).f_locals["theta"]
                updates.append(
                    {
                        "openings": [c[0] for c in calls],
                        "minus": [calls[0][1][n] for n in CATALOG],
                        "plus": [calls[0][2][n] for n in CATALOG],
                        "results": SCRIPT[len(updates) % len(SCRIPT)],
                        "center": [theta[n] for n in CATALOG],
                    }
                )
                calls.clear()
            return real_dumps(data, *args, **kwargs)

        args = mt.build_parser().parse_args(
            ["spsa", "--engine", sys.executable, "--no-nnue", "--openings", str(book)]
            + ["--params", ",".join(CATALOG), "--iterations", str(UPDATES), "--lr", str(LR)]
            + ["--pairs-per-iter", str(PAIRS), "--workers", "1", "--seed", str(SEED)]
            + ["--output", str(root / "out")]
        )
        fake_json = SimpleNamespace(**{k: getattr(json, k) for k in ("loads", "load", "dump")})
        fake_json.dumps = dumps
        fake_json.JSONDecodeError = json.JSONDecodeError
        with (
            patch.object(mt, "query_tuneparams", return_value=catalog),
            patch.object(mt, "play_opening_pair", side_effect=play),
            patch.object(mt, "json", fake_json),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            assert mt.cmd_spsa(args) == 0
    assert len(updates) == UPDATES
    head = {
        "source": f"mglyn/momoku {REVISION} scripts/momoku_tune.py cmd_spsa",
        "license": "GPL-3.0-only",
        "generator": "tests/make_spsa_parity.py",
        "python": platform.python_version(),
        "seed": SEED,
        "updates": UPDATES,
        "pairs": PAIRS,
        "lr": LR,
        "openings": [o["id"] for o in openings],
        "parameters": [
            dict(zip(("name", "default", "min", "max", "step"), (n, *v)))
            for n, v in CATALOG.items()
        ],
    }
    # One update per line.
    print(json.dumps(head, indent=1)[:-2] + ',\n "steps": [')
    print(",\n".join("  " + json.dumps(u) for u in updates))
    print(" ]\n}")


if __name__ == "__main__":
    main(sys.argv[1])
