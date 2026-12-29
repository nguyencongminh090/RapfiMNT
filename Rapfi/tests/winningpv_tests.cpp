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

// Momoku ec762459 tests/search_tests.cpp, adapted for Rapfi on 2026-12-26
// (P1-09, forced replies, publication and TT generation checks).
// SPDX-License-Identifier: GPL-3.0-only
//
// Copyright (C) 2024-2026 Momoku contributors
//
// This file is part of Momoku.

#include "../command/argutils.h"
#include "../config.h"
#include "../game/board.h"
#include "../search/ab/parameter.h"
#include "../search/ab/searcher.h"
#include "../search/ab/winningpv.h"
#include "../search/hashtable.h"
#include "../search/searchthread.h"
#include "testutil.h"

#include <cassert>

namespace {

using namespace Search;
constexpr auto P109   = "h8e9h10f9h12g9i6m9i7i4i8g8j9j11k9e12l9k5d9l5i12h6j13j4m7";
constexpr auto Forced = "c5d8c6f8c7g8c9o1c10";

std::vector<Pos> moves(const char *s)
{
    return Command::parsePositionString(s, 15, 15);
}

void setup(Board &board, const char *s, Rule rule = RENJU)
{
    board.newGame(rule);
    for (Pos p : moves(s))
        board.move(rule, p);
}

void peek_matchingEntry_leavesGenerationUnchanged()
{
    HashTable table(1);
    table.store(0, Value(42), VALUE_NONE, true, BOUND_EXACT, Pos(7, 7), 6, 0);
    table.incGeneration();
    const auto before = table.hashUsage();

    auto hit = table.peek(0, 0);

    assert(hit && hit->move == Pos(7, 7) && hit->value == 42);
    assert(before == 0 && table.hashUsage() == before);
}

void peek_emptyZeroTag_returnsMiss()
{
    const HashTable table(1);

    assert(!table.peek(0, 0));
}

void peek_validHit_matchesProbePayload()
{
    HashTable table(1);
    table.store(73, mate_in(13), Value(-27), true, BOUND_LOWER, Pos(5, 6), 7, 3);
    Value value, eval;
    bool  pv;
    Bound bound;
    Pos   move;
    int   depth;
    bool  found = table.probe(73, value, eval, pv, bound, move, depth, 1);

    auto hit = table.peek(73, 1);

    assert(found && hit && hit->value == mate_in(11) && hit->value == value);
    assert(hit->eval == eval && hit->isPv == pv && hit->bound == bound);
    assert(hit->move == move && hit->depth == depth);
}

void completeWinningPv_renjuP109_replaysWhiteWin()
{
    Board root(15);
    setup(root, P109);
    HashTable  table(16);
    auto       pv   = moves("i5i10i9h9h11");
    const auto full = moves("i5i10i9h9h11j5g7f8k3");
    Board      replay(root, nullptr);
    for (int i = 0; i < 9; ++i) {
        if (i >= 5 && i < 8)
            table.store(replay.zobristKey(),
                        i % 2 ? mated_in(9) : mate_in(9),
                        VALUE_NONE,
                        true,
                        BOUND_EXACT,
                        full[i],
                        6,
                        i);
        replay.move(RENJU, full[i]);
    }
    table.incGeneration();
    std::ostringstream before, after;
    table.dump(before);

    AB::completeWinningPv(root, RENJU, mate_in(9), table, pv);

    table.dump(after);
    assert(before.str() == after.str());
    assert(root.ply() == 25 && root.sideToMove() == WHITE && pv == full);
    for (size_t i = 0; i < pv.size(); ++i) {
        const Color side = root.sideToMove();
        assert(root.isLegal(pv[i]) && (side != BLACK || !root.checkForbiddenPoint(pv[i])));
        assert((root.pattern4(pv[i], side) == A_FIVE) == (i == 8 && side == WHITE));
        root.move(RENJU, pv[i]);
    }
    assert(root.sideToMove() == BLACK);
}

void completeWinningPv_uniqueLegalBlock_finishesWin()
{
    Board root(15);
    setup(root, Forced);
    auto pv = moves("e8");

    AB::completeWinningPv(root, RENJU, mate_in(3), HashTable(1), pv);

    assert(pv == moves("e8h8c8"));
}

void completeWinningPv_singleThreat_blocksWithoutTable()
{
    for (Rule rule : {FREESTYLE, STANDARD, RENJU}) {
        Board root(15);
        setup(root, "a8o1b8o2c8o3", rule);
        auto pv = moves("d8");

        AB::completeWinningPv(root, rule, mate_in(5), HashTable(1), pv);

        assert(pv == moves("d8e8"));
    }
}

void completeWinningPv_alreadyTerminal_keepsPrefix()
{
    Board root(15);
    setup(root, Forced);
    auto pv = moves("e8h8c8a1");

    AB::completeWinningPv(root, RENJU, mate_in(5), HashTable(1), pv);

    assert(pv == moves("e8h8c8"));
}

void completeWinningPv_missingOrAmbiguousReply_stopsSafely()
{
    Board root(15);
    setup(root, "d8o1e8o3f8o5");
    auto pv = moves("g8");

    AB::completeWinningPv(root, RENJU, mate_in(3), HashTable(1), pv);

    assert(pv == moves("g8"));
}

void completeWinningPv_quietOrStaleHint_stops()
{
    for (Pos hint : {Pos(0, 0), Pos(7, 7), Pos::PASS, Pos(15, 15), Pos(9, 4)}) {
        Board root(15);
        setup(root, P109);
        auto  pv = moves("i5i10i9h9h11");
        Board end(root, nullptr);
        for (Pos p : pv)
            end.move(RENJU, p);
        HashTable table(1);
        table.store(end.zobristKey(),
                    hint == Pos(9, 4) ? mated_in(11) : mated_in(9),
                    VALUE_NONE,
                    true,
                    BOUND_EXACT,
                    hint,
                    6,
                    5);

        AB::completeWinningPv(root, RENJU, mate_in(9), table, pv);

        assert(pv == moves("i5i10i9h9h11"));
    }
}

void completeWinningPv_forbiddenOrOccupiedMove_rejectsTail()
{
    for (Pos bad : {Pos(2, 7), Pos(4, 7), Pos(15, 7)}) {
        Board root(15);
        setup(root, Forced);
        std::vector<Pos> pv {Pos(4, 7), bad};

        AB::completeWinningPv(root, RENJU, mate_in(3), HashTable(1), pv);

        assert(pv == moves("e8"));
    }
}

void completeWinningPv_passOrWrongSide_stops()
{
    Board root(15);
    setup(root, "a8o1b8o2c8o3d8");
    auto pv = moves("o5");
    pv.push_back(Pos::PASS);

    AB::completeWinningPv(root, RENJU, mate_in(3), HashTable(1), pv);

    assert(pv == moves("o5"));
}

void completeWinningPv_wrongSideHasFive_doesNotAppendLoss()
{
    Board root(15);
    setup(root, "a8o1b8o2c8o3d8");
    auto pv = moves("o5");

    AB::completeWinningPv(root, RENJU, mate_in(3), HashTable(1), pv);

    assert(pv == moves("o5"));
}

void completeWinningPv_mateLimit_capsLength()
{
    Board root(15);
    setup(root, Forced);
    auto pv = moves("e8h8c8");

    AB::completeWinningPv(root, RENJU, mate_in(1), HashTable(1), pv);

    assert(pv == moves("e8"));
}

void completeWinningPv_engineLimit_capsLongLine()
{
    // Alternate pairs on a repeating four-column pattern, flipping each row.
    // No row, column or diagonal ever contains a five.
    Board root(22);
    root.newGame(FREESTYLE);
    std::vector<Pos> pv;
    for (int y = 0; y < 14; ++y)
        for (int x = 0; x < 20; x += 4)
            for (int offset : {0, 2, 1, 3})
                pv.emplace_back(x + (offset ^ ((y & 1) * 2)), y);

    AB::completeWinningPv(root, FREESTYLE, mate_in(301), HashTable(1), pv);

    assert(pv.size() == AB::MAX_PLY);
}

void completeWinningPv_nonExactHint_rejectsBranch()
{
    Board root(15);
    setup(root, "d8o1e8o3f8o5");
    auto      pv = moves("g8");
    HashTable table(1);
    table.store(root.zobristKeyAfter(pv[0]),
                mated_in(3),
                VALUE_NONE,
                true,
                BOUND_UPPER,
                Pos(7, 7),
                5,
                1);

    AB::completeWinningPv(root, RENJU, mate_in(3), table, pv);

    assert(pv == moves("g8"));
}

struct PrintFixture
{
    MsgMode      saved = Config::GeneralCfg.messageMode;
    SearchEngine engine;

