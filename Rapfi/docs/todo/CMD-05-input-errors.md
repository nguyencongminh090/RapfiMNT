# CMD-05 — Survive malformed and unknown input

**Status:** done 2026-12-28. 588/588 tests, `ctest` 6/6 in both builds, 38/38 malformed inputs, 10/10 search checks identical

**Class:** C (protocol)

**Suggested Codex effort** · Medium

[Execution guide](../instruction/CMD-05-input-errors.md) · [Review note](../notes/2026-12-28-momoku-upstream-review.md)

## Problem

Two faults in [gomocup.cpp](../../command/gomocup.cpp), both reproduced on the PGO release:

1. **Endless error loop.** A failed number read leaves `std::cin` in the fail state. `runProtocol` checks
   only for end of file, so every later read returns an empty command. The engine prints
   `ERROR Unknown command:` about 870 times a second and ignores everything, `END` and `STOP` included.
   Inputs: `INFO TIMEOUT_TURN abc`, `INFO MAX_DEPTH 3000000000`, `INFO RULE` without a value, `START` without
   a size, `TURN a,b`, `YXNBEST q`. Upstream still uses formatted extraction for several of these commands. Its `17e9e7d` handles `TIME_LEFT` and `TIME_INCREMENT` separately.
2. **Values run as commands.** The last branch of `getOption` reports an unknown key but leaves its value
   in the stream. `INFO FOO BEGIN` starts a game.

## Decision

Parse each single-line command within its own line before changing state. The present
`start` reads across newlines, `nbest` can launch a search after extraction fails, and
`takeBack` can undo a move even on invalid input. A trailing stream reset cannot undo those effects.
Keep one diagnostic per malformed command, consume unknown options including their values and
preserve prior settings on rejection. Support `INFO PONDER` as an alias of `INFO PONDERING`.
Keep valid input, including existing multi-line transactions, compatible.

## Code reuse

