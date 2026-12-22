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

// EVAL-05 unit tests: listing and batched evaluation of mix9svq policy cells, and the
// vectorised PolicyBuffer::applySoftmax().
//
// Compiled with -UNDEBUG regardless of build type so every assert() below is
// evaluated (see CLAUDE.md "Verification without a UI").

#include "testutil.h"

#include "../eval/evaluator.h"
#include "../eval/mixcommon.h"
#include "../eval/simdops.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <random>
#include <vector>

namespace Evaluation::mix9svq {
struct PolicyCell
{
    uint16_t inner;
    uint16_t outer;
};
int  listPolicyCells(PolicyCell         *cells,
                     const PolicyBuffer &policyBuffer,
                     const uint16_t     *outerIndexTable,
                     int                 boardSize);
void evaluatePolicyCells(float                         *policy,
                         const PolicyCell              *cells,
                         int                            count,
                         const std::array<int16_t, 32> *mapConv,
                         const int16_t                 *pwconvWeight,
                         const int32_t                 *pwconvBias,
                         const float                   *outputWeight,
                         float                          outputBias);
}  // namespace Evaluation::mix9svq

namespace {

using namespace Evaluation;
using namespace Evaluation::mixnet;
using mix9svq::PolicyCell;

constexpr int PolicyDim = 32;
constexpr int PWDim     = 16;
constexpr int NumRows   = 700;
constexpr int NumCells  = 225;

struct CellFixture
{
    alignas(64) std::array<int16_t, PolicyDim> mapConv[NumRows];
    alignas(64) int16_t weight[PWDim * PolicyDim];
    alignas(64) int32_t bias[PWDim];
    // The weight file only guarantees 16-byte alignment here: offset by 16 on purpose.
    alignas(64) float outWeightStorage[4 + PWDim];
    float      *outWeight = outWeightStorage + 4;
    float       outBias;
    PolicyCell  cells[NumCells];
};

std::unique_ptr<CellFixture> makeCells(uint32_t seed)
{
    auto                                  f = std::make_unique<CellFixture>();
    std::mt19937                          rng(seed);
    std::uniform_int_distribution<int>    feature(-2500, 2000), weight(-900, 900);
    std::uniform_int_distribution<int>    bias(-400000, 400000), row(0, NumRows - 1);
    std::uniform_real_distribution<float> out(-1e-4f, 1e-4f);
    for (auto &r : f->mapConv)
        for (auto &v : r)
            v = int16_t(feature(rng));
    for (auto &v : f->weight)
        v = int16_t(weight(rng));
    for (auto &v : f->bias)
        v = bias(rng);
    for (int i = 0; i < PWDim; ++i)
        f->outWeight[i] = out(rng);
    f->outBias = out(rng) * 1000;
    for (int i = 0; i < NumCells; ++i)
        f->cells[i] = {uint16_t(i), uint16_t(row(rng))};
    std::shuffle(std::begin(f->cells), std::end(f->cells), rng);
    return f;
}

/// The one-cell-at-a-time evaluation used before EVAL-05.
float singleCellReference(const CellFixture &f, const PolicyCell &cell)
{
    alignas(64) int32_t features[PWDim];
    simd::linear<PWDim, PolicyDim, false, true, true>(features,
                                                      f.mapConv[cell.outer].data(),
                                                      f.weight,
                                                      f.bias);
    using B      = Batch<PWDim, float>;
    using LoadU  = simd::detail::VecLoadStore<float, 16, IT>;
    auto  accum  = F32Op::setzero();
    for (int i = 0; i < B::NumBatch; ++i) {
        auto x = I32Op::max(I32LS::load(features + i * B::RegWidth), I32Op::setzero());
        accum  = F32Op::fmadd(Convert<int32_t, float>::convert1(x),
                             LoadU::load(f.outWeight + i * B::RegWidth),
                             accum);
    }
    return F32Op::reduceadd(accum) + f.outBias;
}

bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

void assertCellsMatch(const CellFixture &f, int count)
{
    std::vector<float> policy(NumCells, -777.0f);
    mix9svq::evaluatePolicyCells(policy.data(),
                                 f.cells,
                                 count,
                                 f.mapConv,
                                 f.weight,
                                 f.bias,
                                 f.outWeight,
                                 f.outBias);
    for (int i = 0; i < count; ++i)
        assert(sameBits(policy[f.cells[i].inner], singleCellReference(f, f.cells[i])));
}

void evaluatePolicyCells_countsCoveringAllTails_matchesSingleCellReferenceBitwise()
{
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        auto f = makeCells(seed);
        for (int count : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 225})
            assertCellsMatch(*f, count);
    }
}

