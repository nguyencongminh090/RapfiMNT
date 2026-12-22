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

#include "testutil.h"

#include "../eval/mixcommon.h"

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

void preprocessStarBlock_downProjection_biasFoldedOnlyWithVnni()
{
    const auto  f    = randomFixture(9);
    const auto &raw  = f->raw.value_corner_down;
    const auto &down = f->loaded.value_corner_down;
#if defined(USE_VNNI)
    constexpr int Fold = 128;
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

}  // namespace

void runMix9svqValueTests()
{
    std::printf("-- mix9svq value head (EVAL-04) --\n");
    RUN_TEST(starBlock_randomWeightsAndInputs_matchesScalarReference);
    RUN_TEST(starBlock_boundaryInputs_matchesScalarReference);
    RUN_TEST(starBlock_extremeWeightsAndBiases_matchesScalarReference);
    RUN_TEST(starBlock_singleActivePair_reachesOnlyItsOutput);
    RUN_TEST(preprocessStarBlock_downProjection_biasFoldedOnlyWithVnni);
}
