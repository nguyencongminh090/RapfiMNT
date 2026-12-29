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

#include "../eval/classicalpolicy.h"
#include "../eval/evaluator.h"
#include "../eval/scoretables.h"
#include "../game/board.h"
#include "../game/movegen.h"
#include "compact.h"
#include "movesort.h"
#include "searchthread.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>

#ifdef USE_AVX512
    #include "../game/linebatch.h"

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
    MAIN_REMAINDER,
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

/// Candidates in a MAIN list are unique and in ascending Pos order. A key
/// below the previous one excludes the whole prefix, including ties already
/// consumed by TT or forbidden-move filtering. Leave generation order intact.
ScoredMove *pickNextMain(ScoredMove *begin, ScoredMove *end, const ScoredMove *previous)
{
    const int n = int(end - begin);
    assert(n >= 16 && n <= MAX_MOVES && previous >= begin && previous < end);
    const int bound = int(previous->score) * 65536 + (65535 - int(previous - begin));
#ifdef USE_AVX512
    const auto even  = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
    const auto lanes = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    auto       best  = _mm512_set1_epi32(INT_MIN);
    // Overlap the last two blocks if n is not divisible by 16. Max is idempotent.
    for (int i = n; i > 0;) {
        i                   = std::max(0, i - 16);
        const auto packed   = _mm512_permutex2var_epi32(_mm512_loadu_si512(begin + i),
                                                      even,
                                                      _mm512_loadu_si512(begin + i + 8));
        const auto inv      = _mm512_sub_epi32(_mm512_set1_epi32(65535 - i), lanes);
        const auto keys     = _mm512_mask_mov_epi16(packed, 0x55555555, inv);
        const auto eligible = _mm512_cmplt_epi32_mask(keys, _mm512_set1_epi32(bound));
        best                = _mm512_mask_max_epi32(best, eligible, best, keys);
    }
    const int key = _mm512_reduce_max_epi32(best);
#else
    int key = INT_MIN;
    for (int i = 0; i < n; ++i) {
        const int k = int(begin[i].score) * 65536 + (65535 - i);
        key         = std::max(key, k < bound ? k : INT_MIN);
    }
#endif
    // The short-list insertion sort does not rank its negative tail.
    if (n <= Search::InsertionSortLimit && key < 0)
        return nullptr;
    assert(key != INT_MIN);
    return begin + (65535 - (key & 65535));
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
    , policyCache(args.policyCache)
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
        // Only an ordinary MAIN start may narrow. A defence picker can
        // subsequently fall through to MAIN_MOVES and must stay full.
        if (args.compactCandidates && !generatePassMove && !vcnAttackOrder && !useNormalizedPolicy
            && board.evaluator())
            candidatesMode = Candidates::Compact;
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

#ifdef USE_AVX512
/// Score consecutive cells, then compact only the candidates in ascending Pos order.
/// The scalar picker handles lists that need policy tracing, normalization or VCN tiers.
template <class RawScores>
static ScoredMove *generateMainBatches(const Board              &board,
                                       const Bitboard           &candidates,
                                       const MoveHistoryScoring &history,
                                       ScoredMove               *moves,
                                       ScoredMove              *&end,
                                       RawScores                 rawScores)
{
    static_assert(sizeof(ScoredMove) == 8 && offsetof(ScoredMove, pos) == 0
                  && offsetof(ScoredMove, score) == 2 && offsetof(ScoredMove, rawScore) == 4);
    const Color self    = board.sideToMove();
    const auto  rows    = history.mainHistory->continuationRows(board);
    const Pos   last    = board.getLastMove();
    Pos         counter = Pos::NONE;
    if (history.counterMoveHistory && board.isInBoard(last)) {
        const auto [pos, required] = (*history.counterMoveHistory)[~self][last.moveIndex()].get();
        if (board.isInBoard(pos) && board.pattern4(pos, self) >= required)
            counter = pos;
    }

    const auto lanes = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const auto lo    = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
    const auto hi    = _mm512_add_epi32(lo, _mm512_set1_epi32(8));
    auto       best  = _mm512_set1_epi32(INT_MIN);
    int        count = 0;

    auto emit = [&](Pos first, __mmask16 mask) {
        const auto pairs = board.pattern4Pairs<16>(first);
        const auto p4 =
            _mm512_cvtepu8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(pairs.data())));
        const auto own     = _mm512_and_si512(_mm512_srl_epi32(p4, _mm_cvtsi32_si128(4 * self)),
                                          _mm512_set1_epi32(15));
        const auto attacks = _mm512_cmpge_epi32_mask(own, _mm512_set1_epi32(H_FLEX3));
        const auto bonus   = history.mainHistory->orderingBonuses(self, first, rows, attacks);
        const auto pos     = _mm512_add_epi32(_mm512_set1_epi32(first), lanes);
        const auto cm      = _mm512_cmpeq_epi32_mask(pos, _mm512_set1_epi32(counter));
        const auto raw     = rawScores(first, mask);
        auto       score   = _mm512_add_epi32(raw, bonus);
        score =
            _mm512_mask_add_epi32(score, cm, score, _mm512_set1_epi32(history.counterMoveBonus));
        score             = _mm512_min_epi32(_mm512_max_epi32(score, _mm512_set1_epi32(INT16_MIN)),
                                 _mm512_set1_epi32(INT16_MAX));
        const auto high   = _mm512_slli_epi32(score, 16);
        const auto packed = _mm512_or_si512(high, pos);
        _mm512_mask_compressstoreu_epi64(moves + count,
                                         __mmask8(mask),
                                         _mm512_permutex2var_epi32(packed, lo, raw));
        const int upper = count + _mm_popcnt_u32(mask & 255);
        _mm512_mask_compressstoreu_epi64(moves + upper,
                                         __mmask8(mask >> 8),
                                         _mm512_permutex2var_epi32(packed, hi, raw));

        // Same tie-break as pickNextMain. Map dense list indices back to active lanes.
        const auto inv  = _mm512_sub_epi32(_mm512_set1_epi32(65535 - count), lanes);
        const auto keys = _mm512_or_si512(high, _mm512_maskz_expand_epi32(mask, inv));
        best            = _mm512_mask_max_epi32(best, mask, best, keys);
        count += _mm_popcnt_u32(mask);
    };

    for (int y = 0; y < board.size(); ++y) {
        const uint32_t bits = candidates.row(y);
        if (bits & 0xffff)
            emit(Pos(0, y), __mmask16(bits));
        // Right-align the second window so every history load stays inside its row.
        if (bits >> 16) {
            constexpr int x = MAX_BOARD_SIZE - 16;
            emit(Pos(x, y), __mmask16((bits & 0xffff0000u) >> x));
        }
    }
    end           = moves + count;
    const int key = _mm512_reduce_max_epi32(best);
    if (count <= InsertionSortLimit && key < 0)
        return moves;
    return moves + (65535 - (key & 65535));
}
#endif

