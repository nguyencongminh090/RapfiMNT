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

#include "history.h"

#include "../../game/board.h"
#include "../searchconfig.h"
#include "../searchthread.h"
#include "searcher.h"
#include "searchstack.h"

#ifdef RAPFI_HISTORY_DIAGNOSTICS
    #include <cstdio>
#endif
#include <cstring>
#include <limits>

namespace {

#ifdef RAPFI_HISTORY_DIAGNOSTICS
// One fixed-node search per process. Report each active thread at exit, outside the clock.
thread_local struct HistoryCounters
{
    long long tt = 0, rewards = 0, penalties = 0, cutoffs = 0, first = 0, strong = 0;
    long long attackDelta = 0, quietDelta = 0;

    ~HistoryCounters()
    {
        std::fprintf(stderr,
                     "History tt=%lld rewards=%lld penalties=%lld cutoffs=%lld first=%lld "
                     "strong=%lld attackDelta=%lld quietDelta=%lld\n",
                     tt,
                     rewards,
                     penalties,
                     cutoffs,
                     first,
                     strong,
                     attackDelta,
                     quietDelta);
    }
} counters;
#endif

/// History and stats update bonus, based on depth
constexpr int statBonus(Rule rule, Depth d)
{
    constexpr int StatBonusQuadratic[RULE_NB] = {29, 24, 23};
    return std::min(static_cast<int>(StatBonusQuadratic[rule] * d * d + 99 * d - 164), 8927);
}

constexpr int MainHistoryAttackWeight[RULE_NB + 1] = {492, 531, 511, 520};
constexpr int MainHistoryQuietWeight[RULE_NB + 1]  = {265, 270, 270, 268};
constexpr int CounterMoveBonus[RULE_NB + 1]        = {38, 33, 31, 33};

constexpr int historyTableIndex(Rule rule, Color sideToMove)
{
    return int(rule) + (rule == RENJU ? int(sideToMove) : 0);
}

static_assert(std::numeric_limits<int>::max() >= 1LL * 10692 * 2048);

}  // namespace

namespace Search {

void MainHistory::clear(Rule rule)
{
    raw.init(0);
    continuations.init(0);
    std::memset(bonuses, 0, sizeof(bonuses));
    for (Color side : {BLACK, WHITE}) {
        const int table = historyTableIndex(rule, side);
        weights[side][HIST_ATTACK] = MainHistoryAttackWeight[table];
        weights[side][HIST_QUIET]  = MainHistoryQuietWeight[table];
    }
}

MainHistory::Rows MainHistory::continuationRows(const Board &board) const
{
    // The reserved pass row stays zero for missing moves and null moves.
    auto row = [&](int ply) {
        Pos prev = board.getRecentMove(ply);
        return continuations[ply][board.sideToMove()]
                            [board.isInBoard(prev) ? prev.moveIndex() : MAX_MOVES - 1];
    };
    return {row(0), row(1)};
}

void MainHistory::update(const Board &board, Pos pos, MoveHistoryType type, int bonus)
{
    const Color side  = board.sideToMove();
    auto       &entry = raw[side][pos][type];
#ifdef RAPFI_HISTORY_DIAGNOSTICS
    int before = entry.get();
#endif
    entry << bonus;
#ifdef RAPFI_HISTORY_DIAGNOSTICS
    (type == HIST_ATTACK ? counters.attackDelta : counters.quietDelta) += entry.get() - before;
#endif
    bonuses[side][pos][type] = int16_t(entry.get() * weights[side][type] / WeightScale);

    for (int ply : {0, 1}) {
        Pos prev = board.getRecentMove(ply);
        if (board.isInBoard(prev))
            continuations[ply][side][prev.moveIndex()][pos.moveIndex()] << bonus;
    }
}

}  // namespace Search

