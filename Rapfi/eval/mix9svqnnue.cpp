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

#include "mix9svqnnue.h"

#include "mixcommon.h"

#include "../core/compressor.h"
#include "../core/iohelper.h"
#include "../core/platform.h"
#include "../core/utils.h"
#include "../game/board.h"
#include "simdops.h"
#include "weightloader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <typeinfo>
#include <vector>

// Select the AVX2 input shift and its matching bias correction together.
// Windows already has a specialized signed projection.
#if defined(USE_AVX2) && !defined(USE_AVX512) && !defined(USE_VNNI) && !defined(_WIN32)
    #define MIX9SVQ_SHIFTED_DOWN
#endif

namespace Evaluation::mix9svq {

using namespace Evaluation;
using namespace Evaluation::mixnet;

constexpr int      FeatureDim      = 64;
constexpr int      PolicyDim       = 32;
constexpr int      ValueDim        = 64;
constexpr int      FeatDWConvDim   = 32;
constexpr int      PolicyPWConvDim = 16;
constexpr int      NumHeadBucket   = 1;

template <int OutSize, int InSize>
struct StarBlockWeight
{
    // Each tile owns all its input packets so the inner loop streams consecutive weights.
    // One tile fills four int32 registers.
    static constexpr int UpTile = IT == simd::AVX512 ? 64 : 32;

    FCWeight<OutSize * 2, InSize> value_corner_up1;
    FCWeight<OutSize * 2, InSize> value_corner_up2;
    FCWeight<OutSize, OutSize>    value_corner_down;
};

struct VQMapping
{
    using RowIndex = uint16_t;

    static constexpr uint32_t    ArchHashBase = 0x84a071fe;  // Mix9sVQNet, basicns
    static constexpr const char *Name         = "mix9svq nnue";

    int16_t  rows[2][65536][FeatureDim];
    RowIndex indices[2][ShapeNum];

    RowIndex rowIndex(int mapping, uint32_t shape) const { return indices[mapping][shape]; }

    void read(std::istream &in)
    {
        for (auto &codebook : rows)
            readPackedMapping(in, codebook);
        in.read(reinterpret_cast<char *>(indices), sizeof(indices));
    }
};

struct DenseMapping
{
    using RowIndex = uint32_t;

    static constexpr uint32_t    ArchHashBase = 0x0ceabe4a;  // Mix9sNet, basicns
    static constexpr const char *Name         = "mix9s nnue";

    int16_t rows[2][ShapeNum][FeatureDim];

    RowIndex rowIndex(int, uint32_t shape) const { return shape; }

    void read(std::istream &in)
    {
        for (auto &table : rows)
            readPackedMapping(in, table);
    }
};

struct alignas(64) Head
{
    // 2  Depthwise conv
    int16_t feature_dwconv_weight[9][FeatDWConvDim];
    int16_t feature_dwconv_bias[FeatDWConvDim];

    struct HeadBucket
    {
        // 3  Policy dynamic pointwise conv
        FCWeight<PolicyDim * 2, FeatureDim> policy_pwconv_layer_l1;
        FCWeight<PolicyPWConvDim * PolicyDim + PolicyPWConvDim, PolicyDim * 2>
            policy_pwconv_layer_l2;

        // 4  Value Group MLP (layer 1,2)
        StarBlockWeight<ValueDim, FeatureDim> value_corner;
        StarBlockWeight<ValueDim, FeatureDim> value_edge;
        StarBlockWeight<ValueDim, FeatureDim> value_center;
        StarBlockWeight<ValueDim, ValueDim>   value_quad;

        // 5  Value MLP (layer 1,2,3)
        FCWeight<ValueDim, FeatureDim + ValueDim * 4> value_l1;
        FCWeight<ValueDim, ValueDim>                  value_l2;
        FCWeight<4, ValueDim>                         value_l3;

        // 6  Policy output linear
        float policy_output_weight[16];
        float policy_output_bias;
        char  __padding_to_64bytes_1[44];
    } buckets[NumHeadBucket];
};

template <class Mapping>
struct Weight
{
    Mapping mapping;
    Head    head;
};

// Both serializers write the same tail, including the final 44 padding bytes.
static_assert(sizeof(Head) == 153408);

// Make sure we have proper alignment for SIMD operations
static_assert(offsetof(Head, feature_dwconv_weight) % 64 == 0);
static_assert(offsetof(Head, buckets) % 64 == 0);
static_assert(offsetof(Head::HeadBucket, value_corner) % 64 == 0);
static_assert(offsetof(Head::HeadBucket, value_l1) % 64 == 0);
static_assert(offsetof(Head::HeadBucket, policy_output_weight) % 16 == 0);
static_assert(sizeof(Head::HeadBucket) % 64 == 0);

struct alignas(64) ValueSumType
{
    static constexpr int NGroup = 3;

    std::array<int32_t, FeatureDim> global;
    std::array<int32_t, FeatureDim> group[NGroup][NGroup];
};

// Make sure we have proper alignment for SIMD operations
static_assert(offsetof(ValueSumType, global) % 64 == 0);
static_assert(offsetof(ValueSumType, group) % 64 == 0);

constexpr int MaxOuterCells = (MAX_BOARD_SIZE + 2) * (MAX_BOARD_SIZE + 2);

// Only the played square and board size determine these addresses. Sorting the outputs
// by value group lets the pool keep one group's running sums in registers.
struct MovePlan
{
    struct LineCell
    {
        uint16_t cell;   // unpadded index for the shape and feature sum
        uint16_t power;  // increment of the line code for a black stone
        uint16_t slot;   // top left of the 3x3 scatter on the padded board
        uint8_t  dir, group;
    };

    MovePlan(int size, int x, int y, const int8_t *groupIndex, const int8_t *groupEnd);