/// Score ordinary classical candidates during generation. Keep their order for the tail sort.
/// Kept NO_INLINE so the tight candidate loop gets a full GPR budget instead of spilling inside
/// MovePicker::operator()().
NO_INLINE ScoredMove *MovePicker::generateClassicalMain()
{
    const Color self = board.sideToMove();
#ifdef USE_AVX512
    if (historyScoring.mainHistory && !Evaluation::policyCrossActiveMask(rule, self)) {
        const Evaluation::ClassicalPolicyNumerators numerators(rule, self);
        auto                                        raw = [&](Pos first, __mmask16 mask) {
            const auto patterns = board.patternRows<16>(first);
            const auto indices =
                PatternConfig::patternCodeIndices(_mm512_loadu_si512(patterns.data()));
            // Gather aligned pairs so even the final 16-bit PCODE entry is in bounds.
            auto lookup = [mask](__m512i index, const int32_t *table) {
                const auto pairs = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(),
                                                               mask,
                                                               _mm512_srli_epi32(index, 1),
                                                               PatternConfig::PCODE,
                                                               4);
                const auto odd = _mm512_test_epi32_mask(index, _mm512_set1_epi32(1));
                const auto code = _mm512_and_si512(_mm512_mask_srli_epi32(pairs, odd, pairs, 16),
                                                   _mm512_set1_epi32(PatternConfig::PCODE_MASK));
                return _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), mask, code, table, 4);
            };
            const auto black =
                lookup(_mm512_and_si512(indices, _mm512_set1_epi32(65535)), numerators.black);
            const auto white = lookup(_mm512_srli_epi32(indices, 16), numerators.white);
            const auto sum = _mm512_add_epi32(black, white);
            static_assert(Evaluation::ClassicalPolicyBlend::Scale == 256);
            const auto rounded =
                _mm512_mask_add_epi32(sum, _mm512_movepi32_mask(sum), sum, _mm512_set1_epi32(255));
            return _mm512_min_epi32(
                _mm512_max_epi32(_mm512_srai_epi32(rounded, 8), _mm512_set1_epi32(INT16_MIN)),
                _mm512_set1_epi32(INT16_MAX));
        };
        return generateMainBatches(board,
                                   board.candidateIterSet(),
                                   historyScoring,
                                   moves,
                                   endMove,
                                   raw);
    }