namespace Search::AB {

MoveHistoryScoring makeMoveHistoryScoring(Rule                      rule,
                                          Color                     sideToMove,
                                          const MainHistory        &mainHistory,
                                          const CounterMoveHistory &counterMoveHistory)
{
    int table = historyTableIndex(rule, sideToMove);
    return {&mainHistory, &counterMoveHistory, CounterMoveBonus[table]};
}

void HistoryTracker::addSearchedMove(Pos move, Pos currentBestMove)
{
    // A pass (VCN defender) has no cell to index the history tables with
    if (move == currentBestMove || move == Pos::PASS)
        return;

    Color self = board.sideToMove(), oppo = ~self;
    bool  oppo4 = board.p4Count(oppo, A_FIVE) || board.p4Count(oppo, B_FLEX4);

    if (searchStack->moveP4[self] >= H_FLEX3 && attackCount < MAX_ATTACKS)
        attacksSearched[attackCount++] = move;
    else if (!oppo4 && searchStack->moveP4[self] < H_FLEX3 && quietCount < MAX_QUIETS)
        quietsSearched[quietCount++] = move;
}

void HistoryTracker::updateBestmoveStats(Depth depth,
                                         Pos   bestMove,
                                         Value bestValue,
                                         Value beta,
                                         bool  balanceRoot)
{
    // A pass (VCN defender) has no cell to index the history tables with
    if (bestMove == Pos::PASS)
        return;

    Color    self = board.sideToMove(), oppo = ~self;
    bool     oppo5  = board.p4Count(oppo, A_FIVE);
    bool     oppo4  = oppo5 || board.p4Count(oppo, B_FLEX4);
    Pattern4 selfP4 = board.pattern4(bestMove, self);
    // The balance root compares utility, so its window cannot grade the raw score.
    const auto &options = board.thisThread()->options();
    const bool  strong  = SearchCfg.strongCutoffBonus && !balanceRoot && !options.vcnMode.enabled()
                        && depth >= 1.5f && int64_t(bestValue) > int64_t(beta) + 100;
    int bonus = statBonus(options.rule, strong ? depth + 1.0f : depth);
#ifdef RAPFI_HISTORY_DIAGNOSTICS
    if (!balanceRoot && bestValue >= beta) {
        ++counters.cutoffs;
        counters.first += searchStack->moveCount == 1;
        counters.strong += strong;
    }
#endif

    if (selfP4 >= H_FLEX3) {
        searchData->mainHistory.update(board, bestMove, HIST_ATTACK, bonus);
    }
    else if (!oppo4 && selfP4 < H_FLEX3) {
        updateQuietStats(bestMove, bonus);

        // Decrease stats for all the other played non-best quiet moves
        for (int i = 0; i < quietCount; i++)
            searchData->mainHistory.update(board, quietsSearched[i], HIST_QUIET, -bonus);
    }

    // Decrease stats for all the other played non-best attack moves
    for (int i = 0; i < attackCount; i++)
        searchData->mainHistory.update(board, attacksSearched[i], HIST_ATTACK, -bonus);

    // Update counter move history if last move is valid (not a pass)
    // Only update if last opponent move is not a four (otherwise we only have one possible reply)
    if (Pos lastMove = board.getLastMove(); !oppo5 && board.isInBoard(lastMove)) {
        searchData->counterMoveHistory[oppo][lastMove.moveIndex()] =
            std::make_pair(bestMove, selfP4);
    }
}

void HistoryTracker::updateTTMoveStats(Depth depth, Pos ttMove, Value ttValue, Value beta)
{
#ifdef RAPFI_HISTORY_DIAGNOSTICS
    ++counters.tt;
#endif
    // Pass and missing moves have no cell or history slot.
    if (!board.isInBoard(ttMove) || !board.isEmpty(ttMove))
        return;

    Color self = board.sideToMove(), oppo = ~self;
    if (board.p4Count(oppo, A_FIVE))
        return;

    Pattern4    selfP4  = board.pattern4(ttMove, self);
    const auto &options = board.thisThread()->options();
    int         bonus   = statBonus(options.rule, depth);
    if (SearchCfg.ttAttackHistory && !options.vcnMode.enabled()) {
        // FORBID sorts below H_FLEX3. Reject true fouls before the quiet path.
        if (options.rule == RENJU && self == BLACK && selfP4 == FORBID
            && board.checkForbiddenPoint(ttMove))
            return;
        if (selfP4 >= H_FLEX3) {
            // statBonus can be negative near the leaves.
            int magnitude = std::max(1, bonus);
#ifdef RAPFI_HISTORY_DIAGNOSTICS
            ++(ttValue >= beta ? counters.rewards : counters.penalties);
#endif
            searchData->mainHistory.update(board,
                                           ttMove,
                                           HIST_ATTACK,
                                           ttValue >= beta ? magnitude : -magnitude);
            return;
        }
    }

    if (selfP4 < H_FLEX3 && !board.p4Count(oppo, B_FLEX4)) {
        // Bonus for a quiet ttMove that fails high
        if (ttValue >= beta)
            updateQuietStats(ttMove, bonus);
        // Penalty for a quiet ttMove that fails low
        else
            searchData->mainHistory.update(board, ttMove, HIST_QUIET, -bonus);
    }
}

void HistoryTracker::updateQuietStats(Pos move, int bonus)
{
    searchData->mainHistory.update(board, move, HIST_QUIET, bonus);
    searchStack->setKiller(move);  // Update killer heuristic move
}

}  // namespace Search::AB
