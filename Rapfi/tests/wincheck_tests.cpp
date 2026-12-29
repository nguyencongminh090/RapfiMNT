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

#include "../game/wincheck.h"
#include "mate5.h"
#include "testutil.h"

#include <cassert>
#include <sstream>
#include <tuple>
#include <vector>

namespace {

using Moves = std::vector<Pos>;

/// Reads "x,y x,y ...", the move format of the position files.
Moves parse(const char *text)
{
    Moves              moves;
    std::istringstream in(text);
    for (int x, y; in >> x && in.ignore() && in >> y;)
        moves.emplace_back(x, y);
    return moves;
}

// Black's four-three at (4,4) is blocked at (4,0), a double four. White has no single four.
const Moves BlockIsDoubleFour =
    parse("5,0 1,0 0,5 2,0 4,1 3,0 4,2 0,1 4,3 0,2 5,4 0,3 6,4 3,1 10,10 2,2 12,13 1,3 14,8 4,5");

// White has double threes. Black's only fours are (3,5), a legal false double three, and (3,6), a
// foul. Two moves later White has more of them.
const Moves FourBehindFoul =
    parse("5,4 12,12 3,7 11,12 5,7 10,10 3,4 3,8 4,6 4,8 11,5 4,3 6,12 12,3 4,5 10,6 6,6 8,5 3,3 "
          "12,9 6,5 10,9 11,3");
const Moves FourBehindFoulLater =
    parse("5,4 12,12 3,7 11,12 5,7 10,10 3,4 3,8 4,6 4,8 11,5 4,3 6,12 12,3 4,5 10,6 6,6 8,5 3,3 "
          "12,9 6,5 10,9 11,3 12,8 8,11");

// White's double three is at (5,8). Black has the foul (8,7), without a four.
const Moves FoulWithoutFour = parse("8,10 6,10 10,7 5,6 8,6 5,9 9,7 6,7 11,10 7,6 7,8 11,8 6,9");

// White's four-three at (9,8) is blocked at (7,8), a legal false double three that makes no four.
const Moves BlockIsFalseDoubleThree =
    parse("7,7 7,6 10,10 10,9 8,6 9,5 5,6 6,8 5,11 10,6 11,6 6,6 10,7 7,5 6,7 10,8 10,5 9,10 9,6 "
          "8,8 10,11");

// White's four-three at (7,4) is blocked at (7,7), a legal false double three that makes a four.
const Moves BlockIsFourBehindFoul =
    parse("7,2 7,3 8,7 7,5 9,7 7,6 10,7 6,4 6,6 8,4 9,9 0,0 8,9 0,4 5,6 12,13 5,7 13,11 5,8 12,1 "
          "8,6 2,14 9,5");

// White's four-three at (11,6) is blocked at (11,9), a legal false double three. Black's only other
// four is the foul (12,9).
const Moves BlockIsOnlyFourBehindFoul =
    parse("11,4 0,3 10,9 11,12 12,7 8,11 10,11 1,6 13,8 11,5 9,9 12,14 10,12 9,8 12,8 2,2 9,11 "
          "11,7 13,9 11,8 10,8 10,6 10,13 12,5 9,7");

// White's four-three at (3,3) is blocked at (4,4), a real foul that would also make a four.
const Moves BlockIsRealFoul =
    parse("5,4 5,5 4,3 6,6 4,0 5,1 5,3 10,9 5,2 2,4 6,2 2,2 6,4 12,13 4,1");

// Black's only fours are the double fours (1,1), (1,5), (5,1) and (5,5). White's double three at
// (11,11) is far away.
const Moves ForbiddenCorners =
    parse("2,1 1,0 3,1 5,0 4,1 0,1 1,2 0,5 1,3 6,1 1,4 6,5 5,2 1,6 5,3 5,6 5,4 10,11 2,5 12,11 "
          "3,5 11,10 4,5 11,12 14,14");

Moves operator+(Moves first, const Moves &second)
{
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

// The attack at (11,11) becomes a four-three. Its block at (13,11) is an ordinary move.
const Moves CornersAndFourThree = ForbiddenCorners + Moves {{9, 11}, {8, 11}};

// White has a second double three at the corner (5,1). It frees (1,1) and (5,5) for Black.
const Moves CornersAndTwoDoubleThrees =
    ForbiddenCorners + Moves {{6, 2}, {0, 14}, {7, 3}, {14, 0}, {4, 2}, {0, 9}, {3, 3}, {8, 13}};

/// Any stones as a history. Passes fill in for the side with fewer of them.
Moves history(const Moves &black, const Moves &white, Color toMove)
{
    Moves moves;
    for (size_t i = 0; i < std::max(black.size(), white.size()); i++) {
        moves.push_back(i < black.size() ? black[i] : Pos::PASS);
        moves.push_back(i < white.size() ? white[i] : Pos::PASS);
    }
    if (toMove == WHITE)
        moves.push_back(Pos::PASS);
    return moves;
}

/// The same for a drawing with X for Black and O for White. It starts with a line break.
Moves drawing(const char *text, Color toMove)
{
    Moves stones[2];
    for (int x = 0, y = 0; *text; text++, x++)
        if (*text == '\n')
            x = -1, y++;
        else if (*text != '.')
            stones[*text == 'O'].emplace_back(x, y - 1);
    return history(stones[BLACK], stones[WHITE], toMove);
}

void play(Board &board, Rule rule, const Moves &moves)
{
    board.newGame(rule);
    for (Pos move : moves)
        board.move(rule, move);
}

/// The shortcut as the search asks it, with the Renju checks enabled.
Value winCheck(const Board &board, Rule rule, bool vcfOnly = false)
{
    return quickWinCheck(rule, board, 0, VALUE_MATE_IN_MAX_PLY, vcfOnly);
}

int singleFours(const Board &board, Color side)
{
    return board.p4Count(side, C_BLOCK4_FLEX3) + board.p4Count(side, D_BLOCK4_PLUS)
           + board.p4Count(side, E_BLOCK4);
}

// ---------------------------------------------------------------------------------------------
// quickWinCheck

template <Rule R>
void quickWinCheck_fourThreeBlockIsOnlyDoubleFour_noWin()
{
    Board board(15);
    play(board, R, BlockIsDoubleFour);

    Value value = winCheck(board, R);

    assert(board.pattern4({4, 4}, BLACK) == C_BLOCK4_FLEX3);
    assert(board.pattern4({4, 0}, WHITE) == B_FLEX4 && singleFours(board, WHITE) == 0);
    assert(value == VALUE_ZERO);
    assert(!Mate5(R, 15, BlockIsDoubleFour).wins());
}

template <const Moves &Position>
void quickWinCheck_renjuDoubleThreeBlackFourBehindFoul_noWin()
{
    Board board(15);
    play(board, RENJU, Position);

    Value value = winCheck(board, RENJU);

    assert(board.p4Count(WHITE, F_FLEX3_2X) > 0 && board.p4Count(WHITE, C_BLOCK4_FLEX3) == 0);
    assert(board.p4Count(BLACK, B_FLEX4) + singleFours(board, BLACK) == 0);
    assert(board.pattern4({3, 5}, BLACK) == FORBID && board.pattern({3, 5}, BLACK, 1) == B4S);
    assert(!board.checkForbiddenPoint({3, 5}));
    assert(value == VALUE_ZERO);
    assert(!Mate5(RENJU, 15, Position).wins());
}

void quickWinCheck_renjuFoulPointsWithoutFour_stillWin()
{
    Board board(15);
    play(board, RENJU, FoulWithoutFour);

    Value value = winCheck(board, RENJU);

    assert(board.p4Count(WHITE, F_FLEX3_2X) == 1 && board.p4Count(BLACK, FORBID) == 1);
    assert(value == mate_in(5));
    assert(Mate5(RENJU, 15, FoulWithoutFour).winsAfter({5, 8}));
}

void quickWinCheck_renjuForcedBlockFalseDoubleThree_stillWin()
{
    Board board(15);
    play(board, RENJU, BlockIsFalseDoubleThree);

    Value value = winCheck(board, RENJU);

    assert(board.pattern4({9, 8}, WHITE) == C_BLOCK4_FLEX3 && singleFours(board, BLACK) > 0);
    assert(board.pattern4({7, 8}, BLACK) == FORBID && !board.checkForbiddenPoint({7, 8}));
    assert(value == mate_in(5));
    assert(Mate5(RENJU, 15, BlockIsFalseDoubleThree).winsAfter({9, 8}));
}

void quickWinCheck_renjuForcedBlockLegalFourBehindFoul_noWin()
{
    Board board(15);
    play(board, RENJU, BlockIsFourBehindFoul);

    Value value = winCheck(board, RENJU);

    assert(board.p4Count(WHITE, C_BLOCK4_FLEX3) == 1 && board.p4Count(WHITE, F_FLEX3_2X) == 0);
    assert(board.pattern4({7, 7}, BLACK) == FORBID && board.pattern({7, 7}, BLACK, 0) == B4);
    assert(!board.checkForbiddenPoint({7, 7}));
    assert(value == VALUE_ZERO);
    assert(!Mate5(RENJU, 15, BlockIsFourBehindFoul).wins());
}

void quickWinCheck_renjuForcedBlockOnlyFourBehindFoul_noWin()
{
    Board board(15);
    play(board, RENJU, BlockIsOnlyFourBehindFoul);

    Value value = winCheck(board, RENJU);

    assert(board.p4Count(WHITE, C_BLOCK4_FLEX3) == 1 && board.p4Count(WHITE, F_FLEX3_2X) == 0);
    assert(board.p4Count(BLACK, B_FLEX4) + singleFours(board, BLACK) == 0);
    assert(board.pattern4({11, 9}, BLACK) == FORBID && board.pattern({11, 9}, BLACK, 0) == B4S);
    assert(!board.checkForbiddenPoint({11, 9}));
    assert(value == VALUE_ZERO);
    assert(!Mate5(RENJU, 15, BlockIsOnlyFourBehindFoul).wins());
}

void quickWinCheck_renjuForcedBlockRealFoulWithFour_stillWin()
{
    Board board(15);
    play(board, RENJU, BlockIsRealFoul);

    Value value = winCheck(board, RENJU);

    assert(board.p4Count(WHITE, C_BLOCK4_FLEX3) == 1 && board.p4Count(WHITE, F_FLEX3_2X) == 0);
    assert(board.p4Count(BLACK, B_FLEX4) + singleFours(board, BLACK) == 0);
    assert(board.pattern4({4, 4}, BLACK) == FORBID && board.pattern({4, 4}, BLACK, 1) == B4);
    assert(board.checkForbiddenPoint({4, 4}));
    assert(value == mate_in(5));
    assert(Mate5(RENJU, 15, BlockIsRealFoul).winsAfter({3, 3}));
}

void quickWinCheck_renjuFourThreeFoulFourElsewhere_stillWin()
{
    Board board(15);
    play(board, RENJU, CornersAndFourThree);

    Value value = winCheck(board, RENJU);

    assert(board.pattern4({11, 11}, WHITE) == C_BLOCK4_FLEX3);
    assert(board.pattern4({5, 5}, BLACK) == FORBID && board.pattern4({13, 11}, BLACK) < E_BLOCK4);
    assert(value == mate_in(5));
    assert(Mate5(RENJU, 15, CornersAndFourThree).winsAfter({11, 11}));
}

void quickWinCheck_fourForbiddenCorners_keepsWhiteWin()
{
    Board board(15);
    play(board, RENJU, ForbiddenCorners);

    Value value = winCheck(board, RENJU);

    assert(board.p4Count(WHITE, F_FLEX3_2X) == 1 && board.p4Count(WHITE, C_BLOCK4_FLEX3) == 0);
    assert(board.p4Count(BLACK, B_FLEX4) + singleFours(board, BLACK) == 0);
    for (Pos corner : Moves {{1, 1}, {1, 5}, {5, 1}, {5, 5}})
        assert(board.pattern(corner, BLACK, 0) == B4 && board.checkForbiddenPoint(corner));
    assert(value == mate_in(5));
    assert(Mate5(RENJU, 15, ForbiddenCorners).winsAfter({11, 11}));
}

void quickWinCheck_renjuOnlySecondDoubleThreeSafe_stillWin()
{
    Board board(15);
    play(board, RENJU, CornersAndTwoDoubleThrees);

    Value value = winCheck(board, RENJU);

    assert(board.pattern4({5, 1}, WHITE) == F_FLEX3_2X);
    assert(board.pattern4({11, 11}, WHITE) == F_FLEX3_2X);
    assert(value == mate_in(5));
    Mate5 oracle(RENJU, 15, CornersAndTwoDoubleThrees);
    assert(!oracle.winsAfter({5, 1}) && oracle.winsAfter({11, 11}));
}

void quickWinCheck_renjuBlackFakeFourThree_noWin()
{
    // Black's four-threes are (7,7) and (7,5). Each needs the other point, by then a double four.
    const Moves moves = history({{4, 7}, {5, 7}, {6, 7}, {7, 6}, {7, 8}, {4, 2}, {5, 3}, {6, 4}},
                                {{3, 7}, {7, 10}, {3, 1}},
                                BLACK);
    Board       board(15);
    play(board, RENJU, moves);

    Value value = winCheck(board, RENJU);

    assert(board.p4Count(BLACK, C_BLOCK4_FLEX3) == 2 && board.p4Count(BLACK, B_FLEX4) == 0);
    assert(board.p4Count(WHITE, B_FLEX4) + singleFours(board, WHITE) == 0);
    assert(value == VALUE_ZERO);
    assert(!Mate5(RENJU, 15, moves).wins());
}

void quickWinCheck_vcfOnly_sameCounterFourGuard()
{
    using Case = std::tuple<Rule, Moves, Value>;
    for (const auto &[rule, moves, expected] : {Case {FREESTYLE, BlockIsDoubleFour, VALUE_ZERO},
                                                Case {STANDARD, BlockIsDoubleFour, VALUE_ZERO},
                                                Case {RENJU, BlockIsFourBehindFoul, VALUE_ZERO},
                                                Case {RENJU, BlockIsOnlyFourBehindFoul, VALUE_ZERO},
                                                Case {RENJU, BlockIsFalseDoubleThree, mate_in(5)},
                                                Case {RENJU, BlockIsRealFoul, mate_in(5)}}) {
        Board board(15);
        play(board, rule, moves);

        Value value = winCheck(board, rule, true);

        assert(value == expected);
    }
}

void quickWinCheck_vcfOnlyDoubleThree_noClaim()
{
    for (const Moves &moves : {FoulWithoutFour, ForbiddenCorners}) {
        Board board(15);
        play(board, RENJU, moves);

        Value value = winCheck(board, RENJU, true);

        assert(board.p4Count(WHITE, F_FLEX3_2X) > 0);
        assert(value == VALUE_ZERO);
    }
}

void quickWinCheck_renjuBetaAboveMate_skipsProof()
{
    for (const Moves &moves : {FoulWithoutFour, ForbiddenCorners, CornersAndFourThree}) {
        Board board(15);
        play(board, RENJU, moves);

        Value value = quickWinCheck<RENJU>(board, 0, mate_in(5) + 1);

        assert(value == VALUE_ZERO);
    }
}

void quickWinCheck_betaEqualsMate_encodesNonzeroPly()
{
    for (const Moves &moves : {FoulWithoutFour, ForbiddenCorners, CornersAndFourThree}) {
        Board board(15);
        play(board, RENJU, moves);

        Value value = quickWinCheck<RENJU>(board, 3, mate_in(8));

        assert(value == mate_in(8));
    }
}

/// Whether one of the four-threes or double threes behind a claim wins within five plies.
bool claimIsProven(const Board &board, Rule rule, const Moves &moves)
{
    Mate5 oracle(rule, board.size(), moves);
    FOR_EVERY_EMPTY_POS(&board, p)
    {
        const Pattern4 attack = board.pattern4(p, board.sideToMove());
        if ((attack == C_BLOCK4_FLEX3 || attack == F_FLEX3_2X) && oracle.winsAfter(p))
            return true;
    }
    return false;
}

template <Rule R>
void quickWinCheck_seededPositions_everyFivePlyClaimIsProven()
{
    // Games from an empty board hardly reach a rare counter-four. The others go on from a fixture.
    std::vector<Moves> starts {{}, {}, BlockIsDoubleFour};
    if (R == RENJU)
        starts = {{},
                  {},
                  FourBehindFoul,
                  BlockIsFourBehindFoul,
                  BlockIsOnlyFourBehindFoul,
                  ForbiddenCorners,
                  CornersAndFourThree,
                  CornersAndTwoDoubleThrees};

    for (int size : {5, 15, 20, 22}) {
        int  claims = 0;
        auto visit  = [&](const Board &board, const Moves &moves) {
            if (winCheck(board, R) == mate_in(5)) {
                claims++;
                assert(claimIsProven(board, R, moves));
            }
        };

        for (int game = 0; game < 60; game++)
            playSeededGame(R,
                           size,
                           game,
                           visit,
                           size == 5 ? Moves {} : starts[game % starts.size()]);

        // Two threats do not fit on the smallest board.
        assert(size == 5 ? claims == 0 : claims >= 20);
    }
}

// ---------------------------------------------------------------------------------------------
// Counter-four helpers

void mayHaveCounterFour_noFour_false()
{
    Board board(15);
    play(board, FREESTYLE, history({{3, 7}}, {{5, 7}, {6, 7}}, BLACK));

    bool counter = mayHaveCounterFour(board, WHITE);

    assert(!counter);
}

void mayHaveCounterFour_onlyFlexFour_true()
{
    Board board(15);
    play(board, FREESTYLE, BlockIsDoubleFour);

    bool counter = mayHaveCounterFour(board, WHITE);

    assert(board.p4Count(WHITE, B_FLEX4) == 3 && singleFours(board, WHITE) == 0);
    assert(counter);
}

template <Pattern4 Kind>
void mayHaveCounterFour_singleFour_true()
{
    // A three blocked at (3,7) has two fours. More stones turn both into a stronger kind.
    Moves white {{4, 7}, {5, 7}, {6, 7}};
    if (Kind == D_BLOCK4_PLUS)
        white.push_back({8, 6});
    if (Kind == C_BLOCK4_FLEX3)
        white = white + Moves {{7, 6}, {7, 8}, {8, 6}, {8, 8}};
    Board board(15);
    play(board, FREESTYLE, history({{3, 7}}, white, BLACK));

    bool counter = mayHaveCounterFour(board, WHITE);

    assert(board.p4Count(WHITE, Kind) == 2 && singleFours(board, WHITE) == 2);
    assert(board.p4Count(WHITE, B_FLEX4) == 0);
    assert(counter);
}

// Black threes and fours that cross at (7,7), a foul for Black.
const Moves DoubleThree = history({{6, 7}, {8, 7}, {7, 6}, {7, 8}}, {}, WHITE);
const Moves DoubleFour =
    history({{4, 7}, {5, 7}, {6, 7}, {7, 4}, {7, 5}, {7, 6}}, {{3, 7}, {7, 3}}, WHITE);
const Moves B4AndDoubleThree =
    history({{4, 7}, {5, 7}, {6, 7}, {7, 6}, {7, 8}, {6, 6}, {8, 8}}, {{3, 7}}, WHITE);
const Moves B4SAndDoubleThree =
    history({{3, 7}, {5, 7}, {6, 7}, {7, 6}, {7, 8}, {6, 6}, {8, 8}}, {}, WHITE);

void foulHidesFour_fourDirection_true()
{
    for (const Moves &moves : {DoubleFour, B4AndDoubleThree, B4SAndDoubleThree}) {
        Board board(15);
        play(board, RENJU, moves);

        bool hidden = foulHidesFour(board, {7, 7});

        assert(board.pattern4({7, 7}, BLACK) == FORBID);
        assert(hidden);
    }
}

void foulHidesFour_threesOnly_false()
{
    Board board(15);
    play(board, RENJU, DoubleThree);

    bool hidden = foulHidesFour(board, {7, 7});

    assert(board.pattern4({7, 7}, BLACK) == FORBID);
    assert(!hidden);
}

void foulHidesFour_ordinaryFour_false()
{
    Board board(15);
    play(board, RENJU, DoubleFour);

    bool hidden = foulHidesFour(board, {8, 7});

    assert(board.pattern({8, 7}, BLACK, 0) == B4 && board.pattern4({8, 7}, BLACK) == D_BLOCK4_PLUS);
    assert(!hidden);
}

void foulPointWithFour_noFoulPoint_false()
{
    Board board(15);
    play(board, RENJU, history({{4, 7}, {5, 7}, {6, 7}}, {{3, 7}}, WHITE));

    bool found = foulPointWithFour(board);

    assert(board.p4Count(BLACK, FORBID) == 0 && singleFours(board, BLACK) == 2);
    assert(!found);
}

void foulPointWithFour_doubleThreeOnly_false()
{
    Board board(15);
    play(board, RENJU, DoubleThree);

    bool found = foulPointWithFour(board);

    assert(board.p4Count(BLACK, FORBID) == 1);
    assert(!found);
}

void foulPointWithFour_overlineOnly_false()
{
    Board board(15);
    play(board, RENJU, history({{3, 7}, {4, 7}, {5, 7}, {7, 7}, {8, 7}}, {{2, 7}, {9, 7}}, WHITE));

    bool found = foulPointWithFour(board);

    assert(board.p4Count(BLACK, FORBID) == 1 && board.pattern({6, 7}, BLACK, 0) == OL);
    assert(!found);
}

void foulPointWithFour_doubleFour_true()
{
    Board board(15);
    play(board, RENJU, DoubleFour);

    bool found = foulPointWithFour(board);

    assert(board.p4Count(BLACK, FORBID) == 1);
    assert(found);
}

void foulPointWithFour_maskedB4OrB4S_true()
{
    for (auto [moves, four] : {std::pair {B4AndDoubleThree, B4}, {B4SAndDoubleThree, B4S}}) {
        Board board(15);
        play(board, RENJU, moves);

        bool found = foulPointWithFour(board);

        assert(board.pattern4({7, 7}, BLACK) == FORBID && board.pattern({7, 7}, BLACK, 0) == four);
        assert(found);
    }
}

void foulPointWithFour_sameLineOL_checksOtherCells()
{
    // (6,7) is a double four on one line, stored as OL. The same line has a four at (9,7), which
    // two threes hide. Several fouls without a four come first in board order.
    Board board(15);
    play(board,
         RENJU,
         history({{4, 7}, {7, 7}, {8, 7}, {10, 7}, {9, 6}, {9, 8}, {8, 6}, {10, 8}},
                 {{11, 7}},
                 WHITE));

    bool found = foulPointWithFour(board);

    assert(board.pattern({6, 7}, BLACK, 0) == OL && board.pattern4({6, 7}, BLACK) == FORBID);
    assert(board.pattern({9, 7}, BLACK, 0) == B4 && board.pattern4({9, 7}, BLACK) == FORBID);
    assert(board.pattern4({8, 5}, BLACK) == FORBID);
    assert(found);
}

void hasLegalCounterFour_allRepliesFouls_false()
{
    Board board(15);
    play(board, RENJU, ForbiddenCorners);

    bool counter = hasLegalCounterFour(board, {11, 11});

    assert(foulPointWithFour(board));
    assert(!counter);
}

void hasLegalCounterFour_maskedFourStaysLegal_true()
{
    Board board(15);
    play(board, RENJU, FourBehindFoul);

    bool counter = hasLegalCounterFour(board, {9, 9});

    assert(board.pattern4({9, 9}, WHITE) == F_FLEX3_2X);
    assert(counter);
}

void hasLegalCounterFour_attackUnmasksFour_true()
{
    Board board(15);
    play(board, RENJU, CornersAndTwoDoubleThrees);

    bool counter = hasLegalCounterFour(board, {5, 1});

    assert(board.pattern4({5, 5}, BLACK) == FORBID && !mayHaveCounterFour(board, BLACK));
    board.move<RENJU>({5, 1});
    assert(board.pattern4({5, 5}, BLACK) == E_BLOCK4);
    assert(counter);
}

/// Everything that quickWinCheck can read, and the identity of the position.
std::vector<uint64_t> state(const Board &board)
{
    std::vector<uint64_t> result {board.zobristKey(),
                                  uint64_t(board.ply()),
                                  uint64_t(board.sideToMove())};
    for (Color side : {BLACK, WHITE}) {
        for (int p4 = NONE; p4 < PATTERN4_NB; p4++)
            result.push_back(board.p4Count(side, Pattern4(p4)));
        FOR_EVERY_EMPTY_POS(&board, p)
        {
            result.push_back(board.pattern4(p, side));
            for (int dir = 0; dir < 4; dir++)
                result.push_back(board.pattern(p, side, dir));
        }
    }
    FOR_EVERY_CAND_POS(&board, p)
    {
        result.push_back(p);
    }
    return result;
}

void hasLegalCounterFour_afterProbe_restoresBoard()
{
    for (Pos attack : Moves {{5, 1}, {11, 11}}) {
        Board board(15);
        play(board, RENJU, CornersAndTwoDoubleThrees);
        const auto before = state(board);

        hasLegalCounterFour(board, attack);

        assert(state(board) == before);
    }
}

// ---------------------------------------------------------------------------------------------
// The oracle

void mate5_lastEmptyWithoutFive_draw()
{
    const Moves moves = drawing(R"(
XXOOX
OOXXO
XXOOX
OOXXO
XXOO.)",
                                BLACK);
    for (Rule rule : {FREESTYLE, STANDARD, RENJU}) {
        Mate5 oracle(rule, 5, moves);

        bool wins = oracle.wins();

        assert(!wins);
    }
}

void mate5_noLegalBlackReply_matchesDeclaredTerminalRule()
{
    // White (2,3) makes a four. The last empty cell would give Black seven in a column.
    const Moves moves = drawing(R"(
XXOXXXO
OOXXOXX
OOOXOXO
XX..OOO
OXOXXXO
OOXXOOX
XXOXOXO)",
                                WHITE);
    Mate5       oracle(RENJU, 7, moves);

