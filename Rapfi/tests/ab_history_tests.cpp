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

#include "../config.h"
#include "../search/ab/searcher.h"
#include "../search/ab/searchstack.h"
#include "../search/searchconfig.h"
#include "../search/searchengine.h"
#include "testutil.h"

#include <cassert>
#include <initializer_list>

namespace {

using namespace Search;
using namespace Search::AB;

constexpr Pos   Target(7, 7);
constexpr Pos   Quiet(3, 3);
constexpr Value Beta = Value(100);

struct Fixture
{
    SearchConfig saved = SearchCfg;
    SearchEngine engine;
    SearchStack  stack {nullptr, 0};

    Fixture(Rule                       rule  = FREESTYLE,
            std::initializer_list<Pos> moves = {Pos(5, 7), Pos(0, 0), Pos(6, 7), Pos(0, 2)})
    {
        SearchCfg.ttAttackHistory   = true;
        SearchCfg.strongCutoffBonus = true;
        engine.ctx.options.rule     = {rule, GameRule::FREEOPEN};
        engine.setNumThreads(1);
        engine.waitForIdle();
        engine.main()->clear();
        auto position = std::make_unique<Board>(15);
        position->newGame(rule);
        for (Pos move : moves)
            position->move(rule, move);
        engine.main()->setBoardAndEvaluator(*position);
    }

    ~Fixture() { SearchCfg = saved; }

    Board         &board() { return *engine.main()->board; }
    ABSearchData  &data() { return *engine.main()->searchDataAs<ABSearchData>(); }
    HistoryTracker tracker() { return {board(), &stack}; }

