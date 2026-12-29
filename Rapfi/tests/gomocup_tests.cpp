/*
 *  Rapfi, a Gomoku/Renju playing engine supporting piskvork protocol.
 *  Copyright (C) 2022  Rapfi developers
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

// CMD-01: protocol-level tests for the hand-off between think()'s completion
// callback (main search thread) and runProtocol() (protocol thread). A client
// may answer the engine's move at once with the next command; that command must
// not be dropped as "received while thinking".
//
// Seam: a std::streambuf installed on std::cout. The move line is flushed with
// std::endl inside the callback, which calls sync() on the main search thread
// while it holds protocolMutex. sync() is therefore a deterministic point
// "after the move is visible to the client, before the callback returns", with
// no hook in the engine and no sleeps or timeouts.

#include "testutil.h"

#include "../command/dbcommand.h"
#include "../core/pos.h"
#include "../core/types.h"
#include "../game/board.h"
#include "../search/ab/parameter.h"
#include "../search/ab/searcher.h"
#include "../search/hashtable.h"
#include "../search/searchcommon.h"
#include "../search/searchengine.h"
#include "../search/searchthread.h"
#include "../tuning/tunemap.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <vector>

// Symbols defined in command/gomocup.cpp (namespace, external linkage).
namespace Command::GomocupProtocol {
extern std::unique_ptr<Board> board;
extern Search::SearchOptions  options;
extern std::atomic_bool       thinking;
extern bool                   GUIMode;
bool                          runProtocol();
}  // namespace Command::GomocupProtocol

namespace GP = Command::GomocupProtocol;

namespace {

/// Output sink that plays the role of a fast client. It records every complete
/// output line, and when the first move line ("x,y") is flushed it records the
/// value of `thinking` at that moment and signals the test thread.
/// If `holdWhileThinking` is set and `thinking` is still true at the flush, it
/// keeps the callback inside sync() until the test thread calls release(): this
/// forces the interleaving where the client's next command is read before the
/// callback clears the flag. If `thinking` is already false, it never blocks
/// (the test thread's runProtocol() then waits on protocolMutex instead).
class ClientSink : public std::streambuf
{
public:
    explicit ClientSink(bool holdWhileThinking) : holdWhileThinking(holdWhileThinking) {}

    /// Block until the first move line has been flushed.
    void waitFirstMove()
    {
        std::unique_lock<std::mutex> lk(gateMutex);
        gateCv.wait(lk, [&] { return firstMoveSeen; });
    }

    /// Let a held callback continue.
    void release()
    {
        std::lock_guard<std::mutex> lk(gateMutex);
        released = true;
        gateCv.notify_all();
    }

    bool thinkingAtFirstMove() const { return thinkingAtFirstMoveValue; }

    std::vector<std::string> lines()
    {
        std::lock_guard<std::mutex> lk(textMutex);
        return completeLines;
    }

    std::vector<std::string> moveLines()
    {
        std::vector<std::string> moves;
        for (const auto &l : lines())
            if (isMoveLine(l))
                moves.push_back(l);
        return moves;
    }

    static bool isMoveLine(const std::string &l)
    {
        static const std::regex moveRe("^[0-9]+,[0-9]+$");
        return std::regex_match(l, moveRe);
    }

protected:
    int_type overflow(int_type c) override
    {
        if (c != traits_type::eof()) {
            std::lock_guard<std::mutex> lk(textMutex);
            append(static_cast<char>(c));
        }
        return traits_type::not_eof(c);
    }

    std::streamsize xsputn(const char *s, std::streamsize n) override
    {
        std::lock_guard<std::mutex> lk(textMutex);
        for (std::streamsize i = 0; i < n; i++)
            append(s[i]);
        return n;
    }

    int sync() override
    {
        bool newFirstMove = false;
        {
            std::lock_guard<std::mutex> lk(textMutex);
            if (!firstMoveFlushed)
                for (const auto &l : completeLines)
                    if (isMoveLine(l)) {
                        firstMoveFlushed = newFirstMove = true;
                        break;
                    }
        }
        if (!newFirstMove)
            return 0;

        // The move is now visible to the client. Sample the engine flag.
        bool stillThinking       = GP::thinking.load();
        thinkingAtFirstMoveValue = stillThinking;

        std::unique_lock<std::mutex> lk(gateMutex);
        firstMoveSeen = true;
        gateCv.notify_all();
        if (holdWhileThinking && stillThinking)
            gateCv.wait(lk, [&] { return released; });
        return 0;
    }

private:
    void append(char c)
    {
        if (c == '\n') {
            if (!current.empty() && current.back() == '\r')
                current.pop_back();
            completeLines.push_back(current);
            current.clear();
        }
        else
            current.push_back(c);
    }

    const bool holdWhileThinking;

    std::mutex               textMutex;
    std::string              current;
    std::vector<std::string> completeLines;
    bool                     firstMoveFlushed = false;

    std::mutex              gateMutex;
    std::condition_variable gateCv;
    bool                    firstMoveSeen            = false;
    bool                    released                 = false;
    std::atomic_bool        thinkingAtFirstMoveValue = false;
};

/// RAII install of a streambuf on std::cout.
struct ScopedCoutBuf
{
    std::streambuf *saved;
    explicit ScopedCoutBuf(std::streambuf *b) : saved(std::cout.rdbuf(b)) {}
    ~ScopedCoutBuf() { std::cout.rdbuf(saved); }
};

/// Feed `input` to runProtocol() until it is used up.
void runProtocolOn(const std::string &input)
{
    ScopedCin cin(input);
    while (!GP::runProtocol()) {}
}

// Engine (self, 1) has four in a row on row 7 (x = 7..10) and is to move:
// the only sensible answer is an immediate five at 6,7 or 11,7, which
// tryTrivialBestmove returns without a search.
const std::string kBoardFirst = "BOARD\n"
                                "7,7,1\n0,0,2\n8,7,1\n0,2,2\n9,7,1\n0,4,2\n10,7,1\n0,6,2\n"
                                "DONE\n";
// The client's reply, a different position: five at 2,3 or 7,3.
const std::string kBoardSecond = "BOARD\n"
                                 "3,3,1\n14,14,2\n4,3,1\n14,12,2\n5,3,1\n14,10,2\n6,3,1\n14,8,2\n"
                                 "DONE\n";

// Reset the protocol globals into a known, cheap state.
void resetProtocolState()
{
    Search::Engine.waitForIdle();
    Search::Engine.clear(true);

    GP::options                     = Search::SearchOptions {};
    GP::options.rule                = {Rule::FREESTYLE, GameRule::FREEOPEN};
    GP::options.disableOpeningQuery = true;
    GP::options.maxDepth            = 4;  // in case no trivial move is found
    GP::options.pondering           = false;

    GP::board = std::make_unique<Board>(15, CandidateRange::SQUARE3_LINE4);
    GP::board->newGame(GP::options.rule);
    GP::thinking = false;
}

// ---------------------------------------------------------------------------
// think (completion callback): the flag is cleared before the move is visible.

void test_think_moveFlushedToClient_thinkingAlreadyCleared()
{
    // Arrange
    resetProtocolState();
    ClientSink sink(/*holdWhileThinking=*/false);

    // Act
    {
        ScopedCoutBuf out(&sink);
        runProtocolOn(kBoardFirst);
        sink.waitFirstMove();
        Search::Engine.waitForIdle();
    }

    // Assert
    auto moves = sink.moveLines();
    assert(moves.size() == 1);
    assert(moves[0] == "6,7" || moves[0] == "11,7");
    assert(!sink.thinkingAtFirstMove());
    assert(!GP::thinking.load());
}