    bool wins = oracle.winsAfter({2, 3});

    assert(!wins && !oracle.wins());
    Board board(7);
    play(board, RENJU, moves);
    board.move<RENJU>({2, 3});
    assert(board.movesLeft() == 1 && board.pattern4({3, 3}, WHITE) == A_FIVE);
    assert(board.checkForbiddenPoint({3, 3}));
}

void mate5_renjuBlackOverline_noFive()
{
    // Only the gap at (6,7) can complete the row, with six stones.
    const Moves row {{3, 7}, {4, 7}, {5, 7}, {7, 7}, {8, 7}}, ends {{2, 7}, {9, 7}};

    bool black     = Mate5(RENJU, 15, history(row, ends, BLACK)).wins();
    bool white     = Mate5(RENJU, 15, history(ends, row, WHITE)).wins();
    bool standard  = Mate5(STANDARD, 15, history(row, ends, BLACK)).wins();
    bool freestyle = Mate5(FREESTYLE, 15, history(row, ends, BLACK)).wins();

    assert(!black && !standard);
    assert(white && freestyle);
}

void mate5_defenceMakesFour_refutesClaim()
{
    const Moves threes = parse("6,7 8,7 7,6 7,8");

    bool againstTwo =
        Mate5(FREESTYLE, 15, history(threes, {{1, 1}, {2, 1}}, BLACK)).winsAfter({7, 7});
    bool againstThree =
        Mate5(FREESTYLE, 15, history(threes, {{1, 1}, {2, 1}, {3, 1}}, BLACK)).winsAfter({7, 7});

    assert(againstTwo && !againstThree);
}

