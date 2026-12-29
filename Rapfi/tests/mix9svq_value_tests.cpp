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

// EVAL-04 unit tests: the star block of the mix9svq value head.
//
// Compiled with -UNDEBUG regardless of build type so every assert() below is
// evaluated (see CLAUDE.md "Verification without a UI").

#include "../eval/mix9svqnnue.h"
#include "../eval/mixcommon.h"
#include "testutil.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

namespace Evaluation::mix9svq {
template <int OutSize, int InSize>
struct StarBlockWeight
{
    static constexpr int UpTile = mixnet::IT == simd::AVX512 ? 64 : 32;

    mixnet::FCWeight<OutSize * 2, InSize> value_corner_up1;
    mixnet::FCWeight<OutSize * 2, InSize> value_corner_up2;
    mixnet::FCWeight<OutSize, OutSize>    value_corner_down;
};
void preprocessStarBlock(StarBlockWeight<64, 64> &weights);
void starBlock(int8_t output[64], const int8_t input[64], const StarBlockWeight<64, 64> &weights);
}  // namespace Evaluation::mix9svq

namespace {

using namespace Evaluation;

constexpr int Dim = 64;
using Block       = mix9svq::StarBlockWeight<Dim, Dim>;
struct alignas(64) Vec : std::array<int8_t, Dim>
{};

/// Raw weights as they are in the weight file, and the same after the load-time preprocess.
struct Fixture
{
    alignas(64) Block raw;
    alignas(64) Block loaded;

