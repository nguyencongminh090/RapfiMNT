# TEST-03 — Execution guide

[Task and result](../todo/TEST-03-momoku-match.md) · [TEST-02 runner](TEST-02-paired-sprt.md)

```sh
PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI
cmake --build build/x64-clang-AVX512VNNI-tests --target rapfi_tests
scripts/momoku_match.sh build/<new-dir>            # 50 pairs, 1000 ms, about 75 minutes
python3 scripts/momoku_report.py nps build/<new-dir> 1 8
```

- The Momoku checkout is `../../momoku` ([reuse note](../notes/2026-12-26-momoku-reuse.md)). The build
  goes into the work directory, so the checkout stays clean.
- The runner hashes only the wrapper script. `binaries.sha256` holds the real engine hashes.
- Momoku speaks Piskvork and uses its classical evaluation when no weight file is loaded.
- Freestyle, Renju and game clocks: see the [TEST-04 commands](TEST-04-game-clock-matches.md#momoku-commands).
- Idle machine for both the match and the speed run.
