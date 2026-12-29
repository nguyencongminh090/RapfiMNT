# TEST-05 · Fixed-work replay against Momoku · 2026-12-30

[Task](../todo/TEST-05-momoku-replay.md) · [Input digests](2026-12-30-test05-inputs.sha256) · [Raw searches](2026-12-30-test05-searches.jsonl) · [Historical examples](2026-12-30-test05-controls.jsonl)

**Rapfi changed its move on 12 of 31 boards (38.7%)** when the cap rose from 200k to 1M nodes. All 114 paired repetitions agreed, covering 62 root searches and 52 child searches, each run twice for 228 processes. These are selected disagreements from two historical matches. They cannot estimate how frequently Rapfi changes its mind in general play.

| Logged Rapfi result | Boards | Switches | 200k matches A / C / neither | 1M matches A / C / neither |
|---|---:|---:|---:|---:|
| Changed | 12 | 4 | 3 / 6 / 3 | 3 / 9 / 0 |
| Unchanged | 19 | 8 | 10 / 7 / 2 | 7 / 9 / 3 |
| All | 31 | 12 | 13 / 13 / 5 | 10 / 18 / 3 |

None of the 50 initial divergences had an immediate win or opposing winning cell. The two logged alternatives reversed score order between 1M and 6M on five boards (0182 White, 0633 White, 0993 Black, 0286 Black and 0818 White). On 0182 Black a distinct third choice led at 1M and fell behind A at 6M. All 12 switched positions remain unresolved as to best play. There was no reported mate or explicit score bound. No result establishes a blunder, a late-move reduction defect or an Elo advantage. Keep these openings out of confirmation games.

- **0482 White** had the largest 6M separation. After nine stones, A's (9,9) scored +3 and C's (8,10) scored −177. Both child budgets favored A. This is a useful board for inspecting the two lines.
- **0730 White** switched from (6,4) to C's (4,5). The two logged moves scored −12 and −1 at 6M. The small gap offers little explanation for the logged loss and win.
- **0768 White, 0878 Black, 0887 White and 0701 White** lost in both matches. Both root budgets repeated C on the first three and A on the fourth. No new choice appeared at 1M.

The final reply differed from the last completed PV's first move in 5 of 62 root searches and 4 of 52 child searches. The 31 lower-budget roots reported 200K. At the higher cap 29 reported 1000K and two reported 1001K.

## Historical checks

All results are from Rapfi's perspective. Each row below uses the entire scored prefix of a completed paired match. The referee checks every opening and game, both colors, replies, elapsed times, balances where available, plan digest and saved report. Late games enter the audit only. A missing report, invalid pair or mismatched checker stops extraction.

| Match | W/D/L | Engine | Replies | Over 1 s | Unique blocks | Block µs / all µs | Time share | Small / large misses |
|---|---|---|---:|---:|---:|---:|---:|---:|
| Standard momoku100 | 20/55/25 | Rapfi | 7,672 | 76 | 729 | 549652781 / 6718587584 | 8.1811% | 1 / 0 |
| | | Momoku | 7,676 | 0 | 854 | 682246648 / 6803578567 | 10.0278% | 1 / 0 |
| Freestyle e2-space21 | 33/58/49 | Rapfi | 9,063 | 102 | 799 | 121556254 / 1666369558 | 7.2947% | 0 / 0 |
| | | Momoku | 9,073 | 275 | 987 | 903354 / 1973607911 | 0.0458% | 1 / 0 |

Both controls reproduce the historical counts and rounded percentages. A unique block requires zero wins for the mover and exactly one distinct winning cell for the opponent. All counted blocks were actually played. Standard requires a line of exactly five in at least one direction. Freestyle permits longer lines. Renju is unsupported. Missing node telemetry stays null. These wall times include setup on first turns.

Small covers each stone's radius-two square plus eight line endpoints at distance three. Large uses radius three and distance four. Occupied cells are removed. The only Standard Rapfi miss in the small mask was White (5,5), pair 50, opening 0971 after 23 stones, a draw. The large mask covered it. Played root coverage cannot establish what the engine considered inside the tree.

For a deterministic tactical check, take the first shortest Rapfi block in file order per control. In Standard 0964, White blocked at (10,1) after nine stones. In Freestyle 0014, White blocked at (10,7) after nine stones. Config A repeated both blocks at 200k and 1M. On 0971 it chose (7,8) then (6,6), different from the historical (5,5). These replays use the later A binary. A miss by the small mask in a logged game does not imply that the later engine needed to widen its search.

## Fixed-work protocol

Use the [clock60 histories](2026-12-30-search30-divergences.jsonl) selected before evaluation. Match all 25 opening IDs and both Rapfi colors, check the full book prefix and stop at the first differing move. Absolute pre-move ply determines the mover even for odd books. Of 50 boards, 31 have Rapfi to move, including 19 with unchanged outcomes. The 19 Momoku rows check attribution only. Opening 0818 with Rapfi Black diverged at ply 15 on Momoku's (9,9) versus (9,10).