    void expect(Pos move, MoveHistoryType type, int delta)
    {
        auto &history = data().mainHistory;
        auto &raw     = history[board().sideToMove()][move];
        assert(raw[type].get() == delta);
        assert(raw[type == HIST_ATTACK ? HIST_QUIET : HIST_ATTACK].get() == 0);
        auto rows = history.continuationRows(board());
        assert(rows.reply[move.moveIndex()].get() == delta);
        assert(rows.followUp[move.moveIndex()].get() == delta);
    }
};

void updateTTMoveStats_attackFailHigh_rewardsAttackOnce()
{
    Fixture f;
    f.tracker().updateTTMoveStats(3, Target, Beta, Beta);

    assert(f.board().pattern4(Target, BLACK) == H_FLEX3);
    f.expect(Target, HIST_ATTACK, 394);
    assert(!f.stack.isKiller(Target));
    assert(f.data().counterMoveHistory[WHITE][f.board().getLastMove().moveIndex()].get().first
           == Pos::NONE);
}

void updateTTMoveStats_attackFailLow_penalizesAttackOnce()
{
    Fixture f(STANDARD);
    f.tracker().updateTTMoveStats(3, Target, Beta - 1, Beta);

    f.expect(Target, HIST_ATTACK, -349);
    assert(!f.stack.isKiller(Target));
}

void updateTTMoveStats_quietMove_preservesKillerBehavior()
{
    Fixture f;
    f.stack.setKiller(Target);
    f.tracker().updateTTMoveStats(3, Quiet, Value(500), Beta);

    f.expect(Quiet, HIST_QUIET, 394);
    assert(f.stack.killers[0] == Quiet && f.stack.killers[1] == Target);
}

void updateTTMoveStats_quietFailLow_preservesKiller()
{
    Fixture f;
    f.stack.setKiller(Target);
    f.tracker().updateTTMoveStats(3, Quiet, Beta - 1, Beta);

    f.expect(Quiet, HIST_QUIET, -394);
    assert(f.stack.killers[0] == Target && !f.stack.isKiller(Quiet));
}

void updateTTMoveStats_passOrOccupied_skipsHistory()
{
    for (Pos move : {Pos::NONE, Pos::PASS, Pos(6, 7), Pos(15, 7)}) {
        Fixture f;
        f.stack.setKiller(Target);
        f.stack.setKiller(Quiet);
        f.tracker().updateTTMoveStats(3, move, Beta, Beta);

        assert(f.stack.killers[0] == Quiet && f.stack.killers[1] == Target);
        f.expect(Pos(6, 7), HIST_QUIET, 0);
    }
}

void updateTTMoveStats_opponentFive_skipsAttack()
{
    Fixture f(FREESTYLE, {{5, 7}, {3, 1}, {6, 7}, {4, 1}, {0, 0}, {5, 1}, {0, 2}, {6, 1}});
    f.tracker().updateTTMoveStats(3, Target, Beta, Beta);

    assert(f.board().p4Count(WHITE, A_FIVE) && f.board().pattern4(Target, BLACK) >= H_FLEX3);
    f.expect(Target, HIST_ATTACK, 0);
}

void updateTTMoveStats_opponentFlexFour_allowsAttack()
{
    Fixture f(FREESTYLE, {{5, 7}, {3, 1}, {6, 7}, {4, 1}, {0, 0}, {5, 1}});
    f.tracker().updateTTMoveStats(3, Target, Beta, Beta);

    assert(f.board().p4Count(WHITE, B_FLEX4));
    f.expect(Target, HIST_ATTACK, 394);
}

void updateTTMoveStats_forbiddenBlackMove_skipsAttack()
{
    Fixture f(RENJU, {{5, 7}, {0, 0}, {6, 7}, {0, 2}, {7, 5}, {0, 4}, {7, 6}, {2, 12}});
    f.tracker().updateTTMoveStats(3, Target, Beta, Beta);

    assert(!f.board().p4Count(WHITE, B_FLEX4) && !f.board().p4Count(WHITE, A_FIVE));
    assert(f.board().checkForbiddenPoint(Target));
    f.expect(Target, HIST_ATTACK, 0);
    assert(!f.stack.isKiller(Target));
}

void updateTTMoveStats_legalBlackThreat_rewardsAttack()
{
    Fixture f(RENJU);
    f.tracker().updateTTMoveStats(3, Target, Value(500), Beta);

    assert(!f.board().checkForbiddenPoint(Target));
    f.expect(Target, HIST_ATTACK, 340);
}

void updateTTMoveStats_falseForbiddenBlack_preservesQuietBucket()
{
    // The horizontal three can only open at (4,7), which would make a double four.
    Fixture f(RENJU,
              {{5, 7},
               {0, 0},
               {6, 7},
               {0, 2},
               {7, 5},
               {0, 4},
               {7, 6},
               {2, 12},
               {4, 4},
               {14, 14},
               {4, 5},
               {14, 12},
               {4, 6},
               {9, 7}});
    f.tracker().updateTTMoveStats(3, Target, Beta, Beta);

    assert(!f.board().p4Count(WHITE, B_FLEX4) && !f.board().p4Count(WHITE, A_FIVE));
    assert(f.board().pattern4(Target, BLACK) == FORBID && !f.board().checkForbiddenPoint(Target));
    f.expect(Target, HIST_QUIET, 340);
    assert(f.stack.isKiller(Target));
}

void updateTTMoveStats_whiteFour_rewardsAttack()
{
    Fixture f(RENJU, {{0, 0}, {4, 7}, {0, 2}, {5, 7}, {0, 4}, {6, 7}, {0, 6}});
    f.tracker().updateTTMoveStats(3, Target, Beta, Beta);

    assert(f.board().pattern4(Target, WHITE) == B_FLEX4);
    f.expect(Target, HIST_ATTACK, 340);
}

void updateTTMoveStats_shallowThreat_neverReversesSign()
{
    for (int sign : {-1, 1}) {
        Fixture f;
        f.tracker().updateTTMoveStats(1, Target, Beta + sign, Beta);

        f.expect(Target, HIST_ATTACK, sign);
    }
}

void updateTTMoveStats_disabled_skipsAttack()
{
    Fixture f;
    SearchCfg.ttAttackHistory = false;
    f.tracker().updateTTMoveStats(3, Target, Value(500), Beta);

    f.expect(Target, HIST_ATTACK, 0);
}

void updateBestmoveStats_marginAtThreshold_usesNormalBonus()
{
    Fixture f;
    f.tracker().updateBestmoveStats(1.5f, Target, Value(200), Beta, false);

    f.expect(Target, HIST_ATTACK, 49);
}

void updateBestmoveStats_strongCutoff_addsOnePly()
{
    Fixture f;
    SearchCfg.ttAttackHistory = false;
    f.tracker().updateBestmoveStats(1.5f, Target, Value(201), Beta, false);

    f.expect(Target, HIST_ATTACK, 264);
    assert(f.data().counterMoveHistory[WHITE][f.board().getLastMove().moveIndex()].get().first
           == Target);
}

void updateBestmoveStats_shallowNode_usesNormalBonus()
{
    for (Depth depth : {0.5f, 1.0f, 1.49f}) {
        Fixture f;
        f.tracker().updateBestmoveStats(depth, Target, Value(500), Beta, false);

        f.expect(Target, HIST_ATTACK, int(29 * depth * depth + 99 * depth - 164));
    }
}

void updateBestmoveStats_balanceRoot_preservesRawValue()
{
    Fixture f;
    f.engine.ctx.options.balanceMode = SearchOptions::BALANCE_TWO;
    const Value raw                  = Value(500);
    f.tracker().updateBestmoveStats(3, Target, raw, Beta, true);

    f.expect(Target, HIST_ATTACK, 394);
}

void updateBestmoveStats_mateAgainstInfinity_usesNormalBonus()
{
    Fixture f;
    f.tracker().updateBestmoveStats(5, Target, mate_in(6), VALUE_INFINITE, false);

    f.expect(Target, HIST_ATTACK, 1056);
}

void updateBestmoveStats_deepCutoff_capsBonus()
{
    Fixture f;
    f.tracker().updateBestmoveStats(16, Target, mate_in(6), Beta, false);

    f.expect(Target, HIST_ATTACK, 8927);
}

void updateBestmoveStats_disabled_usesNormalBonus()
{
    Fixture f;
    SearchCfg.strongCutoffBonus = false;
    f.tracker().updateBestmoveStats(3, Target, Value(500), Beta, false);

    f.expect(Target, HIST_ATTACK, 394);
}

void updateBestmoveStats_strongCutoff_scalesPenalties()
{
    Fixture f;
    auto    tracker       = f.tracker();
    f.stack.moveP4[BLACK] = H_FLEX3;
    tracker.addSearchedMove(Target, Pos::NONE);
    f.stack.moveP4[BLACK] = NONE;
    tracker.addSearchedMove(Pos(3, 4), Pos::NONE);
    tracker.updateBestmoveStats(1.5f, Quiet, Value(201), Beta, false);

    f.expect(Quiet, HIST_QUIET, 264);
    f.expect(Target, HIST_ATTACK, -264);
    f.expect(Pos(3, 4), HIST_QUIET, -264);
}

void historyStats_vcn_keepsOriginalDepthAndBuckets()
{
    Fixture f;
    f.engine.ctx.options.vcnMode.n = VCNLevel::VC3;
    f.tracker().updateTTMoveStats(3, Target, Value(500), Beta);
    f.tracker().updateBestmoveStats(3, Quiet, Value(500), Beta, false);

    f.expect(Target, HIST_ATTACK, 0);
    f.expect(Quiet, HIST_QUIET, 394);
}

void update_validPredecessors_updatesBothRowsOnce()
{
    Fixture f;
    auto   &history = f.data().mainHistory;
    history.update(f.board(), Target, HIST_ATTACK, 394);

    f.expect(Target, HIST_ATTACK, 394);
    auto rows = history.continuationRows(f.board());
    assert(history.orderingBonus(BLACK, Target, HIST_ATTACK, rows)
           == 394 * 492 / 65536 + 788 * 492 / 65536);
}

void update_missingPredecessor_keepsPassRowZero()
{
    Fixture f(FREESTYLE, {Pos::PASS});
    auto   &history = f.data().mainHistory;
    history.update(f.board(), Target, HIST_ATTACK, 394);

    auto rows = history.continuationRows(f.board());
    assert(history[WHITE][Target][HIST_ATTACK].get() == 394);
    assert(rows.reply[Target.moveIndex()].get() == 0);
    assert(rows.followUp[Target.moveIndex()].get() == 0);
}

void update_onePredecessor_updatesReplyOnly()
{
    Fixture f(FREESTYLE, {Quiet});
    auto   &history = f.data().mainHistory;
    history.update(f.board(), Target, HIST_ATTACK, 394);

    auto rows = history.continuationRows(f.board());
    assert(rows.reply[Target.moveIndex()].get() == 394);
    assert(rows.followUp[Target.moveIndex()].get() == 0);
}

void readSearch_historySwitches_parseIndependently()
{
    for (bool attack : {false, true}) {
        const auto         saved = SearchCfg;
        std::istringstream in(
            attack ? "[search]\ntt_attack_history=true\nstrong_cutoff_bonus=false\n"
                   : "[search]\ntt_attack_history=false\nstrong_cutoff_bonus=true\n");
        bool ok = Config::loadConfig(in);

        assert(ok && SearchCfg.ttAttackHistory == attack && SearchCfg.strongCutoffBonus != attack);
        assert(!SearchConfig {}.ttAttackHistory && !SearchConfig {}.strongCutoffBonus);
        SearchCfg = saved;
    }
}

}  // namespace