    void load()
    {
        std::memcpy(&loaded, &raw, sizeof(raw));
        mix9svq::preprocessStarBlock(loaded);
    }
};

template <class Rng>
void fill(Block &b, Rng &rng, int upBias, int downBias)
{
    std::uniform_int_distribution<int> weight(-128, 127), up(-upBias, upBias),
        down(-downBias, downBias);
    for (auto *w : {b.value_corner_up1.weight, b.value_corner_up2.weight})
        for (int i = 0; i < Dim * 2 * Dim; ++i)
            w[i] = int8_t(weight(rng));
    for (auto *v : {b.value_corner_up1.bias, b.value_corner_up2.bias})
        for (int i = 0; i < Dim * 2; ++i)
            v[i] = up(rng);
    for (auto &w : b.value_corner_down.weight)
        w = int8_t(weight(rng));
    for (auto &v : b.value_corner_down.bias)
        v = down(rng);
}

std::unique_ptr<Fixture> randomFixture(uint32_t seed)
{
    auto         f = std::make_unique<Fixture>();
    std::mt19937 rng(seed);
    fill(f->raw, rng, 40000, 40000);
    f->load();
    return f;
}

template <class Rng>
Vec randomInput(Rng &rng)
{
    Vec v;
    for (auto &x : v)
        x = int8_t(rng() & 127);
    return v;
}

int32_t affine(const int8_t *weight, int32_t bias, const int8_t *input)
{
    int64_t sum = bias;
    for (int i = 0; i < Dim; ++i)
        sum += int(weight[i]) * int(input[i]);
    assert(sum == int32_t(sum) && "the test data must not overflow the int32 accumulator");
    return int32_t(sum);
}

/// int32 -> int16 with saturation, / 128 rounding down, -> int8 with saturation.
int quantize(int32_t x)
{
    const int i16 = std::clamp<int32_t>(x, -32768, 32767);
    return std::clamp(i16 >> 7, -128, 127);
}

/// Scalar star block over the raw row-major weights.
Vec reference(const Block &raw, const Vec &input)
{
    int8_t dotsum[Dim];
    for (int k = 0; k < Dim; ++k) {
        int dot = 0;
        for (int r = 2 * k; r < 2 * k + 2; ++r) {
            const auto &up1 = raw.value_corner_up1, &up2 = raw.value_corner_up2;
            const int   a = quantize(affine(up1.weight + r * Dim, up1.bias[r], input.data()));
            const int   b = quantize(affine(up2.weight + r * Dim, up2.bias[r], input.data()));
            dot += std::max(a, 0) * b;
        }
        dotsum[k] = int8_t(std::clamp(dot >> 7, -128, 127));
    }
    Vec         out;
    const auto &down = raw.value_corner_down;
    for (int r = 0; r < Dim; ++r)
        out[r] = int8_t(std::max(quantize(affine(down.weight + r * Dim, down.bias[r], dotsum)), 0));
    return out;
}

Vec run(const Fixture &f, const Vec &input)
{
    Vec out;
    mix9svq::starBlock(out.data(), input.data(), f.loaded);
    return out;
}

void starBlock_randomWeightsAndInputs_matchesScalarReference()
{
    for (uint32_t seed = 0; seed < 40; ++seed) {
        const auto   f = randomFixture(seed);
        std::mt19937 rng(seed + 1000);
        for (int i = 0; i < 25; ++i) {
            const Vec input = randomInput(rng);
            assert(run(*f, input) == reference(f->raw, input));
        }
    }
}

void starBlock_boundaryInputs_matchesScalarReference()
{
    const auto       f = randomFixture(77);
    std::vector<Vec> inputs(2);
    inputs[0].fill(0);
    inputs[1].fill(127);
    for (int i = 0; i < Dim; ++i) {
        Vec v {};
        v[i] = 127;
        inputs.push_back(v);
    }
    for (const Vec &input : inputs)
        assert(run(*f, input) == reference(f->raw, input));
}

void starBlock_extremeWeightsAndBiases_matchesScalarReference()
{
    std::mt19937  rng(5);
    const int8_t  weights[] = {-128, -127, -1, 0, 1, 127};
    const int32_t biases[]  = {-5000000, -32769, -32768, -129, -1, 0, 127, 128, 32767, 32768, 5000000};
    for (int trial = 0; trial < 60; ++trial) {
        auto  f   = std::make_unique<Fixture>();
        auto &raw = f->raw;
        // Few distinct weights per trial, so that whole rows reach the largest sums
        const int kinds = 1 + trial % 6;
        for (auto *w : {raw.value_corner_up1.weight, raw.value_corner_up2.weight})
            for (int i = 0; i < Dim * 2 * Dim; ++i)
                w[i] = weights[(i / Dim + rng() % kinds) % 6];
        for (int i = 0; i < Dim * Dim; ++i)
            raw.value_corner_down.weight[i] = weights[(i / Dim + rng() % kinds) % 6];
        for (auto *b : {raw.value_corner_up1.bias, raw.value_corner_up2.bias})
            for (int i = 0; i < Dim * 2; ++i)
                b[i] = biases[rng() % std::size(biases)];
        for (auto &b : raw.value_corner_down.bias)
            b = biases[rng() % std::size(biases)];
        f->load();

        Vec full, zero {};
        full.fill(127);
        for (const Vec &input : {zero, full, randomInput(rng), randomInput(rng)})
            assert(run(*f, input) == reference(raw, input));
    }
}

void starBlock_singleActivePair_reachesOnlyItsOutput()
{
    // Arrange: up rows are constant through their bias; down is 127 * identity
    for (int row = 0; row < Dim * 2; ++row) {
        auto  f   = std::make_unique<Fixture>();
        auto &raw = f->raw;
        std::memset(&raw, 0, sizeof(raw));
        raw.value_corner_up1.bias[row] = 127 * 128;
        raw.value_corner_up2.bias[row] = 100 * 128;
        for (int i = 0; i < Dim; ++i)
            raw.value_corner_down.weight[i * Dim + i] = 127;
        f->load();

        // Act
        const Vec out = run(*f, Vec {});

        // Assert
        for (int i = 0; i < Dim; ++i)
            assert((out[i] != 0) == (i == row / 2));
    }
}

void preprocessStarBlock_downProjection_biasFoldedForKernelInputShift()
{
    const auto  f    = randomFixture(9);
    const auto &raw  = f->raw.value_corner_down;
    const auto &down = f->loaded.value_corner_down;
#if defined(USE_VNNI)
    constexpr int Fold = 128;
#elif defined(USE_AVX2) && !defined(USE_AVX512) && !defined(_WIN32)
    constexpr int Fold = 64;
#else
    constexpr int Fold = 0;
#endif
    for (int r = 0; r < Dim; ++r) {
        int rowsum = 0;
        for (int c = 0; c < Dim; ++c)
            rowsum += raw.weight[r * Dim + c];
        assert(down.bias[r] == raw.bias[r] - Fold * rowsum);
    }
}

void preprocessStarBlock_shiftedBiasCrossesInt32Limits_preservesSignedResult()
{
    // The unshifted input is zero. The row correction crosses an int32 limit
    // in each direction, then cancels during the dot product.
    auto  f    = std::make_unique<Fixture>();
    auto &down = f->raw.value_corner_down;
    for (int r = 0; r < Dim; ++r) {
        down.bias[r] = r % 2 ? INT32_MIN : INT32_MAX;
        std::fill_n(down.weight + r * Dim, Dim, r % 2 ? 127 : -128);
    }

    f->load();
    const auto output = run(*f, Vec {});

    assert(output == reference(f->raw, Vec {}));
}

// PERF-12. Force the signed input of the down projection before it is shifted.

constexpr int8_t DownBoundary[] = {-128, -65, -64, -1, 0, 63, 64, 127};

/// Both up1 values are 64, so (2 * 64 * downInput[k]) >> 7 gives downInput[k].
/// Center the outputs away from saturation to expose missed corrections.
void checkDownInput(const Vec &downInput, const std::vector<int8_t> &weights)
{
    auto  f   = std::make_unique<Fixture>();
    auto &raw = f->raw;
    std::memset(&raw, 0, sizeof(raw));
    for (int row = 0; row < Dim * 2; ++row) {
        raw.value_corner_up1.bias[row] = 64 * 128;
        raw.value_corner_up2.bias[row] = int(downInput[row / 2]) * 128;
    }

    Vec expected;
    for (int r = 0; r < Dim; ++r) {
        int8_t *row = raw.value_corner_down.weight + r * Dim;
        for (int c = 0; c < Dim; ++c)
            row[c] = weights[r * Dim + c];
        expected[r]                   = int8_t(32 + r);
        raw.value_corner_down.bias[r] = expected[r] * 128 + 64 - affine(row, 0, downInput.data());
    }
    f->load();

    const auto output = run(*f, Vec {});
    assert(reference(raw, Vec {}) == expected);
    assert(output == expected);
}

/// Small, extreme, all -128 and all 127 down weights.
std::vector<std::vector<int8_t>> downWeightSets()
{
    std::mt19937        rng(12);
    std::vector<int8_t> small(Dim * Dim), extreme(Dim * Dim);
    const int8_t        extremes[] = {-128, -127, 127};
    for (auto &w : small)
        w = int8_t(int(rng() % 7) - 3);
    for (auto &w : extreme)
        w = extremes[rng() % std::size(extremes)];
    return {small,
            extreme,
            std::vector<int8_t>(Dim * Dim, -128),
            std::vector<int8_t>(Dim * Dim, 127)};
}

Vec cleanDownInput()
{
    const int8_t clean[] = {-64, -1, 0, 63, 17};
    Vec          v;
    for (int i = 0; i < Dim; ++i)
        v[i] = clean[i % std::size(clean)];
    return v;
}

void starBlock_downInputInSevenBitRange_matchesScalarReference()
{
    for (const auto &weights : downWeightSets()) {
        checkDownInput(cleanDownInput(), weights);
        for (int8_t value : {-64, 0, 63}) {
            Vec v;
            v.fill(value);
            checkDownInput(v, weights);
        }
    }
}

void starBlock_oneExceptionalDownByteAtEachOffset_matchesScalarReference()
{
    for (const auto &weights : downWeightSets())
        for (int i = 0; i < Dim; ++i)
            for (int8_t value : {-128, -65, 64, 127}) {
                Vec v = cleanDownInput();
                v[i]  = value;
                checkDownInput(v, weights);
            }
}

void starBlock_mixedBoundaryDownInputs_matchesScalarReference()
{
    for (const auto &weights : downWeightSets())
        for (int shift = 0; shift < int(std::size(DownBoundary)); ++shift) {
            Vec v;
            for (int i = 0; i < Dim; ++i)
                v[i] = DownBoundary[(i + i / 8 + shift) % std::size(DownBoundary)];
            checkDownInput(v, weights);
        }
}

void starBlock_allDownPacketsExceptional_matchesScalarReference()
{
    const int8_t outside[] = {-128, -65, 64, 127};
    for (const auto &weights : downWeightSets()) {
        for (int8_t value : outside) {
            Vec v;
            v.fill(value);
            checkDownInput(v, weights);
        }
        Vec mixed;
        for (int i = 0; i < Dim; ++i)
            mixed[i] = outside[(i + i / 4) % std::size(outside)];
        checkDownInput(mixed, weights);
    }
}

// PERF-11. Drive the real nine lookups with controlled sums. The scalar head
// below always recomputes every group from the unprocessed weights.
using mix9svq::ValueStep;

ValueStep initialStep()
{
    ValueStep s {};
    for (int g = 0; g < 9; ++g)
        for (int i = 0; i < Dim; ++i)
            s.sums[g][i] = 32 * ((i + 17 * g) % 128);
    return s;
}

void checkGroups(const ValueStep &step, const Block &raw)
{
    Vec groups[9];
    for (int g = 0; g < 9; ++g) {
        Vec input;
        for (int i = 0; i < Dim; ++i)
            input[i] = int8_t(std::clamp(step.sums[g][i] >> 5, 0, 127));
        assert(step.inputs[g] == input);
        groups[g] = reference(raw, input);
        assert(step.outputs[g] == groups[g]);
    }

    // EVAL-06's scalar quadrant and final layers. Horizontal pairs round
    // upwards before the vertical pair, then each group of four channels
    // contributes to a distinct final projection.
    int scores[3] {};
    for (int q = 0; q < 4; ++q) {
        const int y = q / 2, x = q % 2;
        Vec       pooled;
        for (int i = 0; i < Dim; ++i) {
            auto pair = [&](int row) {
                return (groups[row * 3 + x][i] + groups[row * 3 + x + 1][i] + 1) / 2;
            };
            pooled[i] = int8_t((pair(y) + pair(y + 1) + 1) / 2);
        }
        const Vec quad = reference(raw, pooled);
        for (int j = 0; j < 16; ++j) {
            int sum = 0;
            for (int k = 0; k < 4; ++k)
                sum += quad[4 * j + k];
            const int layer2 = (sum / 4) * 127 / 128;
            for (int r = 0; r < 3; ++r)
                scores[r] += layer2 * ((16 * q + j + 1) * (r + 1) % 31 - 15);
        }
    }
    for (int r = 0; r < 3; ++r) {
        const float expected = scores[r] / 16384.f;
        assert(std::memcmp(&expected, &step.scores[r], sizeof(float)) == 0);
    }
}

void updateGroupInput_firstUse_populatesAllLanes()
{
    const auto             f = randomFixture(71);
    std::vector<ValueStep> steps {initialStep()};
    ValueStep::run(steps, f->raw, f->raw);
    assert(steps[0].misses == 0x1ff);
    checkGroups(steps[0], f->raw);
}

void updateGroupInput_equalQuantizedBytes_hits()
{
    const auto             f = randomFixture(72);
    std::vector<ValueStep> steps(2, initialStep());
    for (auto &group : steps[1].sums)
        for (auto &v : group)
            v += 31;
    ValueStep::run(steps, f->raw, f->raw);
    assert(steps[1].misses == 0);
    checkGroups(steps[1], f->raw);
}

void updateGroupInput_oneChangedByteAtEachOffset_misses()
{
    const auto             f = randomFixture(73);
    std::vector<ValueStep> steps {initialStep()};
    for (int i = 0; i < Dim; ++i) {
        steps.push_back(steps.back());
        steps.back().sums[i % 9][i] ^= 32;
    }
    ValueStep::run(steps, f->raw, f->raw);
    for (int i = 0; i < Dim; ++i) {
        assert(steps[i + 1].misses == 1 << (i % 9));
        checkGroups(steps[i + 1], f->raw);
    }
}

void updateGroupInput_negativeAndSaturatedSums_matchesCrelu()
{
    const auto             f = randomFixture(74);
    std::vector<ValueStep> steps {initialStep()};
    const int boundary[] = {INT32_MIN, -4097, -32, -1, 0, 31, 32, 4063, 4064, 4096, INT32_MAX};
    for (int i = 0; i < Dim; ++i)
        steps[0].sums[0][i] = boundary[i % std::size(boundary)];
    alignas(64) int8_t expected[Dim];
    alignas(64) auto   sums = steps[0].sums[0];
    simd::crelu<Dim, 32, true>(expected, sums.data());
    ValueStep::run(steps, f->raw, f->raw);
    assert(std::memcmp(steps[0].inputs[0].data(), expected, Dim) == 0);
}

void updateGroupInput_differentBucket_misses()
{
    const auto             f = randomFixture(75);
    std::vector<ValueStep> steps(2, initialStep());
    steps[1].second = true;  // identical weights at a different address
    ValueStep::run(steps, f->raw, f->raw);
    assert(steps[1].misses == 0x1ff);
}

void evaluateValue_changedHead_refreshesAllGroups()
{
    const auto             a = randomFixture(76), b = randomFixture(77);
    std::vector<ValueStep> steps(3, initialStep());
    steps[1].second = true;
    ValueStep::run(steps, a->raw, b->raw);
    checkGroups(steps[1], b->raw);
    checkGroups(steps[2], a->raw);
    assert(steps[1].scores != steps[2].scores);
}

void evaluateValue_mixedGroupHits_matchesUncachedHead()
{
    const auto             f = randomFixture(78);
    std::vector<ValueStep> steps(2, initialStep());
    for (int g : {1, 4, 8})
        steps[1].sums[g].fill(100000);
    ValueStep::run(steps, f->raw, f->raw);
    assert(steps[1].misses == 0x112);
    checkGroups(steps[1], f->raw);
}

}  // namespace

