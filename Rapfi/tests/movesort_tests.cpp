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

// PERF-01 tests (docs/todo/PERF-01-movepick-branch-miss.md): radixSortByScore must reproduce
// std::sort + ScoreComparator byte for byte, and fastPartialSort / MovePicker must keep the exact
// order they had before the change. The fastPartialSort reference is a frozen copy of the
// pre-PERF-01 code, because its insertion and partial_sort branches have implementation-defined
// orders that are part of the search behaviour.
//
// PERF-02 tests (docs/todo/PERF-02-insertion-branch-sort.md): on AVX-512 builds the insertion
// branch under ScoreComparator runs insertionBranchByScore, which must equal the frozen loop byte
// for byte, including the order of the below-limit tail and of duplicate pos (stability).

#include "testutil.h"

#include "../core/pos.h"
#include "../core/random.h"
#include "../core/types.h"
#include "../eval/classicalpolicy.h"
#include "../eval/evaluator.h"
#include "../eval/scoretables.h"
#include "../game/board.h"
#include "../game/movegen.h"
#include "../search/history.h"
#include "../search/movepick.h"
#include "../search/movesort.h"
#include "../search/searchengine.h"
#include "../search/searchthread.h"

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <unordered_set>
#include <vector>

using Search::MovePicker;

namespace {

/// Frozen copy of fastPartialSort as of commit 962fedd (before PERF-01). Do not edit: it is the
/// behavioural reference the live implementation must keep matching.
template <typename Comparator>
void frozenFastPartialSort(ScoredMove *begin, ScoredMove *end, Score limit, Comparator comp)
{
    constexpr size_t InsertionSortLimit = MAX_MOVES / 4;
    constexpr size_t SortLimit          = MAX_MOVES * 2 / 3;

    size_t nMoves = end - begin;
    if (nMoves <= InsertionSortLimit) {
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
        std::sort(begin, end, comp);
    }
    else {
        std::partial_sort(begin, begin + SortLimit, end, comp);
    }
}

constexpr size_t InsertionSortLimit = MAX_MOVES / 4;      // 121
constexpr size_t SortLimit          = MAX_MOVES * 2 / 3;  // 323

uint32_t unionBits(const ScoredMove &m)
{
    uint32_t u;
    std::memcpy(&u, reinterpret_cast<const char *>(&m) + 4, 4);
    return u;
}

void setUnionBits(ScoredMove &m, uint32_t u)
{
    std::memcpy(reinterpret_cast<char *>(&m) + 4, &u, 4);
}

ScoredMove makeMove(int pos, int score, uint32_t bits)
{
    ScoredMove m;
    std::memset(&m, 0, sizeof(m));
    m.pos   = Pos(int16_t(pos));
    m.score = Score(score);
    setUnionBits(m, bits);
    return m;
}

bool sameBytes(const std::vector<ScoredMove> &a, const std::vector<ScoredMove> &b)
{
    return a.size() == b.size()
           && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(ScoredMove)) == 0);
}

/// `n` distinct pos values drawn from the whole int16 range, the extremes included when n >= 2.
std::vector<int> distinctPositions(PRNG &prng, size_t n)
{
    std::vector<int>        out;
    std::unordered_set<int> seen;
    if (n >= 2) {
        out = {-32768, 32767};
        seen.insert(out.begin(), out.end());
    }
    while (out.size() < n) {
        int p = int(int16_t(uint16_t(prng())));
        if (seen.insert(p).second)
            out.push_back(p);
    }
    std::shuffle(out.begin(), out.end(), prng);
    out.resize(n);
    return out;
}

enum class ScoreRange { Full, Narrow };

/// Random move list with distinct pos. Full: scores over all of int16 with the extremes forced
/// in; Narrow: scores in [-4, 4] so ties (broken by pos) are common and negatives are present.
std::vector<ScoredMove> randomScoredList(PRNG &prng, size_t n, ScoreRange range)
{
    std::vector<int>        pos = distinctPositions(prng, n);
    std::vector<ScoredMove> list;
    for (size_t i = 0; i < n; i++) {
        int score = range == ScoreRange::Full ? int(int16_t(uint16_t(prng())))
                                              : int(prng() % 9) - 4;
        if (range == ScoreRange::Full && i == 0)
            score = -32768;
        if (range == ScoreRange::Full && i == 1)
            score = 32767;
        list.push_back(makeMove(pos[i], score, uint32_t(prng())));
    }
    return list;
}

/// Random list with distinct pos and policy values from a small set (ties are common).
std::vector<ScoredMove> randomPolicyList(PRNG &prng, size_t n)
{
    std::vector<int>        pos = distinctPositions(prng, n);
    std::vector<ScoredMove> list;
    for (size_t i = 0; i < n; i++) {
        ScoredMove m = makeMove(pos[i], int(int16_t(uint16_t(prng()))), 0);
        m.policy     = float(prng() % 16) / 16.0f;
        list.push_back(m);
    }
    return list;
}

std::vector<ScoredMove> stdSorted(std::vector<ScoredMove> list)
{
    std::sort(list.begin(), list.end(), ScoredMove::ScoreComparator {});
    return list;
}

// ---------------------------------------------------------------------------
// radixSortByScore
// ---------------------------------------------------------------------------

void radixSortByScore_randomLists_matchStdSortWithScoreComparator()
{
    for (ScoreRange range : {ScoreRange::Full, ScoreRange::Narrow})
        for (size_t n : {size_t(2), size_t(3), size_t(122), size_t(200), size_t(323), size_t(485)})
            for (uint64_t seed = 1; seed <= 8; seed++) {
                // Arrange
                PRNG                    prng(seed * 1000 + n);
                std::vector<ScoredMove> list     = randomScoredList(prng, n, range);
                std::vector<ScoredMove> expected = stdSorted(list);

                // Act
                Search::radixSortByScore(list.data(), list.size());

                // Assert
                assert(sameBytes(list, expected));
            }
}

void radixSortByScore_int16Extremes_orderedByScoreDescThenPosAsc()
{
    // Arrange: every boundary of the key map (score and signed pos at both int16 ends, -1/0).
    std::vector<ScoredMove> list = {
        makeMove(0, 0, 1),           makeMove(32767, -32768, 2), makeMove(-32768, 32767, 3),
        makeMove(-1, -1, 4),         makeMove(5, 32767, 5),      makeMove(-32768, -32768, 6),
        makeMove(32767, 0, 7),       makeMove(-5, 0, 8),         makeMove(1, -1, 9),
    };
    const std::vector<ScoredMove> expected = {
        makeMove(-32768, 32767, 3),  makeMove(5, 32767, 5),      makeMove(-5, 0, 8),
        makeMove(0, 0, 1),           makeMove(32767, 0, 7),      makeMove(-1, -1, 4),
        makeMove(1, -1, 9),          makeMove(-32768, -32768, 6), makeMove(32767, -32768, 2),
    };

    // Act
    Search::radixSortByScore(list.data(), list.size());

    // Assert
    assert(sameBytes(list, expected));
}

void radixSortByScore_allEqualScores_orderedByPosAscending()
{
    // Arrange
    PRNG                    prng(42);
    std::vector<ScoredMove> list = randomScoredList(prng, 200, ScoreRange::Narrow);
    for (ScoredMove &m : list)
        m.score = Score(-7);

    // Act
    Search::radixSortByScore(list.data(), list.size());

    // Assert
    for (size_t i = 0; i + 1 < list.size(); i++)
        assert(list[i].pos < list[i + 1].pos);
    assert(sameBytes(list, stdSorted(list)));
}

void radixSortByScore_unionBits_preservedPerMove()
{
    // Arrange: union bits include quiet/signalling NaN, infinities and -0.0f patterns.
    PRNG                    prng(7);
    std::vector<ScoredMove> list = randomScoredList(prng, 250, ScoreRange::Narrow);
    const uint32_t special[] = {0x7FC00000u, 0x7FA00001u, 0xFFC00000u, 0x7F800000u,
                                0xFF800000u, 0x80000000u, 0x00000000u, 0xFFFFFFFFu};
    for (size_t i = 0; i < std::size(special); i++)
        setUnionBits(list[i], special[i]);
    std::vector<std::pair<int, uint32_t>> before;
    for (const ScoredMove &m : list)
        before.emplace_back(int(m.pos), unionBits(m));
    std::sort(before.begin(), before.end());

    // Act
    Search::radixSortByScore(list.data(), list.size());

    // Assert
    std::vector<std::pair<int, uint32_t>> after;
    for (const ScoredMove &m : list)
        after.emplace_back(int(m.pos), unionBits(m));
    std::sort(after.begin(), after.end());
    assert(after == before);
    assert(sameBytes(list, stdSorted(list)));
}

void radixSortByScore_singleDigitKeys_skippedPassesStillSorted()
{
    // Arrange: one score and pos inside one low byte, so three of four key digits are constant.
    PRNG                    prng(11);
    std::vector<ScoredMove> list;
    for (int p = 0; p < 200; p++)
        list.push_back(makeMove(p, 3, uint32_t(prng())));
    std::shuffle(list.begin(), list.end(), prng);

    // Act
    Search::radixSortByScore(list.data(), list.size());

    // Assert
    for (size_t i = 0; i < list.size(); i++)
        assert(int(list[i].pos) == int(i));
    assert(sameBytes(list, stdSorted(list)));
}

