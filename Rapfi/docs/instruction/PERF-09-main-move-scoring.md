# PERF-09 — Main move scoring

- Compare with SEARCH-20 on the same search tree. Keep both history rows and the
  SEARCH-19 futility guard. Never round the two continuation terms separately.
- Use the candidate snapshot for both policy flags and output. Policy rows have
  stride `board.size()`, continuation rows use `MAX_BOARD_SIZE` and packed
  positions use `FULL_BOARD_SIZE`. Only read policy lanes requested from the evaluator.
- Clamp the classical source before adding ordering bonuses. Apply the final
  saturation after adding history and the counter move.
- Only ordinary MAIN lists arrive in strictly increasing position order. Keep
  this order until calling the original sort. Count filtered entries as consumed.
  Short lists have an unsorted negative tail, and lists over 323 moves have a
  partial-sort tail. Check the whole emitted sequence with the frozen reference.

[Tests and measurements](../todo/PERF-09-main-move-scoring.md)