// ---------------------------------------------------------------------------
// runProtocol: a BOARD sent right after the move is processed, not dropped.

void test_runProtocol_boardSentRightAfterMove_isProcessed()
{
    // Arrange: first BOARD starts a think; the sink holds the callback inside
    // the move's flush if the flag is still set (the HEAD interleaving).
    resetProtocolState();
    ClientSink sink(/*holdWhileThinking=*/true);
    std::vector<std::string> lines;

    {
        ScopedCoutBuf out(&sink);
        runProtocolOn(kBoardFirst);
        sink.waitFirstMove();

        // Act: the client answers the move at once with the next BOARD.
        {
            ScopedCin cin(kBoardSecond);
            GP::runProtocol();  // the BOARD command and its position block
            sink.release();
            Search::Engine.waitForIdle();
            while (!GP::runProtocol()) {}  // whatever is left of the input
        }
        Search::Engine.waitForIdle();
        lines = sink.lines();
    }

    // Assert: both positions were answered, in order, and no token of the
    // second BOARD block was parsed as a command.
    std::vector<std::string> moves;
    for (const auto &l : lines) {
        assert(l.find("Unknown command") == std::string::npos);
        if (ClientSink::isMoveLine(l))
            moves.push_back(l);
    }
    assert(moves.size() == 2);
    assert(moves[0] == "6,7" || moves[0] == "11,7");
    assert(moves[1] == "2,3" || moves[1] == "7,3");
    assert(!GP::thinking.load());
}

// ---------------------------------------------------------------------------
// runProtocol: a command read while a result is still pending is dropped with
// the rest of its line (existing contract, the other side of the boundary).

void test_runProtocol_commandWhileThinking_isDropped()
{
    // Arrange: a result is pending (flag set, nothing published yet).
    resetProtocolState();
    ClientSink sink(/*holdWhileThinking=*/false);
    GP::thinking = true;

    // Act
    std::string next;
    bool        exitRequested;
    {
        ScopedCoutBuf out(&sink);
        ScopedCin     cin("BOARD 1,1,1 2,2,2\nABOUT\n");
        exitRequested = GP::runProtocol();
        std::cin >> next;
    }
    GP::thinking = false;

    // Assert: nothing ran, nothing was printed, and the rest of the dropped
    // line was discarded so the next token is the next line's command.
    assert(!exitRequested);
    assert(sink.lines().empty());
    assert(GP::board->ply() == 0);
    assert(next == "ABOUT");
}

// ---------------------------------------------------------------------------
// CMD-03: search state across START, RESTART and a thread-count change.

constexpr HashKey kProbeKey = 0x9E3779B97F4A7C15ull;

void storeProbeEntry()
{
    Search::TT.store(kProbeKey, Value(12), Value(34), false, BOUND_EXACT, Pos {7, 7}, 5, 0);
}

/// probe() also returns true for an unused entry, so the content is compared.
bool hasProbeEntry()
{
    Value ttValue = VALUE_NONE, ttEval = VALUE_NONE;
    bool  ttIsPv  = false;
    Bound ttBound = BOUND_NONE;
    Pos   ttMove  = Pos::NONE;
    int   ttDepth = 0;
    bool  hit = Search::TT.probe(kProbeKey, ttValue, ttEval, ttIsPv, ttBound, ttMove, ttDepth, 0);
    return hit && ttValue == Value(12) && ttBound == BOUND_EXACT && ttMove == Pos {7, 7};
}

/// Run `input` with the output discarded.
void runProtocolSilently(const std::string &input)
{
    ScopedCoutCapture out;
    runProtocolOn(input);
    Search::Engine.waitForIdle();
}

void start_boardSizeChanged_clearsTranspositionTable()
{
    // Arrange
    resetProtocolState();
    storeProbeEntry();
    assert(hasProbeEntry());

    // Act
    runProtocolSilently("START 20\n");

    // Assert
    assert(GP::board->size() == 20);
    assert(!hasProbeEntry());
    resetProtocolState();
}

void start_sameBoardSize_keepsTranspositionTable()
{
    // Arrange
    resetProtocolState();
    storeProbeEntry();

    // Act
    runProtocolSilently("START 15\n");

    // Assert
    assert(GP::board->size() == 15);
    assert(hasProbeEntry());
}

void restart_keepsTranspositionTable()
{
    // Arrange
    resetProtocolState();
    storeProbeEntry();

    // Act
    runProtocolSilently("RESTART\n");

    // Assert
    assert(hasProbeEntry());
}

void searchMain_threadCountChangedAfterStart_rebuildsReductionTable()
{
    // Arrange: the table was built for four threads, then the client asks for one.
    const size_t savedThreads = Search::Engine.size();
    Search::Engine.setNumThreads(4);
    resetProtocolState();
    auto *searcher = dynamic_cast<Search::AB::ABSearcher *>(Search::Engine.searcher());
    assert(searcher);
    std::array<Depth, MAX_MOVES + 1> expected[RULE_NB];
    Search::AB::initReductionLUT(expected, 1);

    // Act
    runProtocolSilently("INFO THREAD_NUM 1\nBOARD\n7,7,2\n8,8,1\n7,9,2\nDONE\n");

    // Assert
    assert(Search::Engine.size() == 1);
    for (int r = 0; r < RULE_NB; r++)
        assert(searcher->reductions[r] == expected[r]);
    Search::Engine.setNumThreads(savedThreads);
}