    LineCell line[40];
    int      count = 0;
    uint16_t outputs[145];
    uint8_t  end[9] {};  // exclusive output count through each group
};

class Accumulator
    : private MixAccumulatorState<Accumulator, ValueSumType, FeatureDim, FeatDWConvDim>
{
public:
    explicit Accumulator(int boardSize);

    /// Init accumulator state to empty board.
    template <class Mapping>
    void clear(const Weight<Mapping> &w);
    /// Incrementally update the network state for a stone of pieceColor placed at (x, y).
    template <class Mapping>
    void move(const Weight<Mapping> &w, Color pieceColor, int x, int y);
    using MixAccumulatorState::matchesRoot;
    using MixAccumulatorState::undo;

    /// Calculate value (win/loss/draw tuple) of current network state.
    std::tuple<float, float, float> evaluateValue(const Head &head);
    /// Calculate policy value of current network state.
    void evaluatePolicy(const Head &head, PolicyBuffer &policyBuffer);

#ifdef RAPFI_TESTS
    friend struct ValueStep;
    int                                       groupMisses = 0;
    void                                      dump(AccumulatorDump &out) const;
    friend std::vector<std::vector<uint16_t>> listTouchedOuterCells(int boardSize);
#endif

private:
    const MovePlan *plans;
    // A padded board of deltas. Every playable slot starts and ends a move at zero.
    // Border slots can accumulate arbitrary values and are never pooled.
    alignas(Alignment) std::array<int16_t, FeatDWConvDim> deltaConv[MaxOuterCells] {};

    // Each perspective owns its accumulator. All nine slots are populated together.
    const Head::HeadBucket *cachedGroupBucket = nullptr;
    alignas(Alignment) int8_t groupInput[ValueSumType::NGroup][ValueSumType::NGroup][FeatureDim];
    alignas(Alignment) int8_t groupOutput[ValueSumType::NGroup][ValueSumType::NGroup][ValueDim];

    int getBucketIndex() { return 0; }
};

#if defined(USE_VNNI) || defined(MIX9SVQ_SHIFTED_DOWN)
/// Cancel the input shift before the loader permutes the rows. Unsigned arithmetic
/// matches the SIMD accumulator even when a shifted bias crosses an int32 limit.
static void
foldInputShift(const int8_t *weight, int32_t *bias, int outSize, int inSize, uint32_t shift)
{
    for (int r = 0; r < outSize; r++) {
        uint32_t rowsum = 0;
        for (int c = 0; c < inSize; c++)
            rowsum += static_cast<uint32_t>(weight[r * inSize + c]);
        bias[r] = int32_t(uint32_t(bias[r]) - shift * rowsum);
    }
}
#endif

/// EVAL-01: fold the "+128 input-bias" correction into the value_corner_down bias.
///
/// The VNNI biased affine path (simd::linear<..., InputBiased128=true>) feeds
/// (s ^ 0x80) == s + 128 to a single vpdpbusd, computing
///   Sum_i (s_i + 128) * w[r][i] = Sum_i s_i * w[r][i]  +  128 * Sum_i w[r][i].
/// Subtracting 128 * rowsum(w) from bias[r] here cancels the extra term, so the
/// int32 accumulator is bit-identical to the unbiased signed-input path.
///
/// MUST be called on the ORIGINAL row-major weight, i.e. BEFORE
/// simd::preprocessLinear permutes it. Gated on the SAME USE_VNNI macro as the
/// kernel XOR path so a build never applies one without the other. No-op otherwise.
void foldValueCornerDownInputBias(const int8_t *weight, int32_t *bias, int outSize, int inSize)
{
#if defined(USE_VNNI)
    foldInputShift(weight, bias, outSize, inSize, 128);
#else
    (void)weight;
    (void)bias;
    (void)outSize;
    (void)inSize;
#endif
}

/// EVAL-02: deterministically reorder VQMapping codebook rows in descending
/// static hotness order (15x15 border-aware 0/1/2-stone + interior 3-stone line
/// shape prior) and remap indices[m][s] accordingly. Uses in-place cycle
/// permutation so load-time RSS does not spike by an 8 MiB row copy buffer.
/// 100% lossless bijection on all 2 * ShapeNum shapes across all board sizes.
void reorderVQCodebook(int16_t (*rows)[65536][FeatureDim], uint16_t (*indices)[ShapeNum])
{
    constexpr int      CodebookSize = 65536;
    constexpr int      PriorBS      = 15;
    constexpr int      Half         = LineShapeHalf;
    constexpr uint64_t Weight0Stone = 10000;
    constexpr uint64_t Weight1Stone = 200;
    constexpr uint64_t Weight2Stone = 5;
    constexpr uint64_t Weight3Stone = 1;

    // Count how often each border-distance pair (left, right) appears on a 15x15 board
    // for orthogonal (m = 0: dirs 0, 1) and diagonal (m = 1: dirs 2, 3) lines.
    uint32_t mult[2][Half + 1][Half + 1] {};
    for (int y = 0; y < PriorBS; ++y) {
        for (int x = 0; x < PriorBS; ++x) {
            int dx0 = std::min(x, Half);
            int dx1 = std::min(PriorBS - 1 - x, Half);
            int dy0 = std::min(y, Half);
            int dy1 = std::min(PriorBS - 1 - y, Half);
            mult[0][dx0][dx1]++;
            mult[0][dy0][dy1]++;
            mult[1][std::min(dx0, dy1)][std::min(dx1, dy0)]++;
            mult[1][std::min(dx0, dy0)][std::min(dx1, dy1)]++;
        }
    }

    std::vector<uint64_t> score(CodebookSize);
    std::vector<uint16_t> hot;
    hot.reserve(CodebookSize);
    std::vector<uint16_t> perm(CodebookSize);
    std::vector<uint16_t> invPerm(CodebookSize);
    std::vector<uint8_t>  visited(CodebookSize);
    std::vector<uint16_t> coldInLow;
    std::vector<uint16_t> hotInHigh;

    for (int m = 0; m < 2; ++m) {
        std::fill(score.begin(), score.end(), uint64_t(0));
        auto addScore = [&](uint32_t shape, uint64_t weight) {
            assert(shape < static_cast<uint32_t>(ShapeNum));
            score[indices[m][shape]] += weight;
        };

        for (int left = 0; left <= Half; ++left) {
            for (int right = 0; right <= Half; ++right) {
                const uint64_t w = mult[m][left][right];
                if (w == 0)
                    continue;

                const uint32_t base = getBorderEncoding(left, right);
                // Valid stone offsets dist in [-right, +left] -> dist + 5 in [5 - right, 5 + left].
                const int lo = Half - right;
                const int hi = Half + left;

                addScore(base, Weight0Stone * w);

                for (int p1 = lo; p1 <= hi; ++p1) {
                    const uint32_t pw1 = static_cast<uint32_t>(Power3[p1]);
                    for (uint32_t c1 = 1; c1 <= 2; ++c1) {
                        const uint32_t s1 = base + c1 * pw1;
                        addScore(s1, Weight1Stone * w);

                        for (int p2 = p1 + 1; p2 <= hi; ++p2) {
                            const uint32_t pw2 = static_cast<uint32_t>(Power3[p2]);
                            addScore(s1 + 1u * pw2, Weight2Stone * w);
                            addScore(s1 + 2u * pw2, Weight2Stone * w);
                        }
                    }
                }

                // 3-stone shapes on interior lines within [-3, +3] of center (positions [2, 8]).
                if (left == Half && right == Half) {
                    for (int p1 = Half - 3; p1 <= Half + 3; ++p1) {
                        const uint32_t pw1 = static_cast<uint32_t>(Power3[p1]);
                        for (uint32_t c1 = 1; c1 <= 2; ++c1) {
                            const uint32_t s1 = base + c1 * pw1;
                            for (int p2 = p1 + 1; p2 <= Half + 3; ++p2) {
                                const uint32_t pw2 = static_cast<uint32_t>(Power3[p2]);
                                for (uint32_t c2 = 1; c2 <= 2; ++c2) {
                                    const uint32_t s2 = s1 + c2 * pw2;
                                    for (int p3 = p2 + 1; p3 <= Half + 3; ++p3) {
                                        const uint32_t pw3 = static_cast<uint32_t>(Power3[p3]);
                                        addScore(s2 + 1u * pw3, Weight3Stone * w);
                                        addScore(s2 + 2u * pw3, Weight3Stone * w);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Collect and sort all hot rows (score > 0) descending; ties break by original index.
        hot.clear();
        for (int r = 0; r < CodebookSize; ++r) {
            if (score[r] > 0)
                hot.push_back(static_cast<uint16_t>(r));
        }
        std::sort(hot.begin(), hot.end(), [&](uint16_t a, uint16_t b) {
            return score[a] != score[b] ? score[a] > score[b] : a < b;
        });

        // Build bijection perm[newIdx] = oldIdx:
        // - [0, numHot) receives hot rows in sorted hotness order.
        // - Cold rows already in [numHot, 65536) remain fixed points (zero copy).
        // - Cold rows evicted from [0, numHot) fill the slots vacated by hot rows >= numHot.
        const int numHot = static_cast<int>(hot.size());
        coldInLow.clear();
        hotInHigh.clear();
        for (int r = 0; r < numHot; ++r) {
            perm[r] = hot[r];
            if (score[r] == 0)
                coldInLow.push_back(static_cast<uint16_t>(r));
        }
        for (int r = numHot; r < CodebookSize; ++r) {
            if (score[r] > 0)
                hotInHigh.push_back(static_cast<uint16_t>(r));
            else
                perm[r] = static_cast<uint16_t>(r);
        }
        assert(coldInLow.size() == hotInHigh.size());
        for (size_t i = 0; i < hotInHigh.size(); ++i)
            perm[hotInHigh[i]] = coldInLow[i];

        for (int newIdx = 0; newIdx < CodebookSize; ++newIdx)
            invPerm[perm[newIdx]] = static_cast<uint16_t>(newIdx);

        // Permute rows[m] in place via disjoint cycles (rows_after[dst] = rows_before[perm[dst]]).
        std::fill(visited.begin(), visited.end(), uint8_t(0));
        alignas(64) int16_t saved[FeatureDim];
        for (int start = 0; start < CodebookSize; ++start) {
            if (visited[start] || perm[start] == start) {
                visited[start] = 1;
                continue;
            }
            std::memcpy(saved, rows[m][start], sizeof(saved));
            int cur = start;
            for (;;) {
                visited[cur] = 1;
                int next     = perm[cur];
                if (next == start) {
                    std::memcpy(rows[m][cur], saved, sizeof(saved));
                    break;
                }
                std::memcpy(rows[m][cur], rows[m][next], sizeof(saved));
                cur = next;
            }
        }

        // Remap every shape index to the new codebook slot.
        uint16_t *idxRow = indices[m];
        for (int s = 0; s < ShapeNum; ++s)
            idxRow[s] = invPerm[idxRow[s]];
    }
}

/// EVAL-05: a policy cell to evaluate: its index in the policy buffer and its row in mapConv.
struct PolicyCell
{
    uint16_t inner;
    uint16_t outer;
};

/// List the cells whose compute flag is set, in board order. outerIndexTable maps the padded
/// (boardSize + 2)^2 board to mapConv rows. cells must hold MAX_MOVES + 16 entries, because the
/// AVX-512 path writes whole vectors.
int listPolicyCells(PolicyCell         *cells,
                    const PolicyBuffer &policyBuffer,
                    const uint16_t     *outerIndexTable,
                    int                 boardSize)
{
    const int outerBoardSize = boardSize + 2;
    int       count          = 0;
#ifdef USE_AVX512
    static_assert(sizeof(PolicyCell) == 4);
    alignas(64) uint8_t flags[MAX_MOVES + 16];
    for (int i = 0; i < boardSize * boardSize; ++i)
        flags[i] = policyBuffer.getComputeFlag(i);

    const __m512i lanes = _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    for (int y = 0; y < boardSize; ++y) {
        const int       innerRow = y * boardSize;
        const uint16_t *outerRow = outerIndexTable + (y + 1) * outerBoardSize + 1;
        for (int x = 0; x < boardSize; x += 16) {
            const auto      inRow = __mmask16((1u << std::min(16, boardSize - x)) - 1);
            const __m128i   flag  = _mm_loadu_si128(
                reinterpret_cast<const __m128i *>(flags + innerRow + x));
            const __mmask16 mask  = _mm512_mask_cmpneq_epi32_mask(inRow,
                                                                 _mm512_cvtepu8_epi32(flag),
                                                                 _mm512_setzero_si512());
            const __m512i   inner = _mm512_add_epi32(lanes, _mm512_set1_epi32(innerRow + x));
            const __m512i   outer = _mm512_cvtepu16_epi32(
                _mm512_castsi512_si256(_mm512_maskz_loadu_epi16(inRow, outerRow + x)));
            const __m512i   cell  = _mm512_or_si512(inner, _mm512_slli_epi32(outer, 16));
            _mm512_storeu_si512(cells + count, _mm512_maskz_compress_epi32(mask, cell));
            count += popcount(uint64_t(mask));
        }
    }
#else
    for (int y = 0, innerIdx = 0, outerIdx = outerBoardSize + 1; y < boardSize;
         y++, outerIdx += 2) {
        for (int x = 0; x < boardSize; x++, innerIdx++, outerIdx++) {
            cells[count] = {uint16_t(innerIdx), outerIndexTable[outerIdx]};
            count += policyBuffer.getComputeFlag(innerIdx);
        }
    }
#endif
    return count;
}

#ifdef USE_AVX512
/// acc[i32x16] += dot2(weight[i16x32], pair), with the int16 pair broadcast to every lane.
/// Clang rewrites the equivalent intrinsics into a register shuffle plus vpmaddwd and vpaddd and
/// spills the weights to make room, about twice the cycles, hence the explicit instruction.
static FORCE_INLINE void dot2BroadcastAccum(__m512i &acc, __m512i weight, const int32_t &pair)
{
    #if defined(__GNUC__) || defined(__clang__)
        #ifdef USE_VNNI
    __asm__("vpdpwssd %2%{1to16%}, %1, %0" : "+v"(acc) : "v"(weight), "m"(pair));
        #else
    __m512i in;
    __asm__("vpbroadcastd %1, %0" : "=v"(in) : "m"(pair));
    acc = _mm512_add_epi32(acc, _mm512_madd_epi16(in, weight));
        #endif
    #else
    acc = _mm512_add_epi32(acc, _mm512_madd_epi16(_mm512_set1_epi32(pair), weight));
    #endif
}
#endif

/// Apply the dynamic pointwise convolution, relu and output layer to each listed cell.
/// outputWeight only needs 16-byte alignment (a quirk of the weight layout).
void evaluatePolicyCells(float                                    *policy,
                         const PolicyCell                         *cells,
                         int                                       count,
                         const std::array<int16_t, FeatDWConvDim> *mapConv,
                         const int16_t                            *pwconvWeight,
                         const int32_t                            *pwconvBias,
                         const float                              *outputWeight,
                         float                                     outputBias)
{
    static_assert(PolicyDim <= FeatDWConvDim,
                  "Assume PolicyDim <= FeatDWConvDim in evaluatePolicyCells()!");
#ifdef USE_AVX512
    // The whole dynamic weight fits in 16 registers and stays there for all cells. Four cells at
    // a time hide the latency of the accumulation and share one horizontal sum.
    constexpr int Group    = 4;
    constexpr int NumPairs = PolicyDim / 2;
    static_assert(NumPairs == 16 && PolicyPWConvDim == 16 && FeatDWConvDim == 32);

    __m512i weights[NumPairs];
    for (int i = 0; i < NumPairs; ++i)
        weights[i] = I16LS::load(pwconvWeight + i * 32);
    const auto bias    = I32LS::load(pwconvBias);
    const auto outW    = _mm512_loadu_ps(outputWeight);
    const auto outBias = _mm_set1_ps(outputBias);

    for (int first = 0; first < count; first += Group) {
        const int size = std::min(Group, count - first);

        alignas(64) int32_t pairs[Group][NumPairs];
        __m512i             acc[Group];
        for (int g = 0; g < Group; ++g) {
            // A short last group repeats its first cell; the extra results are not stored.
            const auto &row = mapConv[cells[first + (g < size ? g : 0)].outer];
            I32LS::store(pairs[g], I16Op::max(I16LS::load(row.data()), I16Op::setzero()));
            acc[g] = bias;
        }
        // Unrolled so that each weight keeps its own register
#if defined(__clang__)
    #pragma clang loop unroll(full)
#elif defined(__GNUC__)
    #pragma GCC unroll 16
#endif
        for (int i = 0; i < NumPairs; ++i)
            for (int g = 0; g < Group; ++g)
                dot2BroadcastAccum(acc[g], weights[i], pairs[g][i]);

        __m512 out[Group];
        for (int g = 0; g < Group; ++g)
            out[g] = F32Op::fmadd(_mm512_cvtepi32_ps(I32Op::max(acc[g], I32Op::setzero())),
                                  outW,
                                  F32Op::setzero());
        alignas(16) float result[Group];
        _mm_store_ps(result, _mm_add_ps(F32Op::hsum4(out[0], out[1], out[2], out[3]), outBias));
        for (int g = 0; g < size; ++g)
            policy[cells[first + g].inner] = result[g];
    }
#else
    // We can only use alignment 16 here due to a bug in the weight layout:
    // policy_output_weight is only aligned to a 16-byte boundary.
    using F32LSAlign16 = simd::detail::VecLoadStore<float, 16, IT>;
    for (int c = 0; c < count; ++c) {
        // Compute dynamic point-wise policy conv
        alignas(Alignment) int32_t features[PolicyPWConvDim];
        simd::linear<PolicyPWConvDim, PolicyDim, false, true, true>(features,
                                                                    mapConv[cells[c].outer].data(),
                                                                    pwconvWeight,
                                                                    pwconvBias);

        // Apply relu, convert to float and accumulate all channels of pwconv feature
        typedef Batch<PolicyPWConvDim, float> PWConvB;
        auto                                  policyAccum = F32Op::setzero();
        for (int i = 0; i < PWConvB::NumBatch; i++) {
            auto featI32 = I32LS::load(features + i * PWConvB::RegWidth);
            featI32      = I32Op::max(featI32, I32Op::setzero());
            auto featF32 = Convert<int32_t, float>::convert1(featI32);
            auto outputW = F32LSAlign16::load(outputWeight + i * PWConvB::RegWidth);
            policyAccum  = F32Op::fmadd(featF32, outputW, policyAccum);
        }
        policy[cells[c].inner] = F32Op::reduceadd(policyAccum) + outputBias;
    }
#endif
}

}  // namespace Evaluation::mix9svq

namespace {

using namespace Evaluation::mix9svq;

template <class Mapping>
struct MixWeightLoader : WeightLoader<Weight<Mapping>>
{
    LargePagePtr<Weight<Mapping>> load(std::istream &in, Evaluation::EmptyLoadArgs) override
    {
        auto w = make_unique_large_page<Weight<Mapping>>();
        w->mapping.read(in);
        in.read(reinterpret_cast<char *>(&w->head), sizeof(w->head));

        if (in && in.peek() == std::ios::traits_type::eof()) {
            if constexpr (std::is_same_v<Mapping, VQMapping>)
                reorderVQCodebook(w->mapping.rows, w->mapping.indices);
            preprocess(w->head);
            return w;
        }
        else
            return nullptr;
    }

    void preprocess(Head &head)
    {
        for (int bucketIdx = 0; bucketIdx < NumHeadBucket; bucketIdx++) {
            auto &b = head.buckets[bucketIdx];
            simd::preprocessCreluInputCols<PolicyDim * 2, FeatureDim>(b.policy_pwconv_layer_l1.weight);
            simd::preprocessLinear<PolicyDim * 2, FeatureDim>(b.policy_pwconv_layer_l1.weight);
            simd::preprocessCreluInputCols<PolicyPWConvDim * PolicyDim + PolicyPWConvDim, PolicyDim * 2>(
                b.policy_pwconv_layer_l2.weight);
            simd::preprocessDynamicWeightLinear<PolicyPWConvDim,
                                                PolicyDim,
                                                int16_t,
                                                PolicyDim * 2,
                                                0>(b.policy_pwconv_layer_l2.weight,
                                                   b.policy_pwconv_layer_l2.bias);
            simd::preprocessDynamicPack32<PolicyPWConvDim * PolicyDim, PolicyDim * 2>(
                b.policy_pwconv_layer_l2.weight, b.policy_pwconv_layer_l2.bias);
            simd::preprocessLinear<PolicyPWConvDim * PolicyDim + PolicyPWConvDim, PolicyDim * 2>(
                b.policy_pwconv_layer_l2.weight);
            preprocess(b.value_corner);
            preprocess(b.value_edge);
            preprocess(b.value_center);
            preprocess(b.value_quad);
            simd::preprocessLinear<ValueDim, FeatureDim + ValueDim * 4>(b.value_l1.weight);
            simd::preprocessLinear<ValueDim, ValueDim>(b.value_l2.weight);
            simd::preprocessLinear<4, ValueDim>(b.value_l3.weight);
        }
    }

    template <int OutSize, int InSize>
    void preprocess(StarBlockWeight<OutSize, InSize> &b)
    {
        if constexpr (IT == simd::AVX2 || IT == simd::AVX512) {
            constexpr int Tile     = StarBlockWeight<OutSize, InSize>::UpTile;
            constexpr int RegWidth = Batch<Tile, int32_t>::RegWidth;
            static_assert(OutSize * 2 % Tile == 0 && Tile == 4 * RegWidth);
            auto prepare = [&](FCWeight<OutSize * 2, InSize> &up) {
                for (int row = 0; row < OutSize * 2; row += Tile) {
                    FCWeight<Tile, InSize> block;
                    for (int r = 0; r < Tile; ++r) {
                        // Signed packs operate within each 128-bit lane. Place the dwords of one
                        // lane of all four accumulators next to each other in the packed bytes.
                        const int lane   = r % RegWidth / 4;
                        const int source = row + lane * 16 + (r / RegWidth) * 4 + r % 4;
                        std::memcpy(block.weight + r * InSize, up.weight + source * InSize, InSize);
                        block.bias[r] = up.bias[source];
                    }
                    simd::preprocessLinear<Tile, InSize>(block.weight);
                    std::memcpy(up.weight + row * InSize, block.weight, sizeof(block.weight));
                    std::memcpy(up.bias + row, block.bias, sizeof(block.bias));
                }
            };
            prepare(b.value_corner_up1);
            prepare(b.value_corner_up2);
        }
        else {
            simd::preprocessLinear<OutSize * 2, InSize>(b.value_corner_up1.weight);
            simd::preprocessLinear<OutSize * 2, InSize>(b.value_corner_up2.weight);
        }
        // Fold the input shift into each row's bias before preprocessLinear permutes it.
#ifdef MIX9SVQ_SHIFTED_DOWN
        foldInputShift(b.value_corner_down.weight, b.value_corner_down.bias, OutSize, OutSize, 64);
#else
        foldValueCornerDownInputBias(b.value_corner_down.weight,
                                     b.value_corner_down.bias,
                                     OutSize,
                                     OutSize);
#endif
        simd::preprocessLinear<OutSize, OutSize>(b.value_corner_down.weight);
    }
};

template <class Mapping>
Evaluation::WeightRegistry<StandardHeaderLoader<MixWeightLoader<Mapping>>> WeightReg;

#ifdef MIX9SVQ_SHIFTED_DOWN
/// Visit each four-byte packet with an outlier once. Restore +128*w for x >= 64
/// and -128*w for x < -64. Sixteen packets contribute at most 16*2*128 per int16
/// lane. Scale by 128 only after widening the sum to int32.
template <int OutSize>
NO_INLINE void
correctShiftedDown(int32_t *output, const int8_t *input, const int8_t *weight, uint64_t mask)
{
    using B = Batch<OutSize, int32_t>;
    typename I16Op::R acc[B::NumBatch];
    for (int j = 0; j < B::NumBatch; ++j)
        acc[j] = I16Op::setzero();

    do {
        const int i = lsb(mask) & ~3;
        mask &= ~(uint64_t(0xF) << i);

        uint32_t word;
        std::memcpy(&word, input + i, sizeof(word));
        // Bits 7 and 6 of each byte are 01 for x >= 64 and 10 for x < -64
        auto plus  = I32Op::set1(int32_t((word >> 6) & ~(word >> 7) & 0x01010101u));
        auto minus = I32Op::set1(int32_t((word >> 7) & ~(word >> 6) & 0x01010101u));
        for (int j = 0; j < B::NumBatch; ++j) {
            auto weights = I8LS::load(weight + i * OutSize + j * B::RegWidth * 4);
            auto pairs =
                I16Op::sub(I8Op::dot2_u7i8(plus, weights), I8Op::dot2_u7i8(minus, weights));
            acc[j] = I16Op::add(acc[j], pairs);
        }
    } while (mask);

    for (int j = 0; j < B::NumBatch; ++j) {
        auto *out = output + j * B::RegWidth;
        I32LS::store(out, I32Op::add(I32LS::load(out), I16Op::dot2(acc[j], I16Op::set1(128))));
    }
}
#endif

template <int OutSize, int InSize>
inline void
starBlockImpl(int8_t                                  output[OutSize],
              const int8_t                            input[InSize],
              const StarBlockWeight<OutSize, InSize> &w)
{
    alignas(Alignment) int8_t dotsum[OutSize];
    if constexpr (IT == simd::AVX2 || IT == simd::AVX512) {
        constexpr int Tile = StarBlockWeight<OutSize, InSize>::UpTile;
        using B            = Batch<Tile, int32_t>;
        using Pack32       = simd::detail::VecPack<int32_t, int16_t, IT>;
        using Pack16       = simd::detail::VecPack<int16_t, int8_t, IT>;
        auto dotTile       = [&](int row, auto grouped) {
            typename I32Op::R a[B::NumBatch], b[B::NumBatch];
            for (int j = 0; j < B::NumBatch; ++j) {
                a[j] = I32LS::load(w.value_corner_up1.bias + row + j * B::RegWidth);
                b[j] = I32LS::load(w.value_corner_up2.bias + row + j * B::RegWidth);
            }
            if constexpr (decltype(grouped)::value) {
                // In each int16 lane the eight unsigned inputs sum to at most 256.
                // Even eight weights of -128 therefore fit without saturation.
                for (int i = 0; i < 16; i += 4) {
                    typename I32Op::R packets[4];
                    for (int k = 0; k < 4; ++k) {
                        int32_t word;
                        std::memcpy(&word, input + i + k * 16, sizeof(word));
                        packets[k] = I32Op::set1(word);
                    }
                    auto accumulate = [&](typename I32Op::R &acc, const int8_t *weights) {
                        auto pair = [&](int k) {
                            return I8Op::dot2_u7i8(packets[k], I8LS::load(weights + k * 16 * Tile));
                        };
                        auto words =
                            I16Op::add(I16Op::add(pair(0), pair(1)), I16Op::add(pair(2), pair(3)));
                        acc = I32Op::add(acc, I16Op::dot2(words, I16Op::set1(1)));
                    };
                    for (int j = 0; j < B::NumBatch; ++j) {
                        const int offset = row * InSize + i * Tile + j * B::RegWidth * 4;
                        accumulate(a[j], w.value_corner_up1.weight + offset);
                        accumulate(b[j], w.value_corner_up2.weight + offset);
                    }
                }
            }
            else {
                for (int i = 0; i < InSize; i += 4) {
                    int32_t word;
                    std::memcpy(&word, input + i, sizeof(word));
                    auto in = I32Op::set1(word);
                    for (int j = 0; j < B::NumBatch; ++j) {
                        const int offset = row * InSize + i * Tile + j * B::RegWidth * 4;
                        I8Op::dot4_u7i8_accum(a[j],
                                              in,
                                              I8LS::load(w.value_corner_up1.weight + offset));
                        I8Op::dot4_u7i8_accum(b[j],
                                              in,
                                              I8LS::load(w.value_corner_up2.weight + offset));
                    }
                }
            }
            auto quantize = [](const typename I32Op::R(&acc)[B::NumBatch]) {
                auto lo = I16Op::template srai<7>(Pack32::packs(acc[0], acc[1]));
                auto hi = I16Op::template srai<7>(Pack32::packs(acc[2], acc[3]));
                return Pack16::packs(lo, hi);
            };
            auto unsignedUp = I8Op::max(quantize(a), I8Op::setzero());
            return I16Op::template srai<7>(I8Op::dot2_u7i8(unsignedUp, quantize(b)));
        };
        auto project = [&](auto grouped) {
            for (int row = 0; row < OutSize * 2; row += 2 * Tile) {
                auto lo = dotTile(row, grouped);
                auto hi = dotTile(row + Tile, grouped);
                I8LS::store(dotsum + row / 2, Pack16::packs_permuted(lo, hi));
            }
        };
#if defined(USE_AVX2) && !defined(USE_AVX512) && !defined(USE_VNNI)
        static_assert(InSize == 64);
        auto pairSum = [&](int offset) {
            return I8Op::dot2_u7i8(I8LS::load(input + offset), I8Op::set1(1));
        };
        auto partial = I16Op::add(pairSum(0), pairSum(32));
        auto total   = simde_mm_add_epi16(simde_mm256_castsi256_si128(partial),
                                        simde_mm256_extracti128_si256(partial, 1));
        auto exceeds = simde_mm_cmpgt_epi16(total, simde_mm_set1_epi16(256));
        if (simde_mm_movemask_epi8(exceeds) == 0)
            project(std::true_type {});
        else
#endif
            project(std::false_type {});
    }
    else {
        alignas(Alignment) int32_t upi32[OutSize * 2];
        alignas(Alignment) int8_t  up1[OutSize * 2], up2[OutSize * 2];
        simd::linear<OutSize * 2, InSize>(upi32,
                                          input,
                                          w.value_corner_up1.weight,
                                          w.value_corner_up1.bias);
        simd::crelu<OutSize * 2, 128>(up1, upi32);

        simd::linear<OutSize * 2, InSize>(upi32,
                                          input,
                                          w.value_corner_up2.weight,
                                          w.value_corner_up2.bias);
        simd::crelu<OutSize * 2, 128, true>(up2, upi32);

        simd::dot2<OutSize, 128>(dotsum, up1, up2);
    }

    alignas(Alignment) int32_t outputi32[OutSize];
#if defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__)) && !defined(_M_ARM64EC) && defined(USE_AVX2) && !defined(USE_AVX512) && !defined(USE_VNNI)
    static_assert(OutSize == 64);
    const auto zero              = I8Op::setzero();
    auto       negativeMagnitude = [&](const int8_t *x) {
        auto negatives = I8Op::min(I8LS::load(x), zero);
        return simde_mm256_sad_epu8(I8Op::sub(zero, negatives), zero);
    };
    auto sums   = simde_mm256_add_epi64(negativeMagnitude(dotsum), negativeMagnitude(dotsum + 32));
    auto halves = simde_mm_add_epi64(simde_mm256_castsi256_si128(sums),
                                     simde_mm256_extracti128_si256(sums, 1));
    int  correction =
        simde_mm_cvtsi128_si32(simde_mm_add_epi64(halves, simde_mm_srli_si128(halves, 8)));

    // For x < 0, |x| * ~w + |x| equals x * w, including w == -128.
    // The correction is common to every output. Pair products fit in signed int16
    // even when the unsigned magnitude of an input is 128.
    using B = Batch<OutSize, int32_t>;
    typename I32Op::R acc[B::NumBatch];
    for (int j = 0; j < B::NumBatch; ++j)
        acc[j] = I32Op::add(I32LS::load(w.value_corner_down.bias + j * B::RegWidth),
                            I32Op::set1(correction));
    for (int i = 0; i < OutSize; i += 4) {
        int32_t word;
        std::memcpy(&word, dotsum + i, sizeof(word));
        auto in        = I32Op::set1(word);
        auto magnitude = simde_mm256_abs_epi8(in);
        auto sign      = simde_mm256_cmpgt_epi8(zero, in);
        for (int j = 0; j < B::NumBatch; ++j) {
            auto weights =
                I8LS::load(w.value_corner_down.weight + i * OutSize + j * B::RegWidth * 4);
            auto pairs = simde_mm256_maddubs_epi16(magnitude, simde_mm256_xor_si256(weights, sign));
            acc[j]     = I32Op::add(acc[j], I16Op::dot2(pairs, I16Op::set1(1)));
        }
    }
    for (int j = 0; j < B::NumBatch; ++j)
        I32LS::store(outputi32 + j * B::RegWidth, acc[j]);
#elif defined(MIX9SVQ_SHIFTED_DOWN)
    // Adapted from Momoku's AVX2 starBlockFused (ec76245), PERF-12.
    // The bias cancels the +64 shift. Masking to seven bits keeps each pair
    // product in int16. Only bytes outside [-64, 63] need a correction.
    static_assert(OutSize == 64);
    alignas(Alignment) int8_t shifted[OutSize];
    uint64_t                  outside = 0;
    for (int i = 0; i < OutSize; i += 32) {
        // The high bit of x + 64 is set exactly when x is outside [-64, 63]
        auto v = I8Op::add(I8LS::load(dotsum + i), I8Op::set1(64));
        outside |= uint64_t(uint32_t(simde_mm256_movemask_epi8(v))) << i;
        I8LS::store(shifted + i, simde_mm256_and_si256(v, I8Op::set1(127)));
    }
    simd::linear<OutSize, OutSize>(outputi32,
                                   shifted,
                                   w.value_corner_down.weight,
                                   w.value_corner_down.bias);
    if (UNLIKELY(outside))
        correctShiftedDown<OutSize>(outputi32, dotsum, w.value_corner_down.weight, outside);
#else
    // EVAL-01: InputBiased128=true -> single vpdpbusd on (dotsum ^ 0x80); the
    // -128*rowsum(w) correction was folded into value_corner_down.bias at load time
    // (foldValueCornerDownInputBias).
    simd::linearInputBiased128<OutSize, OutSize>(outputi32,
                                                 dotsum,
                                                 w.value_corner_down.weight,
                                                 w.value_corner_down.bias);
#endif
    simd::crelu<OutSize, 128>(output, outputi32);
}

}  // namespace

namespace Evaluation::mix9svq {

/// Bring the raw weights of a star block into the layout starBlock() reads.
void preprocessStarBlock(StarBlockWeight<ValueDim, FeatureDim> &weights)
{
    MixWeightLoader<VQMapping>().preprocess(weights);
}

/// One region of the value head: output = relu(down(relu(up1(input)) . up2(input))).
/// Every input byte must be in [0, 127].
void starBlock(int8_t                                       output[ValueDim],
               const int8_t                                 input[FeatureDim],
               const StarBlockWeight<ValueDim, FeatureDim> &weights)
{
    starBlockImpl<ValueDim, FeatureDim>(output, input, weights);
}

MovePlan::MovePlan(int size, int x, int y, const int8_t *groupIndex, const int8_t *groupEnd)
{
    const int stride = size + 2;
    bool      touched[MaxOuterCells] {};
    auto      mark = [&](int xi, int yi) {
        const int slot = yi * stride + xi;
        for (int dy = 0; dy < 3; ++dy)
            for (int dx = 0; dx < 3; ++dx)
                touched[slot + dy * stride + dx] = true;
        return uint16_t(slot);
    };

    // Clip the inputs before expanding their 3x3 footprints. Clipping only the
    // output of an infinite-board star includes spurious cells near the edges.
    mark(x, y);
    for (int dir = 0; dir < 4; ++dir)
        for (int dist = -LineShapeHalf; dist <= LineShapeHalf; ++dist) {
            const int xi = x + dist * DX[dir], yi = y + dist * DY[dir];
            if (!dist || xi < 0 || xi >= size || yi < 0 || yi >= size)
                continue;
            line[count++] = {uint16_t(yi * size + xi),
                             uint16_t(Power3[dist + LineShapeHalf]),
                             mark(xi, yi),
                             uint8_t(dir),
                             uint8_t(groupIndex[yi] * 3 + groupIndex[xi])};
        }

    // The nine disjoint rectangles cover the playable board, excluding the border.
    int numOutputs = 0;
    for (int gy = 0; gy < 3; ++gy)
        for (int gx = 0; gx < 3; ++gx) {
            const int y0 = gy ? groupEnd[gy - 1] : 1;
            const int x0 = gx ? groupEnd[gx - 1] : 1;
            for (int oy = y0; oy < groupEnd[gy]; ++oy)
                for (int ox = x0; ox < groupEnd[gx]; ++ox) {
                    const int cell = oy * stride + ox;
                    if (touched[cell]) {
                        assert(numOutputs < arraySize(outputs));
                        outputs[numOutputs++] = uint16_t(cell);
                    }
                }
            end[gy * 3 + gx] = uint8_t(numOutputs);
        }
}

Accumulator::Accumulator(int boardSize) : MixAccumulatorState(boardSize)
{
    // Geometry is immutable and shared between perspectives and workers of the same size.
    static std::once_flag        once[MAX_BOARD_SIZE + 1];
    static std::vector<MovePlan> tables[MAX_BOARD_SIZE + 1];
    auto                        &table = tables[boardSize];
    std::call_once(once[boardSize], [&] {
        table.reserve(boardSize * boardSize);
        for (int y = 0; y < boardSize; ++y)
            for (int x = 0; x < boardSize; ++x)
                table.emplace_back(boardSize, x, y, groupIndex, groupEnd);
    });
    plans = table.data();
}

template <class Mapping>
void Accumulator::clear(const Weight<Mapping> &w)
{
    if (currentVersion == -1) {
        initializeEmptyMaps(w.head, [&](int mapping, uint32_t shape) {
            return w.mapping.rows[mapping][w.mapping.rowIndex(mapping, shape)];
        });
    }
    currentVersion = 0;
}

template <class Mapping>
void Accumulator::move(const Weight<Mapping> &w, Color pieceColor, int x, int y)
{
    assert(pieceColor == BLACK || pieceColor == WHITE);

    using FeatB    = Batch<FeatureDim, int16_t>;
    using ConvB    = Batch<FeatDWConvDim, int16_t>;
    using RowIndex = typename Mapping::RowIndex;
    struct OnePointChange
    {
        uint16_t       oldMapIdx, newMapIdx;
        uint16_t       slot;
        uint8_t        group;
        const int16_t *oldFeat, *newFeat;
    } changeTable[40];
    const int dPower3 = pieceColor + 1;

    // One snapshot per stone, including intermediate plies of a multi-move flush.
    const int innerSize = boardSize * boardSize, outerSize = outerBoardSize * outerBoardSize;
    auto     *inner = versionInnerIndexTable + (currentVersion + 1) * innerSize;
    auto     *outer = versionOuterIndexTable + (currentVersion + 1) * outerSize;
    std::copy_n(inner - innerSize, innerSize, inner);
    std::copy_n(outer - outerSize, outerSize, outer);
    auto        next   = versionChangeNumTable[currentVersion];
    const int   center = y * boardSize + x;
    const auto &plan   = plans[center];
    assert(next.inner + 1 + plan.count <= MaxInnerChanges[boardSize]);
    assert(next.outer + plan.end[8] <= MaxOuterChanges[boardSize]);

    auto *const RESTRICT indexTablePtr = indexTable;
    auto *const RESTRICT mapSumPtr     = mapSum;
    auto *const RESTRICT mapConvPtr    = mapConv;
    auto *const RESTRICT deltaPtr      = deltaConv;

    // All four directions change at the center. Sum the four new rows directly.
    const int oldCenter = inner[center];
    const int newCenter = inner[center] = next.inner++;
    RowIndex  newCenterRow[4];
    multiPrefetch<sizeof(int16_t) * FeatureDim>(mapSumPtr[oldCenter].data());
    for (int dir = 0; dir < 4; ++dir) {
        const uint32_t shape = indexTablePtr[oldCenter][dir] + dPower3 * Power3[5];
        assert(shape < ShapeNum);
        indexTablePtr[newCenter][dir] = shape;
        newCenterRow[dir]             = w.mapping.rowIndex(dir / 2, shape);
        multiPrefetch<sizeof(int16_t) * FeatureDim>(w.mapping.rows[dir / 2][newCenterRow[dir]]);
    }

    // Resolve and prefetch both mapping rows while updating the shape codes.
    for (int i = 0; i < plan.count; ++i) {
        const auto    &point  = plan.line[i];
        const uint16_t oldRow = inner[point.cell];
        const uint16_t newRow = inner[point.cell] = next.inner++;

        const uint32_t oldShape = indexTablePtr[oldRow][point.dir];
        const uint32_t newShape = oldShape + dPower3 * point.power;
        assert(newShape < ShapeNum);
        indexTablePtr[newRow]            = indexTablePtr[oldRow];
        indexTablePtr[newRow][point.dir] = newShape;

        const uint8_t m       = point.dir / 2;
        const auto   *oldFeat = w.mapping.rows[m][w.mapping.rowIndex(m, oldShape)];
        const auto   *newFeat = w.mapping.rows[m][w.mapping.rowIndex(m, newShape)];
        multiPrefetch<sizeof(int16_t) * FeatureDim>(oldFeat);
        multiPrefetch<sizeof(int16_t) * FeatureDim>(newFeat);
        changeTable[i] = {oldRow, newRow, point.slot, point.group, oldFeat, newFeat};
    }

    // An off-center cell replaces one signed 10-bit row. Its ReLU delta is
    // at most 1023. At the center the new and old ReLUs are both in [0, 2044].
    // Each of the four lines intersects at most ceil(N/3) cells of a value group.
    constexpr int MaxGroupSide = (MAX_BOARD_SIZE + 2) / 3;
    static_assert(4 * MaxGroupSide * 1023 <= INT16_MAX);               // group without the center
    static_assert(4 * (MaxGroupSide - 1) * 1023 + 2044 <= INT16_MAX);  // with the center
    I16Op::R direct[9][FeatB::NumBatch - ConvB::NumBatch] {};

    // EVAL-02: on AVX-512 (32 ZMM registers, ConvB::NumBatch == 1), keep all 9
    // feature_dwconv_weight[0..8] vectors resident in registers across all cells
    // instead of reloading them from memory 9x per cell (~369 reloads per move).
    constexpr bool HoistConvWeights = (IT == simd::AVX512 && ConvB::NumBatch == 1);
    I16Op::R       convWeights[HoistConvWeights ? 9 : 1];
    if constexpr (HoistConvWeights) {
        for (int k = 0; k < 9; ++k)
            convWeights[k] = I16LS::load(w.head.feature_dwconv_weight[k]);
    }

    auto accumulatePoint = [&](int slot, int group, auto &oldFeats, auto &newFeats) {
        for (int b = 0; b < ConvB::NumBatch; b++) {
            oldFeats[b] = I16Op::slli<2>(oldFeats[b]);  // mul 4
            newFeats[b] = I16Op::slli<2>(newFeats[b]);  // mul 4
        }
        // The full 3x3 scatter fits even at a corner. Each product must be
        // rounded separately before subtraction.
        auto *box = deltaPtr + slot;
        for (int dy = 0; dy <= 2; dy++) {
            for (int dx = 0; dx <= 2; dx++) {
                const int kernelIdx = 8 - dy * 3 - dx;
                auto     *convBase  = box[dy * outerBoardSize + dx].data();
                if constexpr (HoistConvWeights) {
                    auto convW      = convWeights[kernelIdx];
                    auto deltaConvF = I16Op::sub(I16Op::mulhi(convW, newFeats[0]),
                                                 I16Op::mulhi(convW, oldFeats[0]));
                    I16LS::store(convBase, I16Op::add(I16LS::load(convBase), deltaConvF));
                }
                else {
                    auto *convWeightBase = w.head.feature_dwconv_weight[kernelIdx];
                    for (int b = 0; b < ConvB::NumBatch; b++) {
                        auto convW      = I16LS::load(convWeightBase + b * ConvB::RegWidth);
                        auto deltaConvF = I16Op::sub(I16Op::mulhi(convW, newFeats[b]),
                                                     I16Op::mulhi(convW, oldFeats[b]));
                        auto convPtr    = convBase + b * ConvB::RegWidth;
                        I16LS::store(convPtr, I16Op::add(I16LS::load(convPtr), deltaConvF));
                    }
                }
            }
        }

        for (int b = ConvB::NumBatch; b < FeatB::NumBatch; ++b) {
            auto &acc = direct[group][b - ConvB::NumBatch];
            acc       = I16Op::add(acc, I16Op::sub(newFeats[b], oldFeats[b]));
        }
    };

    // Visit the center once, then each off-center row.
    for (int i = -1; i < plan.count; ++i) {
        I16Op::R oldFeats[FeatB::NumBatch], newFeats[FeatB::NumBatch];
        int      slot = y * outerBoardSize + x, group = groupIndex[y] * 3 + groupIndex[x];
        if (i < 0) {
            for (int b = 0; b < FeatB::NumBatch; ++b) {
                const int offset = b * FeatB::RegWidth;
                auto      oldSum = I16LS::load(mapSumPtr[oldCenter].data() + offset);
                auto      newSum = I16Op::setzero();
                for (int dir = 0; dir < 4; ++dir) {
                    const auto *row = w.mapping.rows[dir / 2][newCenterRow[dir]];
                    newSum          = I16Op::add(newSum, I16LS::load(row + offset));
                }
                I16LS::store(mapSumPtr[newCenter].data() + offset, newSum);
                oldFeats[b] = I16Op::max(oldSum, I16Op::setzero());
                newFeats[b] = I16Op::max(newSum, I16Op::setzero());
            }
        }
        else {
            const OnePointChange &c = changeTable[i];
            // Update mapSum
            for (int b = 0; b < FeatB::NumBatch; b++) {
                auto oldMapFeat = I16LS::load(c.oldFeat + b * FeatB::RegWidth);
                auto newMapFeat = I16LS::load(c.newFeat + b * FeatB::RegWidth);
                oldFeats[b]     = I16LS::load(mapSumPtr[c.oldMapIdx].data() + b * FeatB::RegWidth);
                newFeats[b]     = I16Op::sub(oldFeats[b], oldMapFeat);
                newFeats[b]     = I16Op::add(newFeats[b], newMapFeat);
                I16LS::store(mapSumPtr[c.newMapIdx].data() + b * FeatB::RegWidth, newFeats[b]);
                oldFeats[b] = I16Op::max(oldFeats[b], I16Op::setzero());
                newFeats[b] = I16Op::max(newFeats[b], I16Op::setzero());
            }

            slot  = c.slot;
            group = c.group;
        }
        accumulatePoint(slot, group, oldFeats, newFeats);
    }

    // Finish each changed output once. Addition wraps in int16 before ReLU, then
    // widen the difference before summing so an entire group cannot overflow.
    const int firstRow = next.outer;
    next.outer += plan.end[8];
    const auto &parent = valueSumTable[currentVersion];
    auto       &sum    = valueSumTable[currentVersion + 1];
    int         start  = 0;
    for (int g = 0; g < 9; ++g) {
        const int   end      = plan.end[g];
        const auto &oldGroup = parent.group[g / 3][g % 3];
        auto       &newGroup = sum.group[g / 3][g % 3];
        I32Op::R    acc[ConvSumBatches];
        for (int b = 0; b < ConvSumBatches; ++b)
            acc[b] = I32LS::load(oldGroup.data() + b * ValueBatch::RegWidth);
        for (int i = start; i < end; ++i) {
            const int o      = plan.outputs[i];
            const int oldRow = outer[o];
            const int newRow = firstRow + i;
            outer[o]         = uint16_t(newRow);
            for (int b = 0; b < ConvB::NumBatch; ++b) {
                const int offset = b * ConvB::RegWidth;
                auto      oldF   = I16LS::load(mapConvPtr[oldRow].data() + offset);
                auto      newF   = I16Op::add(oldF, I16LS::load(deltaPtr[o].data() + offset));
                I16LS::store(deltaPtr[o].data() + offset, I16Op::setzero());
                I16LS::store(mapConvPtr[newRow].data() + offset, newF);
                auto diff      = I16Op::sub(I16Op::max(newF, I16Op::setzero()),
                                       I16Op::max(oldF, I16Op::setzero()));
                auto [lo, hi]  = Convert<int16_t, int32_t>::convert(diff);
                acc[2 * b]     = I32Op::add(acc[2 * b], lo);
                acc[2 * b + 1] = I32Op::add(acc[2 * b + 1], hi);
            }
        }
        for (int b = 0; b < ConvSumBatches; ++b)
            I32LS::store(newGroup.data() + b * ValueBatch::RegWidth, acc[b]);
        for (int b = ConvB::NumBatch; b < FeatB::NumBatch; ++b) {
            auto [lo, hi]    = Convert<int16_t, int32_t>::convert(direct[g][b - ConvB::NumBatch]);
            const int offset = 2 * b * ValueBatch::RegWidth;
            I32LS::store(newGroup.data() + offset,
                         I32Op::add(I32LS::load(oldGroup.data() + offset), lo));
            I32LS::store(
                newGroup.data() + offset + ValueBatch::RegWidth,
                I32Op::add(I32LS::load(oldGroup.data() + offset + ValueBatch::RegWidth), hi));
        }
        start = end;
    }
    sumGroups(sum);
    versionChangeNumTable[++currentVersion] = next;
}

#ifdef RAPFI_TESTS
void ValueStep::run(std::vector<ValueStep>        &steps,
                    const StarBlockWeight<64, 64> &first,
                    const StarBlockWeight<64, 64> &other)
{
    // The EVAL-06 fixture uses a simple, nonconstant projection so the
    // independent scalar reference can check the complete head.
    auto heads = std::make_unique<Head[]>(2);
    for (int h = 0; h < 2; ++h) {
        auto &b        = heads[h].buckets[0];
        b.value_corner = b.value_edge = b.value_center = b.value_quad = h ? other : first;
        for (int i = 0; i < ValueDim; ++i) {
            for (int j = 0; j < 4; ++j)
                b.value_l1.weight[i * (FeatureDim + 4 * ValueDim) + FeatureDim + 4 * i + j] = 32;
            b.value_l2.weight[i * ValueDim + i] = 127;
            for (int r = 0; r < 3; ++r)
                b.value_l3.weight[r * ValueDim + i] = (i + 1) * (r + 1) % 31 - 15;
        }
        MixWeightLoader<VQMapping>().preprocess(heads[h]);
    }

    Accumulator acc(15);
    acc.currentVersion = 0;
    auto &sum          = acc.valueSumTable[0];
    sum.global.fill(0);
    for (auto &step : steps) {
        for (int g = 0; g < 9; ++g)
            sum.group[g / 3][g % 3] = step.sums[g];
        acc.groupMisses        = 0;
        auto [win, loss, draw] = acc.evaluateValue(heads[step.second]);
        step.scores            = {win, loss, draw};
        step.misses            = acc.groupMisses;
        std::memcpy(step.inputs, acc.groupInput, sizeof(acc.groupInput));
        std::memcpy(step.outputs, acc.groupOutput, sizeof(acc.groupOutput));
    }
}

void Accumulator::dump(AccumulatorDump &out) const
{
    out.boardSize            = boardSize;
    out.version              = currentVersion;
    const int       numCells = boardSize * boardSize;
    const int       numOuter = outerBoardSize * outerBoardSize;
    const uint16_t *inner    = versionInnerIndexTable + currentVersion * numCells;
    const uint16_t *outer    = versionOuterIndexTable + currentVersion * numOuter;
    out.indexTable.resize(numCells);
    out.mapSum.resize(numCells);
    out.mapConv.resize(numOuter);
    for (int i = 0; i < numCells; ++i) {
        out.indexTable[i] = indexTable[inner[i]];
        out.mapSum[i]     = mapSum[inner[i]];
    }
    for (int i = 0; i < numOuter; ++i)
        out.mapConv[i] = mapConv[outer[i]];
    const auto &sum = valueSumTable[currentVersion];
    out.global      = sum.global;
    if (cachedGroupBucket)
        std::memcpy(out.groupOutput.data(), groupOutput, sizeof(groupOutput));
    for (int i = 0; i < ValueSumType::NGroup; ++i)
        for (int j = 0; j < ValueSumType::NGroup; ++j)
            out.group[i][j] = sum.group[i][j];
}

std::vector<std::vector<uint16_t>> listTouchedOuterCells(int boardSize)
{
    Accumulator acc(boardSize);
    std::vector<std::vector<uint16_t>> result;
    for (int i = 0; i < boardSize * boardSize; ++i) {
        const MovePlan &plan = acc.plans[i];
        result.emplace_back(plan.outputs, plan.outputs + plan.end[8]);
    }
    return result;
}
#endif

std::tuple<float, float, float> Accumulator::evaluateValue(const Head &head)
{
    const auto &valueSum = valueSumTable[currentVersion];
    const auto &bucket   = head.buckets[getBucketIndex()];

    // convert value sum from int32 to int8
    // global feature sum
    alignas(Alignment) int8_t layer0[FeatureDim + ValueDim * 4];
    simd::crelu<FeatureDim, 256, true>(layer0, valueSum.global.data());

    const bool sameBucket = cachedGroupBucket == &bucket;
    auto evaluateGroup = [&](int y, int x, const StarBlockWeight<ValueDim, FeatureDim> &weights) {
        alignas(Alignment) int8_t input[FeatureDim];
        simd::crelu<FeatureDim, 32, true>(input, valueSum.group[y][x].data());
        auto &previous = groupInput[y][x];
        if (sameBucket && std::memcmp(input, previous, sizeof(input)) == 0)
            return;

        std::memcpy(previous, input, sizeof(input));
        starBlock(groupOutput[y][x], input, weights);
#ifdef RAPFI_TESTS
        groupMisses |= 1 << (3 * y + x);
#endif
    };
    evaluateGroup(0, 0, bucket.value_corner);
    evaluateGroup(0, 2, bucket.value_corner);
    evaluateGroup(2, 0, bucket.value_corner);
    evaluateGroup(2, 2, bucket.value_corner);
    evaluateGroup(0, 1, bucket.value_edge);
    evaluateGroup(1, 0, bucket.value_edge);
    evaluateGroup(1, 2, bucket.value_edge);
    evaluateGroup(2, 1, bucket.value_edge);
    evaluateGroup(1, 1, bucket.value_center);
    cachedGroupBucket = &bucket;

    // average pooling
    alignas(Alignment) int8_t group2[2][2][ValueDim];
    using I8B = Batch<ValueDim, int8_t>;
    for (int b = 0; b < I8B::NumBatch; b++) {
        auto v00 = I8LS::load(groupOutput[0][0] + b * I8B::RegWidth);
        auto v01 = I8LS::load(groupOutput[0][1] + b * I8B::RegWidth);
        auto v02 = I8LS::load(groupOutput[0][2] + b * I8B::RegWidth);
        auto v10 = I8LS::load(groupOutput[1][0] + b * I8B::RegWidth);
        auto v11 = I8LS::load(groupOutput[1][1] + b * I8B::RegWidth);
        auto v12 = I8LS::load(groupOutput[1][2] + b * I8B::RegWidth);
        auto v20 = I8LS::load(groupOutput[2][0] + b * I8B::RegWidth);
        auto v21 = I8LS::load(groupOutput[2][1] + b * I8B::RegWidth);
        auto v22 = I8LS::load(groupOutput[2][2] + b * I8B::RegWidth);

        auto q00 = I8Op::avg(I8Op::avg(v00, v01), I8Op::avg(v10, v11));
        auto q01 = I8Op::avg(I8Op::avg(v01, v02), I8Op::avg(v11, v12));
        auto q10 = I8Op::avg(I8Op::avg(v10, v11), I8Op::avg(v20, v21));
        auto q11 = I8Op::avg(I8Op::avg(v11, v12), I8Op::avg(v21, v22));

        I8LS::store(group2[0][0] + b * I8B::RegWidth, q00);
        I8LS::store(group2[0][1] + b * I8B::RegWidth, q01);
        I8LS::store(group2[1][0] + b * I8B::RegWidth, q10);
        I8LS::store(group2[1][1] + b * I8B::RegWidth, q11);
    }

    // quadrant linear layer
    starBlock(layer0 + FeatureDim + 0 * ValueDim, group2[0][0], bucket.value_quad);
    starBlock(layer0 + FeatureDim + 1 * ValueDim, group2[0][1], bucket.value_quad);
    starBlock(layer0 + FeatureDim + 2 * ValueDim, group2[1][0], bucket.value_quad);
    starBlock(layer0 + FeatureDim + 3 * ValueDim, group2[1][1], bucket.value_quad);

    // linear 1
    alignas(Alignment) int32_t layer1i32[ValueDim];
    alignas(Alignment) int8_t  layer1[ValueDim];
    simd::linear<ValueDim, FeatureDim + ValueDim * 4>(layer1i32,
                                                      layer0,
                                                      bucket.value_l1.weight,
                                                      bucket.value_l1.bias);
    simd::crelu<ValueDim, 128>(layer1, layer1i32);

    // linear 2
    alignas(Alignment) int32_t layer2i32[ValueDim];
    alignas(Alignment) int8_t  layer2[ValueDim];
    simd::linear<ValueDim, ValueDim>(layer2i32,
                                     layer1,
                                     bucket.value_l2.weight,
                                     bucket.value_l2.bias);
    simd::crelu<ValueDim, 128>(layer2, layer2i32);

    // linear 3 final
    alignas(Alignment) int32_t layer3i32[4];
    simd::linear<4, ValueDim>(layer3i32, layer2, bucket.value_l3.weight, bucket.value_l3.bias);

    const float scale = 1.0f / (128 * 128);
    return {layer3i32[0] * scale, layer3i32[1] * scale, layer3i32[2] * scale};
}

void Accumulator::evaluatePolicy(const Head &head, PolicyBuffer &policyBuffer)
{
    const auto &valueSum = valueSumTable[currentVersion];
    const auto &bucket   = head.buckets[getBucketIndex()];

    // List the cells to compute together with their mapConv row in the current version
    PolicyCell cells[MAX_MOVES + 16];
    const int  count = listPolicyCells(
        cells,
        policyBuffer,
        versionOuterIndexTable + currentVersion * outerBoardSize * outerBoardSize,
        boardSize);
    if (count == 0)
        return;

    alignas(Alignment) int8_t layer0[FeatureDim];
    simd::crelu<FeatureDim, 256, true, Alignment, IT, true>(layer0, valueSum.global.data());

    // policy pwconv weight layer
    alignas(Alignment) int32_t layer1i32[PolicyDim * 2];
    alignas(Alignment) int8_t  layer1[PolicyDim * 2];
    simd::linear<PolicyDim * 2, FeatureDim>(layer1i32,
                                            layer0,
                                            bucket.policy_pwconv_layer_l1.weight,
                                            bucket.policy_pwconv_layer_l1.bias);
    simd::crelu<PolicyDim * 2, 128, false, Alignment, IT, true>(layer1, layer1i32);

    alignas(Alignment) int32_t layer2i32[PolicyPWConvDim * PolicyDim + PolicyPWConvDim];
    alignas(Alignment) int16_t pwconvWeighti16[PolicyPWConvDim * PolicyDim];
    alignas(Alignment) int32_t pwconvBiasi32[PolicyPWConvDim];
    simd::linear<PolicyPWConvDim * PolicyDim + PolicyPWConvDim, PolicyDim * 2>(
        layer2i32,
        layer1,
        bucket.policy_pwconv_layer_l2.weight,
        bucket.policy_pwconv_layer_l2.bias);
    simd::crelu<PolicyPWConvDim * PolicyDim, 1, true, Alignment, IT, true>(pwconvWeighti16, layer2i32);
    // To get pwconv bias, we need to scale the output of layer2 by 128
    {
        typedef Batch<PolicyPWConvDim, int32_t> B;
        for (int i = 0; i < B::NumBatch; i++) {
            auto data = I32LS::load(layer2i32 + PolicyPWConvDim * PolicyDim + i * B::RegWidth);
            data      = I32Op::slli<7>(data);  // scale by 128
            I32LS::store(pwconvBiasi32 + i * B::RegWidth, data);
        }
    }

    evaluatePolicyCells(&policyBuffer(0),
                        cells,
                        count,
                        mapConv,
                        pwconvWeighti16,
                        pwconvBiasi32,
                        bucket.policy_output_weight,
                        bucket.policy_output_bias);
}

template <class Mapping>
MixEvaluator<Mapping>::MixEvaluator(int                          boardSize,
                                    Rule                         rule,
                                    Numa::NumaNodeId             numaNodeId,
                                    const std::filesystem::path &blackWeightPath,
                                    const std::filesystem::path &whiteWeightPath)
    : Base(boardSize, rule, [](Weight<Mapping> *w) { WeightReg<Mapping>.unloadWeight(w); })
{
    constexpr uint32_t ArchHash = Mapping::ArchHashBase
                                  ^ (((FeatDWConvDim / 8) << 20) | ((ValueDim / 8) << 14)
                                     | ((PolicyDim / 8) << 8) | (FeatureDim / 8));
    using Loader = CompressedWrapper<StandardHeaderLoader<MixWeightLoader<Mapping>>>;
    loadWeightPair<Loader>(WeightReg<Mapping>,
                           this->weight,
                           Mapping::Name,
                           ArchHash,
                           boardSize,
                           rule,
                           numaNodeId,
                           blackWeightPath,
                           whiteWeightPath);

    this->initializeAccumulators();
}

template <class Mapping>
MixEvaluator<Mapping>::~MixEvaluator() = default;

template <class Mapping>
ValueType MixEvaluator<Mapping>::evaluateValue(const Board &board, AccLevel level)
{
    Color self = board.sideToMove();

    // Every move finishes its own pool. No pair or sibling has a deferred sum.
    applyMoveCache(self, this->moveCache[self], *this->accumulator[self], *this->weight[self]);
    auto [win, loss, draw] = this->accumulator[self]->evaluateValue(this->weight[self]->head);

    return ValueType(win, loss, draw, true);
}

template <class Mapping>
void MixEvaluator<Mapping>::evaluatePolicy(const Board &board, PolicyBuffer &policyBuffer,
                                          AccLevel level)
{
    Color self = board.sideToMove();

    applyMoveCache(self, this->moveCache[self], *this->accumulator[self], *this->weight[self]);
    this->accumulator[self]->evaluatePolicy(this->weight[self]->head, policyBuffer);
}

template class MixEvaluator<VQMapping>;

#ifdef RAPFI_TESTS
bool dumpAccumulator(const Evaluation::Evaluator &evaluator, Color side, AccumulatorDump &out)
{
    if (auto *vq = dynamic_cast<const MixEvaluator<VQMapping> *>(&evaluator)) {
        vq->accumulator[side]->dump(out);
        return true;
    }
    if (auto *dense = dynamic_cast<const MixEvaluator<DenseMapping> *>(&evaluator)) {
        dense->accumulator[side]->dump(out);
        return true;
    }
    return false;
}
#endif

std::unique_ptr<Evaluation::Evaluator> makeDenseEvaluator(int                          boardSize,
                                                          Rule                         rule,
                                                          Numa::NumaNodeId             numaId,
                                                          const std::filesystem::path &black,
                                                          const std::filesystem::path &white)
{
    return std::make_unique<MixEvaluator<DenseMapping>>(boardSize, rule, numaId, black, white);
}

}  // namespace Evaluation::mix9svq
