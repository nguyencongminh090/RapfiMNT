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

}  // namespace

namespace Search {

/// LSD radix sort under ScoreComparator (PERF-01). Each move is packed into a 64-bit key:
/// [63:48] = 32767 - score (ascending key = descending score), [47:32] = pos ^ 0x8000 (ascending
/// key = ascending signed pos), [31:0] = the rawScore/policy union bits, carried but not sorted
/// on. Up to four stable 8-bit passes over bits 32..63; a pass whose digit is the same for every
/// key is skipped. Unlike introsort it has almost no data-dependent branches.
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
    uint16_t hist[4][256] = {};

    for (size_t i = 0; i < n; i++) {
        uint32_t unionBits;
        std::memcpy(&unionBits, reinterpret_cast<const char *>(&begin[i]) + 4, 4);
        uint32_t hi = (uint32_t(uint16_t(32767 - int(begin[i].score))) << 16)
                      | uint32_t(uint16_t(int16_t(begin[i].pos)) ^ 0x8000u);
        keys[i] = (uint64_t(hi) << 32) | unionBits;
        hist[0][hi & 255]++;
        hist[1][(hi >> 8) & 255]++;
        hist[2][(hi >> 16) & 255]++;
        hist[3][(hi >> 24) & 255]++;
    }

    uint64_t *src = keys, *dst = tmp;
    for (int pass = 0; pass < 4; pass++) {
        const int shift = 32 + 8 * pass;
        if (hist[pass][(src[0] >> shift) & 255] == n)
            continue;  // every key shares this digit: the pass would be the identity

        uint16_t offset[256], sum = 0;
        for (int d = 0; d < 256; d++) {
            offset[d] = sum;
            sum += hist[pass][d];
        }
        for (size_t i = 0; i < n; i++)
            dst[offset[(src[i] >> shift) & 255]++] = src[i];
        std::swap(src, dst);
    }

    for (size_t i = 0; i < n; i++) {
        const uint64_t k         = src[i];
        const uint32_t unionBits = uint32_t(k);
        ScoredMove    &m         = begin[i];
        m.pos   = Pos(int16_t(uint16_t(((k >> 32) & 0xFFFF) ^ 0x8000u)));
        m.score = Score(32767 - int((k >> 48) & 0xFFFF));
        std::memcpy(reinterpret_cast<char *>(&m) + 4, &unionBits, 4);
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
    return [=](ScoredMove &m) {
        int historyBonus = 0;
        if (bool(Type & MAIN_HISTORY) && historyScoring.mainHistory) {
            auto type    = board.pattern4(m.pos, self) >= H_FLEX3 ? HIST_ATTACK : HIST_QUIET;
            historyBonus = historyScoring.mainHistory->orderingBonus(self, m.pos, type);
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
ScoredMove *MovePicker::generateClassicalMain()
{
    const Color                       self = board.sideToMove();
    Evaluation::ClassicalPolicyScorer scorer(rule, board);
    auto        scoreMove = orderingScorer<ScoreType(MAIN_HISTORY | COUNTER_MOVE)>(self, false);
    ScoredMove *best      = moves;
    ScoredMove *out       = moves;
    Score       bestScore = std::numeric_limits<Score>::lowest();
    FOR_EVERY_CAND_POS(&board, pos)
    {
        ScoredMove &m = *out++;
        m.pos         = pos;
        m.rawScore    = classicalMoveScore(scorer, board, self, pos);
        scoreMove(m);
        // Candidates arrive in ascending Pos order, so the first equal score wins.
        if (m.score > bestScore) {
            bestScore = m.score;
            best      = &m;
        }
    }
    endMove = out;
    // A short insertion sort keeps the original first move if no score reaches zero.
    if (size_t(out - moves) <= InsertionSortLimit && bestScore < 0)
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
            && (!board.thisThread() || !board.thisThread()->evaluator)
#ifdef POLICY_TRAINING
            && (!board.thisThread() || !board.thisThread()->engine.policyTraceSession())
#endif
        ) {
            // Keep generation order intact so a second inspection can reproduce the entire tail.
            curMove = generateClassicalMain();
            if (endMove - moves <= 1) {
                stage = ALLMOVES;
                goto top;
            }
            stage = MAIN_REMAINDER;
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

    case MAIN_REMAINDER:
        fastPartialSort(moves, endMove, 0, ScoredMove::ScoreComparator {});
        curMove = moves + 1;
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

        scoreAllMoves<CLASSICAL_ONLY>();
        fastPartialSort(curMove, endMove, 0, ScoredMove::ScoreComparator {});
#ifdef POLICY_TRAINING
        capturePolicyTraceOrder();
#endif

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