void radixSortByScore_emptyOrSingle_isNoop()
{
    // Arrange
    ScoredMove sentinel = makeMove(123, 45, 0xDEADBEEFu);
    ScoredMove one      = makeMove(-9, -32768, 0x7FC00000u);
    ScoredMove oneCopy  = one;

    // Act
    Search::radixSortByScore(&sentinel, 0);
    Search::radixSortByScore(&one, 1);

    // Assert
    ScoredMove sentinelCopy = makeMove(123, 45, 0xDEADBEEFu);
    assert(std::memcmp(&sentinel, &sentinelCopy, sizeof(ScoredMove)) == 0);
    assert(std::memcmp(&one, &oneCopy, sizeof(ScoredMove)) == 0);
}

// ---------------------------------------------------------------------------
// fastPartialSort (regression guards against the frozen pre-PERF-01 copy)
// ---------------------------------------------------------------------------

constexpr size_t ThresholdSizes[] = {0, 1, 2, 120, 121, 122, 200, 322, 323, 324, 485};

void fastPartialSort_scoreComparatorAcrossSizeThresholds_matchFrozenReference()
{
    for (ScoreRange range : {ScoreRange::Full, ScoreRange::Narrow})
        for (size_t n : ThresholdSizes)
            for (uint64_t seed = 1; seed <= 4; seed++) {
                // Arrange
                PRNG                    prng(seed * 7919 + n);
                std::vector<ScoredMove> list     = randomScoredList(prng, n, range);
                std::vector<ScoredMove> expected = list;
                frozenFastPartialSort(expected.data(),
                                      expected.data() + n,
                                      0,
                                      ScoredMove::ScoreComparator {});

                // Act
                Search::fastPartialSort(list.data(),
                                        list.data() + n,
                                        0,
                                        ScoredMove::ScoreComparator {});

                // Assert
                assert(sameBytes(list, expected));
            }
}

void fastPartialSort_policyComparatorAcrossSizeThresholds_matchFrozenReference()
{
    for (size_t n : ThresholdSizes)
        for (uint64_t seed = 1; seed <= 4; seed++) {
            // Arrange
            PRNG                    prng(seed * 104729 + n);
            std::vector<ScoredMove> list     = randomPolicyList(prng, n);
            std::vector<ScoredMove> expected = list;
            frozenFastPartialSort(expected.data(),
                                  expected.data() + n,
                                  0,
                                  ScoredMove::PolicyComparator {});

            // Act
            Search::fastPartialSort(list.data(),
                                    list.data() + n,
                                    0,
                                    ScoredMove::PolicyComparator {});

            // Assert
            assert(sameBytes(list, expected));
        }
}

void fastPartialSort_middleBranch_matchesStdSortWithScoreComparator()
{
    for (size_t n : {InsertionSortLimit + 1, size_t(200), SortLimit}) {
        // Arrange
        PRNG                    prng(n);
        std::vector<ScoredMove> list     = randomScoredList(prng, n, ScoreRange::Full);
        std::vector<ScoredMove> expected = stdSorted(list);

        // Act
        Search::fastPartialSort(list.data(), list.data() + n, 0, ScoredMove::ScoreComparator {});

        // Assert
        assert(sameBytes(list, expected));
    }
}

void fastPartialSort_middleBranchAllEqualScores_orderedByPos()
{
    // Arrange
    PRNG                    prng(99);
    std::vector<ScoredMove> list = randomScoredList(prng, 200, ScoreRange::Narrow);
    for (ScoredMove &m : list)
        m.score = Score(-1);

    // Act
    Search::fastPartialSort(list.data(),
                            list.data() + list.size(),
                            0,
                            ScoredMove::ScoreComparator {});

    // Assert
    for (size_t i = 0; i + 1 < list.size(); i++)
        assert(list[i].pos < list[i + 1].pos);
}

enum class InsertionScheme { NarrowTies, FullInt16, ExtremesOnly, AllNegative, NoneNegative };

/// Random list for the insertion branch. Unlike randomScoredList, pos may repeat when
/// `duplicatePos` is set (real DEFENDFOUR/DEFENDB4F3 lists do that), with random union bits.
std::vector<ScoredMove>
randomInsertionList(PRNG &prng, size_t n, InsertionScheme scheme, bool duplicatePos)
{
    std::vector<ScoredMove> list;
    for (size_t i = 0; i < n; i++) {
        int score = 0;
        switch (scheme) {
        case InsertionScheme::NarrowTies: score = int(prng() % 9) - 4; break;
        case InsertionScheme::FullInt16: score = int(int16_t(uint16_t(prng()))); break;
        case InsertionScheme::ExtremesOnly: {
            const int v[] = {-32768, -1, 0, 32767};
            score         = v[prng() % 4];
            break;
        }
        case InsertionScheme::AllNegative: score = -1 - int(prng() % 32768); break;
        case InsertionScheme::NoneNegative: score = int(prng() % 32768); break;
        }
        const int pos = duplicatePos ? int(prng() % 6) - 3 : int(int16_t(uint16_t(prng())));
        list.push_back(makeMove(pos, score, uint32_t(prng())));
    }
    return list;
}

std::vector<ScoredMove> frozenInsertion(std::vector<ScoredMove> list, Score limit)
{
    assert(list.size() <= InsertionSortLimit);
    frozenFastPartialSort(list.data(),
                          list.data() + list.size(),
                          limit,
                          ScoredMove::ScoreComparator {});
    return list;
}

constexpr size_t InsertionSizes[] = {0, 1, 2, 3, 8, 9, 15, 16, 17, 64, 120, 121};
constexpr InsertionScheme AllInsertionSchemes[] = {InsertionScheme::NarrowTies,
                                                   InsertionScheme::FullInt16,
                                                   InsertionScheme::ExtremesOnly,
                                                   InsertionScheme::AllNegative,
                                                   InsertionScheme::NoneNegative};

void fastPartialSort_insertionBranchDuplicatePos_matchesFrozenReference()
{
    for (InsertionScheme scheme : AllInsertionSchemes)
        for (size_t n : InsertionSizes)
            for (uint64_t seed = 1; seed <= 8; seed++) {
                // Arrange
                PRNG                    prng(seed * 31337 + n * 17 + size_t(scheme));
                std::vector<ScoredMove> list     = randomInsertionList(prng, n, scheme, true);
                std::vector<ScoredMove> expected = frozenInsertion(list, 0);

                // Act
                Search::fastPartialSort(list.data(),
                                        list.data() + n,
                                        0,
                                        ScoredMove::ScoreComparator {});

                // Assert
                assert(sameBytes(list, expected));
            }
}

// ---------------------------------------------------------------------------
// insertionBranchByScore (PERF-02, AVX-512 builds only)
// ---------------------------------------------------------------------------

#ifdef USE_AVX512

void insertionBranchByScore_randomLists_matchFrozenReference()
{
    for (bool dup : {false, true})
        for (InsertionScheme scheme : AllInsertionSchemes)
            for (size_t n : InsertionSizes)
                for (uint64_t seed = 1; seed <= 16; seed++) {
                    // Arrange
                    PRNG prng(seed * 6007 + n * 101 + size_t(scheme) * 7 + size_t(dup));
                    std::vector<ScoredMove> list     = randomInsertionList(prng, n, scheme, dup);
                    std::vector<ScoredMove> expected = frozenInsertion(list, 0);

                    // Act
                    Search::insertionBranchByScore(list.data(), n, 0);

                    // Assert
                    assert(sameBytes(list, expected));
                }
}

void insertionBranchByScore_nonZeroLimit_matchesFrozenReference()
{
    for (int limit : {-32768, -5, -1, 1, 3, 100, 32767})
        for (InsertionScheme scheme : AllInsertionSchemes)
            for (size_t n : InsertionSizes)
                for (uint64_t seed = 1; seed <= 4; seed++) {
                    // Arrange
                    PRNG prng(seed * 7001 + n * 13 + size_t(scheme) + size_t(limit & 0xFFFF));
                    std::vector<ScoredMove> list = randomInsertionList(prng, n, scheme, seed & 1);
                    std::vector<ScoredMove> expected = frozenInsertion(list, Score(limit));

                    // Act
                    Search::insertionBranchByScore(list.data(), n, Score(limit));

                    // Assert
                    assert(sameBytes(list, expected));
                }
}

void insertionBranchByScore_duplicatePos_stableByArrival()
{
    // Arrange: three moves share pos 5 and score 2 but carry different union bits; arrival order
    // A, B, C must survive. A negative move between them exercises the partition too.
    const std::vector<ScoredMove> input = {
        makeMove(5, 2, 0xA), makeMove(9, -3, 0x1), makeMove(5, 2, 0xB),
        makeMove(1, 2, 0x2), makeMove(5, 2, 0xC),
    };
    const std::vector<ScoredMove> expected = {
        makeMove(1, 2, 0x2), makeMove(5, 2, 0xA), makeMove(5, 2, 0xB),
        makeMove(5, 2, 0xC), makeMove(9, -3, 0x1),
    };
    std::vector<ScoredMove> list = input;

    // Act
    Search::insertionBranchByScore(list.data(), list.size(), 0);

    // Assert
    assert(sameBytes(list, expected));
    assert(sameBytes(frozenInsertion(input, 0), expected));
}