void runMix9svqValueTests()
{
    std::printf("-- mix9svq value head (EVAL-04) --\n");
    RUN_TEST(updateGroupInput_firstUse_populatesAllLanes);
    RUN_TEST(updateGroupInput_equalQuantizedBytes_hits);
    RUN_TEST(updateGroupInput_oneChangedByteAtEachOffset_misses);
    RUN_TEST(updateGroupInput_negativeAndSaturatedSums_matchesCrelu);
    RUN_TEST(updateGroupInput_differentBucket_misses);
    RUN_TEST(evaluateValue_changedHead_refreshesAllGroups);
    RUN_TEST(evaluateValue_mixedGroupHits_matchesUncachedHead);
    RUN_TEST(starBlock_randomWeightsAndInputs_matchesScalarReference);
    RUN_TEST(starBlock_boundaryInputs_matchesScalarReference);
    RUN_TEST(starBlock_extremeWeightsAndBiases_matchesScalarReference);
    RUN_TEST(starBlock_singleActivePair_reachesOnlyItsOutput);
    RUN_TEST(preprocessStarBlock_downProjection_biasFoldedForKernelInputShift);
    RUN_TEST(preprocessStarBlock_shiftedBiasCrossesInt32Limits_preservesSignedResult);
    RUN_TEST(starBlock_downInputInSevenBitRange_matchesScalarReference);
    RUN_TEST(starBlock_oneExceptionalDownByteAtEachOffset_matchesScalarReference);
    RUN_TEST(starBlock_mixedBoundaryDownInputs_matchesScalarReference);
    RUN_TEST(starBlock_allDownPacketsExceptional_matchesScalarReference);
}