void mate5_passInHistory_keepsSide()
{
    const Moves moves {{6, 7}, Pos::PASS, {7, 7}, Pos::PASS, {8, 7}, Pos::PASS};

    bool black = Mate5(RENJU, 15, moves).wins();
    bool white = Mate5(RENJU, 15, moves + Moves {Pos::PASS}).wins();

    assert(black && !white);
}

void mate5_winsAfter_judgesOnlyTheGivenAttack()
{
    Mate5 oracle(RENJU, 15, BlockIsFalseDoubleThree);

    bool fourThree = oracle.winsAfter({9, 8}), quiet = oracle.winsAfter({0, 0});

    assert(oracle.wins());
    assert(fourThree && !quiet);
}

void mate5_counterFours_listsOnlyLegalFours()
{
    // (3,6) also makes a four but is a foul. Against a four, (0,0) and (0,4) come too late.
    const Moves afterThrees = Mate5(RENJU, 15, FourBehindFoul).counterFours({9, 9});
    const Moves afterFour   = Mate5(FREESTYLE, 15, BlockIsDoubleFour).counterFours({4, 4});

    assert((afterThrees == Moves {{3, 5}}));
    assert((afterFour == Moves {{4, 0}}));
}

/// Plays out every legal line and looks for a five after each move, by the same terminal rules.
class PlainSearch
{
public:
    PlainSearch(Rule rule, int size, const Moves &moves)
        : rule(rule)
        , board(size, CandidateRange::FULL_BOARD)
        , stones(size, std::vector<Color>(size, EMPTY))
    {
        board.newGame(rule);
        for (Pos move : moves)
            play(move);
    }