void runABHistoryTests()
{
    RUN_TEST(updateTTMoveStats_attackFailHigh_rewardsAttackOnce);
    RUN_TEST(updateTTMoveStats_attackFailLow_penalizesAttackOnce);
    RUN_TEST(updateTTMoveStats_quietMove_preservesKillerBehavior);
    RUN_TEST(updateTTMoveStats_quietFailLow_preservesKiller);
    RUN_TEST(updateTTMoveStats_passOrOccupied_skipsHistory);
    RUN_TEST(updateTTMoveStats_opponentFive_skipsAttack);
    RUN_TEST(updateTTMoveStats_opponentFlexFour_allowsAttack);
    RUN_TEST(updateTTMoveStats_forbiddenBlackMove_skipsAttack);
    RUN_TEST(updateTTMoveStats_legalBlackThreat_rewardsAttack);
    RUN_TEST(updateTTMoveStats_falseForbiddenBlack_preservesQuietBucket);
    RUN_TEST(updateTTMoveStats_whiteFour_rewardsAttack);
    RUN_TEST(updateTTMoveStats_shallowThreat_neverReversesSign);
    RUN_TEST(updateTTMoveStats_disabled_skipsAttack);
    RUN_TEST(updateBestmoveStats_marginAtThreshold_usesNormalBonus);
    RUN_TEST(updateBestmoveStats_strongCutoff_addsOnePly);
    RUN_TEST(updateBestmoveStats_shallowNode_usesNormalBonus);
    RUN_TEST(updateBestmoveStats_balanceRoot_preservesRawValue);
    RUN_TEST(updateBestmoveStats_mateAgainstInfinity_usesNormalBonus);
    RUN_TEST(updateBestmoveStats_deepCutoff_capsBonus);
    RUN_TEST(updateBestmoveStats_disabled_usesNormalBonus);
    RUN_TEST(updateBestmoveStats_strongCutoff_scalesPenalties);
    RUN_TEST(historyStats_vcn_keepsOriginalDepthAndBuckets);
    RUN_TEST(update_validPredecessors_updatesBothRowsOnce);
    RUN_TEST(update_missingPredecessor_keepsPassRowZero);
    RUN_TEST(update_onePredecessor_updatesReplyOnly);
    RUN_TEST(readSearch_historySwitches_parseIndependently);
}
