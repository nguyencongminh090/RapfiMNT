#!/usr/bin/env python3
"""SEARCH-22. Runs tests/wincheck_tests.cpp against older and deliberately broken versions.

Usage (from Rapfi/): scripts/search22/variants.py BUILD_DIR OUT

BUILD_DIR is a finished test build of this tree (BUILD_TESTS=ON, ENABLE_LTO=OFF, target rapfi_tests). OUT
must not exist. Every test runs in its own process, so one failure does not hide the others.

Prints the failed tests of the version before the task (base), of the guard without the fallback
(narrow) and of the current one. Helpers that a version does not have are stubs that return false or
true. Then one condition at a time is broken in game/wincheck.h or in the oracle tests/mate5.h, and at
least one test has to fail. JOBS sets the number of compilers (default 5).
"""
import os
import re
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

WIN, ORACLE = "game/wincheck.h", "tests/mate5.h"
HIDDEN = "board.pattern(pos, BLACK, dir) >= B4"
LEGAL = "if (foulHidesFour(board, pos) && !board.checkForbiddenPoint(pos))"
BLOCK = """foulHidesFour(board, defendMove)
                                            && !board.checkForbiddenPoint(defendMove);"""
FALLBACK = "if (board.pattern4(pos, self) == F_FLEX3_2X && !hasLegalCounterFour(board, pos))"
CLAIM = "\n                    return mate_in(ply + 5);"
EXACT = "rule == STANDARD || rule == RENJU && s == BLACK;"
REPLY = "if (legal(replies[i], oppo) && refutes(replies[i], oppo))"
FORCED = "return !legal(fives[0], oppo) || plies == 5 && !refutes(fives[0], oppo);"