    bool wins(int plies)
    {
        const Color side = board.sideToMove();
        for (Pos attack : legalMoves()) {
            play(attack);
            bool won = hasFive(side);
            if (!won && plies > 1) {
                const Moves replies = legalMoves();
                won                 = !replies.empty();
                for (size_t i = 0; won && i < replies.size(); i++) {
                    play(replies[i]);
                    won = !hasFive(~side) && wins(plies - 2);
                    undo(replies[i]);
                }
            }
            undo(attack);
            if (won)
                return true;
        }
        return false;
    }

    /// No side has a five or could make one at once.
    bool isQuiet()
    {
        for (Color side : {BLACK, WHITE}) {
            if (hasFive(side))
                return false;
            for (auto &row : stones)
                for (Color &cell : row)
                    if (cell == EMPTY) {
                        cell            = side;
                        const bool five = hasFive(side);
                        cell            = EMPTY;
                        if (five)
                            return false;
                    }
        }
        return true;
    }

private:
    void play(Pos p)
    {
        if (p != Pos::PASS)
            stones[p.y()][p.x()] = board.sideToMove();
        board.move(rule, p);
    }

    void undo(Pos p)
    {
        board.undo(rule);
        stones[p.y()][p.x()] = EMPTY;
    }

    Moves legalMoves() const
    {
        Moves moves;
        for (int y = 0; y < board.size(); y++)
            for (int x = 0; x < board.size(); x++)
                if (at(x, y) == EMPTY
                    && !(rule == RENJU && board.sideToMove() == BLACK
                         && board.checkForbiddenPoint({x, y})))
                    moves.emplace_back(x, y);
        return moves;
    }