// ---------------------------------------------------------------------------
// CMD-05: malformed and unknown input. A single-line command owns its physical line: a bad value
// gives one diagnostic, changes nothing and never reaches the next line.
//
// The old code could loop forever on a failed std::cin, so every case bounds the number of
// runProtocol() calls. "No search" means that `thinking` is false right after the dispatch and
// that no move line is printed.

struct ProtocolResult
{
    std::vector<std::string> lines;
    bool                     exited   = false;  ///< runProtocol() asked to leave the loop
    bool                     searched = false;  ///< a search was started or a move was printed

    int count(const std::string &prefix) const
    {
        return (int)std::count_if(lines.begin(), lines.end(), [&](const std::string &l) {
            return l.compare(0, prefix.size(), prefix) == 0;
        });
    }
    int errors() const { return count("ERROR"); }
    int abouts() const { return count("name=\"Rapfi\""); }
    int oks() const { return count("OK"); }
};

/// Dispatch at most `maxCommands` commands from `input`, waiting for the search after each one.
ProtocolResult dispatch(const std::string &input, int maxCommands = 12)
{
    ProtocolResult result;
    ClientSink     sink(/*holdWhileThinking=*/false);
    {
        ScopedCoutBuf out(&sink);
        ScopedCin     cin(input);
        for (int i = 0; i < maxCommands && !result.exited; i++) {
            result.exited = GP::runProtocol();
            result.searched |= GP::thinking.load();
            Search::Engine.waitForIdle();
        }
    }
    result.lines = sink.lines();
    result.searched |= !sink.moveLines().empty();
    return result;
}

/// The malformed line gives one ERROR and no search. ABOUT on the next line still runs once.
void assertRejectedOnce(const ProtocolResult &r)
{
    assert(r.errors() == 1);
    assert(!r.searched);
    assert(r.abouts() == 1);
    assert(r.exited);
}

/// The line is accepted without any output.
void assertAcceptedQuietly(const ProtocolResult &r)
{
    assert(r.lines.size() == 1);
    assert(r.abouts() == 1);
    assert(!r.searched);
    assert(r.exited);
}

/// A stream that breaks (badbit, not end of file) after `text` is used up.
struct BrokenBuf : std::streambuf
{
    std::string text;
    explicit BrokenBuf(std::string s) : text(std::move(s))
    {
        setg(text.data(), text.data(), text.data() + text.size());
    }
    int_type underflow() override { throw std::runtime_error("broken input"); }
};

/// Run one command from a stream that breaks after `text`. Returns the state of std::cin.
std::ios_base::iostate dispatchBroken(const std::string &text)
{
    ScopedCoutCapture out;
    BrokenBuf         broken(text);
    ScopedCin         cin("");
    std::cin.rdbuf(&broken);
    GP::runProtocol();
    std::ios_base::iostate state = std::cin.rdstate();
    Search::Engine.waitForIdle();
    return state;
}

// --- getOption -------------------------------------------------------------

void getOption_unknownKeyWithValues_nextCommandRuns()
{
    resetProtocolState();

    auto r = dispatch("INFO FOO 1 2 3\nABOUT\nEND\n");

    assert(r.errors() == 0);
    assert(r.count("MESSAGE Unknown Info Parameter: FOO") == 1);
    assert(r.lines.size() == 2 && r.abouts() == 1 && r.exited);
}

void getOption_unknownKeyWithCommandAsValue_doesNotRunIt()
{
    resetProtocolState();

    auto r = dispatch("INFO FOO BEGIN\nABOUT\nEND\n");

    assert(!r.searched);
    assert(GP::board->ply() == 0);
    assert(r.lines.size() == 2 && r.abouts() == 1);
}

void getOption_missingKey_preservesNextLine()
{
    resetProtocolState();

    assertRejectedOnce(dispatch("INFO\nABOUT\nEND\n"));
}

void getOption_missingNumber_preservesNextLine()
{
    for (const char *key : {"RULE",
                            "TIMEOUT_TURN",
                            "MAX_MEMORY",
                            "MAX_NODE",
                            "THREAD_NUM",
                            "STRENGTH",
                            "TIME_INCREMENT",
                            "EVALUATOR_DRAW_RATIO"}) {
        resetProtocolState();
        assertRejectedOnce(dispatch(std::string("INFO ") + key + "\nABOUT\nEND\n"));
    }

    // A number on the next line is not an argument of this one.
    resetProtocolState();
    auto r = dispatch("INFO MAX_DEPTH\n7\nABOUT\nEND\n");
    assert(GP::options.maxDepth == 4);
    assert(r.errors() == 2 && r.count("ERROR Unknown command: 7") == 1);
    assert(r.abouts() == 1);
}

void getOption_overflow_keepsOldDepth()
{
    for (const char *value : {"3000000000", "-3000000000", "99999999999999999999999"}) {
        resetProtocolState();
        assertRejectedOnce(dispatch(std::string("INFO MAX_DEPTH ") + value + "\nABOUT\nEND\n"));
        assert(GP::options.maxDepth == 4);
        assertRejectedOnce(dispatch(std::string("INFO START_DEPTH ") + value + "\nABOUT\nEND\n"));
        assert(GP::options.startDepth == Search::SearchOptions {}.startDepth);
    }
}

void getOption_numericSuffix_keepsOldValue()
{
    for (const char *value : {"12abc", "12 13", "1.5", "0x10", "abc"}) {
        resetProtocolState();
        assertRejectedOnce(dispatch(std::string("INFO TIMEOUT_TURN ") + value + "\nABOUT\nEND\n"));
        assert(GP::options.turnTime == 0 && !GP::options.timeLimit);
        assertRejectedOnce(dispatch(std::string("INFO MAX_NODE ") + value + "\nABOUT\nEND\n"));
        assert(GP::options.maxNodes == 0);
    }
    resetProtocolState();
    assertRejectedOnce(dispatch("INFO STRENGTH 65537\nABOUT\nEND\n"));
    assert(GP::options.strengthLevel == 100);
    assertRejectedOnce(dispatch("INFO MAX_NODE -5\nABOUT\nEND\n"));
    assert(GP::options.maxNodes == 0);
}

