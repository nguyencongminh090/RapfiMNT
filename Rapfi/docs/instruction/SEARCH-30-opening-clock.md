# SEARCH-30 · Opening time pilot

[Decision and tests](../todo/SEARCH-30-opening-clock.md) · [Clock analysis](../notes/2026-12-30-momoku-clock60-switches.md#where-the-search-time-went)

Start with config A from the 60 s comparison. In a private copy, add
`opening_clock = true` under `[search.timectl]`. The experiment uses the
normal game clock eligibility checks and additionally requires one worker,
Standard 15×15, zero increment and a fresh balance matching the engine clock.
Send the timeouts before TIME_LEFT. The one-pass forced block keeps its budget.

At ply p below 40, with at least half the initial time left, the soft target
is multiplied by 1 + 0.30 × (40 − p) / 40 and truncated to milliseconds.
The old maximum still applies. The 30% starting value roughly covers the
extra 6.71 s over the first ten replies relative to the 23.94 s A typically
spent. The cutoff and taper are trial parameters. The iteration stop can
finish on the same depth even when the target changes.

## Reproduce the diagnostic

From Rapfi, use a VNNI PGO engine and an unchanged local config A directory.
The script copies the config to a temporary file, sets normal output and
unflipped coordinates, then alternates arm order across eight recorded book
positions. Each search starts cold with a full minute and 128 MiB.

```sh
PYTHONPATH=scripts python3 tests/search30_openings.py \
    build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi build/yixin-net
```

Check the soft and hard targets, completed depths, node counts, elapsed
times and moves. Use the same binary in both arms. For a strength decision
run a separate direct color-paired match at 60+0 on held-out openings.
Freeze the pair cap and statistical test before play. Keep the three switches
from B disabled and track late balances and forfeits. Confirm a positive
result independently before changing the default.
