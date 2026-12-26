/*
 *  Rapfi, a Gomoku/Renju playing engine supporting piskvork protocol.
 *  Copyright (C) 2024  Rapfi developers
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

// PERF-07 tests (docs/todo/PERF-07-board-move-unroll-and-mcts-path.md):
// - Board::move/undo<R, EVALUATOR_ONLY> matches NORMAL on all non-classical state and evaluator
//   hooks across FREESTYLE, STANDARD, and RENJU (including passes), while skipping valueBlack.
// - Non-classical MoveTypes (NO_EVAL, NO_EVAL_MULTI, EVALUATOR_ONLY) match full PCODE lookups when
//   only a single color's line pattern changes, including Renju FORBID and border/corner cells.
// - Tactical tie overwrite order in StateInfo::lastPattern4Move is preserved across the 4-dir walk.
// - Search::MCTS::mctsChildNodeKey matches materialized mctsNodeKey across all 3 rules, VCN modes,
//   odd/even root sides, and roots with prior passes (non-zero rootDefenderPasses).
// - MCTS searchNode does not materialize the child board on a transposition hit before probing the
//   node table, while preserving exact graph keys, visits, and terminal values.

#include "testutil.h"

#include "../core/hash.h"
#include "../core/pos.h"
#include "../core/random.h"
#include "../core/types.h"
#include "../eval/evaluator.h"
#include "../eval/scoretables.h"
#include "../game/board.h"
#include "../game/pattern.h"
#include "../search/mcts/node.h"
#include "../search/mcts/searcher.h"
#include "../search/searchcommon.h"
#include "../search/searchengine.h"
#include "../search/searchthread.h"
#include "../search/vcn.h"

#ifdef USE_AVX512
    #include "../game/linebatch.h"
#endif

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unordered_set>
#include <vector>

using namespace Search;
using namespace Search::MCTS;

namespace {

// ----------------------------------------------------------------------------------------------
// Helpers: board snapshot & recording evaluator for MoveType parity checks

struct EvalHookEvent
{
    enum Kind : uint8_t {
        INIT_EMPTY,
        BEFORE_MOVE,
        AFTER_MOVE,
        BEFORE_UNDO,
        AFTER_UNDO,
        AFTER_PASS,
        AFTER_UNDO_PASS,
    } kind;
    Pos   pos;
    Color sideToMove;
    int   ply;

    bool operator==(const EvalHookEvent &o) const
    {
        return kind == o.kind && pos == o.pos && sideToMove == o.sideToMove && ply == o.ply;
    }
};

class RecordingEvaluator : public Evaluation::Evaluator
{
public:
    std::vector<EvalHookEvent> *log;

    RecordingEvaluator(int boardSize, Rule rule, std::vector<EvalHookEvent> *eventLog)
        : Evaluator(boardSize, rule)
        , log(eventLog)
    {}

    void initEmptyBoard() override
    {
        if (log)
            log->push_back({EvalHookEvent::INIT_EMPTY, Pos::NONE, BLACK, 0});
    }
    void beforeMove(const Board &board, Pos pos) override
    {
        if (log)
            log->push_back({EvalHookEvent::BEFORE_MOVE, pos, board.sideToMove(), board.ply()});
    }
    void afterMove(const Board &board, Pos pos) override
    {
        if (log)
            log->push_back({EvalHookEvent::AFTER_MOVE, pos, board.sideToMove(), board.ply()});
    }
    void beforeUndo(const Board &board, Pos pos) override
    {
        if (log)
            log->push_back({EvalHookEvent::BEFORE_UNDO, pos, board.sideToMove(), board.ply()});
    }
    void afterUndo(const Board &board, Pos pos) override
    {
        if (log)
            log->push_back({EvalHookEvent::AFTER_UNDO, pos, board.sideToMove(), board.ply()});
    }
    void afterPass(const Board &board) override
    {
        if (log)
            log->push_back({EvalHookEvent::AFTER_PASS, Pos::PASS, board.sideToMove(), board.ply()});
    }
    void afterUndoPass(const Board &board) override
    {
        if (log)
            log->push_back(
                {EvalHookEvent::AFTER_UNDO_PASS, Pos::PASS, board.sideToMove(), board.ply()});
    }

    Evaluation::ValueType evaluateValue(const Board &, Evaluation::AccLevel) override
    {
        return Evaluation::ValueType(0.5f, 0.5f, -1.0f);
    }
    void evaluatePolicy(const Board &, Evaluation::PolicyBuffer &, Evaluation::AccLevel) override {}
};

struct BoardSnapshot
{
    HashKey                                        zobrist;
    Color                                          side;
    int                                            ply;
    int                                            nonPassCount;
    int                                            passBlack;
    int                                            passWhite;
    CandArea                                       candArea;
    Pos                                            lastMove;
    Pos                                            lastFlex4[SIDE_NB];
    Pos                                            lastP4[SIDE_NB][3];
    uint16_t                                       p4Count[SIDE_NB][PATTERN4_NB];
    Value                                          valueBlack;
    Bitboard                                       emptyBB;
    Bitboard                                       candIterBB;
    Bitboard                                       emptyCandBB;
    std::array<uint8_t, FULL_BOARD_CELL_COUNT>     p4Pairs;
    std::array<Color, FULL_BOARD_CELL_COUNT>       colors;
    std::array<std::array<uint8_t, 8>, FULL_BOARD_CELL_COUNT> pats;

    static BoardSnapshot capture(const Board &b)
    {
        BoardSnapshot s {};
        s.zobrist      = b.zobristKey();
        s.side         = b.sideToMove();
        s.ply          = b.ply();
        s.nonPassCount = b.nonPassMoveCount();
        s.passBlack    = b.passMoveCountOfSide(BLACK);
        s.passWhite    = b.passMoveCountOfSide(WHITE);
        const StateInfo &st = b.stateInfo();
        s.candArea          = st.candArea;
        s.lastMove          = st.lastMove;
        s.lastFlex4[BLACK]  = st.lastFlex4AttackMove[BLACK];
        s.lastFlex4[WHITE]  = st.lastFlex4AttackMove[WHITE];
        for (Color c : {BLACK, WHITE}) {
            s.lastP4[c][0] = st.lastPattern4(c, C_BLOCK4_FLEX3);
            s.lastP4[c][1] = st.lastPattern4(c, B_FLEX4);
            s.lastP4[c][2] = st.lastPattern4(c, A_FIVE);
            for (int p = 0; p < PATTERN4_NB; ++p)
                s.p4Count[c][p] = st.p4Count[c][p];
        }
        s.valueBlack  = st.valueBlack;
        s.emptyBB     = b.emptyCells();
        s.candIterBB  = b.candidateIterSet();
        s.emptyCandBB = b.emptyCandidates();
        for (int pos = 0; pos < FULL_BOARD_CELL_COUNT; ++pos) {
            Pos p {int16_t(pos)};
            s.p4Pairs[pos] = b.pattern4Pair(p);
            s.colors[pos]  = b.get(p);
            for (int d = 0; d < 4; ++d) {
                s.pats[pos][d]     = uint8_t(b.pattern(p, BLACK, d));
                s.pats[pos][d + 4] = uint8_t(b.pattern(p, WHITE, d));
            }
        }
        return s;
    }

    static bool matchesIgnoringValueBlack(const BoardSnapshot &a, const BoardSnapshot &b)
    {
        if (a.zobrist != b.zobrist || a.side != b.side || a.ply != b.ply
            || a.nonPassCount != b.nonPassCount || a.passBlack != b.passBlack
            || a.passWhite != b.passWhite || a.lastMove != b.lastMove)
            return false;
        if (a.candArea.x0 != b.candArea.x0 || a.candArea.y0 != b.candArea.y0
            || a.candArea.x1 != b.candArea.x1 || a.candArea.y1 != b.candArea.y1)
            return false;
        for (Color c : {BLACK, WHITE}) {
            if (a.lastFlex4[c] != b.lastFlex4[c])
                return false;
            for (int i = 0; i < 3; ++i)
                if (a.lastP4[c][i] != b.lastP4[c][i])
                    return false;
            for (int p = 0; p < PATTERN4_NB; ++p)
                if (a.p4Count[c][p] != b.p4Count[c][p])
                    return false;
        }
        if (std::memcmp(&a.emptyBB, &b.emptyBB, sizeof(Bitboard)) != 0)
            return false;
        if (std::memcmp(&a.candIterBB, &b.candIterBB, sizeof(Bitboard)) != 0)
            return false;
        if (std::memcmp(&a.emptyCandBB, &b.emptyCandBB, sizeof(Bitboard)) != 0)
            return false;
        return a.p4Pairs == b.p4Pairs && a.colors == b.colors && a.pats == b.pats;
    }
};

/// Recompute Pattern4 of every empty cell directly from PatternConfig::pcodeTable<R, C>() and
/// compare with board.pattern4Pair(pos) and p4Count.
template <Rule R>
void assertPattern4MatchesFullPcodeTable(const Board &board)
{
    uint16_t counts[SIDE_NB][PATTERN4_NB] = {};
    FOR_EVERY_EMPTY_POS(&board, pos)
    {
        Pattern pb0 = board.pattern(pos, BLACK, 0);
        Pattern pb1 = board.pattern(pos, BLACK, 1);
        Pattern pb2 = board.pattern(pos, BLACK, 2);
        Pattern pb3 = board.pattern(pos, BLACK, 3);
        Pattern pw0 = board.pattern(pos, WHITE, 0);
        Pattern pw1 = board.pattern(pos, WHITE, 1);
        Pattern pw2 = board.pattern(pos, WHITE, 2);
        Pattern pw3 = board.pattern(pos, WHITE, 3);

        Pattern4 refBlack =
            PatternConfig::pcodeTable<R, BLACK>()[pb0][pb1][pb2][pb3].pattern4();
        Pattern4 refWhite =
            PatternConfig::pcodeTable<R, WHITE>()[pw0][pw1][pw2][pw3].pattern4();
        assert(board.pattern4(pos, BLACK) == refBlack);
        assert(board.pattern4(pos, WHITE) == refWhite);
        counts[BLACK][refBlack]++;
        counts[WHITE][refWhite]++;
    }
    for (Color c : {BLACK, WHITE})
        for (int p = 0; p < PATTERN4_NB; ++p)
            assert(board.p4Count(c, Pattern4(p)) == counts[c][p]);
}

/// Bind a RecordingEvaluator to the engine's main thread and construct a Board hooked to it.
struct BoundBoardFixture
{
    size_t                     savedThreads;
    std::vector<EvalHookEvent> events;

    BoundBoardFixture(int boardSize, Rule rule)
    {
        Search::Engine.waitForIdle();
        savedThreads = Search::Engine.size();
        Search::Engine.setNumThreads(1);
        auto *logPtr = &events;
        Search::Engine.setupEvaluator([logPtr](int bs, Rule r, Numa::NumaNodeId) {
            return std::make_unique<RecordingEvaluator>(bs, r, logPtr);
        });
        Board seed(boardSize, CandidateRange::SQUARE3_LINE4);
        seed.newGame(rule);
        SearchOptions opts;
        opts.rule = {rule, GameRule::FREEOPEN};
        Search::Engine.ctx.options = opts;
        Search::Engine.main()->setBoardAndEvaluator(seed, false);
        events.clear();
    }

    ~BoundBoardFixture()
    {
        Search::Engine.waitForIdle();
        Search::Engine.setupEvaluator(nullptr);
        Search::Engine.setNumThreads(savedThreads);
    }

    Board &board() { return *Search::Engine.main()->board; }
};

std::vector<Pos> generateDeterministicRandomMoves(int boardSize, int count, uint64_t seed)
{
    std::vector<Pos> all;
    all.reserve(boardSize * boardSize);
    for (int y = 0; y < boardSize; ++y)
        for (int x = 0; x < boardSize; ++x)
            all.push_back(Pos(x, y));

    PRNG prng(seed);
    for (size_t i = all.size(); i > 1; --i) {
        size_t j = prng() % i;
        std::swap(all[i - 1], all[j]);
    }
    all.resize(std::min<size_t>(count, all.size()));
    return all;
}

// ----------------------------------------------------------------------------------------------
// Test 1: Board::move/undo<R, EVALUATOR_ONLY> vs NORMAL across all 3 rules

template <Rule R>
void verifyEvaluatorOnlyMatchesNormalForRule(uint64_t seed)
{
    // Arrange: 100 deterministic random moves covering interior, edge, and corner cells.
    const std::vector<Pos> moves = generateDeterministicRandomMoves(15, 100, seed);
    std::vector<BoardSnapshot> normalSnaps;
    std::vector<EvalHookEvent> normalEvents;
    {
        BoundBoardFixture fx(15, R);
        Board            &b = fx.board();
        normalSnaps.push_back(BoardSnapshot::capture(b));
        for (Pos m : moves) {
            b.move<R, Board::MoveType::NORMAL>(m);
            normalSnaps.push_back(BoardSnapshot::capture(b));
        }
        for (size_t i = 0; i < moves.size(); ++i) {
            b.undo<R, Board::MoveType::NORMAL>();
            normalSnaps.push_back(BoardSnapshot::capture(b));
        }
        normalEvents = fx.events;
    }

    // Act: replay the identical move & undo sequence with EVALUATOR_ONLY (both templated and
    // dynamic-dispatch rule overloads).
    std::vector<BoardSnapshot> evalOnlySnaps;
    std::vector<EvalHookEvent> evalOnlyEvents;
    Value                      initialValueBlack = VALUE_ZERO;
    bool                       anyNormalValueChanged = false;
    {
        BoundBoardFixture fx(15, R);
        Board            &b = fx.board();
        initialValueBlack   = b.stateInfo().valueBlack;
        evalOnlySnaps.push_back(BoardSnapshot::capture(b));
        for (size_t idx = 0; idx < moves.size(); ++idx) {
            if (idx % 2 == 0)
                b.move<R, Board::MoveType::EVALUATOR_ONLY>(moves[idx]);
            else
                b.move<Board::MoveType::EVALUATOR_ONLY>(R, moves[idx]);
            evalOnlySnaps.push_back(BoardSnapshot::capture(b));
        }
        for (size_t idx = 0; idx < moves.size(); ++idx) {
            if (idx % 2 == 0)
                b.undo<R, Board::MoveType::EVALUATOR_ONLY>();
            else
                b.undo<Board::MoveType::EVALUATOR_ONLY>(R);
            evalOnlySnaps.push_back(BoardSnapshot::capture(b));
        }
        evalOnlyEvents = fx.events;
    }

    // Assert: every non-classical board field and every evaluator hook matches NORMAL byte-for-byte,
    // while EVALUATOR_ONLY skips updating valueBlack.
    assert(normalSnaps.size() == evalOnlySnaps.size());
    for (size_t i = 0; i < normalSnaps.size(); ++i) {
        assert(BoardSnapshot::matchesIgnoringValueBlack(normalSnaps[i], evalOnlySnaps[i]));
        assert(evalOnlySnaps[i].valueBlack == initialValueBlack);
        if (normalSnaps[i].valueBlack != initialValueBlack)
            anyNormalValueChanged = true;
    }
    assert(anyNormalValueChanged);
    assert(normalEvents == evalOnlyEvents);
}

void boardMove_evaluatorOnly_matchesNormalOnAllPatternsP4CountsZobristAndCandidates()
{
    verifyEvaluatorOnlyMatchesNormalForRule<FREESTYLE>(0x123456789abcdef0ULL);
    verifyEvaluatorOnlyMatchesNormalForRule<STANDARD>(0x23456789abcdef01ULL);
    verifyEvaluatorOnlyMatchesNormalForRule<RENJU>(0x3456789abcdef012ULL);
}

// ----------------------------------------------------------------------------------------------
// Test 2: Unchanged-single-color PCODE skip in NO_EVAL / NO_EVAL_MULTI / EVALUATOR_ONLY

template <Rule R>
void verifySingleColorPatternChangeForRule()
{
    // Arrange: build positions where placing one stone alters ONLY Black's line pattern at some
    // empty cells (White stays DEAD or unchanged) and ONLY White's line pattern at others, plus
    // corners/edges and (for RENJU) double-three / double-four / overline FORBID cells.
    const std::vector<Pos> script = {
        Pos(0, 0),   Pos(14, 14),  // corners
        Pos(0, 1),   Pos(14, 13),  // edge neighbours
        Pos(7, 7),   Pos(7, 12),   // separated clusters (single-color changes on opposite sides)
        Pos(8, 7),   Pos(8, 12),
        Pos(6, 8),   Pos(6, 11),
        Pos(8, 8),   Pos(8, 11),
        Pos(7, 9),   Pos(7, 10),
        Pos(9, 7),   Pos(9, 12),
        Pos(5, 7),   Pos(5, 12),
        Pos(7, 6),   Pos(6, 12),
        Pos(7, 8),   Pos(10, 12),  // triggers tactical patterns and Renju FORBID around center
        Pos(1, 0),   Pos(13, 14),
        Pos(2, 0),   Pos(12, 14),
    };

    Board ref(15, CandidateRange::SQUARE3_LINE4);
    Board noEval(15, CandidateRange::SQUARE3_LINE4);
    Board evalOnly(15, CandidateRange::SQUARE3_LINE4);
    ref.newGame<R>();
    noEval.newGame<R>();
    evalOnly.newGame<R>();

    int singleColorBlackOnlyChanges = 0;
    int singleColorWhiteOnlyChanges = 0;
    int bothColorChanges            = 0;

    // Act & Assert: step through every move, confirming we actually hit all 3 equivalence
    // partitions (black-only changed, white-only changed, both changed) and that NO_EVAL,
    // EVALUATOR_ONLY, and full PCODE recomputation agree at every cell.
    for (Pos m : script) {
        BoardSnapshot before = BoardSnapshot::capture(ref);
        ref.move<R, Board::MoveType::NORMAL>(m);
        noEval.move<R, Board::MoveType::NO_EVAL>(m);
        evalOnly.move<R, Board::MoveType::EVALUATOR_ONLY>(m);

        BoardSnapshot sRef      = BoardSnapshot::capture(ref);
        BoardSnapshot sNoEval   = BoardSnapshot::capture(noEval);
        BoardSnapshot sEvalOnly = BoardSnapshot::capture(evalOnly);
        assert(BoardSnapshot::matchesIgnoringValueBlack(sRef, sNoEval));
        assert(BoardSnapshot::matchesIgnoringValueBlack(sRef, sEvalOnly));
        assertPattern4MatchesFullPcodeTable<R>(noEval);
        assertPattern4MatchesFullPcodeTable<R>(evalOnly);

        FOR_EVERY_EMPTY_POS(&ref, p)
        {
            for (int d = 0; d < 4; ++d) {
                bool bChg = before.pats[p][d] != sRef.pats[p][d];
                bool wChg = before.pats[p][d + 4] != sRef.pats[p][d + 4];
                if (bChg && !wChg)
                    singleColorBlackOnlyChanges++;
                else if (!bChg && wChg)
                    singleColorWhiteOnlyChanges++;
                else if (bChg && wChg)
                    bothColorChanges++;
            }
        }
    }

    // Confirm all three single/both-color partitions were exercised.
    assert(singleColorBlackOnlyChanges > 0);
    assert(singleColorWhiteOnlyChanges > 0);
    assert(bothColorChanges > 0);

    // Also exercise NO_EVAL_MULTI (used by Renju checkForbiddenPoint) on empty cells, including
    // probing FORBID cells when R == RENJU.
    if constexpr (R == RENJU) {
        for (Pos probe : {Pos(6, 6), Pos(9, 8), Pos(3, 0)}) {
            if (!ref.isEmpty(probe))
                continue;
            // Confirm checkForbiddenPoint agrees between NORMAL-maintained and NO_EVAL-maintained
            // boards.
            assert(ref.checkForbiddenPoint(probe) == noEval.checkForbiddenPoint(probe));

            Board multi(15, CandidateRange::SQUARE3_LINE4);
            multi.copyPositionFrom(noEval);
            const Color sideBefore = multi.sideToMove();
            multi.move<RENJU, Board::MoveType::NO_EVAL_MULTI>(probe);
            assert(multi.sideToMove() == sideBefore);
            assertPattern4MatchesFullPcodeTable<RENJU>(multi);
            multi.undo<RENJU, Board::MoveType::NO_EVAL_MULTI>();
            assert(multi.sideToMove() == sideBefore);
            assert(BoardSnapshot::matchesIgnoringValueBlack(BoardSnapshot::capture(noEval),
                                                            BoardSnapshot::capture(multi)));
        }
    }

    // Full undo back to empty board must restore exact parity on every step.
    for (size_t i = 0; i < script.size(); ++i) {
        ref.undo<R, Board::MoveType::NORMAL>();
        noEval.undo<R, Board::MoveType::NO_EVAL>();
        evalOnly.undo<R, Board::MoveType::EVALUATOR_ONLY>();
        assert(BoardSnapshot::matchesIgnoringValueBlack(BoardSnapshot::capture(ref),
                                                        BoardSnapshot::capture(noEval)));
        assert(BoardSnapshot::matchesIgnoringValueBlack(BoardSnapshot::capture(ref),
                                                        BoardSnapshot::capture(evalOnly)));
    }
}

void boardMove_noEvalUnchangedSingleColor_matchesFullPcodeLookup()
{
    verifySingleColorPatternChangeForRule<FREESTYLE>();
    verifySingleColorPatternChangeForRule<STANDARD>();
    verifySingleColorPatternChangeForRule<RENJU>();
}

// ----------------------------------------------------------------------------------------------
// Test 3: Pass handling with EVALUATOR_ONLY

template <Rule R>
void verifyPassWithEvaluatorOnlyForRule()
{
    const std::vector<Pos> seq = {
        Pos(7, 7),
        Pos::PASS,
        Pos(8, 8),
        Pos(6, 7),
        Pos::PASS,
        Pos::PASS,
        Pos(7, 8),
    };

    std::vector<BoardSnapshot> normalSnaps;
    std::vector<EvalHookEvent> normalEvents;
    {
        BoundBoardFixture fx(15, R);
        Board            &b = fx.board();
        for (Pos m : seq) {
            b.move<R, Board::MoveType::NORMAL>(m);
            normalSnaps.push_back(BoardSnapshot::capture(b));
        }
        for (size_t i = 0; i < seq.size(); ++i) {
            b.undo<R, Board::MoveType::NORMAL>();
            normalSnaps.push_back(BoardSnapshot::capture(b));
        }
        normalEvents = fx.events;
    }

    std::vector<BoardSnapshot> evalOnlySnaps;
    std::vector<EvalHookEvent> evalOnlyEvents;
    {
        BoundBoardFixture fx(15, R);
        Board            &b = fx.board();
        for (Pos m : seq) {
            b.move<R, Board::MoveType::EVALUATOR_ONLY>(m);
            evalOnlySnaps.push_back(BoardSnapshot::capture(b));
        }
        for (size_t i = 0; i < seq.size(); ++i) {
            b.undo<R, Board::MoveType::EVALUATOR_ONLY>();
            evalOnlySnaps.push_back(BoardSnapshot::capture(b));
        }
        evalOnlyEvents = fx.events;
    }

    int afterPassCount     = 0;
    int afterUndoPassCount = 0;
    for (const auto &ev : evalOnlyEvents) {
        if (ev.kind == EvalHookEvent::AFTER_PASS)
            afterPassCount++;
        if (ev.kind == EvalHookEvent::AFTER_UNDO_PASS)
            afterUndoPassCount++;
    }

    assert(afterPassCount == 3);
    assert(afterUndoPassCount == 3);
    assert(normalEvents == evalOnlyEvents);
    assert(normalSnaps.size() == evalOnlySnaps.size());
    for (size_t i = 0; i < normalSnaps.size(); ++i)
        assert(BoardSnapshot::matchesIgnoringValueBlack(normalSnaps[i], evalOnlySnaps[i]));
}

void boardMove_passWithEvaluatorOnly_invokesAfterPassAndAfterUndoPass()
{
    verifyPassWithEvaluatorOnlyForRule<FREESTYLE>();
    verifyPassWithEvaluatorOnlyForRule<STANDARD>();
    verifyPassWithEvaluatorOnlyForRule<RENJU>();
}

// ----------------------------------------------------------------------------------------------
// Test 4: Tactical tie overwrite order in StateInfo::lastPattern4Move (pins i-outer dir=0..3)

void boardMove_tacticalTieLastPattern4_preservesExactScanOrder()
{
    // Arrange: place Black stones on horizontal (dir 0) and vertical (dir 1) lines through (7,7)
    // so that placing Black at (7,7) creates two A_FIVE cells at DIFFERENT offsets i along
    // different directions:
    //   - horizontal (dir=0): Black at (4,7),(5,7),(6,7) -> (8,7) is at i=+1, dir=0 (A_FIVE)
    //   - vertical   (dir=1): Black at (7,4),(7,5),(7,6) -> (7,8) is at i=+1, dir=1 (A_FIVE)
    //   - horizontal left:    (3,7) is empty -> actually let's place (5,7),(6,7),(9,7) so (8,7)
    //     at (i=+1, dir=0) is A_FIVE, and (7,3),(7,4),(7,6) so (7,5) at (i=-2, dir=1) is A_FIVE!
    // Under i-outer (i=-4..+4, dir=0..3):
    //   i=-2, dir=1 visits (7,5) BEFORE i=+1, dir=0 visits (8,7) => lastPattern4 == (8,7).
    // Under dir-outer (dir=0..3, i=-4..+4):
    //   dir=0 visits (8,7) BEFORE dir=1 visits (7,5) => lastPattern4 would become (7,5)!
    Board b(15, CandidateRange::SQUARE3_LINE4);
    b.newGame<FREESTYLE>();
    // Black at (5,7), (6,7), (9,7), (7,3), (7,4), (7,6); White far away to keep Black to move.
    const std::vector<Pos> setup = {
        Pos(5, 7), Pos(0, 0),
        Pos(6, 7), Pos(0, 1),
        Pos(9, 7), Pos(0, 2),
        Pos(7, 3), Pos(0, 3),
        Pos(7, 4), Pos(0, 4),
        Pos(7, 6), Pos(0, 5),
    };
    for (Pos p : setup)
        b.move<FREESTYLE, Board::MoveType::NORMAL>(p);
    assert(b.sideToMove() == BLACK);

    // Act: play (7,7) creating A_FIVE at (7,5) [i=-2, dir=1] and (8,7) [i=+1, dir=0].
    b.move<FREESTYLE, Board::MoveType::NORMAL>(Pos(7, 7));

    // Assert: both cells are A_FIVE, and i-outer order leaves (8,7) as lastPattern4(BLACK, A_FIVE).
    assert(b.pattern4(Pos(7, 5), BLACK) == A_FIVE);
    assert(b.pattern4(Pos(8, 7), BLACK) == A_FIVE);
    assert(b.p4Count(BLACK, A_FIVE) >= 2);
    assert(b.stateInfo().lastPattern4(BLACK, A_FIVE) == Pos(8, 7));
}

#ifdef USE_AVX512
template <Rule R>
void checkEveryLineIndex()
{
    constexpr int        L = PatternConfig::HalfLineLen<R>;
    constexpr int        N = 1 << (2 * L);
    alignas(64) uint32_t keys[16], indices[16], patterns[16];
    int                  used = 0, count = 0;
    for (int lo = 0; lo < N; ++lo) {
        if (PatternConfig::detail::denseHalfCode<L, false>(lo) < 0)
            continue;
        for (int hi = 0; hi < N; ++hi) {
            if (PatternConfig::detail::denseHalfCode<L, true>(hi) < 0)
                continue;
            keys[used++] = lo | (3u << (2 * L)) | (hi << (2 * L + 2)) | (~0u << (4 * L + 2));
            if (used == 16 || count + used == PatternConfig::DenseKeyCnt<R>) {
                std::fill(keys + used, keys + 16, keys[0]);
                const auto windows = _mm512_load_si512(keys);
                _mm512_store_si512(indices, PatternConfig::denseKeys<R>(windows));
                _mm512_store_si512(patterns, PatternConfig::lookupPatterns<R>(windows));
                for (int i = 0; i < used; ++i) {
                    assert(indices[i] == PatternConfig::denseKey<R>(keys[i]));
                    const Pattern2x scalar = PatternConfig::lookupPattern<R>(keys[i]);
                    assert(patterns[i] == (scalar.patBlack | (scalar.patWhite << 4)));
                }
                count += used;
                used = 0;
            }
        }
    }
    assert(count == PatternConfig::DenseKeyCnt<R>);
}

void patternCodeIndices_distinctNibbles_matchScalarExtraction()
{
    PRNG                 rng(0x77de555f);
    alignas(64) uint32_t rows[16], indices[16];
    for (int i = 0; i < 256; ++i) {
        for (auto &row : rows)
            row = uint32_t(rng());

        _mm512_store_si512(indices, PatternConfig::patternCodeIndices(_mm512_load_si512(rows)));

        for (int lane = 0; lane < 16; ++lane) {
            uint32_t black = 0, white = 0;
            for (int d = 0; d < 4; ++d) {
                const uint32_t byte = rows[lane] >> (d * 8);
                black |= (byte & 15) << (d * 4);
                white |= ((byte >> 4) & 15) << (d * 4);
            }
            assert(indices[lane] == (black | (white << 16)));
        }
    }
}

void denseKeysAndLookupPatterns_allLegalWindows_matchScalarLookup()
{
    checkEveryLineIndex<FREESTYLE>();
    checkEveryLineIndex<STANDARD>();
    checkEveryLineIndex<RENJU>();
}
#endif

template <Rule R>
void checkBoardUpdates(int size)
{
    Board board(size, CandidateRange::SQUARE3_LINE4);
    board.newGame<R>();
    auto moves = generateDeterministicRandomMoves(size, size * size, 0x847acc1 + size);
    for (Pos move : moves) {
        StateInfo expected = board.stateInfo();

        board.move<R>(move);

        Value total = VALUE_ZERO;
        FOR_EVERY_EMPTY_POS(&board, pos)
        {
            for (int dir = 0; dir < 4; ++dir) {
                auto line = PatternConfig::lookupPattern<R>(board.getKeyAt<R>(pos, dir));
                assert(board.pattern(pos, BLACK, dir) == line.patBlack);
                assert(board.pattern(pos, WHITE, dir) == line.patWhite);
            }
            total += Evaluation::getValueBlack(R, board.pcode<BLACK>(pos), board.pcode<WHITE>(pos));
        }
        assert(board.stateInfo().valueBlack == total);
        assertPattern4MatchesFullPcodeTable<R>(board);

        constexpr int L = PatternConfig::HalfLineLen<R>;
        for (int i = -L; i <= L; ++i)
            for (Direction dir : DIRECTION) {
                Pos p = move + dir * i;
                if (board.isEmpty(p))
                    for (Color c : {BLACK, WHITE})
                        expected.setLastPattern4(c, board.pattern4(p, c), p);
            }
        for (Color c : {BLACK, WHITE})
            for (Pattern4 pat : {C_BLOCK4_FLEX3, B_FLEX4, A_FIVE})
                assert(board.stateInfo().lastPattern4(c, pat) == expected.lastPattern4(c, pat));
    }
}

void boardMove_fullGamesAtBoardLimits_matchScalarWindowsAndEvaluation()
{
    for (int size : {1, 5, 15, MAX_BOARD_SIZE}) {
        checkBoardUpdates<FREESTYLE>(size);
        checkBoardUpdates<STANDARD>(size);
        checkBoardUpdates<RENJU>(size);
    }
}

void boardUndo_occupiedNeighboursOnEveryLine_restoresFrozenPatterns()
{
    Board board(MAX_BOARD_SIZE, CandidateRange::SQUARE3_LINE4);
    board.newGame<RENJU>();
    const Pos center(10, 10);
    for (Direction dir : DIRECTION)
        for (int i : {-5, -2, 1, 4})
            board.move<RENJU>(center + dir * i);
    const auto before = BoardSnapshot::capture(board);

    board.move<RENJU>(center);
    board.undo<RENJU>();

    const auto after = BoardSnapshot::capture(board);
    assert(BoardSnapshot::matchesIgnoringValueBlack(before, after));
    assert(before.valueBlack == after.valueBlack);
}

void boardMove_unchangedWinningNeighbour_refreshesLastFive()
{
    Board board(15, CandidateRange::SQUARE3_LINE4);
    board.newGame<FREESTYLE>();
    // Block both colours between the left endpoint and the later vertical move.
    board.move<FREESTYLE>(Pos(4, 6));
    board.move<FREESTYLE>(Pos(4, 5));
    // Black has two winning endpoints. The last horizontal scan visited the right one last.
    for (int x = 5; x <= 8; ++x) {
        board.move<FREESTYLE>(Pos(x, 7));
        board.move<FREESTYLE>(Pos(x, 0));
    }
    const Pos left(4, 7);
    assert(board.stateInfo().lastPattern4(BLACK, A_FIVE) == Pos(9, 7));
    const auto oldBlack = board.pattern(left, BLACK, 1);
    const auto oldWhite = board.pattern(left, WHITE, 1);

    board.move<FREESTYLE>(Pos(4, 3));

    assert(board.pattern(left, BLACK, 1) == oldBlack);
    assert(board.pattern(left, WHITE, 1) == oldWhite);
    assert(board.stateInfo().lastPattern4(BLACK, A_FIVE) == left);
}

// ----------------------------------------------------------------------------------------------
// Test 5: mctsChildNodeKey incremental XOR matches materialized mctsNodeKey

void mctsChildNodeKey_incrementalXor_matchesMaterializedBoardKey()
{
    const Rule     rules[]  = {FREESTYLE, STANDARD, RENJU};
    const VCNLevel levels[] = {VCNLevel::None, VCNLevel::VC2, VCNLevel::VC3, VCNLevel::VC4};
    const Color    sides[]  = {BLACK, WHITE};

    // Root prefixes covering:
    //  - even ply, no pass (rootSide == BLACK)
    //  - odd ply, no pass (rootSide == WHITE)
    //  - prior passes by both sides so rootDefenderPasses > 0 AND (rootPly & 1) != rootSide
    const std::vector<std::vector<Pos>> rootPrefixes = {
        {Pos(7, 7), Pos(8, 8)},
        {Pos(7, 7), Pos(8, 8), Pos(7, 8)},
        {Pos(7, 7), Pos::PASS, Pos(8, 8), Pos::PASS, Pos::PASS, Pos(6, 7)},
        {Pos(7, 7), Pos(8, 8), Pos::PASS, Pos(7, 6), Pos::PASS},
    };

    const std::vector<Pos> walkMoves = {
        Pos(9, 7),  Pos(6, 8),  Pos(8, 6),  Pos(5, 7),
        Pos(9, 9),  Pos(4, 6),  Pos(10, 7), Pos(6, 5),
        Pos(7, 9),  Pos(8, 5),  Pos(5, 9),  Pos(9, 5),
    };

    for (Rule r : rules) {
        for (const auto &prefix : rootPrefixes) {
            for (VCNLevel lvl : levels) {
                for (Color attacker : sides) {
                    // Arrange
                    Board board(15, CandidateRange::SQUARE3_LINE4);
                    board.newGame(r);
                    for (Pos p : prefix)
                        board.move(r, p);

                    SearchOptions opts;
                    opts.rule             = {r, GameRule::FREEOPEN};
                    opts.vcnMode.n        = lvl;
                    opts.vcnMode.attacker = attacker;

                    const int     rootDefPasses = board.passMoveCountOfSide(~attacker);
                    const Color   rootSide      = board.sideToMove();
                    HashKey       curKey        = mctsNodeKey(board, opts, rootDefPasses);

                    // Act & Assert: walk 12 non-pass edges and verify incremental XOR key matches
                    // materialized mctsNodeKey on every step.
                    for (int ply = 0; ply < int(walkMoves.size()); ++ply) {
                        const Pos   mv   = walkMoves[ply];
                        const Color side = Color(rootSide ^ (ply & 1));
                        assert(board.sideToMove() == side);

                        const HashKey incrementalKey = mctsChildNodeKey(curKey, side, mv);

                        board.move<Board::MoveType::EVALUATOR_ONLY>(r, mv);
                        const HashKey materializedKey = mctsNodeKey(board, opts, rootDefPasses);

                        assert(incrementalKey == materializedKey);
                        curKey = incrementalKey;
                    }
                }
            }
        }
    }
}

// ----------------------------------------------------------------------------------------------
// Test 6: MCTS searchNode transposition hit does not materialize unnecessarily

/// Evaluator that steers a 1T MCTS search into a deterministic diamond transposition:
///   Root -> A -> C -> B  (creates and evaluates terminal node T at ply 3)
///   Root -> B -> C -> A  (links unexplored edge A to existing terminal node T)
/// Tracks how many times Board::move reaches T's Zobrist key via each last move (A vs B).
class DiamondCountingEvaluator : public Evaluation::Evaluator
{
public:
    struct Counters
    {
        HashKey targetHash        = 0;
        Pos     moveA             = Pos::NONE;
        Pos     moveB             = Pos::NONE;
        int     totalAfterMoves   = 0;
        int     materializeViaA   = 0;
        int     materializeViaB   = 0;
        int     evalValueCallsAtT = 0;
    };

    Counters *counters;
    Pos       moveA, moveB, moveC;

    DiamondCountingEvaluator(int boardSize, Rule rule, Counters *c, Pos a, Pos b, Pos cc)
        : Evaluator(boardSize, rule)
        , counters(c)
        , moveA(a)
        , moveB(b)
        , moveC(cc)
    {}

    void initEmptyBoard() override {}

    void afterMove(const Board &board, Pos pos) override
    {
        if (!counters)
            return;
        counters->totalAfterMoves++;
        if (board.zobristKey() == counters->targetHash) {
            if (pos == counters->moveA)
                counters->materializeViaA++;
            else if (pos == counters->moveB)
                counters->materializeViaB++;
        }
    }

    Evaluation::ValueType evaluateValue(const Board &board, Evaluation::AccLevel) override
    {
        if (counters && board.zobristKey() == counters->targetHash)
            counters->evalValueCallsAtT++;
        // Neutral, deterministic value so both branches A and B get explored cleanly.
        return Evaluation::ValueType(0.0f, 0.0f, -1.0f);
    }

    void evaluatePolicy(const Board              &board,
                        Evaluation::PolicyBuffer &policyBuffer,
                        Evaluation::AccLevel) override
    {
        // Give overwhelmingly high logits to {A, B} for Black and {C} for White so the search
        // deterministically builds the diamond A->C->B and B->C->A within a few dozen playouts.
        const Color side = board.sideToMove();
        for (int y = 0; y < boardSize; ++y) {
            for (int x = 0; x < boardSize; ++x) {
                Pos p(x, y);
                if (!policyBuffer.getComputeFlag(x, y))
                    continue;
                float logit = -10.0f;
                if (side == BLACK) {
                    if (p == moveA)
                        logit = 8.0f;  // explored first
                    else if (p == moveB)
                        logit = 7.9f;  // explored right after
                }
                else {
                    if (p == moveC)
                        logit = 12.0f;  // dominant White reply
                }
                policyBuffer(x, y) = logit;
            }
        }
    }
};

/// Find child pointer on `parent` for `move` (or nullptr).
Node *childForMove(Node *parent, Pos move)
{
    if (!parent || parent->isLeaf())
        return nullptr;
    EdgeArray &edges = *parent->getEdges();
    for (uint32_t i = 0; i < edges.numEdges; ++i)
        if (edges[i].getMove() == move)
            return edges[i].getChild();
    return nullptr;
}

/// Walk every reachable node from `node` and assert every stored hash equals mctsNodeKey.
size_t verifyAllGraphHashes(Node                      &node,
                            Board                     &board,
                            const SearchOptions       &opts,
                            int                        rootDefPasses,
                            std::unordered_set<Node *> &seen)
{
    if (!seen.insert(&node).second)
        return 0;
    assert(node.getHash() == mctsNodeKey(board, opts, rootDefPasses));
    size_t count = 1;
    if (EdgeArray *edges = node.getEdges()) {
        for (uint32_t i = 0; i < edges->numEdges; ++i) {
            if (Node *child = (*edges)[i].getChild()) {
                board.move(opts.rule, (*edges)[i].getMove());
                count += verifyAllGraphHashes(*child, board, opts, rootDefPasses, seen);
                board.undo(opts.rule);
            }
        }
    }
    return count;
}

void mctsSearchNode_transpositionHit_doesNotMaterializeUnnecessarily()
{
    // Arrange: quiet 4-stone Freestyle position (Black to move) with maxMoves = rootPly + 3 so
    // both paths A->C->B and B->C->A land on the exact same terminal (draw) transposition node T.
    Board rootBoard(15, CandidateRange::SQUARE3_LINE4);
    rootBoard.newGame(FREESTYLE);
    for (Pos p : {Pos(7, 7), Pos(10, 10), Pos(4, 4), Pos(11, 4)})
        rootBoard.move(FREESTYLE, p);

    const Pos moveA(7, 6);
    const Pos moveB(8, 7);
    const Pos moveC(6, 7);

    // Compute exact expected hash of T = root + {A, C, B}.
    Board targetBoard(15, CandidateRange::SQUARE3_LINE4);
    targetBoard.copyPositionFrom(rootBoard);
    targetBoard.move(FREESTYLE, moveA);
    targetBoard.move(FREESTYLE, moveC);
    targetBoard.move(FREESTYLE, moveB);
    const HashKey targetHash = targetBoard.zobristKey();

    // Sanity check: B -> C -> A produces the identical hash.
    Board altBoard(15, CandidateRange::SQUARE3_LINE4);
    altBoard.copyPositionFrom(rootBoard);
    altBoard.move(FREESTYLE, moveB);
    altBoard.move(FREESTYLE, moveC);
    altBoard.move(FREESTYLE, moveA);
    assert(altBoard.zobristKey() == targetHash);

    DiamondCountingEvaluator::Counters counters;
    counters.targetHash = targetHash;
    counters.moveA      = moveA;
    counters.moveB      = moveB;

    Search::Engine.waitForIdle();
    const size_t savedThreads = Search::Engine.size();
    Search::Engine.setNumThreads(1);
    Search::Engine.setupEvaluator([&counters, moveA, moveB, moveC](int bs, Rule r, Numa::NumaNodeId) {
        return std::make_unique<DiamondCountingEvaluator>(bs, r, &counters, moveA, moveB, moveC);
    });
    Search::Engine.setupSearcher(Search::createSearcher("mcts"));
    Search::Engine.clear(true);

    SearchOptions opts;
    opts.rule                = {FREESTYLE, GameRule::FREEOPEN};
    opts.disableOpeningQuery = true;
    opts.maxNodes            = 120;
    opts.maxMoves            = rootBoard.nonPassMoveCount() + 3;  // ply 3 nodes are terminal draws

    // Act
    {
        ScopedCoutCapture cap;
        Search::Engine.startThinking(rootBoard, opts);
        Search::Engine.waitForIdle();
    }

    auto &searcher = static_cast<MCTSSearcher &>(*Search::Engine.searcher());
    Node *root     = searcher.graph.root;
    Node *nodeA    = childForMove(root, moveA);
    Node *nodeAC   = childForMove(nodeA, moveC);
    Node *nodeACB  = childForMove(nodeAC, moveB);
    Node *nodeB    = childForMove(root, moveB);
    Node *nodeBC   = childForMove(nodeB, moveC);
    Node *nodeBCA  = childForMove(nodeBC, moveA);

    // Assert:
    // 1. Both branches actually linked to the exact same transposition node T in nodeTable.
    assert(nodeACB != nullptr);
    assert(nodeBCA == nodeACB);
    assert(nodeACB->getHash() == targetHash);
    assert(nodeACB->isTerminal());
    assert(nodeACB->getVisits() >= 2);

    // 2. Path 1 (A->C->B) allocated and materialized T once (via moveB).
    //    Path 2 (B->C->A) hit the existing terminal node T in nodeTable BEFORE materializing, so
    //    it NEVER materialized T via moveA!
    assert(counters.materializeViaB == 1);
    assert(counters.materializeViaA == 0);

    // 3. Every reachable node in the graph has the exact mctsNodeKey hash, and the worker board
    //    was cleanly returned to root.
    Board checkBoard(15, CandidateRange::SQUARE3_LINE4);
    checkBoard.copyPositionFrom(rootBoard);
    std::unordered_set<Node *> seen;
    size_t                     nodeCount = verifyAllGraphHashes(*root, checkBoard, opts, 0, seen);
    assert(nodeCount >= 6);
    assert(Search::Engine.main()->board->ply() == rootBoard.ply());
    assert(Search::Engine.main()->board->zobristKey() == rootBoard.zobristKey());

    // Cleanup
    Search::Engine.setupSearcher(Search::createSearcher(""));
    Search::Engine.setupEvaluator(nullptr);
    Search::Engine.setNumThreads(savedThreads);
    Search::Engine.clear(true);
}

// ----------------------------------------------------------------------------------------------
// Test 7: MCTS search in VCN mode from a root with prior passes (odd/even sideToMove mismatch)

class SimpleHashEvaluator : public Evaluation::Evaluator
{
public:
    SimpleHashEvaluator(int boardSize, Rule rule) : Evaluator(boardSize, rule) {}
    void initEmptyBoard() override {}

    Evaluation::ValueType evaluateValue(const Board &board, Evaluation::AccLevel) override
    {
        HashKey h    = board.zobristKey();
        float   win  = float(h & 0xff) / 256.0f;
        float   loss = float((h >> 8) & 0xff) / 256.0f;
        return Evaluation::ValueType(win, loss, -1.0f);
    }

    void evaluatePolicy(const Board &,
                        Evaluation::PolicyBuffer &policyBuffer,
                        Evaluation::AccLevel) override
    {
        for (int i = 0; i < boardSize * boardSize; ++i)
            if (policyBuffer.getComputeFlag(i))
                policyBuffer(i) = float((i * 31) % 13) * 0.1f;
    }
};

void mctsSearchNode_vcnRootWithPriorPasses_allGraphHashesMatchMctsNodeKey()
{
    // Arrange: Freestyle position with a prior defender pass so rootDefenderPasses == 1 and
    // (rootBoard.ply() & 1) != rootBoard.sideToMove().
    Board rootBoard(15, CandidateRange::SQUARE3_LINE4);
    rootBoard.newGame(FREESTYLE);
    for (Pos p : {Pos(7, 7), Pos(8, 8), Pos(7, 8), Pos::PASS, Pos(6, 7), Pos(9, 8)})
        rootBoard.move(FREESTYLE, p);
    assert(rootBoard.ply() == 6);
    assert(rootBoard.sideToMove() == BLACK);
    assert(rootBoard.passMoveCountOfSide(WHITE) == 1);

    Search::Engine.waitForIdle();
    const size_t savedThreads = Search::Engine.size();
    Search::Engine.setNumThreads(1);
    Search::Engine.setupEvaluator([](int bs, Rule r, Numa::NumaNodeId) {
        return std::make_unique<SimpleHashEvaluator>(bs, r);
    });
    Search::Engine.setupSearcher(Search::createSearcher("mcts"));
    Search::Engine.clear(true);

    SearchOptions opts;
    opts.rule                = {FREESTYLE, GameRule::FREEOPEN};
    opts.disableOpeningQuery = true;
    opts.maxNodes            = 400;
    opts.vcnMode.n           = VCNLevel::VC3;
    opts.vcnMode.attacker    = BLACK;

    // Act
    {
        ScopedCoutCapture cap;
        Search::Engine.startThinking(rootBoard, opts);
        Search::Engine.waitForIdle();
    }

    auto &searcher = static_cast<MCTSSearcher &>(*Search::Engine.searcher());
    Node *root     = searcher.graph.root;

    // Assert
    assert(root != nullptr);
    assert(searcher.scratch.rootDefenderPasses == 1);
    Board checkBoard(15, CandidateRange::SQUARE3_LINE4);
    checkBoard.copyPositionFrom(rootBoard);
    std::unordered_set<Node *> seen;
    size_t                     visited = verifyAllGraphHashes(*root, checkBoard, opts, 1, seen);
    assert(visited > 20);
    assert(Search::Engine.main()->board->ply() == rootBoard.ply());
    assert(Search::Engine.main()->board->zobristKey() == rootBoard.zobristKey());

    // Cleanup
    Search::Engine.setupSearcher(Search::createSearcher(""));
    Search::Engine.setupEvaluator(nullptr);
    Search::Engine.setNumThreads(savedThreads);
    Search::Engine.clear(true);
}

}  // namespace

void runBoardMoveMctsPathTests()
{
    std::printf("\n== PERF-07 Board::move & MCTS path ==\n");
    RUN_TEST(boardMove_evaluatorOnly_matchesNormalOnAllPatternsP4CountsZobristAndCandidates);
    RUN_TEST(boardMove_noEvalUnchangedSingleColor_matchesFullPcodeLookup);
    RUN_TEST(boardMove_passWithEvaluatorOnly_invokesAfterPassAndAfterUndoPass);
    RUN_TEST(boardMove_tacticalTieLastPattern4_preservesExactScanOrder);
#ifdef USE_AVX512
    RUN_TEST(denseKeysAndLookupPatterns_allLegalWindows_matchScalarLookup);
    RUN_TEST(patternCodeIndices_distinctNibbles_matchScalarExtraction);
#endif
    RUN_TEST(boardMove_fullGamesAtBoardLimits_matchScalarWindowsAndEvaluation);
    RUN_TEST(boardUndo_occupiedNeighboursOnEveryLine_restoresFrozenPatterns);
    RUN_TEST(boardMove_unchangedWinningNeighbour_refreshesLastFive);
    RUN_TEST(mctsChildNodeKey_incrementalXor_matchesMaterializedBoardKey);
    RUN_TEST(mctsSearchNode_transpositionHit_doesNotMaterializeUnnecessarily);
    RUN_TEST(mctsSearchNode_vcnRootWithPriorPasses_allGraphHashesMatchMctsNodeKey);
}
