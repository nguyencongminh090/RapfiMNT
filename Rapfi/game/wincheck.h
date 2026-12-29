/*
 *  Rapfi, a Gomoku/Renju playing engine supporting piskvork protocol.
 *  Copyright (C) 2022  Rapfi developers
 *  Modified 2026-12-28 for SEARCH-24 (Freestyle four-three completion).
 *  Modified 2026-12-28 for SEARCH-22 (counter-fours against five-ply wins).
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

#pragma once

#include "../core/pos.h"
#include "../core/types.h"
#include "board.h"
#include "scopedmove.h"

/// Line pattern at an offset from a hypothetical Freestyle attack on an empty square.
inline Pattern2x
freestylePatternAfterAttack(const Board &board, Pos pos, Color self, int dir, int offset)
{
    constexpr int radius = PatternConfig::HalfLineLen<FREESTYLE>;
    uint64_t      line = board.getKeyAt<FREESTYLE>(pos, dir) ^ (uint64_t(1 + self) << (2 * radius));
    return PatternConfig::lookupPattern<FREESTYLE>(rotr(line, 2 * offset));
}

/// Offset of the unique five-completing reply on the block-four line of a Freestyle four-three.
inline int freestyleFourCompletionOffset(const Board &board, Pos pos, Color self, int dir)
{
    auto candidate = [&](int step) {
        for (int i = 1; i <= PatternConfig::HalfLineLen<FREESTYLE>; i++) {
            int   offset = i * step;
            Pos   reply  = pos + offset * DIRECTION[dir];
            Color piece  = board.get(reply);
            if (piece != self)
                return piece == EMPTY && board.pattern(reply, self, dir) >= B4 ? offset : 0;
        }
        return 0;
    };

    // Both rays can contain a four before the attack. Only one completes this five.
    int left = candidate(-1), right = candidate(1);
    assert(left || right);
    if (left && (!right || freestylePatternAfterAttack(board, pos, self, dir, left)[self] == F5))
        return left;
    return right;
}

/// A freestyle four-three has one block-four line and a unique winning completion on it.
/// Only that direction changes at the forced reply when the attacker plays the four-three.
inline bool freestyleFourThreeHasCounterFour(const Board &board, Pos pos, Color self)
{
    for (int dir = 0; dir < 4; dir++) {
        Pattern threat = board.pattern(pos, self, dir);
        if (threat != B4 && threat != B4S)
            continue;

        int offset = freestyleFourCompletionOffset(board, pos, self, dir);
        Pos reply  = pos + offset * DIRECTION[dir];
        if (board.pattern4(reply, ~self) < E_BLOCK4)
            return false;
        if (board.pattern(reply, ~self, dir) < B4
            || freestylePatternAfterAttack(board, pos, self, dir, offset)[~self] >= B4)
            return true;
        for (int other = 0; other < 4; other++)
            if (other != dir && board.pattern(reply, ~self, other) >= B4)
                return true;
        return false;
    }
    assert(false && "four-three has no winning completion");
    return true;
}

/// Whether `side` can make a four. A four of Black that is marked as a Renju foul is not counted.
inline bool mayHaveCounterFour(const Board &board, Color side)
{
    return board.p4Count(side, B_FLEX4) + board.p4Count(side, C_BLOCK4_FLEX3)
               + board.p4Count(side, D_BLOCK4_PLUS) + board.p4Count(side, E_BLOCK4)
           > 0;
}

/// Whether `pos` makes a four for Black but is marked as a Renju foul. The mark is provisional:
/// checkForbiddenPoint() can still find a double three legal, and then the four counts.
inline bool foulHidesFour(const Board &board, Pos pos)
{
    if (board.pattern4(pos, BLACK) != FORBID)
        return false;
    for (int dir = 0; dir < 4; dir++)
        if (board.pattern(pos, BLACK, dir) >= B4)
            return true;
    return false;
}

/// Whether any foul mark hides a four of Black. A double four within one line shows as OL at the
/// cell that makes it, but the outermost four point of that line always shows as B4 or B4S.
inline bool foulPointWithFour(const Board &board)
{
    if (board.p4Count(BLACK, FORBID) == 0)
        return false;
    FOR_EVERY_EMPTY_POS(&board, pos)
    {
        if (foulHidesFour(board, pos))
            return true;
    }
    return false;
}

/// Whether Black has a legal four after White's `attack` in Renju. The attack must not make a four
/// itself. Its stone can break one half of a double four, and the other half is then legal.
inline bool hasLegalCounterFour(const Board &board, Pos attack)
{
    ScopedMove<RENJU> probe(board, attack);
    if (mayHaveCounterFour(board, BLACK))
        return true;
    FOR_EVERY_EMPTY_POS(&board, pos)
    {
        if (foulHidesFour(board, pos) && !board.checkForbiddenPoint(pos))
            return true;
    }
    return false;
}

/// Statically detect a forced win or loss for the side to move from the pattern counts the board
/// already maintains, without searching. Cheap enough to call at every node.
/// @param board The board state of a position to check.
/// @param ply The current search ply, used to encode mate distance into the returned value.
/// @param beta Current beta value (alpha-beta only). Lets Renju skip the deeper, more expensive
///     mate types unless detecting one could still raise beta.
/// @param vcfOnly Only report wins made of fours (VCN VC4 attacker). Skips the double-three rule:
///     a double three is not a VCF, and the VCN defender may answer it with a pass.
/// @return VALUE_ZERO when nothing conclusive is found. Otherwise a mate score (>= VALUE_MATE or
///     <= -VALUE_MATE) whose magnitude encodes the number of plies to the end of the game.
template <Rule R>
inline Value
quickWinCheck(const Board &board, int ply, Value beta = VALUE_INFINITE, bool vcfOnly = false)
{
    Color self = board.sideToMove(), oppo = ~self;

    // We complete a five with this move.
    if (board.p4Count(self, A_FIVE))
        return mate_in(ply + 1);

    // Opponent threatens a five next move: we can parry a single one, but two or more is a loss.
    switch (board.p4Count(oppo, A_FIVE)) {
    case 0: break;
    case 1: return VALUE_ZERO;
    default: return mated_in(ply + 2);
    }

    // A flex four is an unstoppable double threat: we win in two of our moves.
    if (board.p4Count(self, B_FLEX4))
        return mate_in(ply + 3);

    // NOTE: a symmetric "opponent has flex four on multiple lines and we have nothing above a
    // block four, so we lose in three" rule is intentionally absent. The pattern counts cannot
    // distinguish two flex fours sharing one line from two on different lines, so this check
    // would misfire on the shared-line case; detecting it is left to the search.

    // Check the deeper, costlier mate types only for Freestyle/Standard, or in Renju when
    // detecting one could still raise beta.
    if (R != Rule::RENJU || mate_in(ply + 5) >= beta) {
        // C_BLOCK4_FLEX3 winning type: a block four that simultaneously makes a flex three.
        if (int c_count = board.p4Count(self, C_BLOCK4_FLEX3)) {
            // If the opponent has no four of their own, the threat is unstoppable.
            if (!mayHaveCounterFour(board, oppo)
                && (R != Rule::RENJU || self == WHITE && !foulPointWithFour(board)))
                return mate_in(ply + 5);

            // Otherwise play out each C_BLOCK4_FLEX3 candidate and check statically whether the
            // opponent's forced block-five reply also defends the follow-up flex three.
            FOR_EVERY_CAND_POS(&board, pos)
            {
                if (board.pattern4(pos, self) != C_BLOCK4_FLEX3)
                    continue;

                if constexpr (R == Rule::FREESTYLE) {
                    if (!freestyleFourThreeHasCounterFour(board, pos, self))
                        return mate_in(ply + 5);
                }
                else {
                    ScopedMove<R> probe(board, pos);
                    Pos           defendMove = board.stateInfo().lastPattern4(self, A_FIVE);
                    Pattern4      defendP4   = board.pattern4(defendMove, oppo);
                    bool          hasDefend  = defendP4 >= E_BLOCK4
                                     || R == Rule::RENJU && foulHidesFour(board, defendMove)
                                            && !board.checkForbiddenPoint(defendMove);
                    // In Renju the flex three may rely on a follow-up flex four that is itself
                    // forbidden, making this C move a false threat.
                    bool isFakeCMove = R == Rule::RENJU && board.p4Count(self, B_FLEX4) == 0;
                    if (!hasDefend && !isFakeCMove)
                        return mate_in(ply + 5);
                }

                if (--c_count == 0)
                    goto check_flex3_2x;
            }
        }

    check_flex3_2x:
        // F_FLEX3_2X winning type: a double flex three is unstoppable if the opponent has no
        // block-four or flex-four reply to interrupt it first. Not a VCF, so not in vcfOnly mode.
        // Renju allows them only to White.
        if (!vcfOnly && board.p4Count(self, F_FLEX3_2X) && !mayHaveCounterFour(board, oppo)) {
            if (R != Rule::RENJU || !foulPointWithFour(board))
                return mate_in(ply + 5);

            // All of Black's fours are marked as fouls. One attack that leaves none legal suffices.
            FOR_EVERY_CAND_POS(&board, pos)
            {
                if (board.pattern4(pos, self) == F_FLEX3_2X && !hasLegalCounterFour(board, pos))
                    return mate_in(ply + 5);
            }
        }
    }

    return VALUE_ZERO;
}

/// Runtime-rule dispatch wrapper around the rule-templated quickWinCheck. Note the default beta
/// differs from the template's (it gates the deeper Renju checks); pass it explicitly when
/// passing vcfOnly.
inline Value quickWinCheck(Rule         rule,
                          const Board &board,
                          int          ply,
                          Value        beta    = VALUE_MATE_IN_MAX_PLY,
                          bool         vcfOnly = false)
{
    switch (rule) {
    default:
    case FREESTYLE: return quickWinCheck<FREESTYLE>(board, ply, beta, vcfOnly);
    case STANDARD: return quickWinCheck<STANDARD>(board, ply, beta, vcfOnly);
    case RENJU: return quickWinCheck<RENJU>(board, ply, beta, vcfOnly);
    }
}