void insertionBranchByScore_negativeFirstMove_keptLastInPrefix()
{
    // Arrange: begin[0] is negative, yet the loop never tests it, so it stays in the sorted
    // prefix and sorts behind the non-negative moves (but ahead of the untested tail).
    const std::vector<ScoredMove> input = {
        makeMove(0, -10, 1), makeMove(1, 5, 2), makeMove(2, -1, 3), makeMove(3, 7, 4),
    };
    const std::vector<ScoredMove> expected = {
        makeMove(3, 7, 4), makeMove(1, 5, 2), makeMove(0, -10, 1), makeMove(2, -1, 3),
    };
    std::vector<ScoredMove> list = input;

    // Act
    Search::insertionBranchByScore(list.data(), list.size(), 0);

    // Assert
    assert(sameBytes(list, expected));
    assert(sameBytes(frozenInsertion(input, 0), expected));
}

void insertionBranchByScore_negativeTail_isFifoQueueOrder()
{
    // Arrange: input  P0 N1 N2 Q3 N4 Q5 (P = prefix, N = negative, Q = qualifying).
    // Queue of negatives: [N1] [N1 N2]; Q3 rotates N1 to the back: [N2 N1]; [N2 N1 N4];
    // Q5 rotates N2: [N1 N4 N2]. The prefix {P0, Q3, Q5} is sorted by score.
    const std::vector<ScoredMove> input = {
        makeMove(10, 1, 0), makeMove(11, -1, 1), makeMove(12, -2, 2),
        makeMove(13, 3, 3), makeMove(14, -4, 4), makeMove(15, 2, 5),
    };
    const std::vector<ScoredMove> expected = {
        makeMove(13, 3, 3),  makeMove(15, 2, 5),  makeMove(10, 1, 0),
        makeMove(11, -1, 1), makeMove(14, -4, 4), makeMove(12, -2, 2),
    };
    std::vector<ScoredMove> list = input;

    // Act
    Search::insertionBranchByScore(list.data(), list.size(), 0);

    // Assert
    assert(sameBytes(list, expected));
    assert(sameBytes(frozenInsertion(input, 0), expected));
}

void insertionBranchByScore_unionBits_preservedPerMove()
{
    // Arrange
    PRNG                    prng(77);
    std::vector<ScoredMove> list = randomInsertionList(prng, 121, InsertionScheme::NarrowTies, false);
    const uint32_t special[] = {0x7FC00000u, 0x7FA00001u, 0xFFC00000u, 0x7F800000u,
                                0xFF800000u, 0x80000000u, 0x00000000u, 0xFFFFFFFFu};
    for (size_t i = 0; i < std::size(special); i++)
        setUnionBits(list[i * 7], special[i]);
    std::vector<std::pair<int, uint32_t>> before;
    for (const ScoredMove &m : list)
        before.emplace_back(int(m.pos), unionBits(m));
    std::sort(before.begin(), before.end());
    const std::vector<ScoredMove> expected = frozenInsertion(list, 0);

    // Act
    Search::insertionBranchByScore(list.data(), list.size(), 0);

    // Assert
    std::vector<std::pair<int, uint32_t>> after;
    for (const ScoredMove &m : list)
        after.emplace_back(int(m.pos), unionBits(m));
    std::sort(after.begin(), after.end());
    assert(after == before);
    assert(sameBytes(list, expected));
}

void insertionBranchByScore_emptyOrSingle_isNoop()
{
    // Arrange
    ScoredMove sentinel = makeMove(123, 45, 0xDEADBEEFu);
    ScoredMove one      = makeMove(-9, -32768, 0x7FC00000u);
    ScoredMove oneCopy  = one;

    // Act
    Search::insertionBranchByScore(&sentinel, 0, 0);
    Search::insertionBranchByScore(&one, 1, 0);

    // Assert
    ScoredMove sentinelCopy = makeMove(123, 45, 0xDEADBEEFu);
    assert(std::memcmp(&sentinel, &sentinelCopy, sizeof(ScoredMove)) == 0);
    assert(std::memcmp(&one, &oneCopy, sizeof(ScoredMove)) == 0);
}

#endif  // USE_AVX512

// ---------------------------------------------------------------------------
// MovePicker (MAIN): drained sequence unchanged vs goldens from the pre-PERF-01 picker
// ---------------------------------------------------------------------------

struct PickerFixture
{
    const char    *name;
    Rule           rule;
    int            boardSize;
    CandidateRange range;
    size_t         numStones;           ///< prefix of fixtureMoves() played on the board
    size_t         minMoves, maxMoves;  ///< fastPartialSort branch the fixture must hit
    size_t         goldenCount;
    uint64_t       goldenPrefixHash;  ///< hash of the first SortLimit moves (portable)
    uint64_t       goldenFullHash;    ///< hash of the whole sequence under libstdc++
};

std::vector<Pos> fixtureMoves(int boardSize)
{
    const int c = boardSize / 2;
    return {Pos(c, c),
            Pos(c - 3, c - 4),
            Pos(c + 1, c),
            Pos(c + 4, c - 2),
            Pos(c, c + 2),
            Pos(c - 2, c + 3),
            Pos(c + 2, c + 1)};
}

uint64_t fnv1a(const std::vector<Pos> &seq, size_t limit = SIZE_MAX)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < std::min(limit, seq.size()); i++) {
        const Pos p = seq[i];
        uint16_t v = uint16_t(int16_t(int(p)));
        for (int b = 0; b < 2; b++) {
            h ^= (v >> (8 * b)) & 0xFF;
            h *= 0x100000001b3ull;
        }
    }
    return h;
}

void movePickerMain_listSizesAcrossSortBranches_sequenceUnchangedVsBaseline()
{
    // Goldens captured 2026-11-04 from the pre-PERF-01 picker (std::sort middle branch), gcc /
    // libstdc++. The first SortLimit moves have a unique order on every toolchain (insertion
    // branch is our own code, sorted prefixes are a strict total order). Beyond SortLimit the
    // partial_sort branch leaves a heap-ordered tail that differs between standard libraries, so
    // the full-sequence hash is checked under libstdc++ only; it is what catches an n > 323 list
    // being routed through another sort.
    const PickerFixture fixtures[] = {
        {"15x15 SQUARE3_LINE4 freestyle (insertion branch)", FREESTYLE, 15,
         CandidateRange::SQUARE3_LINE4, 2, 1, InsertionSortLimit, 86, 0x51c5863317165833ull,
         0x51c5863317165833ull},
        {"15x15 FULL_BOARD freestyle (middle branch)", FREESTYLE, 15, CandidateRange::FULL_BOARD, 7,
         InsertionSortLimit + 1, SortLimit, 218, 0x11eb728ab7eb0b06ull,
         0x11eb728ab7eb0b06ull},
        {"15x15 FULL_BOARD renju (middle branch)", RENJU, 15, CandidateRange::FULL_BOARD, 7,
         InsertionSortLimit + 1, SortLimit, 218, 0x53c89631f0cfe30aull,
         0x53c89631f0cfe30aull},
        {"20x20 FULL_BOARD freestyle (partial_sort branch)", FREESTYLE, 20,
         CandidateRange::FULL_BOARD, 7, SortLimit + 1, MAX_MOVES, 393, 0x4ebe29ff80de942full,
         0xa47c780877b6cb5cull},
    };

    std::vector<std::vector<Pos>> sequences;
    for (const PickerFixture &f : fixtures) {
        // Arrange
        Board board(f.boardSize, f.range);
        board.newGame(f.rule);
        const std::vector<Pos> stones = fixtureMoves(f.boardSize);
        for (size_t i = 0; i < f.numStones; i++)
            board.move(f.rule, stones[i]);
        const Color self = board.sideToMove(), oppo = ~self;
        assert(board.p4Count(self, A_FIVE) + board.p4Count(oppo, A_FIVE)
                       + board.p4Count(oppo, B_FLEX4) + board.p4Count(oppo, C_BLOCK4_FLEX3)
                   == 0
               && "fixture: quiet position, the picker sorts once in its MAIN_MOVES stage");

        // Act
        MovePicker mp(f.rule,
                      board,
                      MovePicker::ExtraArgs<MovePicker::MAIN> {Pos::NONE,
                                                               Search::MoveHistoryScoring {}});
        std::vector<Pos> seq;
        while (Pos m = mp())
            seq.push_back(m);
        sequences.push_back(std::move(seq));
    }

    // Assert (all values are printed first so a mismatch shows every fixture).
    for (size_t i = 0; i < std::size(fixtures); i++)
        std::printf("    %s: count=%zu prefix=0x%016llx full=0x%016llx\n",
                    fixtures[i].name,
                    sequences[i].size(),
                    (unsigned long long)fnv1a(sequences[i], SortLimit),
                    (unsigned long long)fnv1a(sequences[i]));
    std::fflush(stdout);
    for (size_t i = 0; i < std::size(fixtures); i++) {
        const PickerFixture    &f   = fixtures[i];
        const std::vector<Pos> &seq = sequences[i];
        assert(seq.size() >= f.minMoves && seq.size() <= f.maxMoves
               && "fixture: list size selects the intended fastPartialSort branch");
        assert(seq.size() == f.goldenCount);
        assert(fnv1a(seq, SortLimit) == f.goldenPrefixHash);
#ifdef __GLIBCXX__
        assert(fnv1a(seq) == f.goldenFullHash);
#endif
    }
}

