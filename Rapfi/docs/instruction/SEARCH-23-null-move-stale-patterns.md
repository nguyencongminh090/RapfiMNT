# SEARCH-23 — Execution guide

[Task](../todo/SEARCH-23-null-move-stale-patterns.md) · [Evidence](../notes/2026-12-28-momoku-upstream-review.md) · [Measurement guide](../process/measurement.md)

## Direct code reuse

You may copy implementation code and tests directly from upstream Rapfi `test` or Momoku.
List each imported helper and its dedicated test in the task before coding.

Upstream [`3a8737c`](https://github.com/dotb1ue/rapfi/commit/3a8737c8169b105feb3304ee19eafe3d7d39f6bd) clears
both `moveP4` fields beside `Pos::PASS` in `Rapfi/search/ab/search.cpp`. This assignment can
be copied directly. Preserve the local VCN exclusion. Keep singular-search restoration out
of the comparison and measure the optional PERF-05 cleanup separately.

Follow the [reuse guide](../notes/2026-12-26-momoku-reuse.md#how-to-port-a-slice).
Preserve copyright, licence and warranty notices. Mark modifications and their date.
Keep Momoku imports GPL-3.0-only and retain Rapfi's GPL-3.0-or-later notices.

## Approach

1. Use a deterministic single-thread search fixture or a test-only observer at step 9 of
   [`search`](../../search/ab/search.cpp). Seed the reused frame with distinct nonzero values.
   Assert that a null move actually runs. Observe the two- and four-ply lookbacks, not only the
   immediate child. Inspect both colours before a later sibling can overwrite the evidence.
2. Clear both `ss->moveP4` entries to `NONE` beside `ss->currentMove = Pos::PASS`. Leave the
   singular search and VCN pass alone. Compare the corrected tree against the local parent.
3. For diagnostic counts use the probe counters with only the step 9 correction active. In the
   supplied patch, `useNew` also changes the win check and Freestyle generator. The QVCF history
   condition only matters when `!vcfOnly && depth < DEPTH_QVCF_FULL`. Count that gate explicitly.
4. Separately test removal of the `if (!oppo4)` reset and comment at `canEarlyBreakMoveCountPruning`.
   Look for reads after early returns and on shared stack frames before removing it. Require
   identity against step 2, including the targeted fixture.

## Boundaries

- The exclusion search reuses `ss` and can overwrite the selected move's patterns. Its restoration
  is a separate change. The recorded F15 estimate −4.23 [−8.96, 0.49] is inconclusive.
- Keep `!vcnEnabled`. The VCN pass through the ordinary move loop already writes `NONE`.
- Recheck `trustsFutility`, continuous-attack LMR, the repeated-four extension and the QVCF picker.
  Measure actual results separately from the diagnostic counterfactual.

## Repeat the early-break check

Keep separate copies of the engine after step 9 and after removing the reset.
Run both without a neighboring `config.toml`, from `Rapfi/` with the built-in
evaluator. The [fixture](../../tests/null_move.sh) uses `INFO SHOW_DETAIL 2`
to read exact `TOTALNODES` and the full `BESTLINE` at depth 15. The brief
summary rounds the node count.

```sh
d=build/search23
bash tests/null_move.sh "$d/fix/pbrain-rapfi" "$d/cleanup/pbrain-rapfi"
```

For the independent check of the changed AB signatures, keep the parent writes
unchanged in a temporary build. Substitute the probe's `effP4(ss - n, self)` for
`(ss - n)->moveP4[self]` with `n` of 2 or 4 at all four consumers. Compare the
result with the step 9 build. Keep these substitutions out of the engine.