    Color at(int x, int y) const
    {
        return x < 0 || y < 0 || x >= board.size() || y >= board.size() ? WALL : stones[y][x];
    }

    bool hasFive(Color side) const
    {
        const bool exact = rule == STANDARD || rule == RENJU && side == BLACK;
        for (int y = 0; y < board.size(); y++)
            for (int x = 0; x < board.size(); x++)
                for (auto [dx, dy] : {std::pair {1, 0}, {0, 1}, {1, 1}, {1, -1}}) {
                    int length = 0;
                    while (at(x + length * dx, y + length * dy) == side)
                        length++;
                    if (at(x - dx, y - dy) != side && (exact ? length == 5 : length >= 5))
                        return true;
                }
        return false;
    }

    Rule                            rule;
    Board                           board;
    std::vector<std::vector<Color>> stones;
};

template <Rule R>
void mate5_smallEndgames_matchPlainEnumeration()
{
    PRNG prng(22);
    int  outcomes[4] {};  // not won, then won in one, three and five plies
    for (int size : {5, 6, 7})
        for (int boards = 0; boards < 40;) {
            // Stripes without a line of five, some stones changed, and eight cells left open.
            Moves cells, stones[2];
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                    cells.emplace_back(x, y);
            for (size_t i = 0; i < cells.size(); i++) {
                std::swap(cells[i], cells[i + prng() % (cells.size() - i)]);
                const bool stripe = (cells[i].x() + 2 * cells[i].y()) % 4 < 2;
                if (i >= 8)
                    stones[stripe ^ (prng() % 8 == 0)].push_back(cells[i]);
            }
            const Moves moves = history(stones[BLACK], stones[WHITE], Color(prng() % 2));

            // Most boards are decided or dead. Keep those with some play left.
            Board board(size);
            play(board, R, moves);
            PlainSearch plain(R, size, moves);
            if (singleFours(board, board.sideToMove()) < 3 || !plain.isQuiet())
                continue;
            boards++;

            bool wins = Mate5(R, size, moves).wins();

            const int plies = plain.wins(1) ? 1 : plain.wins(3) ? 3 : plain.wins(5) ? 5 : 0;
            assert(wins == (plies > 0));
            outcomes[(plies + 1) / 2]++;
        }
    assert(outcomes[0] >= 50 && outcomes[1] == 0 && outcomes[2] >= 10 && outcomes[3] >= 5);
}

}  // namespace