// ---------------------------------------------------------------------------
// PERF-06: radixSortByPolicy, 2-pass radixSortByScore, evaluator lazy MAIN_REMAINDER,
//          generateClassicalMain loop hoisting
// ---------------------------------------------------------------------------

std::vector<ScoredMove> stdSortedPolicy(std::vector<ScoredMove> list)
{
    std::sort(list.begin(), list.end(), ScoredMove::PolicyComparator {});
    return list;
}

void radixSortByPolicy_randomPositiveSoftmaxPolicies_matchesStdSortByteIdentical()
{
    const size_t sizes[] = {0, 1, 2, 3, 121, 122, 200, 323, MAX_MOVES};
    for (bool ascendingPos : {true, false}) {
        for (size_t n : sizes) {
            for (uint64_t seed = 1; seed <= 6; seed++) {
                // Arrange: softmax-like positive floats including tight top-16-bit collisions and ties.
                PRNG             prng(seed * 9973 + n * 31 + size_t(ascendingPos));
                std::vector<int> pos = distinctPositions(prng, n);
                if (ascendingPos)
                    std::sort(pos.begin(), pos.end());

                std::vector<ScoredMove> list;
                list.reserve(n);
                for (size_t i = 0; i < n; i++) {
                    ScoredMove m = makeMove(pos[i], int(int16_t(uint16_t(prng()))), 0);
                    switch (seed % 3) {
                    case 0: {
                        // Broad exponential softmax spectrum across [1e-7, 0.5]
                        float logit = -float(prng() % 1600) * 0.01f;
                        m.policy    = std::exp(logit);
                        break;
                    }
                    case 1: {
                        // Tight intra-bucket collisions sharing identical top 16 float bits
                        uint32_t base = 0x3D800000u + (uint32_t(prng() % 4) << 16);
                        uint32_t bits = base | uint32_t(prng() & 0xFFFFu);
                        std::memcpy(&m.policy, &bits, 4);
                        break;
                    }
                    case 2:
                        // Heavy exact ties
                        m.policy = float(prng() % 8) / 8.0f;
                        break;
                    }
                    list.push_back(m);
                }
                const std::vector<ScoredMove> expected = stdSortedPolicy(list);

                // Act
                Search::radixSortByPolicy(list.data(), list.size());

                // Assert
                assert(sameBytes(list, expected));
            }
        }
    }
}

void radixSortByPolicy_negativeSubnormalSignedZeroAndEqualKeys_matchesStdSort()
{
    // Arrange: cover every IEEE-754 non-NaN class, signed zeros with ties in both pos orders,
    // subnormals, +/-FLT_MAX, +/-inf, and reversed-pos equal-key stress.
    const float specials[] = {
        -std::numeric_limits<float>::infinity(),
        -FLT_MAX,
        -100.5f,
        -1.0f,
        -FLT_MIN,
        -std::numeric_limits<float>::denorm_min(),
        -0.0f,
        +0.0f,
        -0.0f,
        +0.0f,
        std::numeric_limits<float>::denorm_min(),
        FLT_MIN,
        1e-20f,
        0.5f,
        1.0f,
        FLT_MAX,
        std::numeric_limits<float>::infinity(),
    };
    PRNG                    prng(20261217);
    std::vector<int>        pos = distinctPositions(prng, std::size(specials));
    std::vector<ScoredMove> list;
    for (size_t i = 0; i < std::size(specials); i++) {
        ScoredMove m = makeMove(pos[i], int(i) - 10, 0);
        m.policy     = specials[i];
        list.push_back(m);
    }
    // Verify -0.0f / +0.0f sign bit is intact in input before sorting.
    const std::vector<ScoredMove> expected = stdSortedPolicy(list);

    // Act
    Search::radixSortByPolicy(list.data(), list.size());

    // Assert
    assert(sameBytes(list, expected));

    // Also verify all-equal policies with strictly descending pos (worst-case tie-break).
    std::vector<ScoredMove> ties;
    for (int i = 200; i >= 0; i--) {
        ScoredMove m = makeMove(i - 100, i, 0);
        m.policy     = (i & 1) ? -0.0f : +0.0f;
        ties.push_back(m);
    }
    const std::vector<ScoredMove> tiesExpected = stdSortedPolicy(ties);
    Search::radixSortByPolicy(ties.data(), ties.size());
    assert(sameBytes(ties, tiesExpected));
}

void radixSortByPolicy_nanInput_fallsBackSafelyWithoutCrash()
{
    // Arrange: mix quiet NaN, negative NaN, and signaling NaN payload bits with normal floats.
    PRNG                    prng(555);
    std::vector<int>        pos = distinctPositions(prng, 150);
    std::vector<ScoredMove> list;
    for (size_t i = 0; i < pos.size(); i++) {
        ScoredMove m = makeMove(pos[i], int(int16_t(uint16_t(prng()))), 0);
        m.policy     = float(prng() % 100) / 100.0f;
        list.push_back(m);
    }
    setUnionBits(list[3], 0x7FC00000u);   // +qNaN
    setUnionBits(list[50], 0xFFC00000u);  // -qNaN
    setUnionBits(list[120], 0x7FA00001u); // sNaN payload

    std::vector<uint64_t> beforeWords;
    for (const ScoredMove &m : list) {
        uint64_t w;
        std::memcpy(&w, &m, 8);
        beforeWords.push_back(w);
    }
    std::sort(beforeWords.begin(), beforeWords.end());

    // Act: must not crash or corrupt any ScoredMove word.
    Search::radixSortByPolicy(list.data(), list.size());

    // Assert: exact multiset of 8-byte words preserved.
    std::vector<uint64_t> afterWords;
    for (const ScoredMove &m : list) {
        uint64_t w;
        std::memcpy(&w, &m, 8);
        afterWords.push_back(w);
    }
    std::sort(afterWords.begin(), afterWords.end());
    assert(afterWords == beforeWords);
}

void radixSortByPolicy_preservesScoreFieldBits()
{
    // Arrange
    PRNG                    prng(8888);
    std::vector<int>        pos = distinctPositions(prng, 220);
    std::vector<ScoredMove> list;
    const Score             edgeScores[] = {-32768, -1, 0, 1, 32767};
    for (size_t i = 0; i < pos.size(); i++) {
        Score      sc = i < std::size(edgeScores) ? edgeScores[i] : Score(int16_t(uint16_t(prng())));
        ScoredMove m  = makeMove(pos[i], sc, 0);
        m.policy      = float(int(prng() % 40) - 20) * 0.05f;
        list.push_back(m);
    }
    const std::vector<ScoredMove> expected = stdSortedPolicy(list);

    // Act
    Search::radixSortByPolicy(list.data(), list.size());

    // Assert: every (pos, score, policy) byte matches std::sort identically.
    assert(sameBytes(list, expected));
}

void radixSortByScore_ascendingPosList_matchesFourPassAndStdSortByteIdentical()
{
    const size_t sizes[] = {0, 1, 2, 3, 122, 200, 323, MAX_MOVES};
    for (ScoreRange range : {ScoreRange::Full, ScoreRange::Narrow}) {
        for (size_t n : sizes) {
            for (uint64_t seed = 1; seed <= 6; seed++) {
                // Arrange: strictly ascending pos (like generate<ALL> / generateClassicalMain),
                // testing both full-int16 scores and narrow constant-high-byte scores.
                PRNG                    prng(seed * 4099 + n * 19 + size_t(range));
                std::vector<ScoredMove> list = randomScoredList(prng, n, range);
                std::sort(list.begin(), list.end(), [](const ScoredMove &a, const ScoredMove &b) {
                    return a.pos < b.pos;
                });
                if (seed == 1) {
                    // All scores in [0, 200]: constant high byte of (32767 - score) triggers 1-pass skip.
                    for (ScoredMove &m : list)
                        m.score = Score(prng() % 200);
                }
                const std::vector<ScoredMove> expected = stdSorted(list);

                // Act
                Search::radixSortByScore(list.data(), list.size());

                // Assert
                assert(sameBytes(list, expected));
            }
        }
    }
}

