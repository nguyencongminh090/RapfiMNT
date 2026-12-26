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
#include "pattern.h"

#include <immintrin.h>

namespace PatternConfig {

/// Convert sixteen rolling windows to the same indices as denseKey(). For a
/// half with v visible cells the bias (3^v - 1)/2 adds one to each ternary
/// digit. Thus wall, white, black, empty (00, 01, 10, 11) contribute 0,3,2,1.
/// Flip the high bit when the low bit is set, then dot both halves at once.
template <Rule R>
FORCE_INLINE __m512i denseKeys(__m512i keys)
{
    constexpr int L = HalfLineLen<R>;
    static_assert(power(3, L - 1) * DenseHalfCnt<R> <= INT16_MAX);
    // The low half runs far to near. Put the near-to-far high half
    // in the upper word so each word pair contributes to one index.
    const auto digits = _mm512_xor_si512(
        keys,
        _mm512_slli_epi32(_mm512_and_si512(keys, _mm512_set1_epi32(0x55555555)), 1));
    const auto halves =
        _mm512_mask_mov_epi16(digits, 0xaaaaaaaau, _mm512_slli_epi32(digits, 16 - 2 * L - 2));
    auto index = _mm512_setzero_si512();
    for (int j = 0; j < L; ++j) {
        const auto pair =
            _mm512_and_si512(_mm512_srli_epi32(halves, 2 * j), _mm512_set1_epi32(0x30003));
        const auto weight =
            _mm512_set1_epi32((power(3, j) << 16) | (power(3, L - 1 - j) * DenseHalfCnt<R>));
#ifdef USE_VNNI
        index = _mm512_dpwssd_epi32(index, pair, weight);
#else
        index = _mm512_add_epi32(index, _mm512_madd_epi16(pair, weight));
#endif
    }
    return index;
}

/// Look up one pattern byte per lane. A dword gather at the last three
/// indices would cross the table boundary. Read its last word and shift
/// instead. Even masked-out windows produce bounded indices (digits 0..3).
template <Rule R>
FORCE_INLINE __m512i lookupPatterns(__m512i keys)
{
    const auto index   = denseKeys<R>(keys);
    const auto address = _mm512_min_epu32(index, _mm512_set1_epi32(DenseKeyCnt<R> - 4));
    const auto words   = _mm512_i32gather_epi32(address, pattern2xTable<R>(), 1);
    const auto shift   = _mm512_slli_epi32(_mm512_sub_epi32(index, address), 3);
    return _mm512_and_si512(_mm512_srlv_epi32(words, shift), _mm512_set1_epi32(255));
}

/// Transpose four [white:black] bytes to two 16-bit PCODE indices.
/// Swap the middle nibbles of each word, then group like-coloured bytes.
/// As for Board::pcodePair, the table is invariant under direction reversal.
inline __m512i patternCodeIndices(__m512i rows)
{
    static_assert(PATTERN_NB == 16 && sizeof(Pattern2x) == 1);
    const auto mask  = _mm512_set1_epi32(0x00f000f0);
    const auto diff  = _mm512_and_si512(_mm512_xor_si512(rows, _mm512_srli_epi32(rows, 4)), mask);
    rows             = _mm512_xor_si512(rows, _mm512_xor_si512(diff, _mm512_slli_epi32(diff, 4)));
    const auto order = _mm_setr_epi8(0, 2, 1, 3, 4, 6, 5, 7, 8, 10, 9, 11, 12, 14, 13, 15);
    return _mm512_shuffle_epi8(rows, _mm512_broadcast_i32x4(order));
}

}  // namespace PatternConfig
