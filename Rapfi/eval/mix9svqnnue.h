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

#include "../core/platform.h"
#include "mixevaluator.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace Evaluation::mix9svq {

// Weight layout and the incremental accumulator are implementation details
// (see mix9svqnnue.cpp); only the Evaluator plugin surface is public.
struct VQMapping;
template <class Mapping>
struct Weight;
class Accumulator;

#ifdef RAPFI_TESTS
template <int OutSize, int InSize>
struct StarBlockWeight;

/// One evaluation with controlled group sums and a choice of two head addresses.
struct ValueStep
{
    std::array<int32_t, 64> sums[9];
    bool                    second = false;
    std::array<int8_t, 64>  inputs[9], outputs[9];
    std::array<float, 3>    scores;
    int                     misses;

    static void run(std::vector<ValueStep>        &steps,
                    const StarBlockWeight<64, 64> &first,
                    const StarBlockWeight<64, 64> &other);
};

/// Test hook: a copy of one perspective's accumulator state (tests/mix9svq_acc_tests.cpp).
struct AccumulatorDump
{
    int                                  boardSize = 0;
    int                                  version   = 0;  // committed stones
    std::vector<std::array<uint32_t, 4>> indexTable;     // [N*N] line-shape codes
    std::vector<std::array<int16_t, 64>> mapSum;         // [N*N]
    std::vector<std::array<int16_t, 32>> mapConv;        // [(N+2)^2]; the border ring is not state
    std::array<int32_t, 64>              global;
    std::array<int32_t, 64>              group[3][3];
    std::array<std::array<int8_t, 64>, 9> groupOutput {};
};

/// Copy the state of one perspective of a mix9svq (VQ or dense) evaluator. False for other types.
bool dumpAccumulator(const Evaluation::Evaluator &evaluator, Color side, AccumulatorDump &out);
/// For each playable square, list the padded output indices in its precomputed plan.
std::vector<std::vector<uint16_t>> listTouchedOuterCells(int boardSize);
#endif

template <class Mapping>
class MixEvaluator
    : public mixnet::GroupedEvaluator<MixEvaluator<Mapping>, Weight<Mapping>, Accumulator>
{
    using Base = mixnet::GroupedEvaluator<MixEvaluator<Mapping>, Weight<Mapping>, Accumulator>;

public:
    MixEvaluator(int                          boardSize,
                 Rule                         rule,
                 Numa::NumaNodeId             numaNodeId,
                 const std::filesystem::path &blackWeightPath,
                 const std::filesystem::path &whiteWeightPath);
    ~MixEvaluator() override;

    ValueType evaluateValue(const Board &board, AccLevel level) override;
    void      evaluatePolicy(const Board &board, PolicyBuffer &policyBuffer, AccLevel level) override;

#ifdef RAPFI_TESTS
    friend bool dumpAccumulator(const Evaluation::Evaluator &, Color, AccumulatorDump &);
#endif
};

extern template class MixEvaluator<VQMapping>;
using Evaluator = MixEvaluator<VQMapping>;

std::unique_ptr<Evaluation::Evaluator> makeDenseEvaluator(int                          boardSize,
                                                          Rule                         rule,
                                                          Numa::NumaNodeId             numaId,
                                                          const std::filesystem::path &black,
                                                          const std::filesystem::path &white);

}  // namespace Evaluation::mix9svq