void getOption_malformedMemory_doesNotResize()
{
    resetProtocolState();
    const size_t saved = Search::Engine.searcher()->getMemoryLimit();
    Search::Engine.searcher()->setMemoryLimit(4096);
    const size_t before = Search::Engine.searcher()->getMemoryLimit();
    storeProbeEntry();

    for (const char *line : {"MAX_MEMORY abc",
                             "MAX_MEMORY 67108864x",
                             "MAX_MEMORY -1",
                             "HASH_SIZE -1",
                             "HASH_SIZE 1 2",
                             "HASH_SIZE"})
        assertRejectedOnce(dispatch(std::string("INFO ") + line + "\nABOUT\nEND\n"));

    assert(Search::Engine.searcher()->getMemoryLimit() == before);
    assert(hasProbeEntry());
    Search::Engine.searcher()->setMemoryLimit(saved);
}

void getOption_missingSearchType_doesNotSwitch()
{
    resetProtocolState();
    const auto *before = Search::Engine.searcher();

    assertRejectedOnce(dispatch("INFO SEARCH_TYPE\nABOUT\nEND\n"));

    assert(Search::Engine.searcher() == before);
}

void getOption_unknownSearchType_keepsSearcher()
{
    resetProtocolState();
    storeProbeEntry();

    assertRejectedOnce(dispatch("INFO SEARCH_TYPE foo\nABOUT\nEND\n"));
    assertRejectedOnce(dispatch("INFO SEARCH_TYPE alphabeta mcts\nABOUT\nEND\n"));

    assert(hasProbeEntry());  // a switch clears the search memory
}

void getOption_invalidRule_preservesBoard()
{
    for (const char *value : {"3", "7", "-1", "x", "1 x"}) {
        resetProtocolState();
        GP::options.rule = {Rule::RENJU, GameRule::FREEOPEN};
        GP::board->newGame(GP::options.rule);
        GP::board->move(GP::options.rule, Pos {7, 7});
        storeProbeEntry();

        assertRejectedOnce(dispatch(std::string("INFO RULE ") + value + "\nABOUT\nEND\n"));

        assert(GP::options.rule.rule == Rule::RENJU);
        assert(GP::board->ply() == 1);
        assert(hasProbeEntry());
    }
}

void getOption_ponderAlias_setsPondering()
{
    resetProtocolState();

    assertAcceptedQuietly(dispatch("INFO PONDER 1\nABOUT\nEND\n"));
    assert(GP::options.pondering);
    assertAcceptedQuietly(dispatch("INFO PONDER 0\nABOUT\nEND\n"));
    assert(!GP::options.pondering);
    assertAcceptedQuietly(dispatch("INFO PONDERING 1\nABOUT\nEND\n"));
    assert(GP::options.pondering);

    GP::options.pondering = false;
}

void getOption_maxNodeMinusOne_unlimited()
{
    resetProtocolState();
    GP::options.maxNodes = 5;

    assertAcceptedQuietly(dispatch("INFO MAX_NODE -1\nABOUT\nEND\n"));

    assert(GP::options.maxNodes == 0);
}

void getOption_maxNodeUint64Max_unlimited()
{
    resetProtocolState();
    GP::options.maxNodes = 5;

    assertAcceptedQuietly(dispatch("INFO MAX_NODE 18446744073709551615\nABOUT\nEND\n"));
    assert(GP::options.maxNodes == 0);
    assertAcceptedQuietly(dispatch("INFO MAX_NODE 18446744073709551614\nABOUT\nEND\n"));
    assert(GP::options.maxNodes == 18446744073709551614ull);
}

void getOption_unlimitedTimeLeft_isAccepted()
{
    resetProtocolState();

    assertAcceptedQuietly(dispatch("INFO TIME_LEFT 2147483647\nABOUT\nEND\n"));

    assert(GP::options.timeLeft == std::numeric_limits<Time>::max());
}

void getOption_negativeTimeLeft_isAccepted()
{
    // Yixin-Board sends match - used + increment, which can fall below zero.
    resetProtocolState();

    assertAcceptedQuietly(dispatch("INFO TIME_LEFT -250\nABOUT\nEND\n"));

    assert(GP::options.timeLeft == -250);
}

void getOption_crlfNumber_isAccepted()
{
    resetProtocolState();

    auto r = dispatch("INFO MAX_DEPTH 9\r\nINFO TIMEOUT_TURN +500\r\nABOUT\r\nEND\r\n");

    assertAcceptedQuietly(r);
    assert(GP::options.maxDepth == 9);
    assert(GP::options.turnTime == 500);
}

void getOption_maxMovesOverflow_keepsOldValue()
{
    resetProtocolState();
    GP::options.maxMoves = 50;

    assertRejectedOnce(dispatch("INFO MAX_MOVES 4294967297\nABOUT\nEND\n"));
    assert(GP::options.maxMoves == 50);
    assertAcceptedQuietly(dispatch("INFO MAX_MOVES 0\nABOUT\nEND\n"));
    assert(GP::options.maxMoves == INT32_MAX);
}

void getOption_folderWithSpaces_consumesLine()
{
    resetProtocolState();

    assertAcceptedQuietly(dispatch("INFO folder /tmp/my engine data BEGIN\nABOUT\nEND\n"));
}

void getOption_emptyFolder_isQuiet()
{
    resetProtocolState();

    assertAcceptedQuietly(dispatch("INFO folder \nABOUT\nEND\n"));
}

// --- Tuning options --------------------------------------------------------

int tunedKnob        = 5;
int tunedKnobUpdates = 0;

/// Register the knob once. It stays in the map, like a TUNE() line would.
void resetTunedKnob()
{
    static int registered =
        Tuning::TuneMap::addNewParam("Cmd05Knob", tunedKnob, 0, 100, [] { tunedKnobUpdates++; });
    (void)registered;
    tunedKnob        = 5;
    tunedKnobUpdates = 0;
}

