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

#include "../game/movegen.h"
#include "../game/wincheck.h"
#include "testutil.h"

#include <cassert>
#include <initializer_list>
#include <vector>

namespace {

constexpr Pos Attack(7, 7);

// Black threatens a horizontal four and a vertical three. White passes.
void setFourThree(Board &board, Rule rule, std::initializer_list<int> columns)
{
    board.newGame(rule);
    for (int x : columns) {
        board.move(rule, {x, 7});
        board.move(rule, Pos::PASS);
    }
    board.move(rule, {7, 6});
    board.move(rule, Pos::PASS);
    board.move(rule, {7, 5});
}

template <GenType RuleMask>
std::vector<Pos> defences(const Board &board)
{
    ScoredMove       moves[MAX_MOVES];
    auto             end = generate<DEFEND_B4F3 | RuleMask>(board, moves);
    std::vector<Pos> result;
    for (auto it = moves; it != end; ++it)
        result.push_back(it->pos);
    return result;
}

void generateDefendB4F3_freestyleFourBehindAttack_listsTrueBlock()
{
    // SEARCH-24 position. White threatens at (3,11), with counter-threes around (4,11).
    Board board(15);
    board.newGame<FREESTYLE>();
    constexpr Pos moves[] = {
        {6, 2},  {5, 0},   {5, 3},  {1, 4},  {1, 3},  {5, 2},  {1, 0},   {4, 4},  {3, 4},  {6, 5},
        {4, 6},  {3, 6},   {5, 7},  {7, 4},  {5, 6},  {5, 5},  {4, 5},   {2, 3},  {8, 5},  {6, 7},
        {6, 6},  {8, 4},   {7, 6},  {8, 6},  {7, 9},  {6, 8},  {5, 9},   {2, 4},  {2, 2},  {6, 9},
        {4, 8},  {6, 10},  {6, 11}, {3, 9},  {5, 10}, {5, 8},  {7, 10},  {4, 7},  {2, 5},  {7, 12},
        {10, 4}, {9, 8},   {5, 12}, {4, 13}, {10, 5}, {4, 0},  {6, 3},   {10, 6}, {9, 4},  {9, 5},
        {11, 7}, {11, 6},  {12, 6}, {9, 7},  {7, 2},  {8, 3},  {11, 4},  {7, 8},  {8, 8},  {8, 1},
        {10, 3}, {11, 2},  {12, 4}, {13, 4}, {10, 1}, {10, 2}, {9, 6},   {12, 5}, {10, 7}, {13, 2},
        {12, 2}, {3, 10},  {2, 11}, {10, 8}, {7, 5},  {4, 2},  {4, 1},   {13, 3}, {13, 1}, {9, 1},
        {8, 2},  {13, 6},  {13, 5}, {6, 0},  {3, 0},  {11, 8}, {10, 10}, {12, 8}, {13, 8}, {9, 9},
        {9, 10}, {11, 10}, {10, 9}, {2, 9},  {11, 9}, {5, 13}, {4, 10},  {3, 13}, {2, 13}, {4, 12}};
    for (Pos p : moves)
        board.move<FREESTYLE>(p);

    auto actual = defences<RULE_FREESTYLE>(board);

    assert(board.pattern4({3, 11}, WHITE) == C_BLOCK4_FLEX3);
    const std::vector<Pos> expected {{1, 9}, {2, 10}, {3, 11}, {4, 11}, {3, 12}, {1, 14}, {6, 14}};
    assert(actual == expected);
}

void generateDefendB4F3_freestyleMirroredLine_listsTrueBlock()
{
    Board board(15);
    setFourThree(board, FREESTYLE, {5, 8, 9, 12});

    auto actual = defences<RULE_FREESTYLE>(board);

    const std::vector<Pos> expected {{7, 4}, {6, 7}, Attack, {7, 8}};
    assert(actual == expected);
}

void generateDefendB4F3_standardOverlineBehind_unchanged()
{
    Board board(15);
    // After (7,7), the apparent block at (4,7) would make six from x=3 to x=8.
    setFourThree(board, STANDARD, {3, 5, 6, 8});

    auto actual = defences<RULE_STANDARD>(board);

    const std::vector<Pos> expected {{7, 4}, Attack, {9, 7}, {7, 8}};
    assert(board.pattern({4, 7}, BLACK, 0) == B4);
    assert(actual == expected);
}

void generateDefendB4F3_renjuFoulFour_unchanged()
{
    Board board(15);
    setFourThree(board, RENJU, {2, 4, 6, 8});

    auto actual = defences<RULE_RENJU>(board);

    assert(board.pattern4({5, 7}, BLACK) == FORBID);
    assert(board.checkForbiddenPoint({5, 7}));
    const std::vector<Pos> expected {{7, 4}, {5, 7}, Attack, {7, 8}};
    assert(actual == expected);
}

void freestyleFourThreeHasCounterFour_twoCandidates_usesActualBlock()
{
    Board board(15);
    setFourThree(board, FREESTYLE, {2, 5, 6, 9});
    for (int y : {4, 5, 6}) {
        board.move<FREESTYLE>({8, y});
        board.move<FREESTYLE>(Pos::PASS);
    }

    bool counter = freestyleFourThreeHasCounterFour(board, Attack, BLACK);

    assert(board.pattern4(Attack, BLACK) == C_BLOCK4_FLEX3);
    assert(board.pattern4({4, 7}, WHITE) < E_BLOCK4);
    assert(counter);
}

void freestylePatternAfterAttack_edge_matchesPlayedBoard()
{
    Board board(15);
    board.newGame<FREESTYLE>();
    for (int x : {0, 1, 4}) {
        board.move<FREESTYLE>({x, 0});
        board.move<FREESTYLE>(Pos::PASS);
    }

    auto pattern = freestylePatternAfterAttack(board, {3, 0}, BLACK, 0, -1);

    board.move<FREESTYLE>({3, 0});
    assert(pattern[BLACK] == F5 && pattern[BLACK] == board.pattern({2, 0}, BLACK, 0));
    assert(pattern[WHITE] == board.pattern({2, 0}, WHITE, 0));
}

void freestyleFourCompletionOffset_bothRays_selectsRealFive()
{
    Board board(15);
    setFourThree(board, FREESTYLE, {2, 5, 6, 9});

    int offset = freestyleFourCompletionOffset(board, Attack, BLACK, 0);

    assert(board.pattern({4, 7}, BLACK, 0) >= B4 && board.pattern({8, 7}, BLACK, 0) >= B4);
    assert(offset == 1);
}

void freestyleFourCompletionOffset_onlyOneRay_selectsIt()
{
    Board board(15);
    setFourThree(board, FREESTYLE, {5, 6, 9});

    int offset = freestyleFourCompletionOffset(board, Attack, BLACK, 0);

    assert(board.pattern({4, 7}, BLACK, 0) < B4);
    assert(offset == 1);
}

}  // namespace

void runFourThreeTests()
{
    RUN_TEST(generateDefendB4F3_freestyleFourBehindAttack_listsTrueBlock);
    RUN_TEST(generateDefendB4F3_freestyleMirroredLine_listsTrueBlock);
    RUN_TEST(generateDefendB4F3_standardOverlineBehind_unchanged);
    RUN_TEST(generateDefendB4F3_renjuFoulFour_unchanged);
    RUN_TEST(freestyleFourThreeHasCounterFour_twoCandidates_usesActualBlock);
    RUN_TEST(freestylePatternAfterAttack_edge_matchesPlayedBoard);
    RUN_TEST(freestyleFourCompletionOffset_bothRays_selectsRealFive);
    RUN_TEST(freestyleFourCompletionOffset_onlyOneRay_selectsIt);
}