void radixSortByScore_unsortedAndDuplicatePosList_fallsBackToFourPassAndMatchesReference()
{
    // Part A: shuffled distinct pos exercises the !posSorted 4-pass fallback.
    for (size_t n : {size_t(2), size_t(122), size_t(225), size_t(323)}) {
        PRNG                    prng(12345 + n);
        std::vector<ScoredMove> list     = randomScoredList(prng, n, ScoreRange::Full);
        const auto              expected = stdSorted(list);
        Search::radixSortByScore(list.data(), list.size());
        assert(sameBytes(list, expected));
    }

    // Part B: concatenated DEFEND + VCF list with duplicate pos and distinct union bits.
    // posSorted MUST use strict `>` so duplicates take the 4-pass stable fallback and keep
    // arrival order byte-for-byte identical to std::stable_sort.
    {
        std::vector<ScoredMove> list = {
            makeMove(10, 50, 0xAAAA0001u),
            makeMove(20, 50, 0xBBBB0002u),
            makeMove(20, 50, 0xCCCC0003u),  // duplicate pos with equal score, ascending overall
            makeMove(30, 50, 0xDDDD0004u),
            makeMove(30, -5, 0xEEEE0005u),  // duplicate pos with different score
            makeMove(30, -5, 0xFFFF0006u),
            makeMove(40, 100, 0x11110007u),
        };
        std::vector<ScoredMove> expected = list;
        std::stable_sort(expected.begin(), expected.end(), ScoredMove::ScoreComparator {});

        Search::radixSortByScore(list.data(), list.size());
        assert(sameBytes(list, expected));
    }

    // Part C: large randomized list with duplicate pos.
    for (uint64_t seed = 1; seed <= 6; seed++) {
        PRNG                    prng(seed * 8191);
        std::vector<ScoredMove> list;
        for (int i = 0; i < 200; i++) {
            int pos   = (i / 2) * 3 - 50;  // non-decreasing with adjacent duplicates
            int score = int(prng() % 11) - 5;
            list.push_back(makeMove(pos, score, uint32_t(i) | (uint32_t(prng()) << 16)));
        }
        std::vector<ScoredMove> expected = list;
        std::stable_sort(expected.begin(), expected.end(), ScoredMove::ScoreComparator {});

        Search::radixSortByScore(list.data(), list.size());
        assert(sameBytes(list, expected));
    }
}

/// Deterministic mock evaluator for testing MovePicker's evaluator MAIN_MOVES / MAIN_REMAINDER.
class MockPolicyEvaluator : public Evaluation::Evaluator
{
public:
    using PolicyFn = std::function<float(const Board &, Pos)>;

    MockPolicyEvaluator(int boardSize, Rule rule, PolicyFn fn, Score bias = 0)
        : Evaluator(boardSize, rule)
        , policyFn(std::move(fn))
        , bias(bias)
    {}

    void                  initEmptyBoard() override {}
    Evaluation::ValueType evaluateValue(const Board &, Evaluation::AccLevel) override
    {
        return Evaluation::ValueType(VALUE_ZERO);
    }
    void evaluatePolicy(const Board &board,
                        Evaluation::PolicyBuffer &policyBuffer,
                        Evaluation::AccLevel) override
    {
        policyBuffer.setScoreBias(bias);
        for (int y = 0; y < boardSize; y++) {
            for (int x = 0; x < boardSize; x++) {
                if (policyBuffer.getComputeFlag(x, y))
                    policyBuffer(x, y) = policyFn(board, Pos(x, y));
            }
        }
    }

private:
    PolicyFn policyFn;
    Score    bias;
};

struct ScopedThreadEvaluator
{
    Search::SearchThread                 *th;
    std::unique_ptr<Evaluation::Evaluator> saved;

    ScopedThreadEvaluator(Search::SearchThread *t, std::unique_ptr<Evaluation::Evaluator> next)
        : th(t)
        , saved(std::move(t->evaluator))
    {
        th->evaluator = std::move(next);
    }
    ~ScopedThreadEvaluator() { th->evaluator = std::move(saved); }
};

struct ScopedPolicyCrossReset
{
    Rule                               rule;
    Color                              side;
    Evaluation::StoredPolicyCrossTable saved;

    ScopedPolicyCrossReset(Rule r, Color s)
        : rule(r)
        , side(s)
        , saved(Evaluation::storedPolicyCross(Evaluation::tableIndex(r, s)))
    {}
    ~ScopedPolicyCrossReset()
    {
        Evaluation::installPolicyCross(Evaluation::tableIndex(rule, side), saved);
    }
};

struct EmittedMove
{
    Pos   pos;
    Score score;
    bool  operator==(const EmittedMove &o) const { return pos == o.pos && score == o.score; }
};

/// Independent eager-sort reference for MovePicker MAIN_MOVES (both evaluator and classical).
std::vector<EmittedMove> referenceMainSequence(Rule                             rule,
                                               const Board                     &board,
                                               Pos                              ttMove,
                                               const Search::MoveHistoryScoring &hist,
                                               Evaluation::Evaluator           *evaluator)
{
    std::vector<EmittedMove> out;
    Pos                      validTt = (ttMove != Pos::PASS && board.isLegal(ttMove)) ? ttMove : Pos::NONE;
    if (validTt)
        out.push_back({validTt, Score(0)});

    ScoredMove  buf[MAX_MOVES];
    ScoredMove *end  = generate<ALL>(board, buf);
    const Color self = board.sideToMove();

    Pos      counterMove   = Pos::NONE;
    Pattern4 counterMoveP4 = NONE;
    if (hist.counterMoveHistory) {
        Pos lastMove = board.getLastMove();
        if (board.isInBoard(lastMove)) {
            const auto entry = (*hist.counterMoveHistory)[~self][lastMove.moveIndex()].get();
            counterMove      = entry.first;
            counterMoveP4    = entry.second;
        }
    }

    if (evaluator) {
        Evaluation::PolicyBuffer policy(board.size());
        for (ScoredMove *m = buf; m < end; ++m)
            policy.setComputeFlag(m->pos);
        evaluator->evaluatePolicy(board, policy, Evaluation::ACC_LEVEL_BEST);
        for (ScoredMove *m = buf; m < end; ++m)
            m->rawScore = policy.score(m->pos);
    }
    else {
        Evaluation::ClassicalPolicyScorer scorer(rule, board);
        for (ScoredMove *m = buf; m < end; ++m) {
            const auto [b, w] = board.pcodePair(m->pos);
            m->rawScore = scorer.score(b, w, board.pattern4(m->pos, self), board.pattern4(m->pos, ~self));
        }
    }

    for (ScoredMove *m = buf; m < end; ++m) {
        int historyBonus = 0;
        if (hist.mainHistory) {
            auto type    = board.pattern4(m->pos, self) >= H_FLEX3 ? Search::HIST_ATTACK
                                                                    : Search::HIST_QUIET;
            historyBonus = hist.mainHistory->orderingBonus(self,
                                                           m->pos,
                                                           type,
                                                           hist.mainHistory->continuationRows(board));
        }
        int counterBonus = 0;
        if (m->pos == counterMove && counterMoveP4 <= board.pattern4(m->pos, self))
            counterBonus = hist.counterMoveBonus;
        m->score = Evaluation::clampMoveScore(m->rawScore + historyBonus + counterBonus);
    }

    frozenFastPartialSort(buf, end, 0, ScoredMove::ScoreComparator {});

    const bool checkForbid = (rule == RENJU && self == BLACK);
    for (ScoredMove *m = buf; m < end; ++m) {
        if (m->pos == validTt)
            continue;
        if (checkForbid && board.checkForbiddenPoint(m->pos))
            continue;
        out.push_back({m->pos, m->score});
    }
    return out;
}

std::vector<EmittedMove> drainMainPicker(Rule                             rule,
                                         const Board                     &board,
                                         Pos                              ttMove,
                                         const Search::MoveHistoryScoring &hist,
                                         bool                             expectPolicy)
{
    MovePicker               mp(rule, board, MovePicker::ExtraArgs<MovePicker::MAIN> {ttMove, hist});
    std::vector<EmittedMove> out;
    while (Pos m = mp()) {
        out.push_back({m, mp.curMoveScore()});
        if (m != ttMove)
            assert(mp.hasPolicyScore() == expectPolicy);
    }
    return out;
}

#ifdef USE_AVX512
void candidateRows_everySize_matchIndividualCells()
{
    for (int size = 1; size <= MAX_BOARD_SIZE; ++size) {
        Board board(size, CandidateRange::SQUARE3_LINE4);
        board.newGame(STANDARD);
        board.move(STANDARD, Pos(size - 1, size - 1));
        const auto candidates = board.candidateIterSet();
        for (int y = 0; y < size; ++y) {
            const int  x    = std::max(0, size - 16);
            const auto mask = candidates.row(y);
            const auto rows = board.patternRows<16>(Pos(x, y));

            for (int i = 0; i < MAX_BOARD_SIZE; ++i)
                assert(bool(mask & (1u << i)) == candidates.test(Pos(i, y)));
            for (int i = x; i < size; ++i)
                for (int dir = 0; dir < 4; ++dir)
                    for (Color side : {BLACK, WHITE})
                        assert(rows[i - x][dir][side] == board.pattern(Pos(i, y), side, dir));
        }
    }
}

void scores_maskedCellsWithBias_matchScalar()
{
    Evaluation::PolicyBuffer policy(MAX_BOARD_SIZE);
    const Pos                first(MAX_BOARD_SIZE - 16, MAX_BOARD_SIZE - 1);
    policy.setScoreBias(53);
    for (int i = 0; i < 16; i += 2)
        policy[Pos(first + i)] = i ? (i - 7) * 0.071f : 1023.0f;

    int actual[16];
    _mm512_storeu_si512(actual, policy.scores(first, 0x5555));

    for (int i = 0; i < 16; i += 2)
        assert(actual[i] == policy.score(Pos(first + i)));
}

