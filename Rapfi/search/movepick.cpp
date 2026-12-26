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

#include "movepick.h"

#include "movesort.h"

#include "../eval/classicalpolicy.h"
#include "../eval/evaluator.h"
#include "../eval/scoretables.h"
#include "../game/board.h"
#include "../game/movegen.h"
#include "searchthread.h"

#include <algorithm>
#include <array>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifdef USE_AVX512
    #include <immintrin.h>
#endif

namespace {

/// Move picking stages.
/// Usual procedure: X_TT -> X_PASS (VCN defender only) -> X_MOVES -> ALLMOVES.
/// DEFENDFIVE has no pass stage: a five must always be blocked.
enum Stages {
    MAIN_TT,
    MAIN_PASS,
    MAIN_MOVES,
    DEFENDFIVE_TT,
    DEFENDFIVE_MOVES,
    DEFENDFOUR_TT,
    DEFENDFOUR_PASS,
    DEFENDFOUR_MOVES,
    DEFENDB4F3_TT,
    DEFENDB4F3_PASS,
    DEFENDB4F3_MOVES,
    QVCF_TT,
    QVCF_MOVES,
    MAIN_PICK2,
    MAIN_REMAINDER,
    MAIN_REMAINDER_2,
    ALLMOVES,
};

/// Append VCF moves using the rule-correct variant of the generator.
ScoredMove *generateVCFMoves(Rule rule, const Board &board, ScoredMove *moveList)
{
    return (rule == RENJU ? generate<VCF | RULE_RENJU> : generate<VCF>)(board, moveList);
}

/// Append defence moves against an opponent B4F3 threat using the rule-correct
/// variant of the generator.
ScoredMove *generateDefendB4F3Moves(Rule rule, const Board &board, ScoredMove *moveList)
{
    switch (rule) {
    default:
    case FREESTYLE: return generate<DEFEND_B4F3 | RULE_FREESTYLE>(board, moveList);
    case STANDARD: return generate<DEFEND_B4F3 | RULE_STANDARD>(board, moveList);
    case RENJU: return generate<DEFEND_B4F3 | RULE_RENJU>(board, moveList);
    }
}

/// Make the first current move to have policy = 1.0f and the rest to have policy = 0.0f.
void markFirstMoveOneHot(ScoredMove *curMove, ScoredMove *endMove)
{
    for (auto *m = curMove; m != endMove; ++m)
        m->policy = m == curMove ? 1.0f : 0.0f;
}

/// Find the best move in [begin, end) excluding `excluded` under ScoreComparator when the list
/// is in strictly ascending `pos` order (first equal score wins). Requires end - begin >= 2.
ScoredMove *pickBestExcluding(ScoredMove *begin, ScoredMove *end, const ScoredMove *excluded)
{
    const size_t n       = size_t(end - begin);
    const size_t exclIdx = size_t(excluded - begin);
    assert(n >= 2 && exclIdx < n && n <= MAX_MOVES);

#ifdef USE_AVX512
    // Pack each move as signed int32 `(int32_t(score) << 16) | (65535 - idx)`.
    // Since idx < MAX_MOVES (485), 65535 - idx >= 65051 > 0, so every real key is strictly
    // greater than INT32_MIN, higher score wins, and ties break to smaller idx (smaller pos).
    const __m512i evenIdx = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14,
                                              16, 18, 20, 22, 24, 26, 28, 30);
    const __m512i hiMask  = _mm512_set1_epi32(int32_t(0xFFFF0000u));
    const __m512i minKey  = _mm512_set1_epi32(std::numeric_limits<int32_t>::min());
    const __m512i step16  = _mm512_set1_epi32(16);
    const __m512i exclInv = _mm512_set1_epi32(65535 - int32_t(exclIdx));
    __m512i       invIdx  = _mm512_setr_epi32(65535, 65534, 65533, 65532, 65531, 65530, 65529, 65528,
                                              65527, 65526, 65525, 65524, 65523, 65522, 65521, 65520);
    __m512i       bestVec = minKey;

    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        __m512i  v0     = _mm512_loadu_si512(begin + i);
        __m512i  v1     = _mm512_loadu_si512(begin + i + 8);
        __m512i  packed = _mm512_permutex2var_epi32(v0, evenIdx, v1);
        __m512i  keys   = _mm512_or_si512(_mm512_and_si512(packed, hiMask), invIdx);
        __mmask16 isExcl = _mm512_cmpeq_epi32_mask(invIdx, exclInv);
        keys            = _mm512_mask_mov_epi32(keys, isExcl, minKey);
        bestVec         = _mm512_max_epi32(bestVec, keys);
        invIdx          = _mm512_sub_epi32(invIdx, step16);
    }

    int32_t bestKey = _mm512_reduce_max_epi32(bestVec);
    for (; i < n; i++) {
        if (i == exclIdx)
            continue;
        const int32_t k = (int32_t(begin[i].score) << 16) | (65535 - int32_t(i));
        if (k > bestKey)
            bestKey = k;
    }
    const size_t bestIdx = 65535u - uint32_t(bestKey & 0xFFFFu);
    assert(bestIdx < n && bestIdx != exclIdx);
    return begin + bestIdx;
#else
    ScoredMove *best      = (excluded == begin) ? begin + 1 : begin;
    Score       bestScore = std::numeric_limits<Score>::lowest();
    for (ScoredMove *m = begin; m < excluded; ++m) {
        if (m->score > bestScore) {
            bestScore = m->score;
            best      = m;
        }
    }
    for (ScoredMove *m = const_cast<ScoredMove *>(excluded) + 1; m < end; ++m) {
        if (m->score > bestScore) {
            bestScore = m->score;
            best      = m;
        }
    }
    return best;
#endif
}

}  // namespace

