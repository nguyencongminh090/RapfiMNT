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

#include "../core/pos.h"
#include "../game/movegen.h"

#include <algorithm>
#include <cstddef>
#include <type_traits>

namespace Search {

/// Sort `n` moves best-first under ScoredMove::ScoreComparator (score descending, then pos
/// ascending) with an LSD radix sort on a packed integer key. Every byte of each ScoredMove,
/// including the rawScore/policy union, travels with its move. On a list of distinct `pos` the
/// result is byte-identical to std::sort with ScoreComparator. Requires n <= MAX_MOVES; n <= 1
/// is a no-op. Defined NO_INLINE in movepick.cpp so its stack arrays stay out of search frames.
void radixSortByScore(ScoredMove *begin, size_t n);

/// Sort `n` moves best-first under ScoredMove::PolicyComparator (policy descending, then pos
/// ascending) using a 2-pass LSD radix sort over the order-preserving top-16 bits of IEEE-754
/// float followed by a linear insertion-sort fixup. Normalizes -0.0f to +0.0f for ordering
/// while preserving all 8 bytes of every ScoredMove (including score and -0.0f sign bit).
/// Falls back to std::sort if any policy is NaN. Requires n <= MAX_MOVES; n <= 1 is a no-op.
void radixSortByPolicy(ScoredMove *begin, size_t n);

#ifdef USE_AVX512
/// PERF-02: byte-identical replacement of fastPartialSort's insertion branch (n <=
/// InsertionSortLimit) under ScoredMove::ScoreComparator. That loop is exactly
///  1. a partition by `score >= limit` in which begin[0] always stays in the prefix and the
///     below-limit moves form a FIFO queue (each qualifying move swaps the queue front into its
///     own slot), then
///  2. a *stable* sort of the prefix ({begin[0]} + qualifying moves, in arrival order).
/// This does both without data-dependent branches: a masked-select partition, then an AVX-512
/// rank sort on (score desc, pos asc, arrival index). Stability matters: real lists contain
/// duplicate pos with different union bits. Defined NO_INLINE in movepick.cpp.
void insertionBranchByScore(ScoredMove *begin, size_t n, Score limit);
#endif

/// Lists up to this size take fastPartialSort's insertion branch.
inline constexpr size_t InsertionSortLimit = MAX_MOVES / 4;

/// Partial sort the move list up to the score limit. It dynamiclly decides
/// which sorting algorithm to use based on how many moves are in the list.
template <typename Comparator>
void fastPartialSort(ScoredMove *begin, ScoredMove *end, Score limit, Comparator comp)
{
    // heuristic values
    constexpr size_t SortLimit = MAX_MOVES * 2 / 3;

    size_t nMoves = end - begin;
    if (nMoves <= InsertionSortLimit) {
#ifdef USE_AVX512
        if constexpr (std::is_same_v<Comparator, ScoredMove::ScoreComparator>) {
            insertionBranchByScore(begin, nMoves, limit);
            return;
        }
#endif
        // Sorts moves in descending order up to and including a given limit.
        // The order of moves smaller than the limit is left unspecified.
        for (ScoredMove *sortedEnd = begin, *p = begin + 1; p < end; ++p)
            if (p->score >= limit) {
                ScoredMove tmp = *p, *q;
                *p             = *++sortedEnd;
                for (q = sortedEnd; q != begin && comp(tmp, *(q - 1)); --q)
                    *q = *(q - 1);
                *q = tmp;
            }
    }
    else if (nMoves <= SortLimit) {
        // PERF-01 / PERF-06: same unique order as std::sort (strict total order on distinct pos),
        // without introsort's mispredicted partition branches.
        if constexpr (std::is_same_v<Comparator, ScoredMove::ScoreComparator>)
            radixSortByScore(begin, nMoves);
        else if constexpr (std::is_same_v<Comparator, ScoredMove::PolicyComparator>)
            radixSortByPolicy(begin, nMoves);
        else
            std::sort(begin, end, comp);
    }
    else {
        std::partial_sort(begin, begin + SortLimit, end, comp);
    }
}

}  // namespace Search