void orderingBonuses_signedContinuationsAndBothTypes_matchScalar()
{
    for (Rule rule : {FREESTYLE, STANDARD, RENJU}) {
        for (Color side : {BLACK, WHITE}) {
            Board board(MAX_BOARD_SIZE);
            board.newGame(rule);
            if (side == WHITE)
                board.move(rule, Pos(1, 2));
            board.move(rule, Pos(0, 1));
            board.move(rule, Pos(1, 1));
            auto hist = std::make_unique<Search::MainHistory>();
            hist->clear(rule);
            const Pos first(MAX_BOARD_SIZE - 16, MAX_BOARD_SIZE - 1);
            const int values[] = {-10692, 10692, -1, 1, -128, 127, -5321, 5311};
            for (int i = 0; i < 16; ++i) {
                hist->update(board, Pos(first + i), Search::HIST_ATTACK, values[i % 8]);
                hist->update(board, Pos(first + i), Search::HIST_QUIET, values[(i + 2) % 8]);
            }
            const auto rows = hist->continuationRows(board);
            for (unsigned mask : {0u, 0xffffu, 0x5555u}) {
                int actual[16];
                _mm512_storeu_si512(actual, hist->orderingBonuses(side, first, rows, mask));

                for (int i = 0; i < 16; ++i) {
                    auto type = mask & (1u << i) ? Search::HIST_ATTACK : Search::HIST_QUIET;
                    assert(actual[i] == hist->orderingBonus(side, Pos(first + i), type, rows));
                }
            }
        }
    }
}

void setCandidateFlags_sparseAndFullBoards_matchCandidateSet()
{
    for (int size = 1; size <= MAX_BOARD_SIZE; ++size) {
        for (auto range : {CandidateRange::SQUARE3_LINE4, CandidateRange::FULL_BOARD}) {
            Board board(size, range);
            board.newGame(FREESTYLE);
            board.move(FREESTYLE, Pos(size - 1, size - 1));
            const auto               candidates = board.candidateIterSet();
            Evaluation::PolicyBuffer policy(size);
            policy.setComputeFlagForAllCell(board);

            const bool any = policy.setCandidateFlags(candidates);

            assert(any == (candidates.count() != 0));
            FOR_EVERY_POSITION(&board, p)
            {
                assert(policy.getComputeFlag(p.x(), p.y()) == candidates.test(p));
            }
        }
    }
}
#endif

void checkMainRows(bool network)
{
    auto *thread = Search::Engine.main();
    for (int size : {5, 11, 15, 16, 17, 20, MAX_BOARD_SIZE}) {
        for (auto range : {CandidateRange::SQUARE3_LINE4, CandidateRange::FULL_BOARD}) {
            for (bool pass : {false, true}) {
                const Rule rule  = RENJU;
                auto       score = [](const Board &, Pos p) {
                    if (p.x() == 0)
                        return 1023.0f;
                    if (p.x() == 1)
                        return -1023.0f;
                    return float((p.x() + p.y()) % 7 - 3) * 0.07f;
                };
                ScopedThreadEvaluator guard(
                    thread,
                    network ? std::make_unique<MockPolicyEvaluator>(size, rule, score, -13)
                            : nullptr);
                Board src(size, range);
                src.newGame(rule);
                src.move(rule, Pos(size - 2, size - 2));
                src.move(rule, Pos(size - 1, size - 2));
                if (pass)
                    src.move(rule, Pos::PASS);
                Board board(src, thread);
                auto  hist = std::make_unique<Search::MainHistory>();
                hist->clear(rule);
                FOR_EVERY_CAND_POS(&board, p)
                {
                    hist->update(board, p, Search::HIST_QUIET, p.x() % 2 ? -10692 : 10692);
                }
                Search::CounterMoveHistory cm;
                cm.init({Pos(size - 1, size - 1), NONE});
                const Search::MoveHistoryScoring scoring {hist.get(), &cm, 67};
                const Pos                        tt(size - 2, size - 1);
                const auto                       expected =
                    referenceMainSequence(rule, board, tt, scoring, thread->evaluator.get());

                const auto actual = drainMainPicker(rule, board, tt, scoring, network);

                assert(actual == expected);
            }
        }
    }
}

void generateClassicalMain_rowEdgesAndPassHistory_matchesEagerPicker()
{
    checkMainRows(false);
}

void generateEvaluatorMain_biasedPolicyAndRowEdges_matchesEagerPicker()
{
    checkMainRows(true);
}

void movePicker_tiedPrefixAndNegativeTail_matchesEagerOrder()
{
    auto *thread = Search::Engine.main();
    for (int size : {4, 8, 11, 12, 15, 18, MAX_BOARD_SIZE}) {
        for (int positive : {0, 1, 3, 8, MAX_MOVES}) {
            auto score = [positive](const Board &, Pos p) {
                if (p.moveIndex() < positive)
                    return p.x() % 2 ? 0.0f : 1023.96875f;
                return p.y() % 2 ? -1024.0f : -5.0f;
            };
            ScopedThreadEvaluator guard(
                thread,
                std::make_unique<MockPolicyEvaluator>(size, STANDARD, score));
            Board src(size, CandidateRange::FULL_BOARD);
            src.newGame(STANDARD);
            Board board(src, thread);
            for (Pos tt : {Pos::NONE, Pos(0, 0), Pos(2, 0), Pos(0, 1)}) {
                const auto expected =
                    referenceMainSequence(STANDARD, board, tt, {}, thread->evaluator.get());

                const auto actual = drainMainPicker(STANDARD, board, tt, {}, true);

                assert(expected.size() == size_t(size * size));
                assert(actual == expected);
            }
        }
    }
}