    explicit PrintFixture(int workers = 1)
    {
        Config::GeneralCfg.messageMode = MsgMode::BRIEF;
        engine.setNumThreads(workers);
        engine.waitForIdle();  // setNumThreads queues the worker initialization tasks.
        SearchOptions options;
        options.rule = {RENJU, GameRule::FREEOPEN};
        engine.ctx.reset(options, false);
        engine.ctx.timectl.init(1000, 0, 0, {9, 216});
        for (auto &th : engine) {
            th->board = std::make_unique<Board>(15);
            setup(*th->board, Forced);
            th->numNodes = 72;
            auto &rm     = th->rootMoves.emplace_back(Pos(4, 7));
            rm.value     = mate_in(3);
        }
    }
    ~PrintFixture() { Config::GeneralCfg.messageMode = saved; }

    std::string print(int selected = 0)
    {
        ScopedCoutCapture capture;
        engine.ctx.printer.printSearchEnds(*engine.main(),
                                           engine.ctx.timectl,
                                           12,
                                           *engine[selected]);
        return capture.str();
    }
};

#ifdef MULTI_THREADING
void printSearchEnds_bestWorker_usesSelectedRoot()
{
    PrintFixture f(2);
    auto        &other = f.engine.main()->rootMoves.front();
    other.pv           = moves("a1");
    other.value        = VALUE_ZERO;
    auto       &worker = *f.engine[1];
    const auto  key    = worker.board->zobristKey();
    const auto &rm     = worker.rootMoves.front();

    const auto text = f.print(1);

    assert(text.find("MESSAGE Bestline E8 H8 C8\n") != std::string::npos);
    assert(text.find(" | Eval +M3 | Node 144 | ") != std::string::npos);
    assert(rm.pv == moves("e8") && rm.previousPv == rm.pv && rm.value == mate_in(3));
    assert(other.pv == moves("a1") && other.value == VALUE_ZERO);
    assert(worker.board->zobristKey() == key && worker.board->ply() == 9);
    assert(f.engine.nodesSearched() == 144 && f.engine.ctx.bestMove == Pos::NONE);
}
#endif

void printSearchEnds_stalePreviousPv_keepsCurrentMove()
{
    PrintFixture f;
    f.engine.main()->rootMoves.front().previousPv = moves("a1a2a3");

    const auto text = f.print();

    assert(text.find("MESSAGE Bestline E8 H8 C8\n") != std::string::npos);
}

void printSearchEnds_matchingPreviousPv_replaysLine()
{
    PrintFixture f;
    auto        &th = *f.engine.main();
    setup(*th.board, P109);
    auto &rm      = th.rootMoves.front();
    rm.pv         = moves("i5");
    rm.value      = mate_in(9);
    rm.previousPv = moves("i5i10i9");

    const auto text = f.print();

    assert(text.find("MESSAGE Bestline I5 I10 I9 H9 H11\n") != std::string::npos);
    assert(rm.pv == moves("i5") && rm.previousPv == moves("i5i10i9"));
}

void printSearchEnds_nonWinningScore_keepsOriginalLine()
{
    for (Value value : {VALUE_ZERO, mated_in(2), VALUE_MATE_FROM_DATABASE, VALUE_INFINITE}) {
        PrintFixture f;
        f.engine.main()->rootMoves.front().value = value;

        const auto text = f.print();

        assert(text.find("MESSAGE Bestline E8\n") != std::string::npos);
    }
}

void printSearchEnds_specialModes_keepOriginalLine()
{
    for (bool balance : {false, true}) {
        PrintFixture f;
        if (balance)
            f.engine.ctx.options.balanceMode = SearchOptions::BALANCE_ONE;
        else
            f.engine.ctx.options.vcnMode.n = VCNLevel::VC3;

        const auto text = f.print();

        assert(text.find("MESSAGE Bestline E8\n") != std::string::npos);
    }
}

}  // namespace

