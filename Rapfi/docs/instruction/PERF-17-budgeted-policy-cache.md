# PERF-17 — Fit policy caching under an explicit memory limit

[Task and tests](../todo/PERF-17-budgeted-policy-cache.md) · [Run order, controls and handoff](momoku-handoff.md)

## Derive the resource plan

1. Inspect [MAX_MEMORY and RULE](../../command/gomocup.cpp), [searcher configuration](../../config.cpp), [AB admission](../../search/ab/search.cpp), [cache allocation](../../search/movepick.cpp), [TT allocation](../../search/hashtable.cpp) and [tests](../../tests/policy_cache_tests.cpp). Trace reset, reload, `HASH_SIZE`, `THREAD_NUM`, switching searchers, `BENCH` and worker start/finish. Separate requested process budget from effective TT size. `memoryLimited` alone conveys no byte count.
2. Capture actual allocation sizes, peak process RSS, worker count, resident weights, loading scratch and TT rounding for 1, 3 and 8 workers, including 128 MiB with Standard and dual-network Renju. Test very small limits without allocating extreme test values. Momoku's estimated 42 MiB reserve is specific to its own layout. Rapfi's configured reserve may be zero. State which costs it covers and avoid double subtraction.
3. Design a pure checked planner in one unit, preferably bytes. Account for non-TT memory, measured safety headroom, TT minimum and rounding, and all workers together. Bound slots by `MainPolicyCache::Capacity` and `sizeof(Entry)`. Round each share down to a power of two and recheck the total. Test zero slots before subtracting one. Keep `MAX_MEMORY 0` semantics and distinguish a later KiB `HASH_SIZE`. Document infeasible budgets and retain a safe uncached fallback.

## Integrate and isolate effects

4. Recompute only while idle from the original request. Never shrink an already reduced TT again on repeated settings, resize during search, or discard warm TT every turn. Check worker-count, rule and config changes and allocation failure. Preserve existing exclusions, unbounded controls, raw-score identity, worker ownership and cache cleanup. Keep MCTS and TT entry layout untouched. Add no shared mutation on the search path.
5. Run three arms with the same rule, board, models, threads and binaries where possible. A uses the baseline TT without cache. B uses the reduced TT without cache. C uses B's TT plus cache. Verify actual byte counts and hits using diagnostic counters. Compare B/C for exact single-thread fixed-work identity and isolated cost. Compare A/C for strength under the same total budget. A/B measures the TT loss. Document any arm exceeding the process limit and exclude it from compliance claims.
6. Re-run PERF-13 collision, candidate-mask and changing-history cases with both full and compact masks. Report peak RSS during cold load and steady search separately. Keep the experiment off for unsupported budgets and if the [shared acceptance checks](momoku-handoff.md#decide-whether-to-keep-a-change) fail.