#endif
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

// PERF-13 (2026-12-28), adapted from Rapfi 25c99b8. The worker gets the
// largest power of two within its share. Failure leaves the picker uncached.
size_t MainPolicyCache::workerSlots(size_t workers, size_t totalEntries)
{
    const size_t share = workers ? std::min(totalEntries, Capacity) / workers : 0;
    size_t       slots = Capacity;
    while (slots > share)
        slots /= 2;
    return slots;
}

void MainPolicyCache::allocate(size_t workers, size_t totalEntries, Entry *(*reserve)(size_t))
{
    entries.reset();
    mask               = 0;
    const size_t slots = workerSlots(workers, totalEntries);
    if (!slots)
        return;
    entries.reset(reserve ? reserve(slots) : new (std::nothrow) Entry[slots]);
    if (entries)
        mask = slots - 1;
}

const Score *MainPolicyCache::lookup(const Board &board, const Bitboard &candidates)
{
#ifdef RAPFI_TESTS
    ++probes;
#endif
    const auto  key = board.zobristKey();
    const auto &e   = entries[key & mask];
    // Both generators enumerate the entire clipped bitset in ascending Pos order.
    // Equality therefore also checks the length and the index of every score.
    if (!e.count || e.key != key || e.side != board.sideToMove()
        || std::memcmp(e.rows, board.horizontalRows(), board.size() * sizeof(uint64_t))
        || std::memcmp(e.candidates.words, candidates.words, sizeof(candidates.words)))
        return nullptr;
#ifdef RAPFI_TESTS
    ++hits;
#endif
    return e.scores;
}

void MainPolicyCache::store(const Board      &board,
                            const Bitboard   &candidates,
                            const ScoredMove *moves,
                            int               length)
{
    if (length <= 0 || length > MaxMoves)
        return;
    const auto key = board.zobristKey();
    auto      &e   = entries[key & mask];
    e.key          = key;
    e.count        = uint16_t(length);
    e.side         = board.sideToMove();
    e.candidates   = candidates;
    std::copy_n(board.horizontalRows(), board.size(), e.rows);
    for (int i = 0; i < length; ++i)
        e.scores[i] = moves[i].rawScore;
}

bool MovePicker::expandCandidates(Value bestValue)
{
    if (candidatesMode != Candidates::Compact || stage != ALLMOVES || curMove != endMove
        || bestValue > VALUE_MATED_IN_MAX_PLY)
        return false;

    // Standard has no forbidden points. Exhaustion accounts for every
    // compact cell, including the TT move if present. pickNextMove also
    // suppresses an outside TT move in the second list.
    candidatesMode = Candidates::Omitted;
    stage          = MAIN_MOVES;
    lastMove       = nullptr;
    return true;
}