void runWinningPvTests()
{
#ifdef MULTI_THREADING
    RUN_TEST(printSearchEnds_bestWorker_usesSelectedRoot);
#endif
    RUN_TEST(printSearchEnds_stalePreviousPv_keepsCurrentMove);
    RUN_TEST(printSearchEnds_matchingPreviousPv_replaysLine);
    RUN_TEST(printSearchEnds_nonWinningScore_keepsOriginalLine);
    RUN_TEST(printSearchEnds_specialModes_keepOriginalLine);
    RUN_TEST(peek_matchingEntry_leavesGenerationUnchanged);
    RUN_TEST(peek_emptyZeroTag_returnsMiss);
    RUN_TEST(peek_validHit_matchesProbePayload);
    RUN_TEST(completeWinningPv_renjuP109_replaysWhiteWin);
    RUN_TEST(completeWinningPv_uniqueLegalBlock_finishesWin);
    RUN_TEST(completeWinningPv_singleThreat_blocksWithoutTable);
    RUN_TEST(completeWinningPv_alreadyTerminal_keepsPrefix);
    RUN_TEST(completeWinningPv_missingOrAmbiguousReply_stopsSafely);
    RUN_TEST(completeWinningPv_quietOrStaleHint_stops);
    RUN_TEST(completeWinningPv_forbiddenOrOccupiedMove_rejectsTail);
    RUN_TEST(completeWinningPv_passOrWrongSide_stops);
    RUN_TEST(completeWinningPv_wrongSideHasFive_doesNotAppendLoss);
    RUN_TEST(completeWinningPv_mateLimit_capsLength);
    RUN_TEST(completeWinningPv_engineLimit_capsLongLine);
    RUN_TEST(completeWinningPv_nonExactHint_rejectsBranch);
}
