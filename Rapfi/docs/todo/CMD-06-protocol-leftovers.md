# CMD-06 — Protocol faults left after CMD-05

**Status:** open

**Class:** C (protocol), provisional

Found during [CMD-05](CMD-05-input-errors.md) on 2026-12-28. None is a regression of CMD-05.
Not analysed further, and no fix is chosen.

## Problems

1. **A path command without a path takes the next command, and can overwrite a file.**
   `readPathFromInput` ([dbcommand.cpp](../../command/dbcommand.cpp)) skips whitespace with `std::ws`, blank
   lines included. Reproduced on the engines before and after CMD-05, in an empty folder:

   | Input | Result |
   |---|---|
   | `YXHASHDUMP`, `END` | overwrites an existing file named `END`. The `END` command is lost |
   | `YXHASHDUMP`, blank line, `ABOUT` | writes a file named `ABOUT`. The `ABOUT` command is lost |

   The same reader serves `YXHASHLOAD`, `YXSETDATABASE`, `YXDBTOTXT`, `YXDBTOTXTALL`, `YXLIBTODB`,
   `YXDBTOLIB`, `YXDBSPLIT` and `YXDBSPLITPASS`.
2. **`YXDBMERGE` reads its own line only.** With a database attached, the two-line form of Yixin-Board
   fails with "merge source must not be empty", and the path line is reported as an unknown command.
3. **`YXEDITLABELDATABASE x,y`** without a space and a text takes the next line as the text.
4. **A path keeps the trailing `\r`** of CRLF input for the commands in item 1.
5. **`YXEDITTEXTDATABASE` with an unclosed quote** is rejected only at the end of the input. Until another
   `"` arrives it also takes later commands, `END` included.
6. **`INFO THREAD_NUM` has no upper limit.** A well-formed huge value goes straight to `setNumThreads`
   (read in the code, not run).

## Constraints

- Keep both path forms: on the same line (June4 GUI) and on the next line (Yixin-Board). See the
  [compatibility decision](CMD-05-input-errors.md#compatibility-decision-a-path-on-the-next-line).
  `readPathFromInput_pathOnNextLine_isAccepted` must keep passing.
- The quoted text of `YXEDITTEXTDATABASE` may span lines, and Yixin-Board sends no newline after it.
  `editDatabaseText_guiFraming_readsPosition` must keep passing.
- Yixin-Board sends `yxeditlabeldatabase x,y ` with a trailing space to clear a label.

## Open question

A path on the next line cannot always be told apart from a command, because a file may be named `END`.
Decide first which next lines to refuse as a path, and whether a blank line ends the search for one.

## Before code

Write the function to test-case list here, then the failing tests. Checks as in
[CMD-05](CMD-05-input-errors.md#completion-criteria).