void evaluatePolicyCells_extremeFeaturesAndWeights_matchesSingleCellReferenceBitwise()
{
    auto         f = makeCells(99);
    std::mt19937 rng(100);
    const int    extremes[] = {-32768, -32767, -1, 0, 1, 32766, 32767};
    for (auto &r : f->mapConv)
        for (auto &v : r)
            v = int16_t(extremes[rng() % 7]);
    for (auto &v : f->weight)
        v = int16_t(extremes[rng() % 7]);
    assertCellsMatch(*f, NumCells);
}

void evaluatePolicyCells_scatteredCells_writesOnlyListedCells()
{
    auto f = makeCells(7);
    for (int count : {1, 6, 11}) {
        std::vector<float> policy(NumCells, -777.0f);
        mix9svq::evaluatePolicyCells(policy.data(),
                                     f->cells,
                                     count,
                                     f->mapConv,
                                     f->weight,
                                     f->bias,
                                     f->outWeight,
                                     f->outBias);
        int written = 0;
        for (float p : policy)
            written += p != -777.0f;
        assert(written == count);
        for (int i = 0; i < count; ++i)
            assert(policy[f->cells[i].inner] != -777.0f);
    }
}

void listPolicyCells_randomFlagsAllBoardSizes_matchesScalarScan()
{
    std::mt19937 rng(61);
    for (int boardSize = 5; boardSize <= 22; ++boardSize) {
        const int             outerSize = boardSize + 2;
        std::vector<uint16_t> outerTable(outerSize * outerSize);
        for (auto &v : outerTable)
            v = uint16_t(rng());
        for (int percent : {0, 3, 50, 100}) {
            // Arrange
            PolicyBuffer            buffer(boardSize);
            std::vector<PolicyCell> expected;
            for (int y = 0; y < boardSize; ++y)
                for (int x = 0; x < boardSize; ++x) {
                    if (int(rng() % 100) >= percent)
                        continue;
                    buffer.setComputeFlag(Pos(x, y));
                    expected.push_back({uint16_t(y * boardSize + x),
                                        outerTable[(y + 1) * outerSize + x + 1]});
                }

            // Act
            PolicyCell cells[MAX_MOVES + 16];
            const int  count =
                mix9svq::listPolicyCells(cells, buffer, outerTable.data(), boardSize);

            // Assert
            assert(count == int(expected.size()));
            for (int i = 0; i < count; ++i) {
                assert(cells[i].inner == expected[i].inner);
                assert(cells[i].outer == expected[i].outer);
            }
        }
    }
}

#ifdef USE_AVX512
void hsum4_floatLanes_matchesReduceaddBitwise()
{
    std::mt19937                          rng(5);
    std::uniform_real_distribution<float> value(-1.0f, 1.0f);
    std::uniform_int_distribution<int>    exponent(-12, 12);
    for (int trial = 0; trial < 1000; ++trial) {
        alignas(64) float in[4][16], out[4];
        for (auto &v : in)
            for (float &x : v)
                x = std::ldexp(value(rng), exponent(rng));
        __m512 v[4];
        for (int i = 0; i < 4; ++i)
            v[i] = _mm512_load_ps(in[i]);
        _mm_store_ps(out, F32Op::hsum4(v[0], v[1], v[2], v[3]));
        for (int i = 0; i < 4; ++i)
            assert(sameBits(out[i], F32Op::reduceadd(v[i])));
    }
}
#endif

/// The scalar softmax used before EVAL-05.
void softmaxReference(std::vector<float> &policy, const std::vector<char> &computed, float temp)
{
    float maxPolicy = std::numeric_limits<float>::lowest();
    for (size_t i = 0; i < policy.size(); ++i)
        if (computed[i] && policy[i] > maxPolicy)
            maxPolicy = policy[i];
    float sum = 0, invTemp = 1.0f / temp;
    for (size_t i = 0; i < policy.size(); ++i)
        if (computed[i])
            sum += policy[i] = std::exp((policy[i] - maxPolicy) * invTemp);
    if (sum == 0)
        return;
    const float invSum = 1 / sum;
    for (size_t i = 0; i < policy.size(); ++i)
        if (computed[i])
            policy[i] *= invSum;
}

/// Run applySoftmax() on a board of the given size.
std::vector<float> runSoftmax(int                       boardSize,
                              const std::vector<float> &logits,
                              const std::vector<char>  &computed,
                              float                     temp)
{
    PolicyBuffer buffer(boardSize);
    for (int i = 0; i < int(logits.size()); ++i) {
        buffer(i) = logits[i];
        buffer.setComputeFlag(Pos(i % boardSize, i / boardSize), computed[i]);
    }
    buffer.applySoftmax(temp);
    std::vector<float> result(logits.size());
    for (int i = 0; i < int(result.size()); ++i)
        result[i] = buffer(i);
    return result;
}