# What breaks, the file, the text to replace (has to occur once) and its replacement
BROKEN = [
    ("counter: no flex four", WIN, "board.p4Count(side, B_FLEX4) + ", ""),
    ("counter: no C four", WIN, " + board.p4Count(side, C_BLOCK4_FLEX3)\n", "\n"),
    ("counter: no D four", WIN, "+ board.p4Count(side, D_BLOCK4_PLUS) + board", "+ board"),
    ("counter: no E four", WIN, " + board.p4Count(side, E_BLOCK4)\n           > 0", "\n           > 0"),
    ("hidden four: threes count", WIN, HIDDEN, HIDDEN.replace("B4", "F3")),
    ("hidden four: B4 ignored", WIN, HIDDEN, HIDDEN.replace(">=", ">")),
    ("hidden four: B4S ignored", WIN, HIDDEN, HIDDEN.replace(">=", "==")),
    ("hidden four: any cell", WIN, "    if (board.pattern4(pos, BLACK) != FORBID)\n        return false;\n    for", "    for"),
    ("hidden four: one direction", WIN, f"dir < 4; dir++)\n        if ({HIDDEN})", f"dir < 1; dir++)\n        if ({HIDDEN})"),
    ("scan: first foul decides", WIN, "        if (foulHidesFour(board, pos))\n            return true;",
     "        if (board.pattern4(pos, BLACK) == FORBID)\n            return foulHidesFour(board, pos);"),
    ("legal four: ordinary ones not looked at again", WIN, "    if (mayHaveCounterFour(board, BLACK))\n        return true;\n", ""),
    ("legal four: every hidden four counts", WIN, LEGAL, "if (foulHidesFour(board, pos))"),
    ("legal four: hidden ones ignored", WIN, LEGAL, "if (false)"),
    ("legal four: before the attack", WIN, "    ScopedMove<RENJU> probe(board, attack);\n    if (may", "    if (may"),
    ("four-three: hidden fours ignored", WIN, "self == WHITE && !foulPointWithFour(board)", "self == WHITE"),
    ("four-three: Black too", WIN, "self == WHITE && !foulPointWithFour(board)", "!foulPointWithFour(board)"),
    ("block: legal foul without a four", WIN, "&& foulHidesFour(board, defendMove)", "&& defendP4 == FORBID"),
    ("block: real foul with a four", WIN, BLOCK, "foulHidesFour(board, defendMove);"),
    ("block: foul never defends", WIN, BLOCK, "false;"),
    ("block: flex four does not defend", WIN, "= defendP4 >= E_BLOCK4", "= defendP4 >= E_BLOCK4 && defendP4 != B_FLEX4"),
    ("double three: hidden fours ignored", WIN, "if (R != Rule::RENJU || !foulPointWithFour(board))\n", "if (true)\n"),
    ("double three: only the first attack", WIN, FALLBACK + CLAIM,
     f"if (board.pattern4(pos, self) == F_FLEX3_2X) {{ {FALLBACK}{CLAIM} break; }}"),
    ("double three: no fallback", WIN, FALLBACK, "if (false)"),
    ("double three: also with vcfOnly", WIN, "if (!vcfOnly && board", "if (board"),
    ("double three: own fours instead", WIN, "F_FLEX3_2X) && !mayHaveCounterFour(board, oppo)",
     "F_FLEX3_2X) && !mayHaveCounterFour(board, self)"),
    ("no beta gate", WIN, "if (R != Rule::RENJU || mate_in(ply + 5) >= beta) {", "if (true) {"),
    ("beta gate off by one", WIN, "mate_in(ply + 5) >= beta", "mate_in(ply + 5) > beta"),
    ("fake four-three accepted", WIN, "if (!hasDefend && !isFakeCMove)", "if (!hasDefend)"),
    ("mate distance without ply", WIN, FALLBACK + CLAIM, FALLBACK + CLAIM.replace("ply + 5", "5")),
    ("oracle: no reply is a win", ORACLE, "        if (!canMove(oppo))\n            return false;\n", ""),
    ("oracle: overline is five for Black", ORACLE, EXACT, "rule == STANDARD;"),
    ("oracle: overline is five in Standard", ORACLE, EXACT, "rule == RENJU && s == BLACK;"),
    ("oracle: White overline is no five", ORACLE, EXACT, "rule != FREESTYLE;"),
    ("oracle: only fours refute", ORACLE, REPLY, REPLY.replace("&&", "&& makesFour(replies[i], oppo) &&")),
    ("oracle: fours never refute", ORACLE, REPLY, REPLY.replace("&&", "&& !makesFour(replies[i], oppo) &&")),
    ("oracle: a foul blocks a four", ORACLE, FORCED, FORCED.replace("!legal(fives[0], oppo) || ", "")),
    ("oracle: five plies end in three", ORACLE, FORCED, "return !legal(fives[0], oppo);"),
    ("oracle: a pass keeps the turn", ORACLE, "            side = ~side;\n        }", "            if (move != Pos::PASS) side = ~side;\n        }"),
    ("oracle: illegal counter-fours listed", ORACLE, "if (legal(p, ~side) && makes", "if (grid[p] == EMPTY && makes"),
    ("oracle: any four answers a four", ORACLE, "for (Pos p : fives.empty() ? cells : fives)", "for (Pos p : cells)"),
    ("oracle: attack ignored", ORACLE, "&& winsWith(attack, side, 5);", "&& wins();"),
    ("oracle: threats ignored", ORACLE, "        if (threats.size() > 1)\n            return false;\n"
     "        for (Pos p : threats.empty() ? cells : threats)", "        for (Pos p : cells)"),
]

RUNNER = """
#include "game/wincheck.h"
#ifdef STUB
inline bool mayHaveCounterFour(const Board &, Color) { return STUB; }
inline bool foulHidesFour(const Board &, Pos) { return STUB; }
inline bool foulPointWithFour(const Board &) { return STUB; }
#endif
#if defined(STUB) || defined(STUB_FALLBACK)
inline bool hasLegalCounterFour(const Board &, Pos) { return false; }
#endif
#include "search/ab/searchstack.h"
#include "tests/testutil.h"
#undef RUN_TEST
#define RUN_TEST(fn) runOne(#fn, fn)
#include <sys/wait.h>
#include <unistd.h>
int testsRun, testsPassed;
// search.cpp of a test build calls these hooks of null_move_tests.cpp.
namespace Search::AB {
void observeNullHistory(const SearchStack *) {}
void seedNullMove(SearchStack *) {}
}
void runOne(const char *name, void (*fn)())
{
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        fn();
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    std::printf("%s %s\\n", status ? "[FAIL]" : "[PASS]", name);
}
#include "tests/wincheck_tests.cpp"
int main() { runWinCheckTests(); }
"""