void getOption_tuningOption_usesOnlyThisLine()
{
    resetProtocolState();
    resetTunedKnob();

    assertAcceptedQuietly(dispatch("INFO Cmd05Knob 42\nABOUT\nEND\n"));
    assert(tunedKnob == 42 && tunedKnobUpdates == 1);

    auto r = dispatch("INFO Cmd05Knob\n77\nABOUT\nEND\n");
    assert(tunedKnob == 42 && tunedKnobUpdates == 1);
    assert(r.errors() == 2 && r.count("ERROR Unknown command: 77") == 1);
    assert(r.abouts() == 1);
}

void tryReadOption_invalidTuningValue_keepsPrevious()
{
    for (const char *value : {"abc", "7x", "7 8", ""}) {
        resetProtocolState();
        resetTunedKnob();

        assertRejectedOnce(dispatch(std::string("INFO Cmd05Knob ") + value + "\nABOUT\nEND\n"));

        assert(tunedKnob == 5 && tunedKnobUpdates == 0);
    }
}

void tryReadOption_fractionalValue_roundsInteger()
{
    resetProtocolState();
    resetTunedKnob();

    assertAcceptedQuietly(dispatch("INFO Cmd05Knob 41.6\nABOUT\nEND\n"));
    assert(tunedKnob == 42 && tunedKnobUpdates == 1);
    assertAcceptedQuietly(dispatch("INFO Cmd05Knob 1000\nABOUT\nEND\n"));
    assert(tunedKnob == 100);
}

// --- start, rectStart, takeBack --------------------------------------------

void start_missingSize_keepsBoardAndNextLine()
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});

    auto r = dispatch("START\n20\nABOUT\nEND\n");

    assert(GP::board->size() == 15 && GP::board->ply() == 1);
    assert(r.oks() == 0);
    assert(r.errors() == 2 && r.count("ERROR Unknown command: 20") == 1);
    assert(r.abouts() == 1);
}

void start_overflow_noRestart()
{
    for (const char *value : {"99999999999", "4294967311", "15x", "15 20", "4", "23", "x"}) {
        resetProtocolState();
        GP::board->move(GP::options.rule, Pos {7, 7});

        auto r = dispatch(std::string("START ") + value + "\nABOUT\nEND\n");

        assertRejectedOnce(r);
        assert(r.oks() == 0);
        assert(GP::board->size() == 15 && GP::board->ply() == 1);
    }
}

void rectStart_missingCoordinate_oneDiagnostic()
{
    for (const char *args : {"", " 20", " 20,", " a,b", " 20,15"}) {
        resetProtocolState();
        assertRejectedOnce(dispatch(std::string("RECTSTART") + args + "\nABOUT\nEND\n"));
    }
}

void assertTakeBackRejected(const std::string &args)
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});

    auto r = dispatch("TAKEBACK" + args + "\nABOUT\nEND\n");

    assertRejectedOnce(r);
    assert(r.oks() == 0);
    assert(GP::board->ply() == 1);
}

void takeBack_badCoordinate_noUndo()
{
    for (const char *args : {"", " q", " 7", " 7,", " 7,x", " 99999999999,7", " 7,7 8"})
        assertTakeBackRejected(args);
}

void takeBack_wrongSeparator_noUndo()
{
    for (const char *args : {" 7;7", " 7.7", " 7 7"})
        assertTakeBackRejected(args);
}

void takeBack_validOrPassCoordinate_undoes()
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});
    GP::board->move(GP::options.rule, Pos::PASS);

    // The coordinate does not have to name the last move.
    auto r = dispatch("TAKEBACK -1,-1\nTAKEBACK 3,3\r\nEND\n");

    assert(r.oks() == 2 && r.errors() == 0);
    assert(GP::board->ply() == 0);
}

// --- turn, nbest, searchVCN, balance ---------------------------------------

/// The line is rejected before it touches the board, the whitelist or the search options.
void assertSearchCommandRejected(const std::string &line)
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});
    GP::options.rootMovesWhitelist = {Pos {8, 8}, Pos {6, 6}};
    GP::options.multiPV            = 2;
    GP::options.balanceMode        = Search::SearchOptions::BALANCE_ONE;
    GP::options.balanceBias        = 33;

    auto r = dispatch(line + "\nABOUT\nEND\n");

    assertRejectedOnce(r);
    assert(GP::board->ply() == 1);
    assert(GP::options.rootMovesWhitelist.size() == 2);
    assert(GP::options.multiPV == 2);
    assert(GP::options.balanceMode == Search::SearchOptions::BALANCE_ONE);
    assert(GP::options.balanceBias == 33);
    assert(!GP::options.vcnMode.enabled());
}

void turn_truncatedCoordinate_noSearch()
{
    for (const char *line : {"TURN", "TURN 3", "TURN 3,", "TURN 3,x", "TURN a,b"})
        assertSearchCommandRejected(line);

    // The next line cannot complete the coordinate.
    resetProtocolState();
    auto r = dispatch("TURN 3,\n4\nABOUT\nEND\n");
    assert(!r.searched && GP::board->ply() == 0);
    assert(r.errors() == 2 && r.abouts() == 1);
}

void turn_wrongSeparator_rejected()
{
    for (const char *line : {"TURN 3;4", "TURN 3.4", "TURN 3 4 5"})
        assertSearchCommandRejected(line);
}

void turn_trailingInput_rejected()
{
    for (const char *line : {"TURN 3,4,5", "TURN 3,4 BEGIN", "TURN 3,4x"})
        assertSearchCommandRejected(line);
}

void turn_outOfRange_noBoardChange()
{
    for (const char *line :
         {"TURN 15,0", "TURN 0,15", "TURN -1,3", "TURN 32,7", "TURN 99999999999,7", "TURN 7,7"})
        assertSearchCommandRejected(line);
}

void turn_crlfCoordinate_searches()
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});

    auto r = dispatch("TURN 8, 8\r\nEND\r\n", 1);

    assert(r.searched && r.errors() == 0);
    assert(GP::board->ply() == 3);
    assert(GP::board->getHistoryMove(1) == (Pos {8, 8}));
}

void nbest_badCount_noSearch()
{
    for (const char *line : {"YXNBEST", "YXNBEST q", "YXNBEST 3x", "YXNBEST 3 4"})
        assertSearchCommandRejected(line);
}