Run A's PGO binary and config, Standard 15×15, Mix9SVQ, one thread, 128 MiB MAX_MEMORY including worker allocations, no pondering or time limit, fresh process and TT per search. The private config uses brief messages and unflipped coordinates. All moves are zero-based (x,y). The opening clock is inactive. Four independent jobs ran concurrently. No throughput measurements were taken. The host was an i7-1165G7 with Python 3.14.4. Source baseline was 1d9f311aef40c392970e9eedb3deffa07042919c with local edits. The frozen binary and model digests identify the actual evaluator.

Compare the final legal reply at 200,000 and 1,000,000 nodes. Where it changes, evaluate both logged moves and any distinct 1M choice at 1M each. Treat finite estimates as unresolved and repeat at 6M per child. Each search runs twice. Store one copy after exact agreement on replies, scores, PVs, depths and reported node fields. Child scores are negated into the original mover's perspective. Mate distances stay relative to the searched board. Bounds absent from the protocol are unknown.

The last completed INFO iteration and final reply can differ at the cap. The initial prototype rejected this case. The replay now stores both. `completed.nodes` is the exact TOTALNODES at the last PV DONE, with the depth, score and numeric PV from that iteration. The outer fields hold the actual reply, brief score, letter-coordinate PV (A1 means 0,0) and final node text, truncated to thousands when suffixed K. No exact final count is inferred from the cap.

## All 31 Rapfi decisions

The two letters are the results in A and C. Ply counts stones before the choice. The final column gives child scores at 1M → 6M in order A, C, then the distinct 1M root choice if present. A dash marks a stable root with no child comparison.

| ID and color | Ply | Results | A | C | 200k | 1M | Child scores |
|---|---:|---|---|---|---|---|---|
| 0207 White | 7 | DD | 5,6 | 5,8 | 5,6 | 5,6 | — |
| 0412 White | 9 | WW | 6,8 | 8,9 | 12,11 | 8,9 | 21 → 28 / 54 → 60 |
| 0482 White | 9 | DL | 9,9 | 8,10 | 8,11 | 9,9 | 1 → 3 / -152 → -177 |
| 0730 White | 3 | LW | 4,4 | 4,5 | 6,4 | 4,5 | -6 → -12 / 10 → -1 |
| 0964 White | 25 | DD | 4,8 | 6,3 | 6,3 | 6,3 | — |
| 0182 Black | 12 | DD | 5,10 | 10,12 | 5,10 | 4,10 | -20 → -1 / -29 → -21 / 7 → -5 |
| 0182 White | 11 | DD | 11,12 | 10,11 | 10,11 | 11,12 | 6 → 19 / 25 → -4 |
| 0768 White | 13 | LL | 4,8 | 6,6 | 6,6 | 6,6 | — |
| 0982 Black | 18 | DD | 10,8 | 7,8 | 10,8 | 7,8 | -19 → -29 / -10 → -5 |
| 0982 White | 9 | WD | 12,10 | 9,9 | 9,9 | 9,9 | — |
| 0878 Black | 24 | LL | 11,7 | 10,6 | 10,6 | 10,6 | — |
| 0488 Black | 18 | LD | 9,8 | 8,8 | 4,13 | 8,8 | -17 → -17 / 24 → -9 |
| 0633 White | 9 | DD | 5,6 | 6,6 | 5,6 | 6,6 | -24 → 0 / 3 → -23 |
| 0633 Black | 6 | DD | 5,6 | 6,5 | 5,6 | 5,7 | 34 → -5 / -11 → -39 / 6 → -7 |
| 0993 Black | 10 | DD | 8,7 | 8,9 | 8,7 | 8,9 | 4 → -7 / 1 → -4 |
| 0896 White | 9 | LD | 7,6 | 7,4 | 7,4 | 7,4 | — |
| 0896 Black | 14 | WD | 6,3 | 8,5 | 8,5 | 8,5 | — |
| 0887 Black | 10 | LD | 9,6 | 9,3 | 9,6 | 9,6 | — |
| 0887 White | 23 | LL | 12,7 | 12,5 | 12,5 | 12,5 | — |
| 0271 White | 9 | DL | 4,4 | 6,3 | 6,3 | 6,3 | — |
| 0527 Black | 18 | DD | 5,6 | 8,6 | 5,6 | 5,6 | — |
| 0527 White | 13 | DL | 7,3 | 4,6 | 7,3 | 7,3 | — |
| 0701 White | 13 | LL | 7,9 | 6,9 | 7,9 | 7,9 | — |
| 0701 Black | 34 | DD | 5,8 | 8,11 | 5,8 | 5,8 | — |
| 0286 Black | 8 | DL | 11,6 | 11,5 | 11,6 | 11,5 | -37 → -49 / -46 → 5 |
| 0286 White | 11 | DD | 9,6 | 8,5 | 12,7 | 12,7 | — |
| 0518 White | 11 | DD | 6,5 | 3,4 | 6,5 | 6,5 | — |
| 0518 Black | 8 | LD | 7,4 | 5,4 | 5,4 | 5,4 | — |
| 0818 White | 11 | DD | 9,6 | 10,5 | 10,5 | 9,6 | 4 → 18 / 9 → -15 |
| 0297 Black | 22 | LD | 6,7 | 6,11 | 6,11 | 6,11 | — |
| 0297 White | 29 | DD | 6,12 | 8,11 | 8,11 | 8,11 | — |

