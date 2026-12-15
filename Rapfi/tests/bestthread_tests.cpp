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

// Tests of pickBestResult, the best thread selection of the alpha-beta search.

#include "../search/ab/bestthread.h"
#include "testutil.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

using Search::AB::pickBestResult;
using Search::AB::ThreadResult;

namespace {

const Pos A {3, 3}, B {4, 4}, C {5, 5};

/// Assert that the expected result is picked for every order of the threads.
void assertPicksInAnyOrder(std::vector<ThreadResult> results, ThreadResult expected)
{
    std::vector<size_t> order(results.size());
    for (size_t i = 0; i < order.size(); i++)
        order[i] = i;

    do {
        std::vector<ThreadResult> permuted;
        for (size_t i : order)
            permuted.push_back(results[i]);

        const ThreadResult picked = permuted[pickBestResult(permuted)];
        assert(picked.move == expected.move);
        assert(picked.value == expected.value);
        assert(picked.depth == expected.depth);
    } while (std::next_permutation(order.begin(), order.end()));
}

void pickBestResult_mixedLoss_neverPicksLosingThread()
{
    assertPicksInAnyOrder({{A, Value(50), 10}, {B, Value(-29960), 10}, {C, Value(-200), 10}},
                          {A, Value(50), 10});
}

void pickBestResult_losingThread_doesNotDistortVotes()
{
    // With the loss in the minimum, the two votes for B would outweigh the clearly better A.
    assertPicksInAnyOrder(
        {{A, Value(500), 10}, {B, Value(0), 10}, {B, Value(0), 9}, {C, Value(-29960), 10}},
        {A, Value(500), 10});
}

void pickBestResult_sameMove_picksDeepestNotHighestValue()
{
    assertPicksInAnyOrder({{A, Value(50), 20}, {A, Value(80), 12}, {A, Value(55), 19}},
                          {A, Value(50), 20});
}

void pickBestResult_sameMoveAndDepth_picksHighestValue()
{
    assertPicksInAnyOrder({{A, Value(50), 20}, {A, Value(80), 20}}, {A, Value(80), 20});
}

void pickBestResult_anyWin_picksShortestMate()
{
    assertPicksInAnyOrder({{A, Value(29960), 12}, {B, Value(29980), 8}, {C, Value(300), 20}},
                          {B, Value(29980), 8});
}

void pickBestResult_winAndLoss_picksWin()
{
    assertPicksInAnyOrder({{A, Value(29960), 12}, {B, Value(-29960), 12}}, {A, Value(29960), 12});
}

void pickBestResult_allLosing_picksLongestResistance()
{
    assertPicksInAnyOrder({{A, Value(-29980), 12}, {B, Value(-29950), 8}, {B, Value(-29950), 9}},
                          {B, Value(-29950), 9});
}

void pickBestResult_invalidResults_areIgnored()
{
    assertPicksInAnyOrder({{A, Value(-200), 5},
                           {B, VALUE_NONE, 0},
                           {C, VALUE_BLOCKED, 9},
                           {Pos::NONE, Value(900), 9}},
                          {A, Value(-200), 5});
}

void pickBestResult_noValidResult_fallsBackToMainThread()
{
    assert(pickBestResult({{A, VALUE_NONE, 0}, {B, VALUE_BLOCKED, 0}}) == 0);
}

void pickBestResult_lossBoundary_countsAsLoss()
{
    assertPicksInAnyOrder({{A, VALUE_MATED_IN_MAX_PLY, 20}, {B, Value(-5000), 2}},
                          {B, Value(-5000), 2});
}

void pickBestResult_winBoundary_countsAsWin()
{
    assertPicksInAnyOrder({{A, VALUE_MATE_IN_MAX_PLY, 2}, {B, Value(5000), 20}},
                          {A, VALUE_MATE_IN_MAX_PLY, 2});
}

}  // namespace

void runBestThreadTests()
{
    std::printf("\n== pickBestResult ==\n");
    RUN_TEST(pickBestResult_mixedLoss_neverPicksLosingThread);
    RUN_TEST(pickBestResult_losingThread_doesNotDistortVotes);
    RUN_TEST(pickBestResult_sameMove_picksDeepestNotHighestValue);
    RUN_TEST(pickBestResult_sameMoveAndDepth_picksHighestValue);
    RUN_TEST(pickBestResult_anyWin_picksShortestMate);
    RUN_TEST(pickBestResult_winAndLoss_picksWin);
    RUN_TEST(pickBestResult_allLosing_picksLongestResistance);
    RUN_TEST(pickBestResult_invalidResults_areIgnored);
    RUN_TEST(pickBestResult_noValidResult_fallsBackToMainThread);
    RUN_TEST(pickBestResult_lossBoundary_countsAsLoss);
    RUN_TEST(pickBestResult_winBoundary_countsAsWin);
}