def command(build, needle):
    lines = subprocess.run(["ninja", "-C", str(build), "-t", "commands", "rapfi_tests"], capture_output=True,
                           text=True, check=True).stdout.splitlines()
    line = next(x for x in lines if needle in x)
    return shlex.split(line.removeprefix(": && ").removesuffix(" && :"))


def results(tree, build, defines):
    """Test name to passed. `tree` has the game/ and tests/ to use, the engine objects come from BUILD_DIR."""
    source, obj, exe = tree / "each.cpp", tree / "each.o", tree / "each"
    source.write_text(RUNNER)
    args = command(build, "tests/wincheck_tests.cpp.o -c")
    args[args.index("-c") + 1], args[args.index("-o") + 1] = str(source), str(obj)
    args[1:1] = [f"-I{tree}", *defines]
    subprocess.run(args, cwd=build, check=True, stderr=subprocess.DEVNULL)
    # First in the link, so its inline functions win over those in the engine objects.
    args = [x for x in command(build, "-o rapfi_tests ") if "rapfi_tests.dir/tests/" not in x]
    args[args.index("-o") + 1] = str(exe)
    args.insert(1, str(obj))
    subprocess.run(args, cwd=build, check=True, stderr=subprocess.DEVNULL)
    text = subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout
    return {name: verdict == "PASS" for verdict, name in re.findall(r"\[(PASS|FAIL)\] (\S+)", text)}


def copy(root, tree):
    tree.mkdir(parents=True)
    for entry in root.iterdir():
        if entry.name in ("game", "tests"):
            shutil.copytree(entry, tree / entry.name)
        elif entry.name != "build":
            (tree / entry.name).symlink_to(entry)
    return tree


def main(build, out):
    root, here = Path.cwd(), Path(__file__).resolve().parent
    out.mkdir(parents=True)

    def older(job):
        name, patch, defines = job
        tree = copy(root, out / re.sub(r"\W+", "-", name))
        if patch:
            subprocess.run(["patch", "-s", str(tree / WIN), str(here / patch)], check=True)
        return name, results(tree, build, defines)

    def broken(job):
        number, (name, file, old, new) = job
        tree = copy(root, out / f"broken-{number}")
        text = (tree / file).read_text()
        assert text.count(old) == 1, f"{name}: found {text.count(old)} times"
        (tree / file).write_text(text.replace(old, new))
        return name, results(tree, build, [])

    versions = [("base, stubs return false", "base.patch", ["-DSTUB=false"]),
                ("base, stubs return true", "base.patch", ["-DSTUB=true"]),
                ("narrow", "narrow.patch", ["-DSTUB_FALLBACK"]),
                ("current", None, [])]
    with ThreadPoolExecutor(int(os.environ.get("JOBS", 5))) as pool:
        for name, tests in pool.map(older, versions):
            print(f"{name}: {sum(tests.values())} of {len(tests)} tests pass")
            print("".join(f"  fails {test}\n" for test, passed in tests.items() if not passed), end="", flush=True)
        good = all(tests.values()) and len(tests) > 0
        noticed = 0
        for name, tests in pool.map(broken, enumerate(BROKEN)):
            failed = [test for test, passed in tests.items() if not passed]
            noticed += bool(failed)
            print(f"{'noticed ' if failed else 'SURVIVES'} {name}: {len(failed)} fail", flush=True)
    print(f"{noticed} of {len(BROKEN)} broken variants noticed")
    return not (good and noticed == len(BROKEN))


if __name__ == "__main__":
    if len(sys.argv) != 3 or Path(sys.argv[2]).exists():
        sys.exit(__doc__)
    sys.exit(main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()))
