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

#pragma once

#include "../game/board.h"

namespace Search {

// Local Standard 15x15 policy stencil. A three (including a blocked three) or
// stronger has two stones in a five-cell segment through the move. At least
// one lies at distance <= 3 along a line, for either color.
template <int Radius>
Bitboard compactCandidates(const Board &board, const Bitboard &full)
{
    static_assert(Radius == 2 || Radius == 3);
    assert(board.size() == 15);
    constexpr int Ray = Radius + 1;

    // Leave zero rows above and below the board. Build one square from the
    // union of nearby rows, then add the eight outer endpoints.
    uint32_t stones[15 + 2 * Ray] {};
    for (int y = 0; y < 15; ++y)
        stones[y + Ray] = board.onBoard().row(y) & ~board.emptyCells().row(y);

    Bitboard result {};
    for (int y = 0; y < 15; ++y) {
        const auto *row  = stones + y + Ray;
        uint32_t    band = row[0];
        for (int d = 1; d <= Radius; ++d)
            band |= row[-d] | row[d];
        uint32_t square = band;
        for (int d = 1; d <= Radius; ++d)
            square |= (band << d) | (band >> d);
        const uint32_t outer = row[-Ray] | row[Ray];
        const uint32_t rays  = outer | row[0];
        const uint32_t bits  = square | outer | (rays << Ray) | (rays >> Ray);
        const Pos      first(0, y);
        result.words[first >> 6] |= uint64_t(bits) << (first & 63);
    }
    result.setIntersect(result, full);
    return result;
}

}  // namespace Search
