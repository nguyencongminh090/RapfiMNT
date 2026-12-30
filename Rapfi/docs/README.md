# docs/

Tracking and design documentation for the Rapfi engine core. [`../CLAUDE.md`](../CLAUDE.md) holds
the hard rules; this folder holds the detail.

| Path | Contents |
|---|---|
| [SEARCH-27 archive](instruction/SEARCH-27-policy-lmr.md) | Run the G5 regression or reproduce the policy reduction trials. |
| `process/change-process.md` | Risk classes A/B/C, derived-state audit, definition of done. |
| `process/measurement.md` | Which check covers which code, benchmark and self-play rules, engine and harness traps. |
| `process/unit-tests.md` | Unit test conventions (AAA, naming, partitions, isolation, FIRST). |
| `process/tracking-files.md` | How `TODO.md`, `instruction.md`, todo/instruction/design/rules, fix-log and audit fit together. |
| `todo/<CODE>-<slug>.md` | Task detail, indexed by [`../TODO.md`](../TODO.md). |
| `instruction/<CODE>-<slug>.md` | Execution guidance, indexed by [`../instruction.md`](../instruction.md). |
| `design/<CODE>-<slug>.md` | Class-A design docs. |
| `rules/<CODE>-<slug>.md` | Rule / command-surface specs with worked examples. |
| `fix-log.md` | Append-only log of first fixes and causes that proved wrong. |
| `audit/<date>-<slug>.md` | Non-bug decisions (create on first use). |
| `notes/` | Measurement and event notes on [NPS](notes/notes.md), [upstream sync and PGO training](notes/2026-12-14-upstream-test-sync.md), [PERF-05/06](notes/2026-12-17-perf05-perf06-results.md), [PERF-09 cycles per node](notes/2026-12-26-perf09-node-cost.md), [PERF-10 search cost](notes/2026-12-27-perf10-ab-node-cost.md), [PERF-11 mix9svq](notes/2026-12-27-perf11-mix9svq-node-cost.md), [PERF-14 branch misses](notes/2026-12-28-perf14-branch-misses.md) and the [isolated loop test](notes/2026-12-28-perf14-local.md), [PERF-15 shared VQ rows](notes/2026-12-28-perf15-shared-vq-rows.md), [PERF-18 Mix9SVQ profile](notes/2026-12-29-perf18-mix9svq-profile.md), [Momoku reuse](notes/2026-12-26-momoku-reuse.md), the [Momoku and upstream `test` review](notes/2026-12-28-momoku-upstream-review.md), [SEARCH-22 five-ply wins](notes/2026-12-28-search22-five-ply-wins.md), [TEST-04 game-clock matches](notes/2026-12-28-test04-game-clock-results.md), the [SEARCH-28 multi-threaded clock](notes/2026-12-29-search28-multithread-clock.md) and the [60 s matches against Momoku](notes/2026-12-30-momoku-clock60-switches.md). |

`<CODE>` is a short task code (e.g. `EVAL-01`, `VCN-02`); `<slug>` is a short kebab-case name.
`../features/<slug>/` holds pre-implementation discussion for new rule features.

## Current items

See [`../TODO.md`](../TODO.md) (paired with [`../instruction.md`](../instruction.md)) for the authoritative active and completed task list.