void nbest_countOutOfRange_noSearch()
{
    for (const char *line : {"YXNBEST -1", "YXNBEST 65537", "YXNBEST 99999999999999999999"})
        assertSearchCommandRejected(line);
}

void nbest_validCount_searches()
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});
    GP::options.rootMovesWhitelist = {Pos {8, 8}};

    auto r = dispatch("YXNBEST 3\nEND\n", 1);

    assert(r.searched && r.errors() == 0);
    assert(GP::options.multiPV == 3);
    assert(GP::options.rootMovesWhitelist.empty());
}

void searchVCN_missingLevel_noSearch()
{
    for (const char *line : {"YXVCN", "YXVCN x", "YXVCN 1", "YXVCN 5", "YXVCN 2x", "YXVCN 2 3"})
        assertSearchCommandRejected(line);

    resetProtocolState();
    auto r = dispatch("YXVCN\n3\nABOUT\nEND\n");
    assert(!r.searched && r.errors() == 2 && r.abouts() == 1);
}

void balance_invalidTarget_keepsWhitelist()
{
    for (const char *line : {"YXBALANCEONE",
                             "YXBALANCEONE x",
                             "YXBALANCETWO 1 2",
                             "YXBALANCEONE 6001",
                             "YXBALANCETWO -99999999999"})
        assertSearchCommandRejected(line);
}

// --- Shared readers --------------------------------------------------------

std::optional<Pos> parseCoordQuietly(std::istream &in)
{
    ScopedCoutCapture out;
    return Command::parseLegalCoord(in, *GP::board);
}

void parseLegalCoord_truncatedTurn_rejects()
{
    resetProtocolState();
    for (const char *text : {"", "3", "3,", "3,x", ",3", "x,3"}) {
        std::istringstream in(text);
        assert(!parseCoordQuietly(in));
    }
}

void parseLegalCoord_wrongSeparator_rejects()
{
    resetProtocolState();
    for (const char *text : {"3;4", "3.4", "3 4 5"}) {
        std::istringstream in(text);
        assert(!parseCoordQuietly(in));
    }
}

void parseLegalCoord_oversizedCoordinate_rejects()
{
    // 39 and 32 would alias to a cell of the board if they were packed without a range check.
    resetProtocolState();
    for (const char *text : {"39,7", "7,32", "65543,7", "4294967303,7", "-2,7"}) {
        std::istringstream in(text);
        assert(!parseCoordQuietly(in));
    }
}

void parseLegalCoord_passAndSpaces_areAccepted()
{
    resetProtocolState();
    std::istringstream spaces(" 3 , 4"), pass("-1,-1");

    assert(parseCoordQuietly(spaces) == (Pos {3, 4}));
    assert(parseCoordQuietly(pass) == Pos::PASS);
}

void parseLegalCoord_boardPrefix_preservesPlayer()
{
    resetProtocolState();
    std::istringstream in("3,4,2");

    auto pos = parseCoordQuietly(in);

    char comma = 0;
    int  color = 0;
    in >> comma >> color;
    assert(pos == (Pos {3, 4}));
    assert(comma == ',' && color == 2);
}

void readPathFromInput_pathOnNextLine_isAccepted()
{
    // Yixin-Board sends "yxhashdump\n" and then the path on its own line. The path may also
    // follow the command. Both forms must leave the next command alone.
    std::istringstream nextLine("\nmy dir/a.bin \nABOUT\n"), sameLine(" my dir/a.bin\nABOUT\n");
    std::string        rest;

    assert(Command::readPathFromInput(nextLine) == "my dir/a.bin");
    assert(nextLine >> rest && rest == "ABOUT");
    assert(Command::readPathFromInput(sameLine) == "my dir/a.bin");
    assert(sameLine >> rest && rest == "ABOUT");
}

void loadModel_missingPath_keepsNextCommand()
{
    resetProtocolState();

    assertRejectedOnce(dispatch("LOADMODEL\nABOUT\nEND\n"));
}

void loadModel_crlfPath_dropsCarriageReturn()
{
    resetProtocolState();

    auto r = dispatch("LOADMODEL /nonexistent/cmd05 model.bin\r\nABOUT\r\nEND\r\n");

    assertRejectedOnce(r);
    for (const auto &l : r.lines)
        assert(l.find('\r') == std::string::npos);
    assert(r.lines[0].find("cmd05 model.bin") != std::string::npos);
}

// --- Multi-line commands ---------------------------------------------------

void editDatabaseTVD_missingValue_keepsNextCommand()
{
    for (const char *header : {"1 1 0", "1 W 0 0", "", "1 1 0 0x"}) {
        resetProtocolState();

        auto r =
            dispatch(std::string("YXEDITTVDDATABASE ") + header + "\n7,7\n8,8\nDONE\nABOUT\nEND\n");

        assertRejectedOnce(r);
        assert(GP::board->ply() == 0);
    }
}

void editDatabaseText_unterminatedQuote_isRejected()
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});

    auto r = dispatch("YXEDITTEXTDATABASE \"never closed\n8,8\nDONE\n");

    assert(r.errors() == 1 && r.exited);
    assert(GP::board->ply() == 1);
}

void editDatabaseText_guiFraming_readsPosition()
{
    // Yixin-Board sends no newline after the closing quote, and the comment can hold several lines.
    resetProtocolState();

    auto r =
        dispatch("yxedittextdatabase \"line one\ndone \\\"two\\\"\"7,7\n8,8\ndone\nABOUT\nEND\n");

    assert(r.errors() == 0 && r.abouts() == 1);
    assert(GP::board->ply() == 2);
}

void getPosition_brokenStream_returns()
{
    resetProtocolState();

    assert(dispatchBroken("YXBOARD\n7,7,1\n") & std::ios_base::badbit);
}

void getBlock_brokenStream_returns()
{
    resetProtocolState();

    assert(dispatchBroken("YXBLOCK\n7,7\n") & std::ios_base::badbit);
}

void getBlock_wrongSeparator_rejected()
{
    resetProtocolState();

    auto r = dispatch("YXBLOCK\n7;7\n8,8\nDONE\nABOUT\nEND\n");

    assertRejectedOnce(r);
    assert(GP::options.blockMoves == std::vector<Pos> {(Pos {8, 8})});
}

void analyzeMoves_brokenStream_returns()
{
    resetProtocolState();

    assert(dispatchBroken("YXANALZ\n7;7\n") & std::ios_base::badbit);
}

