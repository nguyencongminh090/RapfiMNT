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

#include "../../core/pos.h"
#include "../../core/types.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace Search::AB {

/// The root result of one search thread, as seen by the best thread selection.
struct ThreadResult
{
    Pos   move;   ///< Best root move, Pos::NONE if the thread has none
    Value value;  ///< Value of the best root move, may be a sentinel
    int   depth;  ///< Completed depth
};

/// Select the thread whose root result should be played. Independent of the thread order, except
/// that the first one is taken among equal results.
///   1. If any thread has a winning mate, pick the shortest mate.
///   2. Otherwise vote among the non-losing threads by value and depth. Threads that agree on the
///      winning move always tie in votes, so the deepest of them is picked before the highest
///      value: the value is reported and drives the swap decision.
///   3. If all threads are losing, pick the longest resistance.
/// Results without a move or with a sentinel value are ignored.
/// @return Index of the selected result, or 0 (the main thread) if no result is valid.
inline size_t pickBestResult(const std::vector<ThreadResult> &results)
{
    constexpr int    DepthBias = 15;
    constexpr size_t None      = size_t(-1);

    auto isValid = [](const ThreadResult &r) {
        return r.move != Pos::NONE && r.value > -VALUE_INFINITE && r.value < VALUE_INFINITE;
    };
    auto isNonMate = [&](const ThreadResult &r) {
        return isValid(r) && r.value > VALUE_MATED_IN_MAX_PLY && r.value < VALUE_MATE_IN_MAX_PLY;
    };

    // The highest value is the shortest win, or the longest loss if every thread is losing.
    size_t best       = None;
    Value  minNonMate = VALUE_INFINITE;
    for (size_t i = 0; i < results.size(); i++) {
        const ThreadResult &r = results[i];
        if (!isValid(r))
            continue;
        if (best == None || r.value > results[best].value
            || (r.value == results[best].value && r.depth > results[best].depth))
            best = i;
        if (isNonMate(r))
            minNonMate = std::min(minNonMate, r.value);
    }

    if (best == None)
        return 0;
    if (!isNonMate(results[best]))
        return best;

    // Complete the vote totals before comparing them.
    std::unordered_map<Pos, int64_t> votes;
    for (const ThreadResult &r : results)
        if (isNonMate(r))
            votes[r.move] += int64_t(r.value - minNonMate + DepthBias) * r.depth;

    best = None;
    for (size_t i = 0; i < results.size(); i++) {
        const ThreadResult &r = results[i];
        if (!isNonMate(r))
            continue;
        if (best == None) {
            best = i;
            continue;
        }

        const ThreadResult &b         = results[best];
        const int64_t       voteDelta = votes[r.move] - votes[b.move];
        if (voteDelta > 0
            || (voteDelta == 0 && (r.depth > b.depth || (r.depth == b.depth && r.value > b.value))))
            best = i;
    }
    return best;
}

}  // namespace Search::AB
