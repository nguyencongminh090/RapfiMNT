# TT-01 — Execution guide

[Task](../todo/TT-01-empty-entry.md) · [Measurement guide](../process/measurement.md) · [Momoku checkout and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Reproduce before editing

Use one engine process with `coord_conversion_mode = "none"`, the built-in
evaluator or a private copy of the network config. This is 15×15 Freestyle
`h7g5j7k5l9d6`. The key at review time was `0xe80a046600000000`.

```text
START 15
INFO RULE 0
INFO THREAD_NUM 1
YXBOARD
7,6,1
6,4,2
9,6,1
10,4,2
11,8,1
3,5,2
DONE
YXHASHCLEAR
TRACEBOARD
TRACESEARCH
END
```

Check the first lookup after clearing. The old trace showed depth `-20`,
evaluation `0` and `Pass`. The fresh evaluations observed were `+164`
classical and `+595` with the review network. Assert a miss independently
of those scores. Also test synthetic keys so a Zobrist change cannot
silently remove coverage.

## Port the occupancy check

Map [`TTEntrySnapshot::occupied`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L91-L96)
to Rapfi’s existing depth byte. Carry over the same-key condition from
[`TTEntry::save`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L172-L194) and
[`TranspositionTable::probe`](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/src/tt.cpp#L282-L305).
Adapt the [cold probe test](https://github.com/mglyn/momoku/blob/ec762459468a8b76e6039a806317c781e4e791c3/tests/search_tests.cpp#L663-L680)
to Rapfi’s output parameters. Momoku refreshes the move on some rejected
shallow writes. Preserve Rapfi’s current early return for that case.
Defer the atomic storage work to TT-02.

## Apply the occupancy check

1. In [hashtable.cpp](../../search/hashtable.cpp), check `depth8 != 0` on
   the entry being compared. Stored depth is offset from `DEPTH_LOWER_BOUND`.
   Negative search depths, including `DEPTH_NONE` and QVCF, can be occupied.
2. In `probe`, skip empty slots before refreshing generation or returning
   fields. Keep looking for a later occupied match. Correct the contract
   in [hashtable.h](../../search/hashtable.h).
3. In `store`, apply the same predicate in the bucket scan, the depth
   protection check and the old-move fallback. An empty slot remains a
   replacement candidate. Packed move zero decodes to `Pos::PASS`.
4. Check generation changes with a controlled table and a nonzero generation.
   Leave caller guards in [history](../../search/ab/history.cpp) and
   [move picking](../../search/movepick.cpp) intact.

Keep this patch separate from [TT-02](../todo/TT-02-atomic-entries.md)
and from the three source snapshots used in [PERF-10](../todo/PERF-10-ab-node-cost.md).
Run `scripts/engine_bench.py verify <base-bin> <new-bin>` and the VCN checks.
