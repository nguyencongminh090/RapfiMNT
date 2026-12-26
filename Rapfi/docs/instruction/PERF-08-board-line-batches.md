# PERF-08 — Board line updates

- Keep the padded bitkeys and the rule-specific Pattern2x and PCODE tables
  as the source of truth. The placed cell and occupied neighbours stay frozen.
- Visit offsets in increasing distance index, with directions 0 through 3 at
  each index. Even an unchanged tactical neighbour refreshes lastPattern4.
- A gather for a byte or word must stay inside the array for its entire
  four-byte access. Mask off padding lanes and check extreme board sizes.
- Keep the current scalar path available. Check all move modes via the
  board tests and all ten deterministic engine cases before comparing speed.
- Check the generated code for `EVALUATOR_ONLY` separately. The AB training
  runs leave it cold, so calls can survive here even when `NORMAL` inlines
  the same helpers.

[Implementation and measurements](../todo/PERF-08-board-line-batches.md)