## Match audit and verification

The frozen checker for A had been replaced in the shared test build. The CLI correctly rejected that binary for A. Reversing just SEARCH-30 in a private source copy reproduced the original checker byte for byte. Its SHA-256 is `6df800c2020022a9daaca04f2741ba9159f99c33d8d973dfe224a02f3f82bca7`. Both matches then passed their own `paired_match.replay_match` audits. A scored 10/28/12 and C 5/36/9 with no exclusions. The normalized JSONL from the two validated logs matched all 50 archived positions byte for byte. The fixed-work run used the standalone positions while the checker was being rebuilt.

Rapfi spent 702,369 of 2,607,151,777 µs on 376 unique blocks in A and 838,085 of 2,798,569,370 µs on 384 in C. All were played. In each match one Rapfi reply fell outside the small mask. A played (11,10) on 0633 as Black after 56 stones. C played (6,4) on 0993 as Black after 54 stones. Both were inside the large mask. The earlier Freestyle time share cannot be transferred directly to these matches.

The Python suite started with a missing-module failure. All 41 tests passed after implementation. Ruff passed. CTest passed 11/11 including 879/879 C++ cases with the existing test executables copied into a newly configured test directory. The assertion sentinel exited 134 as expected. Production code, adjudication, binaries and configs were unchanged. No new engine benchmark or strength match was needed for this Python-only diagnostic.

## Reproduction

Run from Rapfi with the local frozen inputs. Each output directory must be new and outside the input match. A summary is written only on success.

```sh
out=$(mktemp -d)
sha256sum -c docs/notes/2026-12-30-test05-inputs.sha256
PYTHONPATH=scripts python3 tests/test_momoku_replay.py
python3 scripts/momoku_replay.py --match build/momoku100/match \
  --checker build/search26-20261229/historical-checker --output "$out/hist"
python3 scripts/momoku_replay.py --match build/gap01/e2-space21 \
  --checker build/test04/bin/rapfi_tests --output "$out/gap"
python3 scripts/momoku_replay.py --match build/momoku50-1229/match \
  --checker build/test05/checker-A --output "$out/A"
python3 scripts/momoku_replay.py --match build/momoku50-search30/match \
  --checker build/x64-clang-AVX512VNNI-tests/rapfi_tests --output "$out/C"
python3 scripts/momoku_replay.py --match build/momoku50-1229/match \
  --checker build/test05/checker-A --compare build/momoku50-search30/match \
  --compare-checker build/x64-clang-AVX512VNNI-tests/rapfi_tests --output "$out/AC"
python3 scripts/momoku_replay.py --archive docs/notes/2026-12-30-search30-divergences.jsonl \
  --engine build/momoku50-1229/rapfi --config build/yixin-net/config.toml \
  --workers 4 --output "$out/pilot"
cmp "$out/AC/positions.jsonl" "$out/pilot/positions.jsonl"
cmp "$out/pilot/searches.jsonl" docs/notes/2026-12-30-test05-searches.jsonl
```

For a single board, filter the input JSONL by opening and Rapfi color before passing it to `--archive`. That mode verifies board legality and parity independently. It cannot validate the original match, timing or later decisions.

Replay the short block examples and mask miss from their stored histories with the same search helper.

```sh
PYTHONPATH=scripts python3 - <<'PY'
import json
from pathlib import Path
from momoku_replay import replay_position
for row in map(json.loads, Path("docs/notes/2026-12-30-test05-controls.jsonl").read_text().splitlines()):
    for root in row["roots"]:
        for _ in range(2):
            assert replay_position(Path("build/momoku50-1229/rapfi"),
                                   Path("build/yixin-net/config.toml"), row["rule"],
                                   row["history"], root["budget"]) == root
PY
```

### Local checker recovery

These line numbers apply only to the 2026-12-30 source snapshot. Use the pre-SEARCH-30 checker if available. Otherwise run in the private copy below with Clang 21.1.8 and the same absolute source path as the match. The plan digest check remains mandatory. A different build path can change embedded assertion strings.

```sh
src=$PWD
work=$(mktemp -d)
tar --exclude=build --exclude=__pycache__ -cf - . | tar -xf - -C "$work"
(
  cd "$work" || exit 1
  sed -i '1404,1463d;2176,2178d' tests/game_clock_tests.cpp
  sed -i '527d' config.cpp
  sed -i '135d' search/searchconfig.h
  sed -i '546,550d' search/ab/search.cpp
  sed -i '66,68d' search/timecontrol.h
  sed -i '110,117d' search/timecontrol.cpp
  cmake --preset x64-clang-AVX512VNNI -B build/test -DBUILD_TESTS=ON \
    -DENABLE_LTO=OFF -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$PWD=$src"
  cmake --build build/test --target rapfi_tests -j2
  sha256sum build/test/rapfi_tests
)
```

Use `"$work/build/test/rapfi_tests"` for A if its digest matches. The local copy is under the ignored build directory. The source tree and original match directories are never patched by the replay tool.
