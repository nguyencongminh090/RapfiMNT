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

// PERF-05 tests (docs/todo/PERF-05-ab-hotpath-lmp-atomic-qvcf.md):
// - futilityMoveCount shift matches division formula exhaustively
// - canEarlyBreakMoveCountPruning enforces every guard independently
// - MovePicker QVCF_MOVES 0/1/2+ move lists return the exact same moves & order
// - SearchThread::incrementNodes is exact and data-race-free under concurrent loads

#include "testutil.h"

#include "../core/pos.h"
#include "../core/types.h"
#include "../eval/classicalpolicy.h"
#include "../game/board.h"
#include "../game/movegen.h"
#include "../search/ab/searcher.h"
#include "../search/ab/parameter.h"
#include "../search/movepick.h"
#include "../search/movesort.h"
#include "../search/searchengine.h"
#include "../search/searchthread.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

using Search::MovePicker;
using Search::AB::canEarlyBreakMoveCountPruning;
using Search::AB::FutilityMC;
using Search::AB::futilityMoveCount;

namespace {

/// Reference QVCF move sequence: generateNeighbors<VCF> + classical scoring + ScoreComparator sort
/// + Renju forbidden filtering (mirrors MovePicker QVCF_MOVES before PERF-05).
std::vector<Pos> referenceQvcfMoves(Rule rule, const Board &board, bool allowPlainB4, bool fullBoard)
{
    ScoredMove list[MAX_MOVES];
    ScoredMove *end;
    if (fullBoard) {
        end = (rule == RENJU ? generate<VCF | RULE_RENJU> : generate<VCF>)(board, list);
    }
    else {
        Pos selfLast = board.getLastActualMoveOfSide(board.sideToMove());
        end          = (allowPlainB4 ? generateNeighbors<VCF>
                                     : generateNeighbors<VCF | COMB>)(board,
                                                                      list,
                                                                      selfLast,
                                                                      RANGE_SQUARE2_LINE4.data(),
                                                                      RANGE_SQUARE2_LINE4.size());
    }

    const Color                       self = board.sideToMove();
    Evaluation::ClassicalPolicyScorer scorer(rule, board);
    for (ScoredMove *m = list; m < end; ++m) {
        const auto [black, white] = board.pcodePair(m->pos);
        m->rawScore               = scorer.score(black,
                                   white,
                                   board.pattern4(m->pos, self),
                                   board.pattern4(m->pos, ~self));
        m->score                  = Evaluation::clampMoveScore(m->rawScore);
    }
    Search::fastPartialSort(list, end, 0, ScoredMove::ScoreComparator {});

    const bool       checkForbid = (rule == RENJU && self == BLACK);
    std::vector<Pos> out;
    for (ScoredMove *m = list; m < end; ++m) {
        if (!checkForbid || !board.checkForbiddenPoint(m->pos))
            out.push_back(m->pos);
    }
    return out;
}

std::vector<Pos> drainQvcfPicker(Rule rule, const Board &board, bool allowPlainB4, bool fullBoard)
{
    MovePicker mp(rule,
                  board,
                  MovePicker::ExtraArgs<MovePicker::QVCF> {Pos::NONE,
                                                           allowPlainB4 ? DEPTH_QVCF_FULL
                                                                        : DEPTH_QVCF,
                                                           {NONE, NONE},
                                                           allowPlainB4,
                                                           fullBoard});
    std::vector<Pos> out;
    while (Pos m = mp())
        out.push_back(m);
    return out;
}

// ---------------------------------------------------------------------------
// futilityMoveCount
// ---------------------------------------------------------------------------

void futilityMoveCount_allDepthsAndImprovingFlags_matchesDivisionFormula()
{
    // Arrange & Act & Assert
    for (int d = -5; d <= MAX_MOVES; d++) {
        for (float frac : {0.0f, 0.25f, 0.5f, 0.99f}) {
            if (d == MAX_MOVES && frac > 0.0f)
                continue;
            const Depth depth = Depth(d) + frac;
            for (bool improving : {false, true}) {
                const int expected = FutilityMC[std::max(int(depth), 0)] / (2 - improving);
                const int actual   = futilityMoveCount(depth, improving);
                assert(actual == expected);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// canEarlyBreakMoveCountPruning
// ---------------------------------------------------------------------------

void canEarlyBreakMoveCountPruning_depth1NotImprovingAfterOneNonLosingMove_returnsTrue()
{
    // Arrange: depth 1 & 2, !improving => lmpLimit == 2 (FutilityMC[1]=4, [2]=5 -> >>1 == 2).
    assert(futilityMoveCount(1.0f, false) == 2);
    assert(futilityMoveCount(2.0f, false) == 2);

    // Act
    const bool atDepth1   = canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 1, 1.0f, false);
    const bool atDepth2   = canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 1, 2.0f, false);
    const bool atBoundary = canEarlyBreakMoveCountPruning(
        false, false, Pos::NONE, Value(VALUE_MATED_IN_MAX_PLY + 1), 1, 1.0f, false);

    // Assert
    assert(atDepth1);
    assert(atDepth2);
    assert(atBoundary);
}

void canEarlyBreakMoveCountPruning_whenLosingBestValue_returnsFalse()
{
    // Arrange: otherwise qualifying (moveCount=1, lmpLimit=2, !root, !dbCheck, !skipMove).
    const Value losingValues[] = {-VALUE_INFINITE, mated_in(1), mated_in(10), VALUE_MATED_IN_MAX_PLY};

    // Act & Assert
    for (Value v : losingValues)
        assert(!canEarlyBreakMoveCountPruning(false, false, Pos::NONE, v, 1, 1.0f, false));
}

void canEarlyBreakMoveCountPruning_whenSkipMoveOrRootOrDbCheck_returnsFalse()
{
    // Arrange: base case would return true.
    assert(canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 1, 1.0f, false));

    // Act
    const bool whenRoot    = canEarlyBreakMoveCountPruning(true, false, Pos::NONE, Value(0), 1, 1.0f, false);
    const bool whenDbCheck = canEarlyBreakMoveCountPruning(false, true, Pos::NONE, Value(0), 1, 1.0f, false);
    const bool whenSkip    = canEarlyBreakMoveCountPruning(false, false, Pos(7, 7), Value(0), 1, 1.0f, false);

    // Assert: each guard independently blocks early break.
    assert(!whenRoot);
    assert(!whenDbCheck);
    assert(!whenSkip);
}

void canEarlyBreakMoveCountPruning_belowLimit_returnsFalse()
{
    // Arrange:
    // depth=1, !improving -> lmpLimit=2 (moveCount=0 => 0+1 < 2)
    // depth=1, improving  -> lmpLimit=4 (moveCount=2 => 2+1 < 4, moveCount=3 => 3+1 >= 4)
    // depth=3, !improving -> lmpLimit=3 (FutilityMC[3]=3+4=7 -> 7>>1=3; moveCount=1 => 1+1 < 3)
    assert(futilityMoveCount(1.0f, true) == 4);
    assert(futilityMoveCount(3.0f, false) == 3);

    // Act & Assert
    assert(!canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 0, 1.0f, false));
    assert(!canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 2, 1.0f, true));
    assert(canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 3, 1.0f, true));
    assert(!canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 1, 3.0f, false));
    assert(canEarlyBreakMoveCountPruning(false, false, Pos::NONE, Value(0), 2, 3.0f, false));
}