/// Generate and score ordinary evaluator candidates in generation order, returning the move
/// that will land at moves[0] after fastPartialSort(..., 0, ScoreComparator{}).
ScoredMove *MovePicker::generateEvaluatorMain(Evaluation::Evaluator *evaluator)
{
    using Evaluation::PolicyBuffer;
    const Color  self = board.sideToMove();
    PolicyBuffer policy(board.size());
    auto         candidates = board.candidateIterSet();
    if (candidatesMode != Candidates::Full) {
        // Rebuild the same subset after undo on the rare recovery path.
        // One snapshot drives the flags, both scorers and the raw cache.
        const auto local = compactCandidates<3>(board, candidates);
        if (candidatesMode == Candidates::Compact)
            candidates = local;
        else
            for (int i = 0; i < Bitboard::NumWords; ++i)
                candidates.words[i] &= ~local.words[i];
    }
#ifdef USE_AVX512
    if (historyScoring.mainHistory) {
        if (!policy.setCandidateFlags(candidates)) {
            endMove = moves;
            return moves;
        }
        hasPolicy = true;
        if (policyCache) {
            if (auto *scores = policyCache->lookup(board, candidates)) {
                // Expand only the stored scores, including a short final batch.
                return generateMainBatches(
                    board,
                    candidates,
                    historyScoring,
                    moves,
                    endMove,
                    [&](Pos, __mmask16 mask) {
                        const int  n   = _mm_popcnt_u32(mask);
                        const auto raw = _mm256_maskz_loadu_epi16(__mmask16((1u << n) - 1), scores);
                        scores += n;
                        return _mm512_maskz_expand_epi32(mask, _mm512_cvtepi16_epi32(raw));
                    });
            }
        }
        evaluator->evaluatePolicy(board,
                                  policy,
                                  useSmallPolicy ? Evaluation::ACC_LEVEL_HIGH
                                                 : Evaluation::ACC_LEVEL_BEST);
        auto *best = generateMainBatches(
            board,
            candidates,
            historyScoring,
            moves,
            endMove,
            [&](Pos first, __mmask16 mask) { return policy.scores(first, mask); });
        if (policyCache)
            policyCache->store(board, candidates, moves, int(endMove - moves));
        return best;
    }
#endif
    ScoredMove *out = moves;
    for (Bitboard::Cursor cursor(candidates); Pos pos = cursor.next();) {
        *out++ = pos;
        policy.setComputeFlag(pos);
    }
    endMove = out;
    if (endMove == moves)
        return moves;

    const auto *scores = policyCache ? policyCache->lookup(board, candidates) : nullptr;
    if (!scores)
        evaluator->evaluatePolicy(board,
                                  policy,
                                  useSmallPolicy ? Evaluation::ACC_LEVEL_HIGH
                                                 : Evaluation::ACC_LEVEL_BEST);
    hasPolicy = true;

    auto        scoreMove = orderingScorer<ScoreType(MAIN_HISTORY | COUNTER_MOVE)>(self, false);
    ScoredMove *best      = moves;
    Score       bestScore = std::numeric_limits<Score>::lowest();
    for (ScoredMove *m = moves; m < endMove; ++m) {
        m->rawScore = scores ? scores[m - moves] : policy.score(m->pos);
        scoreMove(*m);
        // Candidates arrive in ascending Pos order, so the first equal score wins.
        if (m->score > bestScore) {
            bestScore = m->score;
            best      = m;
        }
    }
    if (policyCache && !scores)
        policyCache->store(board, candidates, moves, int(endMove - moves));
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
            if (endMove - moves <= 1
                || (size_t(endMove - moves) <= InsertionSortLimit && curMove->score < 0)) {
                // A short all-negative list stays in generation order.
                stage = ALLMOVES;
                goto top;
            }
            mainPicked = 1;
            stage      = MAIN_REMAINDER;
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

    case MAIN_REMAINDER: {
        // Defer a full sort while a cutoff or move-count limit is likely.
        // pickNextMove always advances past the examined move, even on a filter.
#ifdef USE_AVX512
        constexpr int LazyLimit = 8;
#else
        constexpr int LazyLimit = 2;
#endif
        if (mainPicked < LazyLimit && endMove - moves >= 16) {
            if (auto *next = pickNextMain(moves, endMove, curMove - 1)) {
                curMove = next;
                ++mainPicked;
                if (Pos move = pickNextMove<Next>(curMove + 1, []() { return true; }))
                    return move;
                goto top;
            }
        }
        fastPartialSort(moves, endMove, 0, ScoredMove::ScoreComparator {});
        curMove = moves + mainPicked;
        stage   = ALLMOVES;
        goto top;
    }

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