/// The AVX-512 path reproduces glibc's expf(), so the results are bit-identical there. Another
/// C library may round expf() differently in the last place.
void assertSoftmaxMatches(int                       boardSize,
                          const std::vector<float> &logits,
                          const std::vector<char>  &computed,
                          float                     temp)
{
    std::vector<float> expected = logits;
    softmaxReference(expected, computed, temp);
    const auto actual = runSoftmax(boardSize, logits, computed, temp);
    for (size_t i = 0; i < logits.size(); ++i) {
#ifdef __GLIBC__
        assert(sameBits(actual[i], expected[i]));
#else
        assert(std::abs(actual[i] - expected[i]) <= 1e-6f);
#endif
    }
}

void applySoftmax_randomLogitsAndTemperatures_matchesScalarReference()
{
    std::mt19937                    rng(41);
    std::normal_distribution<float> logit(-6.0f, 4.0f);
    for (int boardSize : {5, 10, 15, 16, 20, 22}) {
        const int cells = boardSize * boardSize;
        for (float temp : {0.5f, 0.9f, 1.0f, 1.05f, 2.0f}) {
            for (int trial = 0; trial < 40; ++trial) {
                const int          percent = int(rng() % 101);
                std::vector<float> logits(cells);
                std::vector<char>  computed(cells);
                for (int i = 0; i < cells; ++i) {
                    logits[i]   = logit(rng);
                    computed[i] = int(rng() % 100) < percent;
                }
                assertSoftmaxMatches(boardSize, logits, computed, temp);
            }
        }
    }
}

void applySoftmax_extremeLogits_underflowsToZeroWithoutNaN()
{
    // Arrange: from the largest logit down past every float underflow boundary of exp()
    std::vector<float> logits(225);
    std::vector<char>  computed(225, 1);
    for (int i = 0; i < 225; ++i)
        logits[i] = 80.0f - 0.85f * i;
    logits[220] = -1e4f;
    logits[221] = -1e30f;
    logits[222] = std::numeric_limits<float>::lowest() / 2;

    // Act
    const auto actual = runSoftmax(15, logits, computed, 1.0f);

    // Assert
    assertSoftmaxMatches(15, logits, computed, 1.0f);
    for (float p : actual)
        assert(p >= 0 && p <= 1);
    for (int i : {220, 221, 222, 224})
        assert(actual[i] == 0);
}

void applySoftmax_sortedLogits_keepsNonDecreasingOrder()
{
    std::mt19937                          rng(43);
    std::uniform_real_distribution<float> logit(-80.0f, 80.0f);
    std::vector<float>                    logits(225);
    for (float &x : logits)
        x = logit(rng);
    std::sort(logits.begin(), logits.end());
    const auto actual = runSoftmax(15, logits, std::vector<char>(225, 1), 1.0f);
    assert(std::is_sorted(actual.begin(), actual.end()));
    double sum = 0;
    for (float p : actual)
        sum += p;
    assert(std::abs(sum - 1) < 1e-5);
}

void applySoftmax_uncomputedCells_areUntouched()
{
    std::vector<float> logits(225, 50.0f);
    std::vector<char>  computed(225, 0);
    for (int i : {0, 17, 100, 224}) {
        logits[i]   = float(i % 3);
        computed[i] = 1;
    }
    const auto actual = runSoftmax(15, logits, computed, 1.0f);
    for (int i = 0; i < 225; ++i)
        assert(computed[i] ? actual[i] < 1 : actual[i] == 50.0f);
}

void applySoftmax_noComputedCell_leavesBufferUnchanged()
{
    const std::vector<float> logits(225, 3.0f);
    assert(runSoftmax(15, logits, std::vector<char>(225, 0), 1.0f) == logits);
}

}  // namespace

void runMix9svqPolicyTests()
{
    std::printf("-- mix9svq policy head (EVAL-05) --\n");
    RUN_TEST(evaluatePolicyCells_countsCoveringAllTails_matchesSingleCellReferenceBitwise);
    RUN_TEST(evaluatePolicyCells_extremeFeaturesAndWeights_matchesSingleCellReferenceBitwise);
    RUN_TEST(evaluatePolicyCells_scatteredCells_writesOnlyListedCells);
    RUN_TEST(listPolicyCells_randomFlagsAllBoardSizes_matchesScalarScan);
#ifdef USE_AVX512
    RUN_TEST(hsum4_floatLanes_matchesReduceaddBitwise);
#endif
    RUN_TEST(applySoftmax_randomLogitsAndTemperatures_matchesScalarReference);
    RUN_TEST(applySoftmax_extremeLogits_underflowsToZeroWithoutNaN);
    RUN_TEST(applySoftmax_sortedLogits_keepsNonDecreasingOrder);
    RUN_TEST(applySoftmax_uncomputedCells_areUntouched);
    RUN_TEST(applySoftmax_noComputedCell_leavesBufferUnchanged);
}
