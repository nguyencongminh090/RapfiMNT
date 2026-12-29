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

// Adapted for Rapfi on 2026-12-26 from Momoku ec762459 src/search.cpp, complete_pv_from_tt.
// SPDX-License-Identifier: GPL-3.0-only
//
// Copyright (C) 2024-2026 Momoku contributors
//
// This file is part of Momoku.
//
// Momoku is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 3 of the License.
//
// Momoku is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with Momoku. If not, see <https://www.gnu.org/licenses/>.

#include "winningpv.h"

#include "../../game/board.h"
#include "../hashtable.h"
#include "parameter.h"
#include "searcher.h"

#include <algorithm>

namespace Search::AB {

void completeWinningPv(const Board      &root,
                       Rule              rule,
                       Value             value,
                       const HashTable  &table,
                       std::vector<Pos> &pv)
{
    if (pv.empty() || value <= VALUE_MATE_FROM_DATABASE || value >= VALUE_MATE)
        return;

    const int   distance = mate_step(value, 0);
    const int   limit    = std::min({distance, MAX_PLY, root.movesLeft()});
    const Color winner   = root.sideToMove();
    Board       board(root, nullptr);  // Detached from worker history and evaluator.

    auto legal = [&](Pos move) {
        return board.isInBoard(move) && board.isEmpty(move)
               && !(rule == RENJU && board.sideToMove() == BLACK
                    && board.checkForbiddenPoint(move));
    };

    auto uniqueLegalMove = [&](Color side, Pattern4 pattern) {
        Pos only = Pos::NONE;
        FOR_EVERY_EMPTY_POS(&board, pos)
        {
            if (board.pattern4(pos, side) != pattern || !legal(pos))
                continue;
            if (only)
                return Pos::NONE;
            only = pos;
        }
        return only;
    };

    // Replay the selected worker's line, including any saved iteration used for display.
    int ply = 0;
    for (; ply < limit && ply < int(pv.size()); ++ply) {
        Pos move = pv[ply];
        if (!legal(move)) {
            pv.resize(ply);
            return;
        }
        if (board.pattern4(move, board.sideToMove()) == A_FIVE) {
            pv.resize(board.sideToMove() == winner ? ply + 1 : ply);
            return;
        }
        board.move(rule, move);
    }
    pv.resize(ply);

    for (; ply < limit; ++ply) {
        const Color us     = board.sideToMove();
        const bool  wins   = board.p4Count(us, A_FIVE) != 0;
        const bool  blocks = !wins && board.p4Count(~us, A_FIVE);
        if ((wins && us != winner) || (!wins && ply + 1 == distance))
            break;

        // With no immediate five, only consider the last flex-four sequence.
        // A defence against a flex four need not occupy a flex-four point,
        // so even a single such point is not evidence of a forced reply.
        const bool flex = !wins && !blocks;
        if (flex && (distance - ply != (us == winner ? 3 : 4) || !board.p4Count(winner, B_FLEX4)))
            break;

        const Color    side    = blocks ? ~us : winner;
        const Pattern4 pattern = flex ? B_FLEX4 : A_FIVE;
        Pos            next    = flex && us != winner ? Pos::NONE : uniqueLegalMove(side, pattern);

        // Only a matching exact mate can select among tactical alternatives.
        if (!next) {
            auto hint = table.peek(board.zobristKey(), ply);
            if (!hint || hint->bound != BOUND_EXACT
                || hint->value != (us == winner ? value : -value) || !legal(hint->move)
                || board.pattern4(hint->move, side) != pattern)
                break;
            next = hint->move;
        }

        board.move(rule, next);
        if (flex
            && (board.p4Count(~winner, A_FIVE)
                || (us == winner ? board.p4Count(winner, A_FIVE) < 2
                                 : !board.p4Count(winner, B_FLEX4))))
            break;
        pv.push_back(next);
        if (wins)
            break;
    }
}

}  // namespace Search::AB
