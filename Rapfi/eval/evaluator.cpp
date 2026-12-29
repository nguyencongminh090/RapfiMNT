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

#include "evaluator.h"

#include "../game/board.h"
#include "scoretables.h"
#include "simd/vec.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

namespace Evaluation {

ValueType::ValueType(float winLogits, float lossLogits, float drawLogits, bool applySoftmax)
    : winProb(winLogits)
    , lossProb(lossLogits)
    , drawProb(drawLogits)
{
    if (applySoftmax) {
        float maxValue = std::max(std::max(winLogits, lossLogits), drawLogits);
        winProb        = std::exp(winLogits - maxValue);
        lossProb       = std::exp(lossLogits - maxValue);
        drawProb       = std::exp(drawLogits - maxValue);
        float invSum   = 1.0f / (winProb + lossProb + drawProb);
        winProb *= invSum;
        lossProb *= invSum;
        drawProb *= invSum;
    }

    val = Evaluation::winRateToValue(winningRate());
}

ValueType ValueType::valueOfDrawWinRate(float drawWinRate, float newdrawProb)
{
    assert(0 <= drawWinRate && drawWinRate <= 1);
    assert(newdrawProb <= drawProb);

    float extraDrawRate = drawProb - newdrawProb;
    float drawWinProb   = extraDrawRate * drawWinRate;
    float drawLossProb  = extraDrawRate * (1.0f - drawWinRate);

    return ValueType(winProb + drawWinProb, lossProb + drawLossProb, newdrawProb, false);
}

PolicyBuffer::PolicyBuffer(int boardWidth, int boardHeight)
    : boardWidth(boardWidth)
    , bufferSize(boardWidth * boardHeight)
    , scoreBias(0)
{
    std::fill_n(computeFlag, bufferSize, false);
}

void PolicyBuffer::setComputeFlagForAllCell(const Board &board, bool enabled)
{
    FOR_EVERY_POSITION(&board, pos)
    {
        setComputeFlag(pos, enabled);
    }
}

void PolicyBuffer::setComputeFlagForAllEmptyCell(const Board &board, bool enabled)
{
    FOR_EVERY_EMPTY_POS(&board, pos)
    {
        setComputeFlag(pos, enabled);
    }
}

void PolicyBuffer::setComputeFlagForAllCandidateCell(const Board &board, bool enabled)
{
    FOR_EVERY_CAND_POS(&board, pos)
    {
        setComputeFlag(pos, enabled);
    }
}

#ifdef USE_AVX512

bool PolicyBuffer::setCandidateFlags(const Bitboard &candidates)
{
    static_assert(sizeof(bool) == 1 && MAX_BOARD_SIZE < 32);
    const auto columns = (1u << boardWidth) - 1;
    uint32_t   any     = 0;
    for (int y = 0, offset = 0; offset < bufferSize; ++y, offset += boardWidth) {
        const auto bits = candidates.row(y) & columns;
        any |= bits;
        _mm512_mask_storeu_epi8(computeFlag + offset, columns, _mm512_maskz_set1_epi8(bits, 1));
    }
    return any != 0;
}

/// 2^(i/32)
alignas(64) static constexpr double Exp2Table[32] = {
    0x1.0000000000000p+0, 0x1.059b0d3158574p+0, 0x1.0b5586cf9890fp+0, 0x1.11301d0125b51p+0,
    0x1.172b83c7d517bp+0, 0x1.1d4873168b9aap+0, 0x1.2387a6e756238p+0, 0x1.29e9df51fdee1p+0,
    0x1.306fe0a31b715p+0, 0x1.371a7373aa9cbp+0, 0x1.3dea64c123422p+0, 0x1.44e086061892dp+0,
    0x1.4bfdad5362a27p+0, 0x1.5342b569d4f82p+0, 0x1.5ab07dd485429p+0, 0x1.6247eb03a5585p+0,
    0x1.6a09e667f3bcdp+0, 0x1.71f75e8ec5f74p+0, 0x1.7a11473eb0187p+0, 0x1.82589994cce13p+0,
    0x1.8ace5422aa0dbp+0, 0x1.93737b0cdc5e5p+0, 0x1.9c49182a3f090p+0, 0x1.a5503b23e255dp+0,
    0x1.ae89f995ad3adp+0, 0x1.b7f76f2fb5e47p+0, 0x1.c199bdd85529cp+0, 0x1.cb720dcef9069p+0,
    0x1.d5818dcfba487p+0, 0x1.dfc97337b9b5fp+0, 0x1.ea4afa2a490dap+0, 0x1.f50765b6e4540p+0,
};

/// exp(x) of eight floats, for x <= 0. Same algorithm as glibc's expf() (split x * 32/ln2 into an
/// integer and a remainder, table lookup, cubic polynomial, all in double), which makes the result
/// bit-identical to std::exp(float) of that library.
static FORCE_INLINE __m256 expNonPositive(__m256 x)
{
    constexpr double N = 32;
    // Everything below exp(-104) already rounds to zero; the limit keeps the exponent in range.
    const __m512d xd = _mm512_max_pd(_mm512_cvtps_pd(x), _mm512_set1_pd(-104.0));
    const __m512d z  = _mm512_mul_pd(xd, _mm512_set1_pd(0x1.71547652b82fep+0 * N));
    const __m512d k  = _mm512_roundscale_pd(z, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    const __m512d r  = _mm512_sub_pd(z, k);
    const __m512i ki = _mm512_cvtpd_epi64(k);

    // scale = 2^(k/32) = Exp2Table[k mod 32] * 2^(k div 32)
    const __m512d low   = _mm512_permutex2var_pd(_mm512_load_pd(Exp2Table),
                                               ki,
                                               _mm512_load_pd(Exp2Table + 8));
    const __m512d high  = _mm512_permutex2var_pd(_mm512_load_pd(Exp2Table + 16),
                                                ki,
                                                _mm512_load_pd(Exp2Table + 24));
    const __m512d frac  = _mm512_mask_blend_pd(_mm512_test_epi64_mask(ki, _mm512_set1_epi64(16)),
                                              low,
                                              high);
    const __m512d scale = _mm512_castsi512_pd(
        _mm512_add_epi64(_mm512_castpd_si512(frac),
                         _mm512_slli_epi64(_mm512_srai_epi64(ki, 5), 52)));

    // exp(x) = 2^(k/32) * 2^(r/32) ~= scale * (C0*r^3 + C1*r^2 + C2*r + 1)
    const __m512d c0 = _mm512_set1_pd(0x1.c6af84b912394p-5 / N / N / N);
    const __m512d c1 = _mm512_set1_pd(0x1.ebfce50fac4f3p-3 / N / N);
    const __m512d c2 = _mm512_set1_pd(0x1.62e42ff0c52d6p-1 / N);
    const __m512d p  = _mm512_fmadd_pd(c0, r, c1);
    const __m512d q  = _mm512_fmadd_pd(c2, r, _mm512_set1_pd(1.0));
    const __m512d y  = _mm512_fmadd_pd(p, _mm512_mul_pd(r, r), q);
    return _mm512_cvtpd_ps(_mm512_mul_pd(y, scale));
}

void PolicyBuffer::applySoftmax(PolicyType temp)
{
    constexpr int Width = 16;
    __mmask16     computed[MAX_MOVES / Width + 1];

    // Find max computed policy
    __m512 maxPolicies = _mm512_set1_ps(std::numeric_limits<PolicyType>::lowest());
    for (int i = 0, block = 0; i < bufferSize; i += Width, ++block) {
        const __mmask16 inRange = __mmask16((1u << std::min(Width, bufferSize - i)) - 1);
        const __m128i   flags =
            _mm512_castsi512_si128(_mm512_maskz_loadu_epi8(inRange, computeFlag + i));
        const __mmask16 mask =
            _mm512_cmpneq_epi32_mask(_mm512_cvtepu8_epi32(flags), _mm512_setzero_si512());
        computed[block] = mask;
        maxPolicies     = _mm512_mask_max_ps(maxPolicies,
                                         mask,
                                         _mm512_maskz_loadu_ps(mask, policy + i),
                                         maxPolicies);
    }
    const __m512 maxPolicy = _mm512_set1_ps(_mm512_reduce_max_ps(maxPolicies));
    const __m512 invTemp   = _mm512_set1_ps(1.0f / temp);

    // Apply exponent function and list the results in cell order
    alignas(64) PolicyType values[MAX_MOVES + Width];
    int                    numComputed = 0;
    for (int i = 0, block = 0; i < bufferSize; i += Width, ++block) {
        const __mmask16 mask = computed[block];
        const __m512    x    = _mm512_mul_ps(
            _mm512_sub_ps(_mm512_maskz_loadu_ps(mask, policy + i), maxPolicy),
            invTemp);
        const __m512 y =
            _mm512_insertf32x8(_mm512_castps256_ps512(expNonPositive(_mm512_castps512_ps256(x))),
                               expNonPositive(_mm512_extractf32x8_ps(x, 1)),
                               1);
        _mm512_mask_storeu_ps(policy + i, mask, y);
        _mm512_storeu_ps(values + numComputed, _mm512_maskz_compress_ps(mask, y));
        numComputed += popcount(uint64_t(mask));
    }

    // Float addition is not associative: summing in cell order keeps the scalar result.
    PolicyType sumPolicy = 0;
    for (int i = 0; i < numComputed; ++i)
        sumPolicy += values[i];

    // Divide sum policy to normalize
    if (sumPolicy == 0)
        return;
    const __m512 invSumPolicy = _mm512_set1_ps(1 / sumPolicy);
    for (int i = 0, block = 0; i < bufferSize; i += Width, ++block) {
        const __mmask16 mask = computed[block];
        _mm512_mask_storeu_ps(
            policy + i,
            mask,
            _mm512_mul_ps(_mm512_maskz_loadu_ps(mask, policy + i), invSumPolicy));
    }
}

#else

void PolicyBuffer::applySoftmax(PolicyType temp)
{
    // Find max computed policy
    PolicyType maxPolicy = std::numeric_limits<PolicyType>::lowest();
    for (int i = 0; i < bufferSize; i++) {
        if (computeFlag[i] && policy[i] > maxPolicy)
            maxPolicy = policy[i];
    }

    // Apply exponent function and sum
    PolicyType sumPolicy = 0;
    PolicyType invTemp   = 1.0f / temp;
    for (int i = 0; i < bufferSize; i++) {
        if (computeFlag[i])
            sumPolicy += policy[i] = std::exp((policy[i] - maxPolicy) * invTemp);
    }

    // Divide sum policy to normalize
    if (sumPolicy == 0)
        return;
    PolicyType invSumPolicy = 1 / sumPolicy;
    for (int i = 0; i < bufferSize; i++)
        if (computeFlag[i])
            policy[i] *= invSumPolicy;
}

#endif

Evaluator::Evaluator(int boardSize, Rule rule) : boardSize(boardSize), rule(rule) {}

void Evaluator::syncWithBoard(const Board &board)
{
    initEmptyBoard();

    // Clone an empty board for replay moves.
    Board boardClone {board.size()};
    boardClone.newGame(rule);

    for (int i = 0; i < board.ply(); i++) {
        Pos pos = board.getHistoryMove(i);

        if (pos == Pos::PASS) {
            boardClone.move(rule, Pos::PASS);
            afterPass(boardClone);
        }
        else {
            beforeMove(boardClone, pos);
            boardClone.move(rule, pos);
            afterMove(boardClone, pos);
        }
    }
}

}  // namespace Evaluation
