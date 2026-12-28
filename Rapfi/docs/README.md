# docs/

Tracking and design documentation for the Rapfi engine core. [`../CLAUDE.md`](../CLAUDE.md) holds
the hard rules; this folder holds the detail.

| Path | Contents |
|---|---|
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
| `notes/` | Measurement and event notes: `notes.md` (NPS investigation), `2026-12-14-upstream-test-sync.md` (upstream `test` sync, PGO training fix), `2026-12-17-perf05-perf06-results.md` (PERF-05 & PERF-06 PGO benchmarks and harness lessons), [TEST-04 game-clock matches](notes/2026-12-28-test04-game-clock-results.md). |

`<CODE>` is a short task code (e.g. `EVAL-01`, `VCN-02`); `<slug>` is a short kebab-case name.
`../features/<slug>/` holds pre-implementation discussion for new rule features.

## Current items

See [`../TODO.md`](../TODO.md) (paired with [`../instruction.md`](../instruction.md)) for the authoritative active and completed task list.