You may copy relevant implementation code and tests directly from upstream Rapfi `test`
or Momoku, verbatim or with local adaptations. Keep RapfiMNT's protocol behavior and run the
failing tests first. Follow the [source and attribution guidance](../instruction/CMD-05-input-errors.md#direct-code-reuse).

## Tests to write before implementation

| Function | Test cases |
|---|---|
| `getOption` | `getOption_unknownKeyWithValues_nextCommandRuns`, `getOption_unknownKeyWithCommandAsValue_doesNotRunIt`, `getOption_missingKey_preservesNextLine`, `getOption_missingNumber_preservesNextLine`, `getOption_overflow_keepsOldDepth`, `getOption_numericSuffix_keepsOldValue`, `getOption_malformedMemory_doesNotResize`, `getOption_missingSearchType_doesNotSwitch`, `getOption_invalidRule_preservesBoard`, `getOption_ponderAlias_setsPondering` |
| `getOption` compatibility | `getOption_maxNodeMinusOne_unlimited`, `getOption_maxNodeUint64Max_unlimited`, `getOption_unlimitedTimeLeft_isAccepted`, `getOption_folderWithSpaces_consumesLine`, `getOption_tuningOption_usesOnlyThisLine` |
| `start`, `rectStart`, `takeBack` | `start_missingSize_keepsBoardAndNextLine`, `start_overflow_noRestart`, `rectStart_missingCoordinate_oneDiagnostic`, `takeBack_badCoordinate_noUndo`, `takeBack_wrongSeparator_noUndo` |
| `turn`, `nbest`, `searchVCN` | `turn_truncatedCoordinate_noSearch`, `turn_wrongSeparator_rejected`, `turn_outOfRange_noBoardChange`, `nbest_badCount_noSearch`, `searchVCN_missingLevel_noSearch` |
| Shared readers and other line handlers | `parseLegalCoord_truncatedTurn_rejects`, `parseLegalCoord_boardPrefix_preservesPlayer`, `readPathFromInput_pathOnNextLine_isAccepted`, `loadModel_missingPath_keepsNextCommand`, `balance_invalidTarget_keepsWhitelist`, `tryReadOption_invalidTuningValue_keepsPrevious` |
| `runProtocol` | `runProtocol_badInputThenAboutThenEnd_recoversOnce`, `runProtocol_badLineAtEOF_exits`, `runProtocol_thinking_dropsWholeLine`, `runProtocol_stopDuringSearch_stillStops`, `runProtocol_boardThenAbout_preservesFraming`, `runProtocol_unknownCommandWithArguments_dropsLine`, `runProtocol_noBoard_dropsArguments` |

### New helpers and changed shared readers

Written before the code, 2026-12-28. "Guard" marks a test that must already pass on the old code.

| Function | Change | Tests |
|---|---|---|
| `readCoord` ([dbcommand.cpp](../../command/dbcommand.cpp), new) | Reads `x,y` and checks the comma. Leaves the rest of the stream alone. | through `parseLegalCoord`, `takeBack` and `getBlock` |
| `parseLegalCoord` (shared) | Uses `readCoord`. The range check stays in `inputCoordConvert`. | the listed two, `parseLegalCoord_wrongSeparator_rejects`, `parseLegalCoord_oversizedCoordinate_rejects` (guard), `parseLegalCoord_passAndSpaces_areAccepted` (guard) |
| `skipPosition` (was the private `discardDeletePosition`) | Shared reader that drops a position block up to `DONE`. | through the `noBoard` and `editDatabase` cases |
| `editDatabaseTVD` | Rejects a bad header before it reads the position. | `editDatabaseTVD_missingValue_keepsNextCommand` |
| `editDatabaseText` | Rejects a comment without its closing quote. | `editDatabaseText_unterminatedQuote_isRejected`, `editDatabaseText_guiFraming_readsPosition` (guard) |
| `readInteger` (gomocup.cpp, new) | One integer in a range, then the end of the line. | through `getOption`, `start`, `nbest`, `searchVCN` |
| `TuneMap::tryReadOption` (shared) | Tells "not my key" from "my key, bad value". Checks trailing input before the update. | the listed two, `tryReadOption_fractionalValue_roundsInteger` (guard) |
| `getPosition`, `getBlock`, `analyzeMoves` | Leave the loop on a broken stream. | `getPosition_brokenStream_returns`, `getBlock_brokenStream_returns`, `getBlock_wrongSeparator_rejected`, `analyzeMoves_brokenStream_returns` |
| `loadModel` | Rejects an empty path. | `loadModel_missingPath_keepsNextCommand`, `loadModel_crlfPath_dropsCarriageReturn` |

More cases for the functions in the first table:

- `getOption`: `getOption_crlfNumber_isAccepted` (guard), `getOption_negativeTimeLeft_isAccepted` (guard),
  `getOption_unknownSearchType_keepsSearcher`, `getOption_maxMovesOverflow_keepsOldValue`,
  `getOption_emptyFolder_isQuiet`.
- `takeBack`: `takeBack_validOrPassCoordinate_undoes` (guard).
- `turn`: `turn_crlfCoordinate_searches` (guard), `turn_trailingInput_rejected`.
- `nbest`: `nbest_countOutOfRange_noSearch`, `nbest_validCount_searches` (guard).
- `readPathFromInput`: `readPathFromInput_pathOnNextLine_isAccepted` (guard).
- `runProtocol`: `runProtocol_noBoardMultiLine_dropsBody`, `runProtocol_noBoardEditText_dropsQuotedText`,
  `runProtocol_noBoardEditLabel_dropsHeaderLine`, `runProtocol_stopWithArguments_dropsLine`,
  `runProtocol_extraInputAfterCommand_isDropped`, `runProtocol_unknownCommandInGuiMode_isSilent`,
  `runProtocol_failedStream_recovers`, `runProtocol_brokenStream_exits`.

## Completion criteria

- For reused code and tests, record the source commit, file, symbols, local destination and
  any adaptations in the task results. Preserve the applicable notices and licence terms.
- Drive each failing line with a bounded number of dispatches. Also run a timed subprocess smoke
  test. One diagnostic, no unintended move or state change, one `ABOUT` reply and a clean `END`.
  Verify a missing value followed by a numeric line cannot borrow its argument.
- List any new helper or modified shared reader and its test before coding. Run `rapfi_tests`
  including `tests/gomocup_tests.cpp` with `-UNDEBUG` confirmed. Register new files in
  `TEST_DRIVER_SOURCES`. All ten `scripts/engine_bench.py verify` cases must be identical.

## Results

2026-12-28. Changed: `command/gomocup.cpp`, `command/dbcommand.cpp`, `command/dbcommand.h`,
`tuning/tunemap.h`, `tests/gomocup_tests.cpp`, `tests/testutil.h` (`ScopedCin` restores the state flags).
`tests/analyzeMoves_tests.cpp`, `tests/vcn_tests.cpp` and `tests/mcts_vcn_tests.cpp` pass the stream to the
handlers that now take one. No code was copied from upstream or Momoku. The `PONDER` alias follows
the idea of upstream `faa9c14`.

### Behaviour

- A command owns the rest of its line. `readsPastLine` names the exceptions: the blocks up to `DONE`
  and the path commands that Yixin-Board sends on two lines.
- **No board:** one error, then the input is consumed the way the handler would read it. Before, the
  body ran as commands.
- **Extra input after a command without arguments:** the command runs and the rest is dropped without
  a message. The same holds for `STOP` and `YXSTOP`, after the stop has taken effect.
- **`RULE`:** an unknown id keeps the rule and the board. It used to reset both to Freestyle.
- **`SEARCH_TYPE`:** a missing or unknown name keeps the searcher. `createSearcher` alone would fall
  back to alpha-beta and clear the memory. The two names are repeated in `getOption`.
- `YXEDITTVDDATABASE` with a missing value used to write a record at the wrong position. It now
  writes nothing.
- An empty `INFO FOLDER` is accepted, because the value is ignored anyway.

### Checks

| Check | Result |
|---|---|
| New tests on the old code | 51 of 68 fail: 48 on an assertion, 3 (the broken-stream cases) in an endless loop. The 17 that pass are guards |
| `rapfi_tests`, `-UNDEBUG` confirmed by `--check-asserts-live` | 588/588, with `AB_TUNING=ON` 597/597 |
| `ctest`, both builds | 6/6 |
| Malformed input, engine as a subprocess, 38 cases | new 38/38, old 9/38 |
| Valid commands, old against new, 144 steps with 15 searches | same output and same files, except the random `SWAP2BOARD` opening |
| Command strings in the sources of Yixin-Board, the June4 GUI, c-gomoku-cli and `scripts/`, by reading | none has a form that is now rejected. `Gomocalc` is an empty folder here, not checked |
| `scripts/engine_bench.py verify`, plain Release builds | identical, 10 cases. `13847260 / faff749a`, `3640842 / d0c6a886` |

### Compatibility decision: a path on the next line

Decided by the user on 2026-12-28. The planned test `readPathFromInput_emptyLine_keepsNextCommand` was
dropped, because its scope was too wide: it contradicts a real client.

- Yixin-Board (`main.c` at `e947fa6`, for example lines 3943–3944) sends `yxhashdump` and the path on two
  lines. It does the same for `yxhashload`, `yxsetdatabase`, `yxdbtotxt`, `yxdbtotxtall`, `yxlibtodb`,
  `yxdbtolib`, `yxdbmerge` and `yxdbsplit`. The June4 GUI sends `YXSETDATABASE` with the path on the same line.
- `readPathFromInput` is unchanged and accepts both forms.
  `readPathFromInput_pathOnNextLine_isAccepted` protects the two-line form.
- `RELOADCONFIG`, `LOADMODEL` and `EXPORTMODEL` have no such client and read their own line only.
  `loadModel_missingPath_keepsNextCommand` protects this.
- The cost, present before this task: one of the other path commands without any path takes the next
  non-empty line as its path.

That cost and the other protocol faults found on the way are tracked in
[CMD-06](CMD-06-protocol-leftovers.md).