// ---------------------------------------------------------------------------
// MovePicker QVCF_MOVES (0, 1, and 2+ moves across all rules)
// ---------------------------------------------------------------------------

void qvcfPicker_emptyAndSingletonLists_matchScoredOrderAndReturnSameMoves()
{
    for (Rule rule : {FREESTYLE, STANDARD, RENJU}) {
        // Case 1: 0 VCF moves (quiet position)
        {
            Board board(15, CandidateRange::FULL_BOARD);
            board.newGame(rule);
            board.move(rule, Pos(7, 7));
            board.move(rule, Pos(8, 8));
            board.move(rule, Pos(7, 8));
            board.move(rule, Pos(9, 9));

            const auto expected = referenceQvcfMoves(rule, board, true, false);
            assert(expected.empty());

            MovePicker mp(rule,
                          board,
                          MovePicker::ExtraArgs<MovePicker::QVCF> {
                              Pos::NONE, DEPTH_QVCF_FULL, {NONE, NONE}, true, false});
            assert(mp() == Pos::NONE);
            assert(mp.curMoveScore() == 0);
        }

        // Case 2a: 1 VCF|COMB move (singleton D_BLOCK4_PLUS: (7,8) combines horizontal B4 with
        // vertical F2, while (7,9) is only a plain E_BLOCK4).
        {
            Board board(15, CandidateRange::FULL_BOARD);
            board.newGame(rule);
            board.move(rule, Pos(7, 5));   // B
            board.move(rule, Pos(7, 4));   // W blocks left
            board.move(rule, Pos(7, 6));   // B
            board.move(rule, Pos(7, 10));  // W bounds right
            board.move(rule, Pos(5, 8));   // B -> gives (7,8) horizontal F2A without touching (7,9)
            board.move(rule, Pos(0, 0));   // W far
            board.move(rule, Pos(7, 7));   // B (selfLast)
            board.move(rule, Pos(0, 1));   // W far

            const auto expected = referenceQvcfMoves(rule, board, false, false);
            assert(expected.size() == 1 && expected[0] == Pos(7, 8));

            MovePicker mp(rule,
                          board,
                          MovePicker::ExtraArgs<MovePicker::QVCF> {
                              Pos::NONE, DEPTH_QVCF, {NONE, NONE}, false, false});
            const Pos first  = mp();
            const Pos second = mp();
            assert(first == expected[0]);
            assert(second == Pos::NONE);
            assert(!mp.hasPolicyScore());
        }

        // Case 2b: 1 plain VCF move inside RANGE_SQUARE2_LINE4 around selfLast (5,6):
        // (7,8) is at offset (+2,+2) [inside stencil], while (7,9) is at (+2,+3) [outside stencil].
        {
            Board board(15, CandidateRange::FULL_BOARD);
            board.newGame(rule);
            board.move(rule, Pos(7, 5));   // B
            board.move(rule, Pos(7, 4));   // W blocks left
            board.move(rule, Pos(7, 6));   // B
            board.move(rule, Pos(7, 10));  // W bounds right
            board.move(rule, Pos(7, 7));   // B -> B4s at (7,8) and (7,9)
            board.move(rule, Pos(0, 0));   // W far
            board.move(rule, Pos(5, 6));   // B (selfLast): reaches (7,8) only
            board.move(rule, Pos(0, 1));   // W far

            const auto expected = referenceQvcfMoves(rule, board, true, false);
            assert(expected.size() == 1 && expected[0] == Pos(7, 8));

            MovePicker mp(rule,
                          board,
                          MovePicker::ExtraArgs<MovePicker::QVCF> {
                              Pos::NONE, DEPTH_QVCF_FULL, {NONE, NONE}, true, false});
            const Pos first  = mp();
            const Pos second = mp();
            assert(first == expected[0]);
            assert(second == Pos::NONE);
            assert(!mp.hasPolicyScore());
        }

        // Case 3: 2+ VCF moves (open 3-in-a-row + another blocked 3 nearby -> multiple fours to score & sort)
        {
            // Black has (7,6),(7,7),(7,8) (2 F4/B4 endpoints at (7,5) and (7,9)) plus (6,7),(5,7)
            // creating vertical threats too -> at least 2 VCF moves around selfLast (7,7).
            Board board(15, CandidateRange::FULL_BOARD);
            board.newGame(rule);
            board.move(rule, Pos(7, 6));   // B
            board.move(rule, Pos(0, 0));   // W
            board.move(rule, Pos(7, 8));   // B
            board.move(rule, Pos(14, 0));  // W
            board.move(rule, Pos(5, 7));   // B
            board.move(rule, Pos(4, 7));   // W blocks top of vertical line
            board.move(rule, Pos(6, 7));   // B
            board.move(rule, Pos(0, 14));  // W
            board.move(rule, Pos(7, 7));   // B (selfLast) -> horizontal 3 + vertical blocked 3
            board.move(rule, Pos(14, 14)); // W

            for (bool fullBoard : {false, true}) {
                const auto expected = referenceQvcfMoves(rule, board, true, fullBoard);
                assert(expected.size() >= 2);
                const auto actual = drainQvcfPicker(rule, board, true, fullBoard);
                assert(actual == expected);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// SearchThread::incrementNodes
// ---------------------------------------------------------------------------

void incrementNodes_singleWriterMultiReader_tsanCleanAndExactCount()
{
    // Arrange
    Search::SearchThread *th = Search::Engine.main();
    assert(th != nullptr);
    const uint64_t saved = th->numNodes.load(std::memory_order_relaxed);
    th->numNodes.store(0, std::memory_order_relaxed);

    constexpr uint64_t N = 200000;
    std::atomic<bool>  done {false};
    bool               monotonic = true;

    // Act: one writer calls incrementNodes(), concurrent reader loads relaxed.
    std::thread reader([&] {
        uint64_t prev = 0;
        while (!done.load(std::memory_order_acquire)) {
            const uint64_t cur = th->numNodes.load(std::memory_order_relaxed);
            if (cur < prev || cur > N)
                monotonic = false;
            prev = cur;
        }
    });

    for (uint64_t i = 0; i < N; i++)
        th->incrementNodes();
    done.store(true, std::memory_order_release);
    reader.join();

    const uint64_t finalCount = th->numNodes.load(std::memory_order_relaxed);
    th->numNodes.store(saved, std::memory_order_relaxed);

    // Assert
    assert(monotonic);
    assert(finalCount == N);
}

}  // namespace

void runABHotpathTests()
{
    std::printf("\n== PERF-05 AB hot-path ==\n");
    RUN_TEST(futilityMoveCount_allDepthsAndImprovingFlags_matchesDivisionFormula);
    RUN_TEST(canEarlyBreakMoveCountPruning_depth1NotImprovingAfterOneNonLosingMove_returnsTrue);
    RUN_TEST(canEarlyBreakMoveCountPruning_whenLosingBestValue_returnsFalse);
    RUN_TEST(canEarlyBreakMoveCountPruning_whenSkipMoveOrRootOrDbCheck_returnsFalse);
    RUN_TEST(canEarlyBreakMoveCountPruning_belowLimit_returnsFalse);
    RUN_TEST(qvcfPicker_emptyAndSingletonLists_matchScoredOrderAndReturnSameMoves);
    RUN_TEST(incrementNodes_singleWriterMultiReader_tsanCleanAndExactCount);
}