void movePicker_evaluatorMainLazyRemainder_emitsExactSameSequenceAsEagerSort()
{
    Search::SearchThread *th = Search::Engine.main();
    assert(th != nullptr);

    auto                       mainHist = std::make_unique<Search::MainHistory>();
    Search::CounterMoveHistory cmHist;
    mainHist->clear(STANDARD);
    cmHist.init({Pos::NONE, NONE});

    // Scenario A: 15x15 FULL_BOARD (n > InsertionSortLimit), with ttMove = NONE / top1 / top2 / mid,
    // both with and without history/countermove.
    {
        auto evalFn = [](const Board &, Pos p) -> float {
            return float(((int(p) * 73) % 29) - 10) * 0.25f;
        };
        ScopedThreadEvaluator guard(th, std::make_unique<MockPolicyEvaluator>(15, STANDARD, evalFn));

        Board src(15, CandidateRange::FULL_BOARD);
        src.newGame(STANDARD);
        for (Pos p : fixtureMoves(15))
            src.move(STANDARD, p);
        Board board(src, th);

        // Populate deterministic history bonuses from the scored board, so that its two
        // continuation rows are filled too.
        PRNG prng(4242);
        for (int y = 0; y < 15; y++) {
            for (int x = 0; x < 15; x++) {
                Pos p(x, y);
                mainHist->update(board, p, Search::HIST_QUIET, int(prng() % 4000) - 2000);
                mainHist->update(board, p, Search::HIST_ATTACK, int(prng() % 4000) - 2000);
            }
        }

        Pos lastMove = board.getLastMove();
        cmHist[~board.sideToMove()][lastMove.moveIndex()] = {Pos(6, 6), NONE};

        const Search::MoveHistoryScoring histCases[] = {
            {},
            {mainHist.get(), &cmHist, 33},
        };
        for (const auto &hist : histCases) {
            const auto baseSeq = referenceMainSequence(STANDARD, board, Pos::NONE, hist, th->evaluator.get());
            assert(baseSeq.size() > InsertionSortLimit);
            const Pos ttCases[] = {Pos::NONE, baseSeq[0].pos, baseSeq[1].pos, baseSeq[10].pos};
            for (Pos tt : ttCases) {
                const auto expected = referenceMainSequence(STANDARD, board, tt, hist, th->evaluator.get());
                const auto actual   = drainMainPicker(STANDARD, board, tt, hist, true);
                assert(actual == expected);
            }
        }
    }

    // Scenario B: n <= InsertionSortLimit with ALL NEGATIVE scores (bestScore < 0 pins moves[0]!).
    {
        auto allNegFn = [](const Board &, Pos p) -> float {
            return -5.0f + float((int(p) * 17) % 10) * 0.25f;  // always <= -2.75 => score < 0
        };
        ScopedThreadEvaluator guard(th, std::make_unique<MockPolicyEvaluator>(15, FREESTYLE, allNegFn));

        Board src(15, CandidateRange::SQUARE3_LINE4);
        src.newGame(FREESTYLE);
        src.move(FREESTYLE, Pos(7, 7));
        src.move(FREESTYLE, Pos(8, 8));
        Board board(src, th);

        const auto baseSeq = referenceMainSequence(FREESTYLE, board, Pos::NONE, {}, th->evaluator.get());
        assert(baseSeq.size() > 1 && baseSeq.size() <= InsertionSortLimit);
        for (const auto &em : baseSeq)
            assert(em.score < 0);

        for (Pos tt : {Pos::NONE, baseSeq[0].pos, baseSeq[1].pos}) {
            const auto expected = referenceMainSequence(FREESTYLE, board, tt, {}, th->evaluator.get());
            const auto actual   = drainMainPicker(FREESTYLE, board, tt, {}, true);
            assert(actual == expected);
        }
    }

    // Scenario C: n <= InsertionSortLimit with mixed negative & positive scores (moves[0] < 0, best > 0).
    {
        auto mixedFn = [](const Board &, Pos p) -> float {
            return (p == Pos(9, 9) || p == Pos(6, 8)) ? 3.5f : -2.0f;
        };
        ScopedThreadEvaluator guard(th, std::make_unique<MockPolicyEvaluator>(15, FREESTYLE, mixedFn));

        Board src(15, CandidateRange::SQUARE3_LINE4);
        src.newGame(FREESTYLE);
        src.move(FREESTYLE, Pos(7, 7));
        src.move(FREESTYLE, Pos(8, 8));
        Board board(src, th);

        for (Pos tt : {Pos::NONE, Pos(6, 8), Pos(9, 9)}) {
            const auto expected = referenceMainSequence(FREESTYLE, board, tt, {}, th->evaluator.get());
            const auto actual   = drainMainPicker(FREESTYLE, board, tt, {}, true);
            assert(actual == expected);
        }
    }

    // Scenario D: Renju Black where the top-2 policy moves are forbidden points (double-three).
    {
        Board src(15, CandidateRange::FULL_BOARD);
        src.newGame(RENJU);
        // Build two double-three forbidden points for Black at (7,7) and (11,11):
        // (7,7) joins horizontal (6,7),(8,7) and vertical (7,6),(7,8) -> double-three!
        // (11,11) joins horizontal (10,11),(12,11) and vertical (11,10),(11,12) -> double-three!
        const Pos blackStones[] = {Pos(6, 7), Pos(8, 7), Pos(7, 6), Pos(7, 8),
                                   Pos(10, 11), Pos(12, 11), Pos(11, 10), Pos(11, 12)};
        const Pos whiteStones[] = {Pos(0, 0), Pos(14, 0), Pos(0, 14), Pos(14, 14),
                                   Pos(0, 2), Pos(14, 2), Pos(0, 12), Pos(14, 12)};
        for (size_t i = 0; i < std::size(blackStones); i++) {
            src.move(RENJU, blackStones[i]);
            src.move(RENJU, whiteStones[i]);
        }
        assert(src.sideToMove() == BLACK);
        assert(src.checkForbiddenPoint(Pos(7, 7)));
        assert(src.checkForbiddenPoint(Pos(11, 11)));

        auto renjuFn = [](const Board &, Pos p) -> float {
            if (p == Pos(7, 7))
                return 20.0f;  // top-1 is forbidden
            if (p == Pos(11, 11))
                return 19.0f;  // top-2 is ALSO forbidden
            return float(((int(p) * 31) % 23) - 5) * 0.25f;
        };
        ScopedThreadEvaluator guard(th, std::make_unique<MockPolicyEvaluator>(15, RENJU, renjuFn));
        Board                 board(src, th);

        const auto expected = referenceMainSequence(RENJU, board, Pos::NONE, {}, th->evaluator.get());
        const auto actual   = drainMainPicker(RENJU, board, Pos::NONE, {}, true);
        assert(actual == expected);
        for (const auto &em : actual)
            assert(em.pos != Pos(7, 7) && em.pos != Pos(11, 11));
    }

    // Scenario E: n == 1 and n == 0 on a 5x5 board.
    {
        auto tinyFn = [](const Board &, Pos p) -> float { return float(p.x() + p.y()); };
        ScopedThreadEvaluator guard(th, std::make_unique<MockPolicyEvaluator>(5, FREESTYLE, tinyFn));

        // Build a 5x5 board with no 5-in-a-row / 4-in-a-row threat and only 1 empty cell left,
        // then fill that last cell for n == 0.
        // Pattern avoiding any 4-in-a-row on 5x5: checkerboard with alternating 2x2-free rows.
        // Actually use a 5x5 with 24 stones carefully placed (row-period-3 pattern):
        // (x + 2*y) % 3 == 0 -> B, else alternate B/W so no 4-in-a-row exists for either color!
        Board src(5, CandidateRange::FULL_BOARD);
        src.newGame(FREESTYLE);
        // Deterministic non-4-in-a-row fill of 24 cells (leaving (4,4) empty):
        // Row 0: B W B W B
        // Row 1: B W B W B
        // Row 2: W B W B W
        // Row 3: W B W B W
        // Row 4: B W B W .
        // Max run of either color in any row/col/diag is <= 3!
        const int grid[5][5] = {
            {1, 2, 1, 2, 1},
            {1, 2, 1, 2, 1},
            {2, 1, 2, 1, 2},
            {2, 1, 2, 1, 2},
            {1, 2, 1, 2, 0},
        };
        std::vector<Pos> blacks, whites;
        for (int y = 0; y < 5; y++)
            for (int x = 0; x < 5; x++)
                if (grid[y][x] == 1)
                    blacks.push_back(Pos(x, y));
                else if (grid[y][x] == 2)
                    whites.push_back(Pos(x, y));
        assert(blacks.size() == 12 && whites.size() == 12);
        for (size_t i = 0; i < 12; i++) {
            src.move(FREESTYLE, blacks[i]);
            src.move(FREESTYLE, whites[i]);
        }
        assert(src.p4Count(WHITE, A_FIVE) == 0 && src.p4Count(WHITE, B_FLEX4) == 0
               && src.p4Count(WHITE, C_BLOCK4_FLEX3) == 0);

        // n == 1
        {
            Board      board(src, th);
            const auto expected = referenceMainSequence(FREESTYLE, board, Pos::NONE, {}, th->evaluator.get());
            assert(expected.size() == 1 && expected[0].pos == Pos(4, 4));
            const auto actual = drainMainPicker(FREESTYLE, board, Pos::NONE, {}, true);
            assert(actual == expected);
        }

        // n == 0
        src.move(FREESTYLE, Pos(4, 4));
        {
            Board      board(src, th);
            const auto expected = referenceMainSequence(FREESTYLE, board, Pos::NONE, {}, th->evaluator.get());
            assert(expected.empty());
            const auto actual = drainMainPicker(FREESTYLE, board, Pos::NONE, {}, true);
            assert(actual.empty());
        }
    }
}

void generateClassicalMain_withAndWithoutPolicyCrossAndHistory_matchesReferencePicker()
{
    for (Rule rule : {FREESTYLE, STANDARD, RENJU}) {
        // Construct a position with rich tactical patterns AND boxed-in all-dead cells (pattern2xs == 0)
        // surrounded by opponent stones, plus quiet cells.
        for (CandidateRange range : {CandidateRange::SQUARE3_LINE4, CandidateRange::FULL_BOARD}) {
            Board board(15, range);
            board.newGame(rule);
            // Place stones including a corner cage around (0,0) so (0,0) is DEAD in all 4 directions
            // for Black when White walls it off, plus central tactical stones.
            const Pos movesSeq[] = {
                Pos(7, 7),  Pos(1, 0),
                Pos(8, 8),  Pos(0, 1),
                Pos(6, 7),  Pos(1, 1),
                Pos(8, 6),  Pos(2, 0),
                Pos(5, 8),  Pos(0, 2),
                Pos(9, 7),  Pos(2, 2),
                Pos(7, 9),  Pos(10, 10),
            };
            for (Pos p : movesSeq)
                board.move(rule, p);

            const Color self = board.sideToMove();
            assert(board.p4Count(~self, A_FIVE) == 0 && board.p4Count(~self, B_FLEX4) == 0
                   && board.p4Count(~self, C_BLOCK4_FLEX3) == 0);

            // Verify pcodePair() (including BMI2 PEXT fast path) matches pcode<BLACK/WHITE>().
            FOR_EVERY_CAND_POS(&board, pos)
            {
                const auto [pb, pw] = board.pcodePair(pos);
                assert(pb == board.pcode<BLACK>(pos));
                assert(pw == board.pcode<WHITE>(pos));
            }

            // Populate MainHistory & CounterMoveHistory (including tie-breaking countermove).
            auto                       mainHist = std::make_unique<Search::MainHistory>();
            Search::CounterMoveHistory cmHist;
            mainHist->clear(rule);
            cmHist.init({Pos::NONE, NONE});
            PRNG prng(777 + int(rule) * 13 + int(range));
            for (int y = 0; y < 15; y++) {
                for (int x = 0; x < 15; x++) {
                    Pos p(x, y);
                    mainHist->update(board, p, Search::HIST_QUIET, int(prng() % 6000) - 3000);
                    mainHist->update(board, p, Search::HIST_ATTACK, int(prng() % 6000) - 3000);
                }
            }
            const Pos lastMove = board.getLastMove();

            // Test all 4 combinations: policyCrossActive in {false, true} x mainHistory in {null, non-null}
            ScopedPolicyCrossReset crossGuard(rule, self);
            for (bool enableCross : {false, true}) {
                Evaluation::StoredPolicyCrossTable tbl {};
                if (enableCross) {
                    for (size_t i = 0; i < tbl.size(); i++)
                        tbl[i] = Score(int((i * 19) % 41) - 20);
                }
                Evaluation::installPolicyCross(Evaluation::tableIndex(rule, self), tbl);

                for (bool enableHist : {false, true}) {
                    for (Pattern4 cmReqP4 : {NONE, H_FLEX3}) {
                        cmHist[~self][lastMove.moveIndex()] = {Pos(7, 6), cmReqP4};
                        Search::MoveHistoryScoring hist {
                            enableHist ? mainHist.get() : nullptr,
                            enableHist ? &cmHist : nullptr,
                            35,
                        };
                        const auto expected = referenceMainSequence(rule, board, Pos::NONE, hist, nullptr);
                        const auto actual   = drainMainPicker(rule, board, Pos::NONE, hist, false);
                        assert(actual == expected);
                    }
                }
            }
        }
    }
}