// --- runProtocol -----------------------------------------------------------

void runProtocol_badInputThenAboutThenEnd_recoversOnce()
{
    for (const char *line : {"INFO TIMEOUT_TURN abc",
                             "INFO MAX_NODE x",
                             "INFO MAX_DEPTH 3000000000",
                             "TURN a,b",
                             "YXNBEST q",
                             "INFO RULE",
                             "START",
                             "TURN",
                             "TURN 3,",
                             "TAKEBACK q",
                             "YXVCN q"}) {
        resetProtocolState();
        assertRejectedOnce(dispatch(std::string(line) + "\nABOUT\nEND\n"));
    }
}

void runProtocol_badLineAtEOF_exits()
{
    for (const char *text : {"INFO MAX_DEPTH abc",
                             "INFO MAX_DEPTH abc\n",
                             "INFO MAX_DEPTH ",
                             "TURN 3,",
                             "YXNBEST q",
                             "START x"}) {
        resetProtocolState();

        auto r = dispatch(text);

        assert(r.exited && r.errors() == 1 && r.lines.size() == 1);
        assert(!r.searched);
    }
}

void runProtocol_thinking_dropsWholeLine()
{
    resetProtocolState();
    GP::thinking = true;
    ClientSink sink(/*holdWhileThinking=*/false);

    std::string rest;
    {
        ScopedCoutBuf out(&sink);
        ScopedCin     cin("INFO MAX_DEPTH abc BEGIN\nABOUT\n");
        assert(!GP::runProtocol());
        std::cin >> rest;
    }
    GP::thinking = false;

    assert(sink.lines().empty());
    assert(rest == "ABOUT");
}

void runProtocol_stopDuringSearch_stillStops()
{
    resetProtocolState();
    GP::options.maxDepth = 99;
    ClientSink sink(/*holdWhileThinking=*/false);

    // No wait between the commands: without the STOP this search would not end.
    {
        ScopedCoutBuf out(&sink);
        ScopedCin     cin("BOARD\n7,7,2\n8,8,1\n7,9,2\nDONE\nSTOP\nABOUT\n");
        assert(!GP::runProtocol());
        assert(!GP::runProtocol());
        Search::Engine.waitForIdle();
        assert(!GP::runProtocol());
    }

    assert(sink.moveLines().size() == 1);
    assert(sink.lines().back().compare(0, 5, "name=") == 0);
}

void runProtocol_stopWithArguments_dropsLine()
{
    for (const char *line : {"STOP BEGIN", "YXSTOP BEGIN"}) {
        resetProtocolState();
        assertAcceptedQuietly(dispatch(std::string(line) + "\nABOUT\nEND\n"));
    }
}

void runProtocol_boardThenAbout_preservesFraming()
{
    // The body may start on the command line, and a command may follow DONE.
    for (const char *text : {"YXBOARD\n7,7,1\n8,8,2\nDONE\nABOUT\nEND\n",
                             "YXBOARD 7,7,1 8,8,2 DONE ABOUT\nEND\n",
                             "yxboard\r\n7,7,1\r\n8,8,2\r\ndone\r\nABOUT\r\nEND\r\n"}) {
        resetProtocolState();

        assertAcceptedQuietly(dispatch(text));

        assert(GP::board->ply() == 2);
    }
}

void runProtocol_unknownCommandWithArguments_dropsLine()
{
    resetProtocolState();

    auto r = dispatch("FOO 1 BEGIN\nABOUT\nEND\n");

    assertRejectedOnce(r);
    assert(r.count("ERROR Unknown command: FOO") == 1);
}

void runProtocol_unknownCommandInGuiMode_isSilent()
{
    resetProtocolState();
    GP::GUIMode = true;

    auto r = dispatch("FOO 1 BEGIN\nABOUT\nEND\n");

    GP::GUIMode = false;
    assertAcceptedQuietly(r);
}

void runProtocol_extraInputAfterCommand_isDropped()
{
    resetProtocolState();
    GP::board->move(GP::options.rule, Pos {7, 7});

    auto r = dispatch("RESTART BEGIN\nABOUT\nEND\n");

    assert(r.oks() == 1 && r.errors() == 0 && !r.searched);
    assert(r.abouts() == 1);
}

void runProtocol_noBoard_dropsArguments()
{
    for (const char *line :
         {"TURN 7,7", "TAKEBACK 7,7", "YXNBEST 3", "YXVCN 2", "YXBALANCEONE 0", "BEGIN"}) {
        resetProtocolState();
        GP::board.reset();

        auto r = dispatch(std::string(line) + "\nABOUT\nEND\n");

        assertRejectedOnce(r);
        assert(r.count("ERROR No game has been started.") == 1);
    }
    resetProtocolState();
}

void runProtocol_noBoardMultiLine_dropsBody()
{
    for (const char *head : {"BOARD",
                             "YXBOARD",
                             "YXBLOCK",
                             "YXBLOCKUNDO",
                             "YXANALZ",
                             "SWAP2BOARD",
                             "YXQUERYDATABASEALL",
                             "YXQUERYDATABASEONE",
                             "YXQUERYDATABASETEXT",
                             "YXQUERYDATABASEALLT",
                             "YXEDITTVDDATABASE 1 1 0 0",
                             "YXDELETEDATABASEONE",
                             "YXDELETEDATABASEALL wl",
                             "YXDELETEDATABASEALLPASS"}) {
        resetProtocolState();
        GP::board.reset();

        auto r = dispatch(std::string(head) + "\n7,7\n8,8\nDONE\nABOUT\nEND\n");

        assertRejectedOnce(r);
        assert(r.count("ERROR No game has been started.") == 1);
    }
    resetProtocolState();
}

void runProtocol_noBoardEditText_dropsQuotedText()
{
    resetProtocolState();
    GP::board.reset();

    auto r = dispatch("yxedittextdatabase \"all\ndone BEGIN\"done\nABOUT\nEND\n");

    assertRejectedOnce(r);
    resetProtocolState();
}

void runProtocol_noBoardEditLabel_dropsHeaderLine()
{
    resetProtocolState();
    GP::board.reset();

    auto r = dispatch("yxeditlabeldatabase 7,7 done\n8,8\ndone\nABOUT\nEND\n");

    assertRejectedOnce(r);
    resetProtocolState();
}