void runWinCheckTests()
{
    RUN_TEST(quickWinCheck_fourThreeBlockIsOnlyDoubleFour_noWin<FREESTYLE>);
    RUN_TEST(quickWinCheck_fourThreeBlockIsOnlyDoubleFour_noWin<STANDARD>);
    RUN_TEST(quickWinCheck_renjuDoubleThreeBlackFourBehindFoul_noWin<FourBehindFoul>);
    RUN_TEST(quickWinCheck_renjuDoubleThreeBlackFourBehindFoul_noWin<FourBehindFoulLater>);
    RUN_TEST(quickWinCheck_renjuFoulPointsWithoutFour_stillWin);
    RUN_TEST(quickWinCheck_renjuForcedBlockFalseDoubleThree_stillWin);
    RUN_TEST(quickWinCheck_renjuForcedBlockLegalFourBehindFoul_noWin);
    RUN_TEST(quickWinCheck_renjuForcedBlockOnlyFourBehindFoul_noWin);
    RUN_TEST(quickWinCheck_renjuForcedBlockRealFoulWithFour_stillWin);
    RUN_TEST(quickWinCheck_renjuFourThreeFoulFourElsewhere_stillWin);
    RUN_TEST(quickWinCheck_fourForbiddenCorners_keepsWhiteWin);
    RUN_TEST(quickWinCheck_renjuOnlySecondDoubleThreeSafe_stillWin);
    RUN_TEST(quickWinCheck_renjuBlackFakeFourThree_noWin);
    RUN_TEST(quickWinCheck_vcfOnly_sameCounterFourGuard);
    RUN_TEST(quickWinCheck_vcfOnlyDoubleThree_noClaim);
    RUN_TEST(quickWinCheck_renjuBetaAboveMate_skipsProof);
    RUN_TEST(quickWinCheck_betaEqualsMate_encodesNonzeroPly);
    RUN_TEST(quickWinCheck_seededPositions_everyFivePlyClaimIsProven<FREESTYLE>);
    RUN_TEST(quickWinCheck_seededPositions_everyFivePlyClaimIsProven<STANDARD>);
    RUN_TEST(quickWinCheck_seededPositions_everyFivePlyClaimIsProven<RENJU>);
    RUN_TEST(mayHaveCounterFour_noFour_false);
    RUN_TEST(mayHaveCounterFour_onlyFlexFour_true);
    RUN_TEST(mayHaveCounterFour_singleFour_true<E_BLOCK4>);
    RUN_TEST(mayHaveCounterFour_singleFour_true<D_BLOCK4_PLUS>);
    RUN_TEST(mayHaveCounterFour_singleFour_true<C_BLOCK4_FLEX3>);
    RUN_TEST(foulHidesFour_fourDirection_true);
    RUN_TEST(foulHidesFour_threesOnly_false);
    RUN_TEST(foulHidesFour_ordinaryFour_false);
    RUN_TEST(foulPointWithFour_noFoulPoint_false);
    RUN_TEST(foulPointWithFour_doubleThreeOnly_false);
    RUN_TEST(foulPointWithFour_overlineOnly_false);
    RUN_TEST(foulPointWithFour_doubleFour_true);
    RUN_TEST(foulPointWithFour_maskedB4OrB4S_true);
    RUN_TEST(foulPointWithFour_sameLineOL_checksOtherCells);
    RUN_TEST(hasLegalCounterFour_allRepliesFouls_false);
    RUN_TEST(hasLegalCounterFour_maskedFourStaysLegal_true);
    RUN_TEST(hasLegalCounterFour_attackUnmasksFour_true);
    RUN_TEST(hasLegalCounterFour_afterProbe_restoresBoard);
    RUN_TEST(mate5_lastEmptyWithoutFive_draw);
    RUN_TEST(mate5_noLegalBlackReply_matchesDeclaredTerminalRule);
    RUN_TEST(mate5_renjuBlackOverline_noFive);
    RUN_TEST(mate5_defenceMakesFour_refutesClaim);
    RUN_TEST(mate5_passInHistory_keepsSide);
    RUN_TEST(mate5_winsAfter_judgesOnlyTheGivenAttack);
    RUN_TEST(mate5_counterFours_listsOnlyLegalFours);
    RUN_TEST(mate5_smallEndgames_matchPlainEnumeration<FREESTYLE>);
    RUN_TEST(mate5_smallEndgames_matchPlainEnumeration<STANDARD>);
    RUN_TEST(mate5_smallEndgames_matchPlainEnumeration<RENJU>);
}