// --------------------------------------------------------------------------
// Two-ply continuation history

std::unique_ptr<Board> boardAfter(std::vector<Pos> moves)
{
    auto board = std::make_unique<Board>(15, CandidateRange::SQUARE3_LINE4);
    board->newGame(FREESTYLE);
    for (Pos p : moves)
        board->move(FREESTYLE, p);
    return board;
}

std::unique_ptr<Search::MainHistory> clearedHistory()
{
    auto hist = std::make_unique<Search::MainHistory>();
    hist->clear(FREESTYLE);
    return hist;
}

void continuationRows_afterUpdate_splitByEachOfTheLastTwoMoves()
{
    // Arrange: black to move on every board; only the last two moves identify the rows
    const Pos  move  = Pos(9, 9);
    const int  idx   = move.moveIndex();
    const auto board = boardAfter({Pos(7, 7), Pos(8, 8)});
    auto       hist  = clearedHistory();

    // Act
    hist->update(*board, move, Search::HIST_QUIET, 1000);

    // Assert
    const auto same = hist->continuationRows(*board);
    assert(same.reply[idx].get() == 1000 && same.followUp[idx].get() == 1000);
    const auto sameReplyOnly = hist->continuationRows(*boardAfter({Pos(6, 7), Pos(8, 8)}));
    assert(sameReplyOnly.reply[idx].get() == 1000 && sameReplyOnly.followUp[idx].get() == 0);
    const auto sameFollowUpOnly = hist->continuationRows(*boardAfter({Pos(7, 7), Pos(6, 8)}));
    assert(sameFollowUpOnly.reply[idx].get() == 0 && sameFollowUpOnly.followUp[idx].get() == 1000);
    const auto otherSide = hist->continuationRows(*boardAfter({Pos(0, 0), Pos(7, 7), Pos(8, 8)}));
    assert(otherSide.reply[idx].get() == 0 && otherSide.followUp[idx].get() == 0);
}

void orderingBonus_withContinuation_addsBothRowsWithTheHistoryWeight()
{
    // Arrange: freestyle weights are 265 (quiet) and 492 (attack), scale 65536
    const Pos  move  = Pos(9, 9);
    const auto board = boardAfter({Pos(7, 7), Pos(8, 8)});
    auto       hist  = clearedHistory();

    // Act
    hist->update(*board, move, Search::HIST_QUIET, 1000);
    const auto rows = hist->continuationRows(*board);

    // Assert: 1000 * 265 / 65536 = 4, 2000 * 265 / 65536 = 8, 2000 * 492 / 65536 = 15
    assert(hist->orderingBonus(BLACK, move, Search::HIST_QUIET, rows) == 4 + 8);
    assert(hist->orderingBonus(BLACK, move, Search::HIST_ATTACK, rows) == 0 + 15);
    assert((*hist)[BLACK][move][Search::HIST_QUIET] == 1000 && "reductions read raw history only");
}

void continuationRows_passOrMissingMove_staysZero()
{
    // Arrange: no previous move, one previous move, and a pass as the last move
    const Pos  move      = Pos(9, 9);
    const int  idx       = move.moveIndex();
    const auto empty     = boardAfter({});
    const auto single    = boardAfter({Pos(7, 7)});
    const auto afterPass = boardAfter({Pos(7, 7), Pos::PASS});
    auto       hist      = clearedHistory();

    // Act
    for (const auto *board : {empty.get(), single.get(), afterPass.get()})
        hist->update(*board, move, Search::HIST_QUIET, 1000);

    // Assert
    assert(hist->continuationRows(*empty).reply[idx].get() == 0);
    assert(hist->continuationRows(*empty).followUp[idx].get() == 0);
    assert(hist->continuationRows(*single).reply[idx].get() == 1000);
    assert(hist->continuationRows(*single).followUp[idx].get() == 0);
    assert(hist->continuationRows(*afterPass).reply[idx].get() == 0);
    assert(hist->continuationRows(*afterPass).followUp[idx].get() == 1000);
}

void mainHistoryClear_afterUpdate_resetsContinuationRows()
{
    const Pos  move  = Pos(9, 9);
    const auto board = boardAfter({Pos(7, 7), Pos(8, 8)});
    auto       hist  = clearedHistory();
    hist->update(*board, move, Search::HIST_QUIET, 1000);

    hist->clear(FREESTYLE);

    const auto rows = hist->continuationRows(*board);
    assert(rows.reply[move.moveIndex()].get() == 0 && rows.followUp[move.moveIndex()].get() == 0);
    assert(hist->orderingBonus(BLACK, move, Search::HIST_QUIET, rows) == 0);
}

}  // namespace

void runMoveSortTests()
{
    std::printf("\n== PERF-01 move sort ==\n");
    RUN_TEST(fastPartialSort_scoreComparatorAcrossSizeThresholds_matchFrozenReference);
    RUN_TEST(fastPartialSort_policyComparatorAcrossSizeThresholds_matchFrozenReference);
    RUN_TEST(fastPartialSort_middleBranch_matchesStdSortWithScoreComparator);
    RUN_TEST(fastPartialSort_middleBranchAllEqualScores_orderedByPos);
    RUN_TEST(movePickerMain_listSizesAcrossSortBranches_sequenceUnchangedVsBaseline);
    RUN_TEST(radixSortByScore_emptyOrSingle_isNoop);
    RUN_TEST(radixSortByScore_int16Extremes_orderedByScoreDescThenPosAsc);
    RUN_TEST(radixSortByScore_allEqualScores_orderedByPosAscending);
    RUN_TEST(radixSortByScore_unionBits_preservedPerMove);
    RUN_TEST(radixSortByScore_singleDigitKeys_skippedPassesStillSorted);
    RUN_TEST(radixSortByScore_randomLists_matchStdSortWithScoreComparator);

    std::printf("\n== PERF-02 insertion branch ==\n");
    RUN_TEST(fastPartialSort_insertionBranchDuplicatePos_matchesFrozenReference);
#ifdef USE_AVX512
    RUN_TEST(insertionBranchByScore_emptyOrSingle_isNoop);
    RUN_TEST(insertionBranchByScore_negativeFirstMove_keptLastInPrefix);
    RUN_TEST(insertionBranchByScore_negativeTail_isFifoQueueOrder);
    RUN_TEST(insertionBranchByScore_duplicatePos_stableByArrival);
    RUN_TEST(insertionBranchByScore_unionBits_preservedPerMove);
    RUN_TEST(insertionBranchByScore_randomLists_matchFrozenReference);
    RUN_TEST(insertionBranchByScore_nonZeroLimit_matchesFrozenReference);
#else
    std::printf("    (insertionBranchByScore cases skipped: not an AVX-512 build)\n");
#endif

    std::printf("\n== PERF-06 policy radix sort & lazy move picking ==\n");
    RUN_TEST(radixSortByPolicy_randomPositiveSoftmaxPolicies_matchesStdSortByteIdentical);
    RUN_TEST(radixSortByPolicy_negativeSubnormalSignedZeroAndEqualKeys_matchesStdSort);
    RUN_TEST(radixSortByPolicy_nanInput_fallsBackSafelyWithoutCrash);
    RUN_TEST(radixSortByPolicy_preservesScoreFieldBits);
    RUN_TEST(radixSortByScore_ascendingPosList_matchesFourPassAndStdSortByteIdentical);
    RUN_TEST(radixSortByScore_unsortedAndDuplicatePosList_fallsBackToFourPassAndMatchesReference);
#ifdef USE_AVX512
    RUN_TEST(candidateRows_everySize_matchIndividualCells);
    RUN_TEST(scores_maskedCellsWithBias_matchScalar);
    RUN_TEST(orderingBonuses_signedContinuationsAndBothTypes_matchScalar);
    RUN_TEST(setCandidateFlags_sparseAndFullBoards_matchCandidateSet);
#endif
    RUN_TEST(generateClassicalMain_rowEdgesAndPassHistory_matchesEagerPicker);
    RUN_TEST(generateEvaluatorMain_biasedPolicyAndRowEdges_matchesEagerPicker);
    RUN_TEST(movePicker_tiedPrefixAndNegativeTail_matchesEagerOrder);
    RUN_TEST(movePicker_evaluatorMainLazyRemainder_emitsExactSameSequenceAsEagerSort);
    RUN_TEST(generateClassicalMain_withAndWithoutPolicyCrossAndHistory_matchesReferencePicker);

    std::printf("\n== Two-ply continuation history ==\n");
    RUN_TEST(continuationRows_afterUpdate_splitByEachOfTheLastTwoMoves);
    RUN_TEST(orderingBonus_withContinuation_addsBothRowsWithTheHistoryWeight);
    RUN_TEST(continuationRows_passOrMissingMove_staysZero);
    RUN_TEST(mainHistoryClear_afterUpdate_resetsContinuationRows);
}