void runProtocol_failedStream_recovers()
{
    resetProtocolState();
    ScopedCoutCapture out;
    ScopedCin         cin("leftover BEGIN\nABOUT\n");
    std::cin.setstate(std::ios_base::failbit);

    assert(!GP::runProtocol());

    assert(out.str().compare(0, 5, "name=") == 0);
    assert(std::cin.good());
}

void runProtocol_brokenStream_exits()
{
    resetProtocolState();
    ScopedCoutCapture out;
    BrokenBuf         broken("");
    ScopedCin         cin("");
    std::cin.rdbuf(&broken);

    assert(GP::runProtocol());
    assert(out.str().empty());
}

}  // namespace

void runGomocupTests()
{
    RUN_TEST(test_runProtocol_commandWhileThinking_isDropped);
    RUN_TEST(test_think_moveFlushedToClient_thinkingAlreadyCleared);
    RUN_TEST(test_runProtocol_boardSentRightAfterMove_isProcessed);
    RUN_TEST(start_boardSizeChanged_clearsTranspositionTable);
    RUN_TEST(start_sameBoardSize_keepsTranspositionTable);
    RUN_TEST(restart_keepsTranspositionTable);
    RUN_TEST(searchMain_threadCountChangedAfterStart_rebuildsReductionTable);
    RUN_TEST(getOption_unknownKeyWithValues_nextCommandRuns);
    RUN_TEST(getOption_unknownKeyWithCommandAsValue_doesNotRunIt);
    RUN_TEST(getOption_missingKey_preservesNextLine);
    RUN_TEST(getOption_missingNumber_preservesNextLine);
    RUN_TEST(getOption_overflow_keepsOldDepth);
    RUN_TEST(getOption_numericSuffix_keepsOldValue);
    RUN_TEST(getOption_malformedMemory_doesNotResize);
    RUN_TEST(getOption_missingSearchType_doesNotSwitch);
    RUN_TEST(getOption_unknownSearchType_keepsSearcher);
    RUN_TEST(getOption_invalidRule_preservesBoard);
    RUN_TEST(getOption_ponderAlias_setsPondering);
    RUN_TEST(getOption_maxNodeMinusOne_unlimited);
    RUN_TEST(getOption_maxNodeUint64Max_unlimited);
    RUN_TEST(getOption_unlimitedTimeLeft_isAccepted);
    RUN_TEST(getOption_negativeTimeLeft_isAccepted);
    RUN_TEST(getOption_crlfNumber_isAccepted);
    RUN_TEST(getOption_maxMovesOverflow_keepsOldValue);
    RUN_TEST(getOption_folderWithSpaces_consumesLine);
    RUN_TEST(getOption_emptyFolder_isQuiet);
    RUN_TEST(getOption_tuningOption_usesOnlyThisLine);
    RUN_TEST(tryReadOption_invalidTuningValue_keepsPrevious);
    RUN_TEST(tryReadOption_fractionalValue_roundsInteger);
    RUN_TEST(start_missingSize_keepsBoardAndNextLine);
    RUN_TEST(start_overflow_noRestart);
    RUN_TEST(rectStart_missingCoordinate_oneDiagnostic);
    RUN_TEST(takeBack_badCoordinate_noUndo);
    RUN_TEST(takeBack_wrongSeparator_noUndo);
    RUN_TEST(takeBack_validOrPassCoordinate_undoes);
    RUN_TEST(turn_truncatedCoordinate_noSearch);
    RUN_TEST(turn_wrongSeparator_rejected);
    RUN_TEST(turn_trailingInput_rejected);
    RUN_TEST(turn_outOfRange_noBoardChange);
    RUN_TEST(turn_crlfCoordinate_searches);
    RUN_TEST(nbest_badCount_noSearch);
    RUN_TEST(nbest_countOutOfRange_noSearch);
    RUN_TEST(nbest_validCount_searches);
    RUN_TEST(searchVCN_missingLevel_noSearch);
    RUN_TEST(balance_invalidTarget_keepsWhitelist);
    RUN_TEST(parseLegalCoord_truncatedTurn_rejects);
    RUN_TEST(parseLegalCoord_wrongSeparator_rejects);
    RUN_TEST(parseLegalCoord_oversizedCoordinate_rejects);
    RUN_TEST(parseLegalCoord_passAndSpaces_areAccepted);
    RUN_TEST(parseLegalCoord_boardPrefix_preservesPlayer);
    RUN_TEST(readPathFromInput_pathOnNextLine_isAccepted);
    RUN_TEST(loadModel_missingPath_keepsNextCommand);
    RUN_TEST(loadModel_crlfPath_dropsCarriageReturn);
    RUN_TEST(editDatabaseTVD_missingValue_keepsNextCommand);
    RUN_TEST(editDatabaseText_unterminatedQuote_isRejected);
    RUN_TEST(editDatabaseText_guiFraming_readsPosition);
    RUN_TEST(getPosition_brokenStream_returns);
    RUN_TEST(getBlock_brokenStream_returns);
    RUN_TEST(getBlock_wrongSeparator_rejected);
    RUN_TEST(analyzeMoves_brokenStream_returns);
    RUN_TEST(runProtocol_badInputThenAboutThenEnd_recoversOnce);
    RUN_TEST(runProtocol_badLineAtEOF_exits);
    RUN_TEST(runProtocol_thinking_dropsWholeLine);
    RUN_TEST(runProtocol_stopDuringSearch_stillStops);
    RUN_TEST(runProtocol_stopWithArguments_dropsLine);
    RUN_TEST(runProtocol_boardThenAbout_preservesFraming);
    RUN_TEST(runProtocol_unknownCommandWithArguments_dropsLine);
    RUN_TEST(runProtocol_unknownCommandInGuiMode_isSilent);
    RUN_TEST(runProtocol_extraInputAfterCommand_isDropped);
    RUN_TEST(runProtocol_noBoard_dropsArguments);
    RUN_TEST(runProtocol_noBoardMultiLine_dropsBody);
    RUN_TEST(runProtocol_noBoardEditText_dropsQuotedText);
    RUN_TEST(runProtocol_noBoardEditLabel_dropsHeaderLine);
    RUN_TEST(runProtocol_failedStream_recovers);
    RUN_TEST(runProtocol_brokenStream_exits);
}
