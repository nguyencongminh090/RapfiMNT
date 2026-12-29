# PERF-17 — Fit policy caching under an explicit memory limit

**Status:** in progress · 2026-12-29 · P2

**Class:** B

**Implementation** · Codex XHigh

**Review** · Claude Opus Max

[Execution guide](../instruction/PERF-17-budgeted-policy-cache.md) · [Assignment and shared checks](../instruction/momoku-handoff.md)

## Decision and scope

[PERF-13](PERF-13-policy-score-cache.md) reduced cycles on an uncapped workload. The paired runner sends MAX_MEMORY and disables this cache. Test whether an explicit budget can accommodate it at the expense of some TT space. Preserve the current behavior by default. An allocation estimate alone cannot establish a process memory ceiling.

## Decision before implementation

Try an explicit `[search] budgeted_policy_cache = true` with the Mix9SVQ
configuration. Keep the default and the uncapped PERF-13 path. Preserve the
original byte request across turns, use a later HASH_SIZE as a KiB ceiling
until the next MAX_MEMORY, and size the TT on the idle controller. Use the
larger of the configured non-TT reserve and the measured allowance. Target
15×15, one NUMA node, the shipped models and at most eight workers. A smaller
TT may offset the policy savings. Check uncached A against reduced-TT B,
B against cached C for exact results, hits and cycles, and A against C for
RSS and paired strength. No long match in this assignment.

## Tests to write before implementation

Proposed helper names can change. Update this list before adding or renaming functions.

| Function | Named cases |
|---|---|
| `planAbMemory` | `planAbMemory_tinyBudget_cacheOff`, `planAbMemory_zeroProtocolValue_usesDocumentedBudget`, `planAbMemory_largeInputs_noOverflow`, `planAbMemory_nonPowerWorkers_bounded`, `planAbMemory_dualRenju_reservesBoth` |
| `setSearcherMemoryLimit` | `setSearcherMemoryLimit_repeatedOptions_idempotent`, `setSearcherMemoryLimit_ruleSwitch_replansFromOriginal`, `setSearcherMemoryLimit_hashSizeAfterCap_obeysContract` |
| `cacheEnabled` | `cacheEnabled_optOut_legacy`, `cacheEnabled_insufficientBudget_false`, `cacheEnabled_eligibleCappedMix_true`, `cacheEnabled_mctsPonderDbTraining_false` |
| `allocate` | `allocate_zeroSlots_uncached`, `allocate_threeWorkers_bounded`, `allocate_allocationFailure_safeFallback` |
| `lookup` | `lookup_changedMask_miss`, `lookup_sameRawDifferentHistory_rescored` |
| `store` | `store_over256_skipped`, `store_shortTail_noStaleRead` |
| `benchmark` | `benchmark_afterMaxMemory_usesSameBudget`, `benchmark_noLimit_preservesExistingCache` |

Additional checks listed before coding. Use the existing policy cache driver
and the real protocol via its `--cache-bench` entry point.

| Function | Named cases |
|---|---|
| `planAbMemory`, `workerSlots` | `planAbMemory_roundingAndReserve_chargedOnce`, `planAbMemory_lastByte_boundsCache`, `workerSlots_extremes_safe`, `planAbMemory_unsupportedShape_uncached` |
| `getOption`, `setSearcherMemoryLimit`, `setupSearcher` | `getOption_workerChange_replansFromCap`, `getOption_searcherSwitch_restoresBudget`, `getOption_hashOnly_keepsUncappedControl` |
| `readSearch`, both `loadConfig` paths, `reloadConfig`, `think` | `loadConfig_optIn_requiresMix`, `loadConfig_cappedReload_keepsWarmEntry`, `reloadConfig_capped_replansWithoutDefaultResize`, `think_autoReload_keepsBudget` |
| `start`, `ABSearcher::search`, `cacheEnabled` | `start_boardResize_replans`, `search_cappedWorkers_obeyPlanAndRelease`, `search_cappedMix_hitsMatchUncached` |
| `benchmark` | Both protocol cases above, including state restoration and one worker per rule |
| `lookup`, `store`, MAIN ranking | Repeat PERF-13 collision, mask and history cases with compact and full tables |
| `wait_for_ack` (protocol runner) | `wait_for_ack_plain_acceptsBoth`, `wait_for_ack_nulTerminated_acceptsBoth`, `wait_for_ack_invalid_rejects` |

## Acceptance

For the same TT size require identical search results and measurable cache hits. Under equal total memory require measured peak RSS within the declared supported budget, repeatable lower cycles per node and paired non-regression with the smaller TT. State the minimum feasible budget. No claim for limits the base engine cannot meet.

## Review handoff · 2026-12-29

[Measurements and raw data](../notes/2026-12-28-perf17-budgeted-policy-cache.md#results-on-2026-12-29)
cover the opt-in planner, one-slot boundaries, 128 MiB trials and six
Standard rounds. All equal-TT single-worker checks matched. C saved 1.55%
cycles per node versus B and 2.74% versus A on the screened position.
Keep the default off. The independent A/C paired non-regression trial
remains open under the [review procedure](../instruction/momoku-handoff.md#run-a-paired-comparison).
No long match was run in this assignment.