namespace Search {

/// LSD radix sort under ScoreComparator (PERF-01 / PERF-06). Each move is packed into a 64-bit
/// key: [63:48] = 32767 - score (ascending key = descending score), [47:32] = pos ^ 0x8000
/// (ascending key = ascending signed pos), [31:0] = the rawScore/policy union bits, carried but
/// not sorted on. When `pos` is already strictly ascending (95%+ of calls, e.g. generate<ALL> /
/// generateClassicalMain), LSD stability makes the two pos passes the identity so only 2 passes
/// on `score` run. Unsorted or duplicate-pos lists fall back to all 4 stable passes.
NO_INLINE void radixSortByScore(ScoredMove *begin, size_t n)
{
    static_assert(sizeof(ScoredMove) == 8, "radix key packs a whole ScoredMove into 64 bits");
    static_assert(offsetof(ScoredMove, rawScore) == 4 && offsetof(ScoredMove, policy) == 4,
                  "radix key assumes the rawScore/policy union sits at byte offset 4");
    static_assert(MAX_MOVES <= UINT16_MAX, "histogram counters are 16-bit");
    assert(n <= MAX_MOVES);
    if (n <= 1)
        return;

    uint64_t keys[MAX_MOVES], tmp[MAX_MOVES];
    uint16_t histScore[2][256] = {};

    bool posSorted = true;
    int  prevPos   = std::numeric_limits<int>::min();
    for (size_t i = 0; i < n; i++) {
        uint32_t unionBits;
        std::memcpy(&unionBits, reinterpret_cast<const char *>(&begin[i]) + 4, 4);
        const int      curPos   = int(int16_t(begin[i].pos));
        posSorted &= (curPos > prevPos);
        prevPos                 = curPos;
        const uint16_t scoreKey = uint16_t(32767 - int(begin[i].score));
        const uint32_t hi       = (uint32_t(scoreKey) << 16)
                                  | uint32_t(uint16_t(int16_t(begin[i].pos)) ^ 0x8000u);
        keys[i]                 = (uint64_t(hi) << 32) | unionBits;
        histScore[0][scoreKey & 255]++;
        histScore[1][scoreKey >> 8]++;
    }

    uint64_t *src = keys, *dst = tmp;
    auto      radixPass = [&](const uint16_t hist[256], auto extractDigit) {
        if (hist[extractDigit(src[0])] == n)
            return;  // every key shares this digit: the pass would be the identity

        uint16_t offset[256], sum = 0;
        for (int d = 0; d < 256; d++) {
            offset[d] = sum;
            sum += hist[d];
        }
        for (size_t i = 0; i < n; i++)
            dst[offset[extractDigit(src[i])]++] = src[i];
        std::swap(src, dst);
    };

    if (!posSorted) {
        uint16_t histPos[2][256] = {};
        for (size_t i = 0; i < n; i++) {
            histPos[0][(src[i] >> 32) & 255]++;
            histPos[1][(src[i] >> 40) & 255]++;
        }
        radixPass(histPos[0], [](uint64_t k) { return (k >> 32) & 255; });
        radixPass(histPos[1], [](uint64_t k) { return (k >> 40) & 255; });
    }

    radixPass(histScore[0], [](uint64_t k) { return (k >> 48) & 255; });
    radixPass(histScore[1], [](uint64_t k) { return k >> 56; });

    for (size_t i = 0; i < n; i++) {
        const uint64_t k         = src[i];
        const uint32_t unionBits = uint32_t(k);
        ScoredMove    &m         = begin[i];
        m.pos   = Pos(int16_t(uint16_t(((k >> 32) & 0xFFFF) ^ 0x8000u)));
        m.score = Score(32767 - int((k >> 48) & 0xFFFF));
        std::memcpy(reinterpret_cast<char *>(&m) + 4, &unionBits, 4);
    }
}

/// PERF-06: 2-pass LSD radix sort on the inverted top 16 bits of IEEE-754 float followed by a
/// linear insertion-sort fixup using PolicyComparator. Preserves all 8 bytes of every ScoredMove
/// (including score and -0.0f sign bit) and falls back to std::sort if any policy is NaN.
NO_INLINE void radixSortByPolicy(ScoredMove *begin, size_t n)
{
    static_assert(sizeof(ScoredMove) == 8, "radix sort copies ScoredMove as 64-bit words");
    static_assert(offsetof(ScoredMove, policy) == 4,
                  "radixSortByPolicy assumes policy sits at byte offset 4");
    static_assert(MAX_MOVES <= UINT16_MAX, "index and histogram counters are 16-bit");
    assert(n <= MAX_MOVES);
    if (n <= 1)
        return;

    uint32_t   keys[MAX_MOVES], tmp[MAX_MOVES];
    ScoredMove orig[MAX_MOVES];
    uint16_t   hist[2][256] = {};
    bool       hasNaN       = false;

    for (size_t i = 0; i < n; i++) {
        orig[i] = begin[i];
        uint32_t bits;
        std::memcpy(&bits, reinterpret_cast<const char *>(&begin[i]) + 4, 4);
        hasNaN |= ((bits & 0x7FFFFFFFu) > 0x7F800000u);
        // Normalize -0.0f to +0.0f for ordering only (orig[i] retains exact original bits).
        const uint32_t normBits = (bits == 0x80000000u) ? 0u : bits;
        const uint32_t mask     = uint32_t(-int32_t(normBits >> 31)) | 0x80000000u;
        const uint32_t descKey  = ~(normBits ^ mask);
        const uint32_t top16    = descKey >> 16;
        keys[i]                 = (top16 << 16) | uint32_t(i);
        hist[0][top16 & 255]++;
        hist[1][top16 >> 8]++;
    }

    if (hasNaN) {
        std::sort(begin, begin + n, ScoredMove::PolicyComparator {});
        return;
    }

    uint32_t *src = keys, *dst = tmp;
    if (hist[0][(src[0] >> 16) & 255] != n) {
        uint16_t offset[256], sum = 0;
        for (int d = 0; d < 256; d++) {
            offset[d] = sum;
            sum += hist[0][d];
        }
        for (size_t i = 0; i < n; i++)
            dst[offset[(src[i] >> 16) & 255]++] = src[i];
        std::swap(src, dst);
    }
    if (hist[1][src[0] >> 24] != n) {
        uint16_t offset[256], sum = 0;
        for (int d = 0; d < 256; d++) {
            offset[d] = sum;
            sum += hist[1][d];
        }
        for (size_t i = 0; i < n; i++)
            dst[offset[src[i] >> 24]++] = src[i];
        std::swap(src, dst);
    }

    for (size_t i = 0; i < n; i++)
        begin[i] = orig[src[i] & 0xFFFFu];

    const ScoredMove::PolicyComparator comp {};
    for (size_t i = 1; i < n; i++) {
        const ScoredMove cur = begin[i];
        if (!(cur.policy < begin[i - 1].policy) && comp(cur, begin[i - 1])) {
            size_t j = i;
            do {
                begin[j] = begin[j - 1];
                --j;
            } while (j > 0 && comp(cur, begin[j - 1]));
            begin[j] = cur;
        }
    }
}

#ifdef USE_AVX512
/// PERF-02, see the contract in movesort.h. Proof and measurements:
/// docs/audit/2026-11-04-perf02-insertion-branch-research.md.
NO_INLINE void insertionBranchByScore(ScoredMove *a, size_t n, Score limit)
{
    static_assert(sizeof(ScoredMove) == 8, "a whole ScoredMove moves as one 64-bit word");
    constexpr size_t Cap = MAX_MOVES / 4 + 8;  // InsertionSortLimit, padded to 8 keys
    assert(n <= MAX_MOVES / 4);
    if (n < 2)
        return;

    alignas(64) ScoredMove pre[Cap];  // prefix members in arrival order
    alignas(64) uint64_t   key[Cap];

    // 1. Partition. j + 1 is the queue front (first below-limit move); a qualifying a[p] takes
    //    it, a below-limit a[p] stays. Both choices are a mask select, not a branch. pre[j + 1]
    //    is written every step and kept only when a[p] qualifies (j advances).
    pre[0]   = a[0];
    size_t j = 0;
    for (size_t p = 1; p < n; p++) {
        uint64_t x, y;
        std::memcpy(&x, &a[p], 8);
        std::memcpy(&y, &a[j + 1], 8);
        const uint64_t f    = uint64_t(a[p].score >= limit);
        const uint64_t mask = 0 - f;
        const uint64_t v    = (y & mask) | (x & ~mask);
        std::memcpy(&a[p], &v, 8);
        std::memcpy(&pre[j + 1], &x, 8);
        j += f;
    }
    const size_t m = j + 1;

    // 2. Stable sort of pre[0, m). Keys are distinct (arrival index in the low bits), and
    //    ascending key order is ScoreComparator order with ties kept in arrival order.
    for (size_t i = 0; i < m; i++) {
        const uint32_t hi = (uint32_t(uint16_t(32767 - int(pre[i].score))) << 16)
                            | uint32_t(uint16_t(int16_t(pre[i].pos)) ^ 0x8000u);
        key[i] = (uint64_t(hi) << 32) | i;
    }
    const size_t m8 = (m + 7) & ~size_t(7);
    for (size_t i = m; i < m8; i++)
        key[i] = ~uint64_t(0);  // padding never compares below a real key

    // rank_i = #{k : key_k < key_i}, eight keys per compare; ranks are a permutation of [0, m).
    for (size_t i = 0; i < m; i++) {
        const __m512i ki = _mm512_set1_epi64((long long)key[i]);
        int           r  = 0;
        for (size_t t = 0; t < m8; t += 8)
            r += popcount(_mm512_cmplt_epu64_mask(_mm512_load_si512(key + t), ki));
        a[r] = pre[i];
    }
}
#endif

/// MovePicker constructor at the root node.
/// Generate all legal moves for current side to move.
template <>
MovePicker::MovePicker(Rule rule, const Board &board, ExtraArgs<MovePicker::ROOT> args)
    : board(board)
    , historyScoring()
    , stage(ALLMOVES)
    , rule(rule)
    , ttMove(Pos::NONE)
    , allowPlainB4InVCF(false)
    , generatePassMove(false)
    , fullBoardVCF(false)
    , vcnAttackOrder(false)
    , hasPolicy(false)
    , useNormalizedPolicy(args.useNormalizedPolicy)
    , normalizedPolicyTemp(args.normalizedPolicyTemp)
#ifdef POLICY_TRAINING
    , traceEligible(false)
#endif
{
    Color self = board.sideToMove(), oppo = ~self;
    curMove = moves;

    if (board.p4Count(self, A_FIVE)) {
        endMove = generate<WINNING>(board, curMove);
        if (useNormalizedPolicy) {
            markFirstMoveOneHot(curMove, endMove);
            hasPolicy = true;
        }
    }
    else if (board.p4Count(oppo, A_FIVE)) {
        endMove = generate<DEFEND_FIVE>(board, curMove);
        if (useNormalizedPolicy) {
            markFirstMoveOneHot(curMove, endMove);
            hasPolicy = true;
        }
    }
    else if (board.p4Count(self, B_FLEX4)) {
        endMove = generate<WINNING>(board, curMove);
        if (useNormalizedPolicy) {
            markFirstMoveOneHot(curMove, endMove);
            hasPolicy = true;
        }
    }
    else if (board.p4Count(oppo, B_FLEX4)) {
        endMove = generate<DEFEND_FOUR | ALL>(board, curMove);
        endMove = generateVCFMoves(rule, board, endMove);
        if (useNormalizedPolicy)
            scoreAllMoves<POLICY>();
    }
    else if (board.p4Count(oppo, C_BLOCK4_FLEX3)
             && (rule != Rule::RENJU || validateOpponentCMove(board))) {
        endMove = generateDefendB4F3Moves(rule, board, curMove);

        if (endMove == curMove)
            endMove = generate<ALL>(board, curMove);
        else
            endMove = generateVCFMoves(rule, board, endMove);

        if (useNormalizedPolicy)
            scoreAllMoves<POLICY>();
    }
    else {
        endMove = generate<ALL>(board, curMove);
        if (useNormalizedPolicy)
            scoreAllMoves<POLICY>();
    }

    if (useNormalizedPolicy)
        fastPartialSort(curMove, endMove, 0, ScoredMove::PolicyComparator {});
}

/// MovePicker constructor for the main search.
template <>
MovePicker::MovePicker(Rule rule, const Board &board, ExtraArgs<MovePicker::MAIN> args)
    : board(board)
    , historyScoring(args.historyScoring)
    , rule(rule)
    , allowPlainB4InVCF(false)
    , generatePassMove(args.generatePassMove)
    , fullBoardVCF(false)
    , vcnAttackOrder(args.vcnAttackOrder)
    , useSmallPolicy(args.useSmallPolicy)
    , hasPolicy(false)
    , useNormalizedPolicy(args.useNormalizedPolicy)
    , normalizedPolicyTemp(args.normalizedPolicyTemp)
#ifdef POLICY_TRAINING
    , traceEligible(true)
#endif
{
    Color self = board.sideToMove(), oppo = ~self;
    bool  ttmValid;

    // A TT probe can decode Pos::PASS from an aliased empty entry. PASS does
    // not address a board cell, so normalize it to NONE before any pattern
    // lookup (isLegal alone would accept it as a passable move).
    // A normalized pick must come from the generated list to receive its prior.
    if (args.useNormalizedPolicy || args.ttMove == Pos::PASS)
        args.ttMove = Pos::NONE;

    if (board.p4Count(oppo, A_FIVE)) {
        stage    = DEFENDFIVE_TT;
        ttmValid = args.ttMove != Pos::PASS && board.pattern4(args.ttMove, oppo) == A_FIVE;
    }
    else if (board.p4Count(oppo, B_FLEX4)) {
        stage = DEFENDFOUR_TT;

        // A pass has no pattern; it is a valid ttMove only for the VCN defender
        ttmValid = args.ttMove == Pos::PASS
                   || board.pattern4(args.ttMove, BLACK) >= E_BLOCK4
                   || board.pattern4(args.ttMove, BLACK) == FORBID
                   || board.pattern4(args.ttMove, WHITE) >= E_BLOCK4;
    }
    else if (board.p4Count(oppo, C_BLOCK4_FLEX3)
             && (rule != Rule::RENJU || validateOpponentCMove(board))) {
        stage    = DEFENDB4F3_TT;
        ttmValid = true;
    }
    else {
        stage    = MAIN_TT;
        ttmValid = true;
    }

    // A pass ttMove is only meaningful while this picker generates the VCN defender's pass
    if (args.ttMove == Pos::PASS)
        ttmValid = ttmValid && generatePassMove && stage != DEFENDFIVE_TT;

    // check legality for defence ttmove
    ttmValid = ttmValid && board.isLegal(args.ttMove);

    stage += !ttmValid;
    ttMove = ttmValid ? args.ttMove : Pos::NONE;
}

/// MovePicker constructor for quick vcf search.
template <>
MovePicker::MovePicker(Rule rule, const Board &board, ExtraArgs<MovePicker::QVCF> args)
    : board(board)
    , historyScoring()
    , rule(rule)
    , allowPlainB4InVCF(
          args.forceAllowB4InVCF || args.depth >= DEPTH_QVCF_FULL
          || (args.previousSelfP4[0] >= D_BLOCK4_PLUS && args.previousSelfP4[1] >= D_BLOCK4_PLUS))
    , generatePassMove(false)
    , fullBoardVCF(args.fullBoardVCF)
    , vcnAttackOrder(false)
    , hasPolicy(false)
    , useNormalizedPolicy(false)
    , normalizedPolicyTemp(1.0f)
#ifdef POLICY_TRAINING
    , traceEligible(true)
#endif
{
    Color self = board.sideToMove(), oppo = ~self;
    bool  ttmValid;

    // A TT probe can decode Pos::PASS from an aliased empty entry. PASS does
    // not address a board cell, so normalize it to NONE before any pattern
    // lookup (isLegal alone would accept it as a passable move).
    if (args.ttMove == Pos::PASS)
        args.ttMove = Pos::NONE;

    if (board.p4Count(oppo, A_FIVE)) {
        stage    = DEFENDFIVE_TT;
        ttmValid = args.ttMove != Pos::PASS && board.pattern4(args.ttMove, oppo) == A_FIVE;
    }
    else {
        stage    = QVCF_TT;
        ttmValid = args.ttMove != Pos::PASS && board.pattern4(args.ttMove, self) >= E_BLOCK4;
    }

    // check legality for defence ttmove
    ttmValid = ttmValid && board.isLegal(args.ttMove);

    stage += !ttmValid;
    ttMove = ttmValid ? args.ttMove : Pos::NONE;
}

/// Return the next move satisfying a predicate function.
/// Selected move is recorded in curMoves. It never returns the TT move.
/// If there is no move left, it returns Pos::NONE.
template <MovePicker::PickType T, typename Pred>
Pos MovePicker::pickNextMove(ScoredMove *stop, Pred filter)
{
    bool forbidden = rule == Rule::RENJU && board.sideToMove() == BLACK;

    while (curMove < stop) {
        if constexpr (T == Best)
            // ScoreComparator orders best-first, so the best remaining move is the
            // *minimum* under it. (max_element here would deliver worst-first.)
            std::swap(*curMove,
                      *std::min_element(curMove, stop, ScoredMove::ScoreComparator {}));

        const bool isTtMove    = curMove->pos == ttMove;
        const bool isForbidden = forbidden && board.checkForbiddenPoint(curMove->pos);
        const bool accepted    = !isTtMove && !isForbidden && filter();
#ifdef POLICY_TRAINING
        if (Tuning::PolicyTraceCandidate *candidate = policyTraceCandidate(curMove->pos)) {
            if (candidate->disposition == Tuning::PolicyTraceDisposition::Pending) {
                if (isTtMove) {
                    candidate->filter      = Tuning::PolicyTraceFilter::TtMove;
                    candidate->disposition = Tuning::PolicyTraceDisposition::Filtered;
                }
                else if (isForbidden) {
                    candidate->filter      = Tuning::PolicyTraceFilter::Forbidden;
                    candidate->disposition = Tuning::PolicyTraceDisposition::Filtered;
                }
                else if (accepted) {
                    if (candidate->policyOrdinal == std::numeric_limits<uint16_t>::max())
                        candidate->policyOrdinal = tracePolicyOrdinal++;
                }
                else {
                    candidate->filter      = Tuning::PolicyTraceFilter::RootExcluded;
                    candidate->disposition = Tuning::PolicyTraceDisposition::Filtered;
                }
            }
        }
#endif
        if (accepted) {
            lastMove = curMove;
            return *curMove++;
        }

        curMove++;
    }

    return Pos::NONE;
}

/// Ordering bonus for the VCN attacker by the strength of a move's own threat. The tiers sit well
/// above the policy score range (int16, observed about -111..387 with the network), so a four
/// is tried before a three, a three before a two, and those before every non-threat move; within
/// a tier the policy/history order decides. The sizes are not tuned, the tier order is the design.
constexpr int vcnThreatBonus(Pattern4 p4)
{
    if (p4 >= E_BLOCK4)
        return 12000;
    if (p4 >= H_FLEX3)
        return 8000;
    if (p4 >= I_BLOCK3_PLUS || p4 == J_FLEX2_2X || p4 == K_BLOCK3 || p4 == L_FLEX2)
        return 4000;
    return 0;
}

/// Compute the raw policy score before applying history and countermove bonuses.
static Score classicalMoveScore(const Evaluation::ClassicalPolicyScorer &scorer,
                                const Board                             &board,
                                Color                                    self,
                                Pos                                      pos)
{
    const auto [black, white] = board.pcodePair(pos);
    return scorer.score(black, white, board.pattern4(pos, self), board.pattern4(pos, ~self));
}

/// Bind the previous move's reply once for this candidate list.
template <MovePicker::ScoreType Type>
auto MovePicker::orderingScorer(Color self, [[maybe_unused]] bool trace)
{
    Pos      counterMove   = Pos::NONE;
    Pattern4 counterMoveP4 = NONE;
    if constexpr (bool(Type & COUNTER_MOVE)) {
        if (historyScoring.counterMoveHistory) {
            Pos lastMove = board.getLastMove();
            if (board.isInBoard(lastMove)) {
                const auto entry =
                    (*historyScoring.counterMoveHistory)[~self][lastMove.moveIndex()].get();
                counterMove   = entry.first;
                counterMoveP4 = entry.second;
            }
        }
    }
    MainHistory::Rows rows {};
    if (bool(Type & MAIN_HISTORY) && historyScoring.mainHistory)
        rows = historyScoring.mainHistory->continuationRows(board);

    return [=](ScoredMove &m) {
        int historyBonus = 0;
        if (bool(Type & MAIN_HISTORY) && historyScoring.mainHistory) {
            auto type    = board.pattern4(m.pos, self) >= H_FLEX3 ? HIST_ATTACK : HIST_QUIET;
            historyBonus = historyScoring.mainHistory->orderingBonus(self, m.pos, type, rows);
        }

        int counterMoveBonus = 0;
        if constexpr (bool(Type & COUNTER_MOVE)) {
            if (m.pos == counterMove && counterMoveP4 <= board.pattern4(m.pos, self))
                counterMoveBonus = historyScoring.counterMoveBonus;
        }

        int threatBonus = 0;
        if (bool(Type & VCN_ATTACK))
            threatBonus = vcnThreatBonus(board.pattern4(m.pos, self));

        m.score = Evaluation::clampMoveScore(m.rawScore + historyBonus + counterMoveBonus
                                             + threatBonus);
#ifdef POLICY_TRAINING
        if (trace)
            recordPolicyTraceCandidate(m, historyBonus, counterMoveBonus);
#endif
    };
}

/// Score ordinary classical candidates during generation. Keep their order for the tail sort.
/// Kept NO_INLINE so the tight candidate loop gets a full GPR budget instead of spilling inside
/// MovePicker::operator()().
NO_INLINE ScoredMove *MovePicker::generateClassicalMain()
{
    const Color                       self = board.sideToMove();
    Evaluation::ClassicalPolicyScorer scorer(rule, board);

    Pos      counterMove   = Pos::NONE;
    Pattern4 counterMoveP4 = NONE;
    if (historyScoring.counterMoveHistory) {
        Pos lastMove = board.getLastMove();
        if (board.isInBoard(lastMove)) {
            const auto entry =
                (*historyScoring.counterMoveHistory)[~self][lastMove.moveIndex()].get();
            counterMove   = entry.first;
            counterMoveP4 = entry.second;
        }
    }

    const int   selfShift   = 4 * self;
    const int   oppoShift   = 4 * (~self);
    const int   cmBonus     = historyScoring.counterMoveBonus;
    const auto *mainHistory = historyScoring.mainHistory;
    const auto &crossTable  = scorer.policyCrossTable();
    const auto  rows = mainHistory ? mainHistory->continuationRows(board) : MainHistory::Rows {};

    // PERF-06: hoist loop-invariant policyCrossActive and mainHistory null checks outside
    // FOR_EVERY_CAND_POS, keep best/bestScore/out in local registers, and read pattern4x2[pos]
    // at most once per candidate.
    auto run = [&](auto crossTag, auto histTag) -> ScoredMove * {
        constexpr bool CrossActive = decltype(crossTag)::value;
        constexpr bool HasHistory  = decltype(histTag)::value;

        ScoredMove *out       = moves;
        ScoredMove *best      = moves;
        Score       bestScore = std::numeric_limits<Score>::lowest();

        FOR_EVERY_CAND_POS(&board, pos)
        {
            ScoredMove &m             = *out++;
            m.pos                     = pos;
            const auto [black, white] = board.pcodePair(pos);
            int raw                   = scorer.baseScoreUnclamped(black, white);

            Pattern4 selfP4 = NONE;
            if constexpr (CrossActive) {
                const uint8_t  p4pair = board.pattern4Pair(pos);
                selfP4                = Pattern4((p4pair >> selfShift) & 0xF);
                const Pattern4 oppoP4 = Pattern4((p4pair >> oppoShift) & 0xF);
                raw += crossTable[selfP4][oppoP4];
            }
            else if constexpr (HasHistory) {
                selfP4 = board.pattern4(pos, self);
            }

            const Score rawScore = Evaluation::clampMoveScore(raw);
            m.rawScore           = rawScore;

            int total = rawScore;
            if constexpr (HasHistory) {
                const auto type = selfP4 >= H_FLEX3 ? HIST_ATTACK : HIST_QUIET;
                total += mainHistory->orderingBonus(self, pos, type, rows);
            }
            if (pos == counterMove) {
                if constexpr (!CrossActive && !HasHistory)
                    selfP4 = board.pattern4(pos, self);
                if (counterMoveP4 <= selfP4)
                    total += cmBonus;
            }
            const Score score = Evaluation::clampMoveScore(total);
            m.score           = score;

            // Candidates arrive in ascending Pos order, so the first equal score wins.
            if (score > bestScore) {
                bestScore = score;
                best      = &m;
            }
        }

        endMove = out;
        // A short insertion sort keeps the original first move if no score reaches zero.
        if (size_t(out - moves) <= InsertionSortLimit && bestScore < 0)
            return moves;
        return best;
    };

    if (scorer.policyCrossActive()) {
        return mainHistory ? run(std::true_type {}, std::true_type {})
                           : run(std::true_type {}, std::false_type {});
    }
    return mainHistory ? run(std::false_type {}, std::true_type {})
                       : run(std::false_type {}, std::false_type {});
}

/// Generate and score ordinary evaluator candidates in generation order, returning the move
/// that will land at moves[0] after fastPartialSort(..., 0, ScoreComparator{}).
ScoredMove *MovePicker::generateEvaluatorMain(Evaluation::Evaluator *evaluator)
{
    using Evaluation::PolicyBuffer;
    const Color  self = board.sideToMove();
    PolicyBuffer policy(board.size());
    ScoredMove  *out = moves;
    FOR_EVERY_CAND_POS(&board, pos)
    {
        *out++ = pos;
        policy.setComputeFlag(pos);
    }
    endMove = out;
    if (endMove == moves)
        return moves;

    evaluator->evaluatePolicy(board,
                              policy,
                              useSmallPolicy ? Evaluation::ACC_LEVEL_HIGH
                                             : Evaluation::ACC_LEVEL_BEST);
    hasPolicy = true;

    auto        scoreMove = orderingScorer<ScoreType(MAIN_HISTORY | COUNTER_MOVE)>(self, false);
    ScoredMove *best      = moves;
    Score       bestScore = std::numeric_limits<Score>::lowest();
    for (ScoredMove *m = moves; m < endMove; ++m) {
        m->rawScore = policy.score(m->pos);
        scoreMove(*m);
        // Candidates arrive in ascending Pos order, so the first equal score wins.
        if (m->score > bestScore) {
            bestScore = m->score;
            best      = m;
        }
    }
    // A short insertion sort keeps the original first move if no score reaches zero.
    if (size_t(endMove - moves) <= InsertionSortLimit && bestScore < 0)
        return moves;
    return best;
}

/// Score all remaining moves according to score type.
template <MovePicker::ScoreType Type>
void MovePicker::scoreAllMoves()
{
    using Evaluation::Evaluator;
    using Evaluation::PolicyBuffer;
    const Color self      = board.sideToMove();
    auto        scoreMove = orderingScorer<Type>(self, true);

    if constexpr (Type & POLICY) {
        Evaluator *evaluator = board.thisThread() ? board.thisThread()->evaluator.get() : nullptr;
        if (evaluator) {
            PolicyBuffer policy(board.size());
            for (auto &m : *this)
                policy.setComputeFlag(m.pos);
            evaluator->evaluatePolicy(board,
                                      policy,
                                      useSmallPolicy ? Evaluation::ACC_LEVEL_HIGH
                                                     : Evaluation::ACC_LEVEL_BEST);
            hasPolicy = true;
            for (auto &m : *this) {
                m.rawScore = policy.score(m.pos);
                scoreMove(m);
            }
            if (useNormalizedPolicy) {
                policy.applySoftmax();
                for (auto &m : *this)
                    m.policy = policy[m.pos];
            }
            return;
        }
    }

    Evaluation::ClassicalPolicyScorer scorer(rule, board);
#ifdef POLICY_TRAINING
    beginPolicyTrace();
#endif
    for (auto &m : *this) {
        m.rawScore = classicalMoveScore(scorer, board, self, m.pos);
        scoreMove(m);
    }
    if (useNormalizedPolicy && begin() != end()) {
        Score maxPolicyScore = begin()->rawScore;
        for (const auto &m : *this)
            maxPolicyScore = std::max(maxPolicyScore, m.rawScore);

        const float scale     = 1.0f / PolicyBuffer::ScoreScale;
        float       sumPolicy = 0;
        for (auto &m : *this)
            sumPolicy += m.policy = std::exp((m.rawScore - maxPolicyScore) * scale);
        float invSumPolicy = 1.0f / sumPolicy;
        for (auto &m : *this)
            m.policy *= invSumPolicy;
    }
}

template <MovePicker::ScoreType ExtraFlags>
void MovePicker::scoreAndSortMoves()
{
    if (useNormalizedPolicy) {
        scoreAllMoves<POLICY>();
        fastPartialSort(curMove, endMove, 0, ScoredMove::PolicyComparator {});
    }
    else {
        scoreAllMoves<ScoreType(POLICY | ExtraFlags)>();
        fastPartialSort(curMove, endMove, 0, ScoredMove::ScoreComparator {});
    }
#ifdef POLICY_TRAINING
    capturePolicyTraceOrder();
#endif
}

/// Pick the next legal move until there is no legal move left.
/// @return Next legal move, or Pos::NONE if there is no legal move left.
Pos MovePicker::operator()()
{
top:
    switch (stage) {
    case MAIN_TT:
    case DEFENDFIVE_TT:
    case DEFENDFOUR_TT:
    case DEFENDB4F3_TT:
    case QVCF_TT: ++stage; return ttMove;

    case MAIN_PASS:
    case DEFENDFOUR_PASS:
    case DEFENDB4F3_PASS:
        ++stage;  // advance to the matching *_MOVES stage
        if (generatePassMove                     // only the VCN defender may pass
            && board.getLastMove() != Pos::PASS  // never pass twice in a row
            && ttMove != Pos::PASS) {            // a pass ttMove has already been returned
            lastMove = nullptr;  // a pass has no generated entry: score 0, policy 0
            return Pos::PASS;
        }
        goto top;

    case MAIN_MOVES:
        assert(!board.p4Count(~board.sideToMove(), A_FIVE));
        assert(!board.p4Count(~board.sideToMove(), B_FLEX4));

        curMove = moves;
        if (!useNormalizedPolicy && !vcnAttackOrder
#ifdef POLICY_TRAINING
            && (!board.thisThread() || !board.thisThread()->engine.policyTraceSession())
#endif
        ) {
            Evaluation::Evaluator *evaluator =
                board.thisThread() ? board.thisThread()->evaluator.get() : nullptr;
            // Keep generation order intact so a second inspection can reproduce the entire tail.
            curMove = evaluator ? generateEvaluatorMain(evaluator) : generateClassicalMain();
            if (endMove - moves <= 1) {
                stage = ALLMOVES;
                goto top;
            }
            if (size_t(endMove - moves) > InsertionSortLimit) {
                firstPicked = curMove;
                stage       = MAIN_PICK2;
            }
            else {
                stage = MAIN_REMAINDER;
            }
            if (Pos move = pickNextMove<Next>(curMove + 1, []() { return true; }))
                return move;
            goto top;
        }
        endMove = generate<ALL>(board, curMove);
        if (vcnAttackOrder)
            scoreAndSortMoves<ScoreType(MAIN_HISTORY | COUNTER_MOVE | VCN_ATTACK)>();
        else
            scoreAndSortMoves<ScoreType(MAIN_HISTORY | COUNTER_MOVE)>();

        stage = ALLMOVES;
        goto top;

    case MAIN_PICK2:
        curMove = pickBestExcluding(moves, endMove, firstPicked);
        stage   = MAIN_REMAINDER_2;
        if (Pos move = pickNextMove<Next>(curMove + 1, []() { return true; }))
            return move;
        goto top;

    case MAIN_REMAINDER:
        fastPartialSort(moves, endMove, 0, ScoredMove::ScoreComparator {});
        curMove = moves + 1;
        stage   = ALLMOVES;
        goto top;

    case MAIN_REMAINDER_2:
        fastPartialSort(moves, endMove, 0, ScoredMove::ScoreComparator {});
        curMove = moves + 2;
        stage   = ALLMOVES;
        goto top;

    case DEFENDFIVE_MOVES:
        assert(board.p4Count(~board.sideToMove(), A_FIVE));

        curMove = moves;
        endMove = !ttMove ? generate<DEFEND_FIVE>(board, moves) : moves;
        if (useNormalizedPolicy)
            markFirstMoveOneHot(curMove, endMove);

        stage = ALLMOVES;
        goto top;

    case DEFENDFOUR_MOVES:
        assert(board.p4Count(~board.sideToMove(), B_FLEX4));

        curMove = moves;
        endMove = generate<DEFEND_FOUR>(board, curMove);
        endMove = generateVCFMoves(rule, board, endMove);
        scoreAndSortMoves<MAIN_HISTORY>();

        stage = ALLMOVES;
        goto top;

    case DEFENDB4F3_MOVES:
        assert(board.p4Count(~board.sideToMove(), C_BLOCK4_FLEX3));

        curMove = moves;
        endMove = generateDefendB4F3Moves(rule, board, curMove);

        if (endMove == curMove) {
            stage = MAIN_MOVES;
            goto top;
        }

        endMove = generateVCFMoves(rule, board, endMove);
        scoreAndSortMoves<MAIN_HISTORY>();

        stage = ALLMOVES;
        goto top;

    case QVCF_MOVES:
        curMove = moves;
        if (fullBoardVCF)  // every four, wherever it is (the VCN VC4 attacker proves a VCF)
            endMove = generateVCFMoves(rule, board, curMove);
        else {
            Pos selfLast = board.getLastActualMoveOfSide(board.sideToMove());
            endMove =
                (allowPlainB4InVCF ? generateNeighbors<VCF>
                                   : generateNeighbors<VCF | COMB>)(board,
                                                                    curMove,
                                                                    selfLast,
                                                                    RANGE_SQUARE2_LINE4.data(),
                                                                    RANGE_SQUARE2_LINE4.size());
        }

        // PERF-05: ~75% of QVCF lists have 0 or 1 move; no QVCF caller reads curMoveScore().
        // Under POLICY_TRAINING, keep scoring singletons when an active trace session exists.
        if (endMove - curMove > 1
#ifdef POLICY_TRAINING
            || (endMove != curMove && board.thisThread()
                && board.thisThread()->engine.policyTraceSession())
#endif
        ) {
            scoreAllMoves<CLASSICAL_ONLY>();
            fastPartialSort(curMove, endMove, 0, ScoredMove::ScoreComparator {});
#ifdef POLICY_TRAINING
            capturePolicyTraceOrder();
#endif
        }

        stage = ALLMOVES;
        [[fallthrough]];

    case ALLMOVES: return pickNextMove<Next>(endMove, []() { return true; });
    }

    // This should never be reached, unless a bug occurs
    assert(false && "unknown MovePicker stage occurred");
    return Pos::NONE;
}

#ifdef POLICY_TRAINING
void MovePicker::beginPolicyTrace()
{
    if (!traceEligible || curMove == endMove || traceEvent || !board.thisThread())
        return;
    Tuning::PolicyTraceSession *session = board.thisThread()->engine.policyTraceSession();
    if (!session)
        return;

    // Trace the actual context even when zero residual tables let the scorer skip it.
    const Evaluation::PolicyContext context = Evaluation::classifyPolicyContext(board);
    const bool                      p3Active =
        Evaluation::policyCrossActiveMask(rule, board.sideToMove()) & uint8_t(1U << context);
    const Tuning::PolicyTraceEventContext eventContext =
        session->beginEvent(board.thisThread()->id);
    traceEvent                = std::make_unique<Tuning::PolicyTraceEvent>();
    traceEvent->identity      = eventContext.identity;
    traceEvent->openingFamily = eventContext.openingFamily;
    traceEvent->split         = eventContext.split;
    traceEvent->rule          = rule;
    traceEvent->boardSize     = static_cast<uint8_t>(board.size());
    traceEvent->sideToMove    = board.sideToMove();
    traceEvent->policyContext = context;
    traceEvent->p3Active      = p3Active;
    traceEvent->positionKey   = board.zobristKey();
    traceEvent->ttMove        = ttMove;
    traceEvent->bestMove      = Pos::NONE;
    traceEvent->bestValue     = VALUE_NONE;
    traceEvent->bestBound     = BOUND_NONE;
    traceEvent->completion    = Tuning::PolicyTraceCompletion::Terminated;
    traceEvent->domain        = stage == DEFENDFOUR_MOVES   ? Tuning::PolicyTraceDomain::DefendFour
                                : stage == DEFENDB4F3_MOVES ? Tuning::PolicyTraceDomain::DefendB4F3
                                : stage == QVCF_MOVES       ? Tuning::PolicyTraceDomain::Qvcf
                                                            : Tuning::PolicyTraceDomain::Main;
    traceEvent->history.reserve(board.ply());
    for (int i = 0; i < board.ply(); i++)
        traceEvent->history.push_back(board.getHistoryMove(i));
}

void MovePicker::recordPolicyTraceCandidate(const ScoredMove &move,
                                            int               historyBonus,
                                            int               counterMoveBonus)
{
    if (!traceEvent || policyTraceCandidate(move.pos))
        return;

    const Color self                    = board.sideToMove();
    const auto [pcodeBlack, pcodeWhite] = board.pcodePair(move.pos);
    const int baseScore = Evaluation::classicalPolicyBaseScore(rule, self, pcodeBlack, pcodeWhite);
    Tuning::PolicyTraceCandidate candidate {};
    candidate.move             = move.pos;
    candidate.generatedOrdinal = static_cast<uint16_t>(traceEvent->candidates.size());
    candidate.selectionOrdinal = std::numeric_limits<uint16_t>::max();
    candidate.policyOrdinal    = std::numeric_limits<uint16_t>::max();
    candidate.filter           = Tuning::PolicyTraceFilter::None;
    candidate.disposition      = Tuning::PolicyTraceDisposition::Pending;
    candidate.selfPattern      = board.pattern4(move.pos, self);
    candidate.opponentPattern  = board.pattern4(move.pos, ~self);
    candidate.positionScore    = baseScore;
    candidate.p3Residual       = int(move.rawScore) - baseScore;
    candidate.mainHistory      = historyBonus;
    candidate.counterMove      = counterMoveBonus;
    candidate.finalScore       = move.score;
    candidate.teacherLogit     = move.rawScore;
    candidate.bound            = BOUND_NONE;
    traceEvent->candidates.push_back(candidate);
}

void MovePicker::capturePolicyTraceOrder()
{
    for (uint16_t ordinal = 0; ordinal < uint16_t(endMove - curMove); ordinal++) {
        if (traceEvent) {
            if (Tuning::PolicyTraceCandidate *candidate = policyTraceCandidate(curMove[ordinal].pos);
                candidate
                && candidate->selectionOrdinal == std::numeric_limits<uint16_t>::max())
                candidate->selectionOrdinal = ordinal;
        }
    }
}

Tuning::PolicyTraceCandidate *MovePicker::policyTraceCandidate(Pos move)
{
    if (!traceEvent)
        return nullptr;
    auto candidate = std::find_if(
        traceEvent->candidates.begin(),
        traceEvent->candidates.end(),
        [move](const Tuning::PolicyTraceCandidate &entry) { return entry.move == move; });
    return candidate == traceEvent->candidates.end() ? nullptr : &*candidate;
}

void MovePicker::commitPolicyTrace()
{
    if (!traceEvent)
        return;
    Tuning::PolicyTraceSession *session =
        board.thisThread() ? board.thisThread()->engine.policyTraceSession() : nullptr;
    if (!session)
        throw std::logic_error("policy trace session detached before event commit");
    session->commit(std::move(*traceEvent));
    traceEvent.reset();
}

#endif

}  // namespace Search
