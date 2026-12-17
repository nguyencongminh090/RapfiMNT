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

// EVAL-02 unit tests: shared mixnet::getBorderEncoding helper and deterministic
// static VQMapping codebook reordering (Evaluation::mix9svq::reorderVQCodebook).
//
// Compiled with -UNDEBUG regardless of build type so every assert() below is
// evaluated (see CLAUDE.md "Verification without a UI").

#include "testutil.h"

#include "../eval/mixcommon.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <random>
#include <set>
#include <vector>

namespace Evaluation::mix9svq {
void reorderVQCodebook(int16_t (*rows)[65536][64], uint16_t (*indices)[mixnet::ShapeNum]);
}  // namespace Evaluation::mix9svq

namespace {

using namespace Evaluation;
using namespace Evaluation::mixnet;

constexpr int CodebookSize = 65536;
constexpr int FeatureDim   = 64;

struct SyntheticVQ
{
    int16_t  rows[2][CodebookSize][FeatureDim];
    uint16_t indices[2][ShapeNum];
};

// Minimal concrete state to exercise MixAccumulatorState::initIndexTable() directly.
struct DummyValueSum
{
    static constexpr int NGroup = 3;

    std::array<int32_t, FeatureDim> global;
    std::array<int32_t, FeatureDim> group[NGroup][NGroup];
};

struct DummyAccState : MixAccumulatorState<DummyAccState, DummyValueSum, FeatureDim, 32>
{
    explicit DummyAccState(int bs) : MixAccumulatorState(bs) {}
};

// Stamp each (mapping, rowIdx) with a deterministic, globally unique 64-element row
// whose values stay inside the real signed 10-bit codebook range [-512, 511].
void fillUniqueRows(SyntheticVQ &vq, uint32_t seed)
{
    std::mt19937                       rng(seed);
    std::uniform_int_distribution<int> dist(-512, 511);

    for (int m = 0; m < 2; ++m) {
        for (int r = 0; r < CodebookSize; ++r) {
            for (int c = 0; c < FeatureDim; ++c)
                vq.rows[m][r][c] = static_cast<int16_t>(dist(rng));
            // Unique fingerprint in first 3 lanes so no two original rows ever collide.
            vq.rows[m][r][0] = static_cast<int16_t>((r & 0xFF) - 128);
            vq.rows[m][r][1] = static_cast<int16_t>(((r >> 8) & 0xFF) - 128);
            vq.rows[m][r][2] = static_cast<int16_t>(m == 0 ? -500 : 500);
        }
    }
}

uint32_t decodeRowId(const int16_t row[FeatureDim], int expectedMapping)
{
    assert(row[2] == (expectedMapping == 0 ? -500 : 500));
    uint32_t lo = static_cast<uint32_t>(row[0] + 128);
    uint32_t hi = static_cast<uint32_t>(row[1] + 128);
    assert(lo < 256 && hi < 256);
    return lo | (hi << 8);
}

// ===========================================================================
// Evaluation::mixnet::getBorderEncoding

void getBorderEncoding_allLeftRightPairsAndMaxStones_inBoundsAndMatchesInitIndexTable()
{
    // Arrange: build an empty 15x15 MixAccumulatorState whose initIndexTable() fills indexTable.
    constexpr int BS   = 15;
    constexpr int Half = 5;
    DummyAccState acc(BS);

    // Act & Assert 1: every cell and direction on 15x15 matches getBorderEncoding().
    for (int y = 0; y < BS; ++y) {
        for (int x = 0; x < BS; ++x) {
            const auto &idxs   = acc.indexTable[y * BS + x];
            int         distx0 = std::min(x, Half);
            int         distx1 = std::min(BS - 1 - x, Half);
            int         disty0 = std::min(y, Half);
            int         disty1 = std::min(BS - 1 - y, Half);

            assert(idxs[0] == getBorderEncoding(distx0, distx1));
            assert(idxs[1] == getBorderEncoding(disty0, disty1));
            assert(idxs[2] == getBorderEncoding(std::min(distx0, disty1), std::min(distx1, disty0)));
            assert(idxs[3] == getBorderEncoding(std::min(distx0, disty0), std::min(distx1, disty1)));
        }
    }

    // Act & Assert 2: for every (left, right) in [0..5]x[0..5], filling every valid stone
    // position dist+5 in [5 - right, 5 + left] with max trit (2) stays strictly < ShapeNum.
    uint32_t maxObserved = 0;
    for (int left = 0; left <= Half; ++left) {
        for (int right = 0; right <= Half; ++right) {
            uint32_t base = getBorderEncoding(left, right);
            assert(base < static_cast<uint32_t>(ShapeNum));

            uint32_t full = base;
            for (int p = Half - right; p <= Half + left; ++p)
                full += 2u * static_cast<uint32_t>(Power3[p]);
            assert(full < static_cast<uint32_t>(ShapeNum));
            maxObserved = std::max(maxObserved, full);
        }
    }
    // Tight upper boundary: (left=0, right=5) filled with 2s hits ShapeNum - 1 == 442502.
    assert(maxObserved == static_cast<uint32_t>(ShapeNum - 1));
    assert(getBorderEncoding(Half, Half) == 0u);
}

// ===========================================================================
// Evaluation::mix9svq::reorderVQCodebook

void reorderVQCodebook_everyShape0ToShapeNum_mapsToBitIdenticalFeatureRow()
{
    // Arrange: randomized synthetic codebook + snapshot of original mapping.
    auto vq   = std::make_unique<SyntheticVQ>();
    auto orig = std::make_unique<SyntheticVQ>();
    fillUniqueRows(*vq, 0xE201u);

    std::mt19937                            rng(0xE202u);
    std::uniform_int_distribution<uint32_t> idxDist(0, CodebookSize - 1);
    for (int m = 0; m < 2; ++m)
        for (int s = 0; s < ShapeNum; ++s)
            vq->indices[m][s] = static_cast<uint16_t>(idxDist(rng));

    std::memcpy(orig.get(), vq.get(), sizeof(SyntheticVQ));

    // Act
    mix9svq::reorderVQCodebook(vq->rows, vq->indices);

    // Assert: every single (m, s) in [0, ShapeNum) resolves to the bit-identical 64-element row.
    for (int m = 0; m < 2; ++m) {
        for (int s = 0; s < ShapeNum; ++s) {
            const int16_t *got = vq->rows[m][vq->indices[m][s]];
            const int16_t *exp = orig->rows[m][orig->indices[m][s]];
            assert(std::memcmp(got, exp, sizeof(int16_t) * FeatureDim) == 0);
        }
    }
}

void reorderVQCodebook_emptyAndOneStoneShapes_placedAtLowestCodebookIndices()
{
    // Arrange: assign unique HIGH codebook indices (counting down from 65535) to every
    // 0-stone and 1-stone 15x15 border-encoded shape, and cold indices to all other shapes.
    auto vq = std::make_unique<SyntheticVQ>();
    fillUniqueRows(*vq, 0xE203u);

    for (int m = 0; m < 2; ++m)
        for (int s = 0; s < ShapeNum; ++s)
            vq->indices[m][s] = static_cast<uint16_t>(s % 40000);

    constexpr int           BS   = 15;
    constexpr int           Half = 5;
    std::set<uint32_t>      zeroStoneShapes[2];
    std::set<uint32_t>      oneStoneShapes[2];
    int                     mult[2][6][6] {};

    for (int y = 0; y < BS; ++y) {
        for (int x = 0; x < BS; ++x) {
            int dx0 = std::min(x, Half);
            int dx1 = std::min(BS - 1 - x, Half);
            int dy0 = std::min(y, Half);
            int dy1 = std::min(BS - 1 - y, Half);
            mult[0][dx0][dx1]++;
            mult[0][dy0][dy1]++;
            mult[1][std::min(dx0, dy1)][std::min(dx1, dy0)]++;
            mult[1][std::min(dx0, dy0)][std::min(dx1, dy1)]++;
        }
    }

    for (int m = 0; m < 2; ++m) {
        uint16_t nextHigh = CodebookSize - 1;
        for (int left = 0; left <= Half; ++left) {
            for (int right = 0; right <= Half; ++right) {
                if (mult[m][left][right] == 0)
                    continue;
                uint32_t base = getBorderEncoding(left, right);
                if (zeroStoneShapes[m].insert(base).second)
                    vq->indices[m][base] = nextHigh--;

                for (int p = Half - right; p <= Half + left; ++p) {
                    for (int c = 1; c <= 2; ++c) {
                        uint32_t s1 = base + static_cast<uint32_t>(c * Power3[p]);
                        if (oneStoneShapes[m].insert(s1).second)
                            vq->indices[m][s1] = nextHigh--;
                    }
                }
            }
        }
        // Sanity: all hot shapes started at the cold tail (> 64000).
        assert(nextHigh > 64000);
    }

    // Act
    mix9svq::reorderVQCodebook(vq->rows, vq->indices);

    // Assert: interior 0-stone shape (0) lands at codebook index 0; all 0-stone shapes sit
    // in [0, num0); all 1-stone shapes sit immediately after in [num0, num0 + num1).
    for (int m = 0; m < 2; ++m) {
        const size_t num0 = zeroStoneShapes[m].size();
        const size_t num1 = oneStoneShapes[m].size();

        assert(vq->indices[m][getBorderEncoding(Half, Half)] == 0);

        for (uint32_t s0 : zeroStoneShapes[m])
            assert(vq->indices[m][s0] < num0);

        for (uint32_t s1 : oneStoneShapes[m]) {
            assert(vq->indices[m][s1] >= num0);
            assert(vq->indices[m][s1] < num0 + num1);
        }
    }
}

void reorderVQCodebook_duplicateIndicesAndUnusedRows_preservesBijectionWithoutCorruption()
{
    // Arrange: only 32 codebook slots are referenced across all 442,503 shapes (extreme
    // sharing), leaving 65,504 rows completely unreferenced.
    auto vq   = std::make_unique<SyntheticVQ>();
    auto orig = std::make_unique<SyntheticVQ>();
    fillUniqueRows(*vq, 0xE204u);

    constexpr uint16_t UsedBase = 60000;
    for (int m = 0; m < 2; ++m) {
        for (int s = 0; s < ShapeNum; ++s)
            vq->indices[m][s] = static_cast<uint16_t>(UsedBase + (s % 32));
    }
    std::memcpy(orig.get(), vq.get(), sizeof(SyntheticVQ));

    // Act
    mix9svq::reorderVQCodebook(vq->rows, vq->indices);

    // Assert 1: every shape still resolves to its exact original row.
    for (int m = 0; m < 2; ++m) {
        for (int s = 0; s < ShapeNum; ++s) {
            const int16_t *got = vq->rows[m][vq->indices[m][s]];
            const int16_t *exp = orig->rows[m][orig->indices[m][s]];
            assert(std::memcmp(got, exp, sizeof(int16_t) * FeatureDim) == 0);
        }
    }

    // Assert 2: all 65,536 original rows (including the 65,504 unused ones) appear exactly once.
    for (int m = 0; m < 2; ++m) {
        std::vector<uint8_t> seen(CodebookSize, 0);
        for (int r = 0; r < CodebookSize; ++r) {
            uint32_t origId = decodeRowId(vq->rows[m][r], m);
            assert(seen[origId] == 0);
            seen[origId] = 1;
            assert(std::memcmp(vq->rows[m][r], orig->rows[m][origId], sizeof(int16_t) * FeatureDim)
                   == 0);
        }
        // All 32 active slots must have moved into [0, 32).
        for (int s = 0; s < 32; ++s)
            assert(vq->indices[m][s] < 32);
    }
}

void reorderVQCodebook_calledTwice_isDeterministicAndPreservesAllMappings()
{
    // Arrange: two identical synthetic codebooks.
    auto vq1  = std::make_unique<SyntheticVQ>();
    auto vq2  = std::make_unique<SyntheticVQ>();
    auto orig = std::make_unique<SyntheticVQ>();
    fillUniqueRows(*vq1, 0xE205u);

    std::mt19937                            rng(0xE206u);
    std::uniform_int_distribution<uint32_t> idxDist(0, CodebookSize - 1);
    for (int m = 0; m < 2; ++m)
        for (int s = 0; s < ShapeNum; ++s)
            vq1->indices[m][s] = static_cast<uint16_t>(idxDist(rng));

    std::memcpy(vq2.get(), vq1.get(), sizeof(SyntheticVQ));
    std::memcpy(orig.get(), vq1.get(), sizeof(SyntheticVQ));

    // Act: reorder vq1 once, reorder vq2 once (determinism check), then reorder vq1 a second time.
    mix9svq::reorderVQCodebook(vq1->rows, vq1->indices);
    mix9svq::reorderVQCodebook(vq2->rows, vq2->indices);
    assert(std::memcmp(vq1.get(), vq2.get(), sizeof(SyntheticVQ)) == 0);

    mix9svq::reorderVQCodebook(vq1->rows, vq1->indices);

    // Assert: second pass is a fixed point (idempotent) and preserves every shape mapping.
    assert(std::memcmp(vq1.get(), vq2.get(), sizeof(SyntheticVQ)) == 0);
    for (int m = 0; m < 2; ++m) {
        for (int s = 0; s < ShapeNum; ++s) {
            const int16_t *got = vq1->rows[m][vq1->indices[m][s]];
            const int16_t *exp = orig->rows[m][orig->indices[m][s]];
            assert(std::memcmp(got, exp, sizeof(int16_t) * FeatureDim) == 0);
        }
    }
}

}  // namespace

void runMix9svqVqTests()
{
    std::printf("\n== EVAL-02 mix9svq VQ codebook locality ==\n");
    RUN_TEST(getBorderEncoding_allLeftRightPairsAndMaxStones_inBoundsAndMatchesInitIndexTable);
    RUN_TEST(reorderVQCodebook_everyShape0ToShapeNum_mapsToBitIdenticalFeatureRow);
    RUN_TEST(reorderVQCodebook_emptyAndOneStoneShapes_placedAtLowestCodebookIndices);
    RUN_TEST(reorderVQCodebook_duplicateIndicesAndUnusedRows_preservesBijectionWithoutCorruption);
    RUN_TEST(reorderVQCodebook_calledTwice_isDeterministicAndPreservesAllMappings);
}
