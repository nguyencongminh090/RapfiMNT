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
#include "../eval/evaluator.h"
#include "../game/board.h"
#include "../search/ab/searcher.h"
#include "../search/searchconfig.h"
#include "../search/searchengine.h"
#include "testutil.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>
#include <vector>
#ifdef MULTI_THREADING
    #include <chrono>
    #include <condition_variable>
    #include <mutex>
    #include <thread>
#endif

namespace Command::GomocupProtocol {
extern std::unique_ptr<Board>        board;
extern Search::SearchOptions         options;
extern std::optional<CandidateRange> candRange;
extern std::optional<Time>           pendingIncrement;
extern Time                          freshBalance;
extern bool                          explicitDepth;
bool                                 runProtocol();
}  // namespace Command::GomocupProtocol

/// Private searcher steps that the pool tests call directly (SEARCH-28).
namespace Search::AB {
struct SearcherProbe
{
    static void     prepareRows(ABSearcher &s, SearchThread &th) { s.preparePvNodeCounters(th); }
    static uint64_t pvNodes(const ABSearcher &s, const SearchThread &th, const RootMove &move)
    {
        return s.pvNodesSearched(th, move);
    }
    static std::pair<uint64_t, uint64_t> share(const ABSearcher &s, const SearchThread &th)
    {
        const auto nodes = s.leaderShare(th);
        return {nodes.leader, nodes.total};
    }
    static int nextDepth(const ABSearcher &s, SearchEngine &pool, uint32_t id, int last)
    {
        return s.pickNextDepth(pool, id, last);
    }
    static SearchThread *vote(const ABSearcher &s, SearchEngine &pool)
    {
        return s.pickBestThread(pool);
    }
};
}  // namespace Search::AB

namespace {
namespace GP = Command::GomocupProtocol;
using namespace Search;
using namespace Search::AB;

const std::string win = "7,7,1\n0,0,2\n8,7,1\n0,2,2\n9,7,1\n0,4,2\n10,7,1\n0,6,2\nDONE\n";

struct Protocol
{
    ScopedCoutCapture output;
    Protocol()
    {
        Engine.waitForIdle();
        GP::options = {};
        GP::board   = std::make_unique<Board>(15);
        GP::board->newGame(FREESTYLE);
        GP::pendingIncrement.reset();
        GP::freshBalance  = 0;
        GP::explicitDepth = false;
        GP::candRange.reset();
        GP::options.setTimeControl(10000, 10000);
    }
    ~Protocol()
    {
        GP::options = {};
        GP::board.reset();
        GP::candRange.reset();
        GP::pendingIncrement.reset();
        GP::freshBalance  = 0;
        GP::explicitDepth = false;
    }
    SearchOptions send(std::string input)
    {
        ScopedCin stream(input);
        while (!GP::runProtocol())
            Engine.waitForIdle();
        return Engine.ctx.options;
    }
};

void getOption_incrementBeforeSetup_survivesUntilFirstSearch()
{
    Protocol p;
    auto o = p.send("INFO TIME_INCREMENT 100\nSTART 15\nINFO RULE 1\nINFO TIME_LEFT 9000\nBOARD\n"
                    + win);
    assert(o.increment == 100 && o.gameBalance == 9000 && !GP::pendingIncrement);
}
void getOption_zeroIncrement_disablesPlan()
{
    Protocol p;
    GP::options.increment = 100;
    auto o                = p.send("INFO TIME_INCREMENT 0\nBOARD\n" + win);
    assert(o.increment == 0);
}
void getOption_negativeIncrement_disablesPlan()
{
    Protocol p;
    GP::options.increment = 100;
    auto o                = p.send("INFO TIME_INCREMENT -1\nBOARD\n" + win);
    assert(o.increment == 0);
}
void getOption_malformedClock_keepsPreviousSetting()
{
    Protocol p;
    auto o = p.send("INFO TIME_INCREMENT 50\nINFO TIME_LEFT 900\nINFO TIME_INCREMENT 12 x\nINFO "
                    "TIME_LEFT 9223372036854775808\nINFO MAX_DEPTH q\nBOARD\n"
                    + win);
    assert(o.increment == 50 && o.gameBalance == 900
           && p.output.str().find("ERROR") != std::string::npos);
}
void getOption_balanceBeforeTimeouts_preservedForPlanning()
{
    Protocol p;
    auto o = p.send("INFO TIME_LEFT 900\nINFO TIMEOUT_MATCH 5000\nINFO TIMEOUT_TURN 5000\nBOARD\n"
                    + win);
    assert(o.gameBalance == 900 && o.timeLeft == 5000);
}
void start_activeIncrement_cleared()
{
    Protocol p;
    GP::options.increment = 100;
    auto o                = p.send("INFO TIME_LEFT 900\nSTART 15\nBOARD\n" + win);
    assert(!o.increment && !o.gameBalance);
}
void restart_pendingIncrement_survives()
{
    Protocol p;
    auto     o = p.send("INFO TIME_INCREMENT 40\nRESTART\nBOARD\n" + win);
    assert(o.increment == 40);
}
void restart_consumedBalance_notFresh()
{
    Protocol p;
    p.send("INFO TIME_INCREMENT 12\nINFO TIME_LEFT 900\nBOARD\n" + win);
    auto o = p.send("RESTART\nBOARD\n" + win);
    assert(!o.gameBalance && !o.increment);
}
void getOption_ruleOrOpeningChange_resetsActiveIncrement()
{
    for (auto rule : {"1", "5"}) {
        Protocol p;
        GP::options.increment = 100;
        p.send(std::string("INFO TIME_LEFT 900\nINFO RULE ") + rule + "\n");
        assert(!GP::options.increment && !GP::freshBalance);
    }
}
void think_freshBalance_consumedOnce()
{
    Protocol p;
    auto     o = p.send("INFO TIME_LEFT 888\nBOARD\n" + win);
    assert(o.gameBalance == 888 && !GP::freshBalance);
}
void think_deductedBalance_notFresh()
{
    Protocol p;
    p.send("INFO TIME_INCREMENT 13\nINFO TIME_LEFT 888\nBOARD\n" + win);
    auto o = p.send("BOARD\n" + win);
    assert(!o.gameBalance && o.increment == 13);
}
void think_unlimitedBalance_keepsSentinel()
{
    Protocol p;
    p.send("INFO TIME_LEFT 2147483647\nBOARD\n" + win);
    assert(GP::options.timeLeft == INT64_MAX);
}
void think_explicitDefaultDepthOrCandidate_excluded()
{
    for (auto key : {"MAX_DEPTH 99", "START_DEPTH 2", "CAUTION_FACTOR 5"}) {
        Protocol p;
        auto     o =
            p.send(std::string("INFO ") + key + "\nSTART 15\nINFO TIME_LEFT 888\nBOARD\n" + win);
        assert(!o.gameBalance);
    }
}
void begin_freshReport_marksPlay()
{
    Protocol p;
    auto     o = p.send("INFO TIME_LEFT 50\nBEGIN\n");
    assert(o.gameBalance == 50);
}
void turn_previousSwap_usesCurrentIntent()
{
    Protocol p;
    GP::options.swapable = true;
    auto o               = p.send("INFO TIME_LEFT 50\nTURN 7,7\n");
    assert(!o.swapable && o.gameBalance == 50);
}
void getPosition_boardKeepsFreshBalance()
{
    Protocol p;
    auto     o = p.send("INFO TIME_LEFT 888\nINFO RULE 0\nBOARD\n" + win);
    assert(o.gameBalance == 888);
}
void nbest_singlePv_stillAnalysis()
{
    Protocol p;
    auto     o = p.send("YXBOARD\n" + win + "INFO TIME_LEFT 888\nYXNBEST 1\n");
    assert(o.timeLimit && o.multiPV == 1 && !o.gameBalance && !GP::freshBalance);
}
void analyzeMoves_timedWhitelist_stillAnalysis()
{
    Protocol p;
    auto     o = p.send("YXBOARD\n" + win + "INFO TIME_LEFT 888\nYXANALZ\n6,7\nDONE\n");
    assert(!o.gameBalance && o.rootMovesWhitelist.size() == 1);
}
void searchDefend_timed_stillAnalysis()
{
    Protocol p;
    auto     o = p.send("YXBOARD\n" + win + "INFO TIME_LEFT 888\nYXSEARCHDEFEND\n");
    assert(!o.gameBalance && o.multiPV > 1);
}
void balance_timed_stillAnalysis()
{
    Protocol p;
    auto     o = p.send("YXBOARD\n" + win + "INFO TIME_LEFT 888\nYXBALANCEONE 0\n");
    assert(!o.gameBalance && o.balanceMode == SearchOptions::BALANCE_ONE);
}
void searchVCN_timed_stillAnalysis()
{
    Protocol p;
    auto     o = p.send("YXBOARD\n" + win + "INFO TIME_LEFT 888\nYXVCN 3\n");
    assert(!o.gameBalance && o.vcnMode.enabled());
}
void swap2board_swapDecision_stillAnalysis()
{
    Protocol p;
    GP::options.increment = 100;
    auto o                = p.send("INFO TIME_LEFT 888\nSWAP2BOARD\n" + win);
    assert(!o.gameBalance && !o.increment && o.swapable);
}

SearchOptions game()
{
    SearchOptions o;
    o.setTimeControl(10000, 10000);
    o.gameBalance = 10000;
    return o;
}
/// Each change alone makes a game move ineligible, whatever the number of workers.
void (*const Excluded[])(SearchOptions &) = {
    [](SearchOptions &o) { o.gameBalance = 0; },
    [](SearchOptions &o) { o.gameBalance = -1; },
    [](SearchOptions &o) { o.gameBalance = INT64_MAX; },
    [](SearchOptions &o) { o.timeLimit = false; },
    [](SearchOptions &o) { o.turnTime = 999; },
    [](SearchOptions &o) { o.turnTime = o.matchTime = 0; },
    [](SearchOptions &o) { o.maxNodes = 1; },
    [](SearchOptions &o) { o.maxDepth--; },
    [](SearchOptions &o) { o.startDepth++; },
    [](SearchOptions &o) { o.multiPV = 2; },
    [](SearchOptions &o) { o.strengthLevel = 99; },
    [](SearchOptions &o) { o.pondering = true; },
    [](SearchOptions &o) { o.vcnMode.n = VCNLevel::VC2; },
    [](SearchOptions &o) { o.swapable = true; },
    [](SearchOptions &o) { o.rule.opRule = GameRule::SWAP2; },
    [](SearchOptions &o) { o.balanceMode = SearchOptions::BALANCE_TWO; },
    [](SearchOptions &o) { o.blockMoves.emplace_back(7, 7); },
    [](SearchOptions &o) { o.rootMovesWhitelist.emplace_back(7, 7); },
};
constexpr ClockContext native {1, true, false, false};
void                   useGameClock_ordinaryMove_true()
{
    auto o = game();
    assert(useGameClock(o, native));
}
void useGameClock_analysisOrExplicitLimits_false()
{
    for (auto change : Excluded) {
        auto o = game();
        change(o);
        assert(!useGameClock(o, native));
    }
}
void useGameClock_nonstandardSearch_false()
{
    auto o = game();
    for (ClockContext c : {ClockContext {2, true, false, false},
                           {1, false, false, false},
                           {1, true, true, false},
                           {1, true, false, true}})
        assert(!useGameClock(o, c));
    const int old            = SearchCfg.maxSearchDepth;
    SearchCfg.maxSearchDepth = 42;
    const bool eligible      = useGameClock(o, native);
    SearchCfg.maxSearchDepth = old;
    assert(!eligible);
}
void clearData_newRoot_clearsGameClock()
{
    SearchEngine engine;
    engine.setNumThreads(1);
    engine.waitForIdle();
    auto &sd     = *engine.main()->searchDataAs<ABSearchData>();
    sd.gameClock = true;
    sd.clearData(*engine.main());
    assert(!sd.gameClock);
}
void searchMain_freshBalance_preservesLegacyBudget()
{
    Protocol p;
    p.send("INFO TIME_LEFT 900\nINFO TIMEOUT_TURN 100\nINFO TIMEOUT_MATCH 100\nTURN 7,7\n");
    assert(Engine.ctx.timectl.maximum() == 0);
}

// A deterministic evaluator lets the full worker and root loop run without external weights.
struct UniformEvaluator : Evaluation::Evaluator
{
    using Evaluator::Evaluator;
    void                  initEmptyBoard() override {}
    Evaluation::ValueType evaluateValue(const Board &, Evaluation::AccLevel) override
    {
        return Evaluation::ValueType(Value(42));
    }
    void evaluatePolicy(const Board              &board,
                        Evaluation::PolicyBuffer &policy,
                        Evaluation::AccLevel) override
    {
        for (int i = 0; i < board.cellCount(); ++i)
            policy(i) = 0;
    }
};

struct ClockSearch
{
    ScopedCoutCapture capture;
    TimeConfig        savedTime   = TimeCfg;
    SearchConfig      savedSearch = SearchCfg;
    std::atomic<Time> clock {0};
    SearchEngine      engine;
    Board             board {15};
    SearchOptions     opts = game();

    ClockSearch()
    {
        SearchCfg.numIterationAfterMate         = 1;
        SearchCfg.numIterationAfterSingularRoot = 1;
        TimeCfg                                 = {};
        TimeCfg.onePassBlock                    = true;
        board.newGame(FREESTYLE);
        // White wins only on (4,0).
        for (Pos p : {Pos(7, 7),
                      Pos(0, 0),
                      Pos(3, 6),
                      Pos(1, 0),
                      Pos(9, 9),
                      Pos(2, 0),
                      Pos(12, 6),
                      Pos(3, 0)})
            board.move(FREESTYLE, p);
        opts.disableOpeningQuery = true;
        engine.setNumThreads(1);
        engine.setupEvaluator([](int size, Rule rule, auto) {
            return std::make_unique<UniformEvaluator>(size, rule);
        });
        engine.clear(true);
        engine.ctx.timectl.testElapsed = 0;
    }
    ~ClockSearch()
    {
        TimeCfg   = savedTime;
        SearchCfg = savedSearch;
    }
    ABSearchData &sd() { return *engine.main()->searchDataAs<ABSearchData>(); }
    ABSearcher   &ab() { return *static_cast<ABSearcher *>(engine.searcher()); }
    /// Read the time from `clock`, which the test and any worker may move during a search.
    void setNow(Time ms)
    {
        clock                          = ms;
        engine.ctx.timectl.testElapsed = -1;
        engine.ctx.timectl.testNow     = &clock;
    }
    void run()
    {
        engine.startThinking(board, opts);
        engine.waitForIdle();
    }
};

void readSearch_blockSwitch_defaultsOff()
{
    const auto         saved = TimeCfg;
    std::istringstream in("[search.timectl]\none_pass_block=true\n");
    bool               ok = Config::loadConfig(in);
    assert(ok && TimeCfg.onePassBlock && !TimeConfig {}.onePassBlock);
    TimeCfg = saved;
}

void search_uniqueForcedBlockWithOrWithoutIncrement_oneScoredPass()
{
    for (Time inc : {0, 100}) {
        ClockSearch f;
        f.opts.increment = inc;
        f.run();
        auto &root = f.engine.main()->rootMoves.front();
        assert(f.sd().completedDepth == 2 && root.previousValue == VALUE_NONE);
        assert(root.value != VALUE_NONE && root.value != -VALUE_INFINITE);
        assert(root.pv.front() == Pos(4, 0) && f.engine.ctx.bestMove == root.pv.front());
        assert(root.numNodes > 0 && !f.engine.ctx.startPonderAfterThinking);
    }
}
void search_uniqueForcedBlockFixedTurn_unchanged()
{
    ClockSearch f;
    f.opts.setTimeControl(1000, 0);
    f.run();
    assert(!f.sd().gameClock && f.sd().completedDepth > 2);
}
void search_uniqueForcedBlockVcn_unchanged()
{
    ClockSearch f;
    f.opts.vcnMode = {BLACK, VCNLevel::VC4};
    f.run();
    assert(!f.sd().gameClock && f.sd().completedDepth > 2);
}
void search_ownFiveOrTwoOpponentFives_unchanged()
{
    for (bool own : {false, true}) {
        Board b(15);
        b.newGame(FREESTYLE);
        for (int i = 0; i < 4; i++) {
            b.move(FREESTYLE, Pos(own ? i : i * 2, 7));
            b.move(FREESTYLE, Pos(i + !own, 0));
        }
        assert(b.p4Count(WHITE, A_FIVE) == (own ? 1 : 2));
        assert(!isUniqueBlock(b, RootMoves {Pos(4 + !own, 0)}));
    }
}
void search_singleRootWithoutFive_unchanged()
{
    Board board(15);
    board.newGame(FREESTYLE);
    assert(!isUniqueBlock(board, RootMoves {Pos(7, 7)}));
}
void isUniqueBlock_wrongSquareOrMultipleRoots_false()
{
    ClockSearch f;
    assert(!isUniqueBlock(f.board, RootMoves {Pos(5, 0)}));
    assert(!isUniqueBlock(f.board, RootMoves {Pos(4, 0), Pos(5, 0)}));
}
void isAmple_horizonBoundary_strictComparison()
{
    for (Time t : {1000, 1001}) {
        TimeControl tc;
        tc.init(100, 100, t, {4, 10});
        assert(tc.isAmple() == (t > 1000));
    }
}
void search_ampleClock_noBlockShortcut()
{
    ClockSearch f;
    f.opts.gameBalance = f.opts.timeLeft = 1000000;
    f.run();
    assert(f.engine.ctx.timectl.isAmple() && f.sd().completedDepth > 2);
}
void search_interruptedPass_noFabricatedCompletion()
{
    ClockSearch f;
    f.engine.ctx.timectl.testElapsed = 10000;
    f.ab().previousBestValue         = Value(11);
    f.run();
    assert(!f.sd().completedDepth && f.ab().previousBestValue == Value(11));
    assert(!f.engine.ctx.startPonderAfterThinking);
}
void search_block_followingTurnFeedbackValid()
{
    ClockSearch f;
    f.ab().previousTimeReduction = 1.25f;
    f.run();
    assert(f.ab().previousBestValue == f.engine.main()->rootMoves.front().value);
    assert(f.ab().previousTimeReduction == 1.0f);
}
void init_lowBalance_integerCutoff()
{
    for (Time bank : {210, 216, 217}) {
        TimeControl tc;
        tc.init(14000, 14000, bank, {6, 219});
        assert(tc.maximum() == (bank == 217 ? 1 : 0));
    }
}

void readSearch_incrementSwitch_defaultsOff()
{
    const auto         saved = TimeCfg;
    std::istringstream in("[search.timectl]\nincrement_plan=true\n");
    bool               ok = Config::loadConfig(in);
    assert(ok && TimeCfg.incrementPlan && !TimeConfig {}.incrementPlan && !TimeCfg.onePassBlock);
    TimeCfg = saved;
}

TimeControl planned(Rule rule = FREESTYLE,
                    Time bank = 10000,
                    Time inc  = 100,
                    int  ply  = 6,
                    int  left = 219,
                    Time turn = 10000)
{
    TimeControl tc;
    tc.init(turn, turn, bank, {ply, left});
    tc.planIncrement(rule, turn, bank, inc, {ply, left});
    return tc;
}

void planIncrement_eachRule_matchesReference()
{
    for (Rule rule : {FREESTYLE, STANDARD, RENJU}) {
        auto       early    = planned(rule);
        auto       mid      = planned(rule, 10000, 100, 52, 173);
        auto       late     = planned(rule, 10000, 100, 110, 115);
        auto       longGame = planned(rule, 60000, 600, 6, 219, 60000);
        const bool free     = rule == FREESTYLE;
        assert(early.optimum() == (free ? 983 : 888) && early.maximum() == (free ? 4020 : 3552));
        assert(mid.optimum() == (free ? 743 : 671) && late.optimum() == (free ? 493 : 445));
        assert(longGame.optimum() == (free ? 5990 : 5413)
               && longGame.maximum() == (free ? 24499 : 21652));
    }
}
void planIncrement_rounding_exactMillisecond()
{
    auto tc = planned(FREESTYLE, 55410, 100, 52, 173, 60000);
    assert(tc.optimum() == 3656);
}
void planIncrement_noIncrementOrAmple_fallsBack()
{
    for (auto bank : {10000, 1000000}) {
        TimeControl ref;
        ref.init(10000, 10000, bank, {6, 219});
        auto tc = planned(FREESTYLE, bank, bank == 10000 ? 0 : 100);
        assert(tc.optimum() == ref.optimum() && tc.maximum() == ref.maximum());
    }
}
void planIncrement_reserveBoundary_safe()
{
    for (Time bank : {30, 31, 210, 216, 217}) {
        auto tc = planned(FREESTYLE, bank);
        assert(tc.maximum() == (bank == 30 ? 0 : bank == 31 ? 1 : bank * 4 / 5 - 10));
        assert(tc.maximum() <= bank - 30 && tc.optimum() <= tc.maximum());
    }
    auto old                 = TimeCfg.turnTimeReserved;
    TimeCfg.turnTimeReserved = -1;
    auto tiny                = planned(FREESTYLE, 1);
    TimeCfg.turnTimeReserved = old;
    assert(tiny.maximum() == 0);
}
void planIncrement_twoAndThreePlies_capsCredits()
{
    TimeControl ref;
    ref.init(10000, 10000, 10000, {6, 2});
    auto two   = planned(FREESTYLE, 10000, 100, 6, 2);
    auto three = planned(FREESTYLE, 10000, 100, 6, 3);
    auto four  = planned(FREESTYLE, 10000, 100, 6, 4);
    assert(two.optimum() == ref.optimum() && two.maximum() == ref.maximum());
    assert(three.optimum() == 839 && three.maximum() == 3431 && four.optimum() == 839);
}
void planIncrement_aboveBase_capsTurn()
{
    auto tc                  = planned(STANDARD, 19000, 100000);
    auto old                 = TimeCfg.turnTimeReserved;
    TimeCfg.turnTimeReserved = 0;
    auto extra               = planned(STANDARD, 19000, 100000);
    TimeCfg.turnTimeReserved = old;
    assert(tc.maximum() == 9970 && tc.optimum() == 9970);
    assert(extra.maximum() == 9990 && extra.optimum() == 9990);
}
void planIncrement_extremeInputs_noOverflow()
{
    const Time bank = INT64_MAX - 1;
    auto       tc   = planned(RENJU, bank, INT64_MAX, 6, 219, INT64_MAX);
    assert(tc.maximum() == 7378697629483820634LL && tc.optimum() == tc.maximum());
}
void init_unlimitedOrLargeTimes_noOverflow()
{
    TimeControl tc;
    tc.init(INT64_MAX, 0, 0, {224, 1});
    assert(tc.maximum() == INT64_MAX - 30 && tc.optimum() <= tc.maximum());
}
void clockBudget_extremeTimes_saturates()
{
    TimeControl tc;
    tc.init(INT64_MAX, INT64_MAX, INT64_MAX, {1, 1});
    assert(tc.maximum() == INT64_MAX - 30 && !tc.isAmple());
}
void searchMain_maxMovesBeforeFullBoard_limitsCredits()
{
    ClockSearch f;
    TimeCfg.incrementPlan = true;
    f.opts.increment      = 100;
    f.opts.maxMoves       = f.board.nonPassMoveCount() + 3;
    f.run();
    assert(f.engine.ctx.timectl.optimum() == 836 && f.engine.ctx.timectl.maximum() == 3419);
}
void searchMain_reportBeforeTimeouts_usesReportedBank()
{
    ClockSearch f;
    TimeCfg.incrementPlan = true;
    f.opts.increment      = 100;
    f.opts.gameBalance    = 9000;
    f.run();
    assert(f.engine.ctx.timectl.optimum() == 896 && f.engine.ctx.timectl.maximum() == 3664);
}
using Iter = TimeControl::IterParams;
void expectStop(TimeControl tc, Iter iter, Time ms)
{
    float reduction = 0;
    tc.testElapsed  = ms - 1;
    bool before     = tc.checkStop(iter, reduction);
    tc.testElapsed  = ms;
    bool at         = tc.checkStop(iter, reduction);
    assert(!before && at);
}
void init_afterIncrement_resetsSchedule()
{
    auto tc = planned();
    tc.init(10000, 10000, 10000, {6, 219});
    float reduction = 0;
    tc.testElapsed  = 0;
    tc.checkStop({8, 4, VALUE_ZERO, VALUE_ZERO, 1, 0}, reduction);
    assert(std::abs(reduction - 1.05f) < 0.00001f);
}
void checkStop_mctsAfterReset_usesOptimum()
{
    auto tc = planned();
    tc.init(1000, 0, 0, {6, 219});
    tc.testElapsed = tc.optimum() - 1;
    bool before    = tc.checkStop();
    tc.testElapsed++;
    assert(!before && tc.checkStop());
}
void checkStop_missingOrMateScore_neutralFallingFactor()
{
    for (Value score : {VALUE_NONE, VALUE_MATE_IN_MAX_PLY, -VALUE_MATE_IN_MAX_PLY}) {
        expectStop(planned(), {6, 6, score, VALUE_ZERO, 1, 0}, 743);
        expectStop(planned(), {6, 6, VALUE_ZERO, score, 1, 0}, 743);
    }
    expectStop(planned(STANDARD), {6, 6, VALUE_ZERO, VALUE_ZERO, 1, 0}, 639);
}
void checkStop_dominantMoveAtThreshold_strictComparison()
{
    expectStop(planned(), {6, 2, VALUE_ZERO, VALUE_ZERO, 1, 0, 88, 100}, 663);
    expectStop(planned(), {6, 2, VALUE_ZERO, VALUE_ZERO, 1, 0, 89, 100}, 563);
    expectStop(planned(), {5, 1, VALUE_ZERO, VALUE_ZERO, 1, 0, 89, 100}, 663);
    expectStop(planned(), {6, 3, VALUE_ZERO, VALUE_ZERO, 1, 0, 89, 100}, 681);
    expectStop(planned(), {6, 2, VALUE_ZERO, VALUE_ZERO, 1, 0, 0, 0}, 663);
}
void checkStop_stabilityAndChanges_matchReference()
{
    expectStop(planned(), {14, 2, VALUE_ZERO, VALUE_ZERO, 1, 0}, 546);
    expectStop(planned(), {15, 2, VALUE_ZERO, VALUE_ZERO, 1, 0}, 546);
    expectStop(planned(), {6, 6, VALUE_ZERO, VALUE_ZERO, 1, 2}, 1857);
    expectStop(planned(), {6, 6, VALUE_ZERO, VALUE_ZERO, 4, 0}, 1003);
    expectStop(planned(), {6, 6, VALUE_ZERO, Value(10), 1, 0}, 787);
    expectStop(planned(), {6, 6, VALUE_ZERO, Value(120), 1, 0}, 1226);
    expectStop(planned(), {6, 6, Value(120), VALUE_ZERO, 1, 0}, 408);
}
void checkStop_softTarget_neverAboveMaximum()
{
    expectStop(planned(), {6, 6, VALUE_ZERO, Value(120), 4, 2}, 4020);
}
void init_ordinaryNegativeReserve_preservesConfiguredOffset()
{
    const int old            = TimeCfg.turnTimeReserved;
    TimeCfg.turnTimeReserved = -5;
    TimeControl tc;
    tc.init(1000, 0, 0, {6, 219});
    TimeCfg.turnTimeReserved = old;
    assert(tc.maximum() == 1005);
}

void checkStop_simulatedClock_noOverdraft()
{
    Time bank = 10000;
    for (int ply = 6; ply < 225; ply += 2) {
        auto tc        = planned(FREESTYLE, bank, 100, ply, 225 - ply);
        tc.testElapsed = tc.maximum();
        ABSearcher ab;
        assert(ab.checkTimeupCondition(tc) && tc.maximum() < bank);
        bank -= tc.maximum();
        bank += 100;
    }
}

void readSearch_halfPlySwitch_defaultsOff()
{
    const auto         saved = TimeCfg;
    std::istringstream in("[search.timectl]\nhalf_ply=true\n");
    bool               ok = Config::loadConfig(in);
    assert(ok && TimeCfg.halfPly && !TimeConfig {}.halfPly && !TimeCfg.incrementPlan);
    TimeCfg = saved;
}

struct PassSearch : ClockSearch
{
    std::vector<Depth>    inputs;
    std::vector<int>      reported, completed;
    std::vector<uint64_t> nodes;
    Depth                 interrupt = 0;

    PassSearch()
    {
        TimeCfg.onePassBlock   = false;
        TimeCfg.incrementPlan  = true;
        TimeCfg.halfPly        = true;
        opts.increment         = 100;
        sd().observeAspiration = [this](uint32_t, Depth depth) {
            inputs.push_back(depth);
            reported.push_back(sd().rootDepth);
            completed.push_back(sd().completedDepth);
            nodes.push_back(engine.main()->rootMoves.front().numNodes);
            if (depth == interrupt)
                engine.stopThinking();
        };
    }
};

void aspirationSearch_halfStep_observesFraction()
{
    PassSearch f;
    f.run();
    assert(f.inputs.size() == 3 && f.inputs[1] == 2.5f);
    assert(f.nodes[1] > 0 && f.nodes[2] > f.nodes[1]);
}
void search_halfPlySteps_passesFractionalDepthToAspiration()
{
    PassSearch f;
    SearchCfg.numIterationAfterSingularRoot = 2;
    f.run();
    assert(f.inputs == std::vector<Depth>({2, 2.5f, 3, 3.5f, 4}));
}
void search_halfPlySteps_reportsCompletedWholeDepths()
{
    PassSearch f;
    f.run();
    assert(f.reported == std::vector<int>({2, 2, 3}));
    assert(f.completed == std::vector<int>({0, 2, 2}) && f.sd().completedDepth == 3);
}
void search_halfStepInterrupted_keepsLastCompletion()
{
    PassSearch f;
    f.interrupt = 2.5f;
    f.run();
    assert(f.inputs.size() == 2 && f.sd().completedDepth == 2);
    assert(!f.engine.ctx.startPonderAfterThinking);
}
void elapsedPlies_halfStart_truncatesDifference()
{
    assert(elapsedPlies(6, 2.5f) == 3 && elapsedPlies(6.5f, 2.5f) == 4);
}
void search_halfPlyChange_countsStableWholePlies()
{
    PassSearch f;
    SearchCfg.numIterationAfterSingularRoot = 2;
    f.interrupt                             = 3.5f;
    f.run();
    assert(f.sd().completedDepth == 3 && std::abs(f.ab().previousTimeReduction - 1.03f) < 1e-6f);
}
void search_mateAndSingularStops_useElapsedPlies()
{
    for (bool mate : {false, true}) {
        PassSearch f;
        if (mate) {
            f.board.newGame(FREESTYLE);
            for (int i = 0; i < 4; i++) {
                f.board.move(FREESTYLE, Pos(2 * i, 7));
                f.board.move(FREESTYLE, Pos(i + 1, 0));
            }
            SearchCfg.numIterationAfterSingularRoot = 4;
        }
        f.run();
        assert(f.inputs.size() == 3 && f.inputs.back() == 3);
        assert((std::abs(f.ab().previousBestValue) >= VALUE_MATE_IN_MAX_PLY) == mate);
    }
}
void search_planFallback_keepsEligibleRootCadence()
{
    PassSearch f;
    f.opts.maxMoves = f.board.nonPassMoveCount() + 2;
    f.run();
    assert(f.inputs.size() >= 2 && f.inputs[1] == 2.5f);
}
void search_ineligibleClock_wholeSteps()
{
    for (int mode : {0, 1, 2, 3}) {
        PassSearch f;
        if (mode == 0)
            f.opts.increment = 0;
        if (mode == 1)
            f.opts.gameBalance = 0;
        if (mode == 2)
            TimeCfg.incrementPlan = false;
        if (mode == 3)
            TimeCfg.halfPly = false;
        f.run();
        assert(f.inputs == std::vector<Depth>({2, 3}));
    }
}

void readSearch_chargeSetup_defaultsOff()
{
    const auto         saved = TimeCfg;
    std::istringstream in("[search.timectl]\ncharge_setup=true\n");
    bool               ok = Config::loadConfig(in);
    assert(ok && TimeCfg.chargeSetup && !TimeConfig {}.chargeSetup);
    TimeCfg = saved;
}

void init_setupBelowCap_preservesResidual()
{
    const std::atomic<Time> clock {180};
    TimeControl             tc;
    tc.testNow = &clock;
    tc.init(1000, 0, 0, {5, 220}, 100);
    assert(tc.maximum() == 970 && tc.maximum() - tc.elapsed() == 890);
}

void init_setupAtOrAboveCap_noUnderflow()
{
    const std::atomic<Time> clock {300};
    for (Time turn : std::initializer_list<Time> {INT64_MIN, 1, 30, 31, 210, 216, 217, INT64_MAX}) {
        TimeControl tc;
        tc.testNow = &clock;
        tc.init(turn, 0, 0, {5, 220}, 0);
        assert(tc.maximum() >= 0 && (tc.elapsed() >= tc.maximum()) == (turn != INT64_MAX));
    }
}

void init_zeroTurn_keepsExistingSemantics()
{
    SearchOptions o;
    o.setTimeControl(0, 0);
    assert(!o.timeLimit);
}

void planIncrement_bankBelowReserve_noPhantomCredit()
{
    const std::atomic<Time> clock {80};
    TimeControl             tc;
    tc.testNow = &clock;
    tc.init(1000, 10000, 29, {5, 220}, 0);
    tc.planIncrement(STANDARD, 1000, 29, 100, {5, 220});
    assert(tc.maximum() == 0 && tc.elapsed() == 80);
}

void planIncrement_reinitialization_keepsOriginalOrigin()
{
    ClockSearch f;
    TimeCfg.incrementPlan = true;
    f.opts.increment      = 100;
    f.opts.gameBalance    = 9000;
    f.setNow(180);
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    assert(f.engine.ctx.timectl.elapsed() == 80 && f.engine.ctx.timectl.maximum() == 3664);
}

void runSearch_expiredDuringSetup_legalRootReply()
{
    ClockSearch f;
    f.opts.setTimeControl(1000, 0);
    f.setNow(1070);
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    assert(f.engine.ctx.bestMove == Pos(4, 0) && !f.sd().completedDepth
           && !f.engine.nodesSearched());
}

void startThinking_delayedWorkerSetup_includesDispatchDelay()
{
    ClockSearch f;
    auto       &tc = f.engine.ctx.timectl;
    f.setNow(105);
    f.engine.setupEvaluator([&](int size, Rule rule, auto) {
        f.clock += 75;
        return std::make_unique<UniformEvaluator>(size, rule);
    });
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    assert(tc.elapsed() == 80);
}

void startThinking_ponder_doesNotReusePlayOrigin()
{
    ClockSearch f;
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    f.board.newGame(FREESTYLE);
    f.engine.startThinking(f.board, f.opts, true);
    f.engine.waitForIdle();
    assert(!f.engine.ctx.playOrigin);
}

void think_analysis_preservesExistingMode()
{
    Protocol   p;
    const auto saved    = TimeCfg;
    TimeCfg.chargeSetup = true;
    p.send("YXBOARD\n" + win + "YXNBEST 1\n");
    TimeCfg = saved;
    assert(!Engine.ctx.playOrigin);
}

void think_newPlay_capturesFreshOrigin()
{
    Protocol   p;
    const auto saved    = TimeCfg;
    TimeCfg.chargeSetup = true;
    const Time before   = now();
    p.send("BOARD\n" + win);
    TimeCfg = saved;
    assert(Engine.ctx.playOrigin && *Engine.ctx.playOrigin >= before
           && *Engine.ctx.playOrigin <= now());
}

void searchMain_expiredAfterReplan_noCompletedScore()
{
    ClockSearch f;
    f.run();
    TimeCfg.incrementPlan = true;
    f.opts.increment      = 100;
    f.opts.gameBalance    = 9000;
    f.setNow(3764);
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    assert(!f.sd().completedDepth && !f.engine.nodesSearched()
           && f.engine.ctx.bestMove == Pos(4, 0));
}

void runSearch_interrupted_noStalePV()
{
    ClockSearch f;
    f.run();
    f.engine.setupEvaluator([&](int size, Rule rule, auto) {
        f.engine.stopThinking();
        return std::make_unique<UniformEvaluator>(size, rule);
    });
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    assert(f.engine.isTerminating() && !f.sd().completedDepth && !f.engine.nodesSearched());
    assert(f.engine.ctx.bestMove == Pos(4, 0) && f.engine.main()->rootMoves[0].pv.size() == 1);
}

void runSearch_trivialMove_singleReply()
{
    ClockSearch f;
    f.board.newGame(FREESTYLE);
    int calls = 0;
    f.engine.startThinking(f.board, f.opts, false, [&] { ++calls; }, 100);
    f.engine.waitForIdle();
    assert(calls == 1 && f.engine.ctx.bestMove == f.board.centerPos() && !f.engine.nodesSearched());
}

void setBoardAndEvaluator_ruleOrSizeChange_reloadsCorrectWeights()
{
    ClockSearch                       f;
    std::vector<std::pair<int, Rule>> loaded;
    f.engine.setupEvaluator([&](int size, Rule rule, auto) {
        loaded.emplace_back(size, rule);
        return std::make_unique<UniformEvaluator>(size, rule);
    });
    auto *worker = f.engine.main();
    worker->setBoardAndEvaluator(f.board);
    f.board.newGame(STANDARD);
    f.engine.ctx.options.rule = {STANDARD, GameRule::FREEOPEN};
    worker->setBoardAndEvaluator(f.board, true);
    Board other(13);
    other.newGame(STANDARD);
    worker->setBoardAndEvaluator(other, true);
    assert(
        (loaded
         == std::vector<std::pair<int, Rule>> {{15, FREESTYLE}, {15, STANDARD}, {13, STANDARD}}));
}

void setBoardAndEvaluator_warmContinuation_keepsState()
{
    ClockSearch f;
    f.run();
    auto *evaluator = f.engine.main()->evaluator.get();
    f.board.move(FREESTYLE, Pos(4, 0));
    f.engine.main()->setBoardAndEvaluator(f.board, true);
    assert(f.engine.main()->evaluator.get() == evaluator);
    assert(f.engine.main()->board->ply() == f.board.ply());
}

void begin_restart_freshOrigin()
{
    Protocol   p;
    const auto saved      = TimeCfg;
    TimeCfg.chargeSetup   = true;
    Engine.ctx.playOrigin = -1;
    p.send("RESTART\nBEGIN\n");
    TimeCfg = saved;
    assert(Engine.ctx.playOrigin && *Engine.ctx.playOrigin >= 0);
}

void turn_afterTakeback_freshOrigin()
{
    Protocol   p;
    const auto saved    = TimeCfg;
    TimeCfg.chargeSetup = true;
    GP::options.setTimeControl(1, 0);
    GP::board->move(FREESTYLE, Pos(7, 7));
    Engine.ctx.playOrigin = -1;
    p.send("TAKEBACK 7,7\nTURN 7,7\n");
    TimeCfg = saved;
    assert(Engine.ctx.playOrigin && *Engine.ctx.playOrigin >= 0 && GP::board->ply() == 2);
}

void getPosition_swap_noPlayOrigin()
{
    Protocol   p;
    const auto saved    = TimeCfg;
    TimeCfg.chargeSetup = true;
    p.send("SWAP2BOARD\n" + win);
    TimeCfg = saved;
    assert(Engine.ctx.options.swapable && !Engine.ctx.playOrigin);
}

void elapsed_injectedNow_measuresFromOrigin()
{
    std::atomic<Time> clock {115};
    TimeControl       tc;
    tc.testNow = &clock;
    tc.init(1000, 0, 0, {5, 220}, 100);
    clock = 130;
    assert(tc.elapsed() == 30);
}

void reset_nextRequest_clearsOrigin()
{
    ClockSearch f;
    f.engine.ctx.playOrigin = 100;
    f.engine.ctx.reset(f.opts, false);
    assert(!f.engine.ctx.playOrigin);
}

void setBoardAndEvaluator_firstRuleLoad_chargedOnce()
{
    ClockSearch f;
    auto       &tc = f.engine.ctx.timectl;
    f.setNow(100);
    int loads = 0;
    f.engine.setupEvaluator([&](int size, Rule rule, auto) {
        ++loads;
        f.clock += 80;
        return std::make_unique<UniformEvaluator>(size, rule);
    });
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    const auto cold = tc.elapsed();
    f.clock         = 205;
    f.engine.startThinking(f.board, f.opts, false, nullptr, 200);
    f.engine.waitForIdle();
    assert(loads == 1 && cold == 80 && tc.elapsed() == 5);
}

void startThinking_lateCallback_nextRequestUsesFreshOrigin()
{
    ClockSearch f;
    auto       &tc = f.engine.ctx.timectl;
    f.setNow(180);
    Time previous = -1;
    f.engine.startThinking(
        f.board,
        f.opts,
        false,
        [&] {
            previous = *f.engine.ctx.playOrigin;
            f.clock  = 230;
        },
        100);
    // startThinking must drain the first callback before resetting the context.
    f.engine.startThinking(f.board, f.opts, false, nullptr, 200);
    f.engine.waitForIdle();
    assert(previous == 100 && tc.elapsed() == 30);
}

void startThinking_fixedNodes_ignoresPlayOrigin()
{
    ClockSearch f;
    f.opts.maxNodes = 10;
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    assert(!f.engine.ctx.playOrigin);
}

void runSearch_expiredWithBlockedRoot_usesFilteredList()
{
    ClockSearch f;
    f.board.newGame(FREESTYLE);
    f.board.move(FREESTYLE, Pos(7, 7));
    f.opts.blockMoves                = {Pos(8, 7), Pos(8, 8)};
    f.engine.ctx.timectl.testElapsed = 10000;
    f.engine.startThinking(f.board, f.opts, false, nullptr, 100);
    f.engine.waitForIdle();
    const Pos move = f.engine.ctx.bestMove;
    assert(f.board.isLegal(move) && move != Pos(8, 7) && move != Pos(8, 8));
    assert(move == f.engine.main()->rootMoves.front().pv.front() && !f.engine.nodesSearched());
}

// ---------------------------------------------------------------------------
// SEARCH-28: the same clock for more than one worker.

struct SavedTimeCfg
{
    TimeConfig saved = TimeCfg;
    ~SavedTimeCfg() { TimeCfg = saved; }
};

void elapsed_copiedClock_sharesInjectedNow()
{
    std::atomic<Time> clock {100};
    TimeControl       tc;
    tc.testNow = &clock;
    tc.init(1000, 0, 0, {5, 220});
    const TimeControl copy = tc;
    clock                  = 130;
    assert(tc.elapsed() == 30 && copy.elapsed() == 30);
}
void isPlanned_planFallbackOrInit_reportsActiveRule()
{
    auto tc = planned();
    assert(tc.isPlanned());
    assert(!planned(FREESTYLE, 10000, 0).isPlanned() && !planned(FREESTYLE, 1000000).isPlanned());
    assert(!planned(FREESTYLE, 10000, 100, 6, 2).isPlanned());
    tc.init(10000, 10000, 10000, {6, 219});
    assert(!tc.isPlanned());
}
void readSearch_multiThreadClockAbsent_defaultsOff()
{
    SavedTimeCfg       restore;
    std::istringstream in("[search.timectl]\nincrement_plan=true\n");
    TimeCfg.multiThreadClock = true;  // An earlier config must not leak through.
    const bool ok            = Config::loadConfig(in);
    assert(ok && TimeCfg.incrementPlan && !TimeCfg.multiThreadClock);
    assert(!TimeConfig {}.multiThreadClock);
}
void readSearch_multiThreadClockAlone_noSliceEnabled()
{
    SavedTimeCfg       restore;
    std::istringstream in("[search.timectl]\nmulti_thread_clock=true\n");
    const bool         ok = Config::loadConfig(in);
    assert(ok && TimeCfg.multiThreadClock);
    assert(!TimeCfg.onePassBlock && !TimeCfg.incrementPlan && !TimeCfg.halfPly);
    assert(!TimeCfg.chargeSetup);
}

SearchOptions standardGame()
{
    auto o = game();
    o.rule = {STANDARD, GameRule::FREEOPEN};
    return o;
}
void useGameClock_oneWorker_unchanged()
{
    SavedTimeCfg restore;
    for (bool flag : {false, true})
        for (Rule rule : {FREESTYLE, STANDARD, RENJU})
            for (int size : {0, 13, 15, 20}) {
                TimeCfg.multiThreadClock = flag;
                auto o                   = game();
                o.rule                   = {rule, GameRule::FREEOPEN};
                assert(useGameClock(o, {1, true, false, false, size}));
            }
}
void useGameClock_standardWorkersOptIn_eligible()
{
    SavedTimeCfg restore;
    for (size_t workers : {2, 3, 4, 8, 256}) {
        TimeCfg.multiThreadClock = false;
        assert(!useGameClock(standardGame(), {workers, true, false, false, 15}));
        TimeCfg.multiThreadClock = true;
        assert(useGameClock(standardGame(), {workers, true, false, false, 15}));
    }
}
void useGameClock_otherRuleOrSize_legacy()
{
    SavedTimeCfg restore;
    TimeCfg.multiThreadClock = true;
    for (Rule rule : {FREESTYLE, RENJU}) {
        auto o = game();
        o.rule = {rule, GameRule::FREEOPEN};
        assert(!useGameClock(o, {8, true, false, false, 15}));
    }
    for (int size : {13, 14, 16, 20})
        assert(!useGameClock(standardGame(), {8, true, false, false, size}));
    assert(!useGameClock(standardGame(), {8, true, false, false}));  // Size not supplied.
    assert(!useGameClock(standardGame(), {0, true, false, false, 15}));
}
void useGameClock_multiWorkerExcludedOptions_false()
{
    SavedTimeCfg restore;
    TimeCfg.multiThreadClock = true;
    for (auto change : Excluded) {
        auto o = standardGame();
        change(o);
        assert(!useGameClock(o, {8, true, false, false, 15}));
    }
    for (ClockContext c : {ClockContext {8, false, false, false, 15},
                           {8, true, true, false, 15},
                           {8, true, false, true, 15}})
        assert(!useGameClock(standardGame(), c));
    const int old            = SearchCfg.maxSearchDepth;
    SearchCfg.maxSearchDepth = 42;
    const bool eligible      = useGameClock(standardGame(), {8, true, false, false, 15});
    SearchCfg.maxSearchDepth = old;
    assert(!eligible);
}

#ifdef MULTI_THREADING

/// Records whether each root was synchronized from scratch or continued.
struct RootCounter : UniformEvaluator
{
    std::atomic<int> &syncs, &continues;

    RootCounter(int size, Rule rule, std::atomic<int> &syncs, std::atomic<int> &continues)
        : UniformEvaluator(size, rule)
        , syncs(syncs)
        , continues(continues)
    {}
    void syncWithBoard(const Board &) override { ++syncs; }
    bool tryContinueRoot(const Board &, const Board &) override
    {
        ++continues;
        return true;
    }
};

/// A Standard pool with the rollout switch on and every worker observed. By default White
/// threatens one five, at (4,0). A wait gives up after five seconds, so a broken interleaving
/// fails an assertion and cannot hang the suite.
struct PoolSearch
{
    ScopedCoutCapture capture;
    MsgMode           savedMode   = Config::GeneralCfg.messageMode;
    TimeConfig        savedTime   = TimeCfg;
    SearchConfig      savedSearch = SearchCfg;

    std::mutex                           mutex;  // Guards entries and depths.
    std::condition_variable              changed;
    std::vector<int>                     entries;  // ABSearcher::search calls of each worker
    std::vector<std::vector<Depth>>      depths;   // Aspiration depths of each worker
    std::function<void(uint32_t, Depth)> step;     // Runs on the worker after its depth is recorded
    std::atomic<Time>                    clock {0};
    std::atomic<int>                     syncs {0}, continues {0};
    int                                  replies = 0;

    SearchEngine  engine;
    Board         board {15};
    SearchOptions opts = standardGame();

    explicit PoolSearch(size_t workers)
    {
        Config::GeneralCfg.messageMode          = MsgMode::BRIEF;
        SearchCfg.numIterationAfterMate         = 1;
        SearchCfg.numIterationAfterSingularRoot = 1;
        TimeCfg                                 = {};
        TimeCfg.multiThreadClock                = true;
        opts.disableOpeningQuery                = true;
        block();
        resize(workers);
        engine.setupEvaluator([this](int size, Rule rule, auto) {
            return std::make_unique<RootCounter>(size, rule, syncs, continues);
        });
        engine.clear(true);
        engine.ctx.timectl.testNow = &clock;
    }
    ~PoolSearch()
    {
        engine.waitForIdle();
        Config::GeneralCfg.messageMode = savedMode;
        TimeCfg                        = savedTime;
        SearchCfg                      = savedSearch;
    }

    ABSearchData &sd(size_t worker = 0) { return *engine[worker]->searchDataAs<ABSearchData>(); }
    ABSearcher   &ab() { return *static_cast<ABSearcher *>(engine.searcher()); }
    TimeControl  &tc() { return engine.ctx.timectl; }

    void play(std::initializer_list<Pos> moves)
    {
        board.newGame(opts.rule);
        for (Pos move : moves)
            board.move(opts.rule, move);
    }
    void block() { play({{7, 7}, {0, 0}, {3, 6}, {1, 0}, {9, 9}, {2, 0}, {12, 6}, {3, 0}}); }
    /// The board of tests/search25_clock.sh: 888/3552 ms planned from 10 s + 100 ms.
    void quiet() { play({{7, 7}, {8, 6}, {6, 7}, {7, 6}, {7, 3}, {8, 8}}); }
    void plan(bool half = false)
    {
        TimeCfg.incrementPlan = true;
        TimeCfg.halfPly       = half;
        opts.increment        = 100;
    }
    void resize(size_t workers)
    {
        engine.setNumThreads(workers);
        engine.waitForIdle();
        for (auto &th : engine) {
            sd(th->id).observeSearch = [this](uint32_t id) {
                std::lock_guard<std::mutex> lock(mutex);
                ++entries[id];
            };
            sd(th->id).observeAspiration = [this](uint32_t id, Depth depth) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    depths[id].push_back(depth);
                }
                changed.notify_all();
                if (step)
                    step(id, depth);
            };
        }
    }
    void start(bool ponder = false, std::optional<Time> origin = std::nullopt)
    {
        engine.waitForIdle();
        entries.assign(engine.size(), 0);
        depths.assign(engine.size(), {});
        auto reply = [this] { ++replies; };
        engine.startThinking(board,
                             opts,
                             ponder,
                             ponder ? std::function<void()> {} : reply,
                             origin);
    }
    void run(std::optional<Time> origin = std::nullopt)
    {
        start(false, origin);
        engine.waitForIdle();
    }
    /// Hold the calling thread until workers `first` and up have each started `count` depths.
    void await(size_t count, size_t first = 1)
    {
        std::unique_lock<std::mutex> lock(mutex);
        const bool                   ready = changed.wait_for(lock, std::chrono::seconds(5), [&] {
            return std::all_of(depths.begin() + first, depths.end(), [&](const auto &own) {
                return own.size() >= count;
            });
        });
        assert(ready);
    }
    /// End the search from the main thread at `limit`, once every helper has completed a depth.
    void stopAt(Depth limit)
    {
        step = [this, limit](uint32_t id, Depth depth) {
            if (id == 0 && depth >= limit) {
                await(2);
                engine.stopThinking();
            }
        };
    }
    bool onlyMainEntered() const
    {
        return entries.front() == 1
               && std::all_of(entries.begin() + 1, entries.end(), [](int n) { return n == 0; });
    }
    bool everyoneEntered() const
    {
        return std::all_of(entries.begin(), entries.end(), [](int n) { return n == 1; });
    }
    /// Answer with the searched move, then let White play far away.
    void nextTurn()
    {
        board.move(opts.rule, engine.ctx.bestMove);
        board.move(opts.rule, Pos(14, 14));
    }
};

void readSearch_openingClock_defaultsOff()
{
    const auto saved = TimeCfg;
    std::istringstream on("[search.timectl]\nopening_clock=true\n");
    std::istringstream off("[search.timectl]\n");
    assert(!TimeConfig {}.openingClock);
    assert(Config::loadConfig(on) && TimeCfg.openingClock);
    assert(Config::loadConfig(off) && !TimeCfg.openingClock);
    TimeCfg = saved;
}

void boostOpening_earlyAndLate_tapersWithinCap()
{
    for (int ply : {0, 20, 40, 80}) {
        TimeControl tc;
        tc.init(60000, 60000, 60000, {ply, 225 - ply});
        const Time soft = tc.optimum(), hard = tc.maximum();
        tc.boostOpening(ply);
        assert(tc.maximum() == hard && !tc.isPlanned());
        assert(tc.optimum() == soft + soft * (ply == 0 ? 30 : ply == 20 ? 15 : 0) / 100);
    }
    TimeControl low;
    low.init(60000, 60000, 217, {0, 225});
    low.boostOpening(0);
    assert(low.optimum() <= low.maximum());
}

void searchMain_openingClock_onlyEligibleTurns()
{
    struct Case
    {
        bool   enabled;
        size_t workers;
        Time   bank;
        Time   increment;
        bool   boosted;
    };
    const Case cases[] = {
        {true, 1, 10000, 0, true},
        {true, 1, 5000, 0, true},
        {true, 1, 4999, 0, false},
        {false, 1, 10000, 0, false},
        {true, 1, 10000, 100, false},
        {true, 2, 10000, 0, false},
    };
    for (const auto &test : cases) {
        PoolSearch f(test.workers);
        f.quiet();
        TimeCfg.openingClock = test.enabled;
        f.opts.increment     = test.increment;
        f.opts.timeLeft = f.opts.gameBalance = test.bank;
        TimeControl ref;
        ref.init(10000, 10000, test.bank, {6, 219});
        f.stopAt(4);
        f.run();
        assert(f.tc().maximum() == ref.maximum());
        assert(f.tc().optimum() == ref.optimum() * (test.boosted ? 1255 : 1000) / 1000);
    }
}

void searchMain_forcedBlockOnlyMainScores_noHelperVote()
{
    for (size_t workers : {2, 4, 8})
        for (Time inc : {0, 100}) {
            PoolSearch f(workers);
            f.plan(true);
            f.opts.increment     = inc;
            TimeCfg.onePassBlock = true;
            // Any vote would prefer this idle helper.
            f.step = [&](uint32_t id, Depth) {
                assert(id == 0);
                f.engine[1]->rootMoves.front().value = Value(5000);
                f.sd(1).completedDepth               = 50;
            };

            f.run();

            auto &root = f.engine.main()->rootMoves.front();
            assert(f.onlyMainEntered() && f.depths.front() == std::vector<Depth>({2}));
            assert(f.sd().onePassBlock && f.sd().completedDepth == 2);
            assert(root.previousValue == VALUE_NONE && root.numNodes > 0);
            assert(root.value > -VALUE_INFINITE && root.pv.front() == Pos(4, 0));
            assert(f.engine.nodesSearched() == f.engine.main()->numNodes);
            assert(f.engine.ctx.bestMove == Pos(4, 0) && f.replies == 1);
            assert(f.capture.str().find(" | Depth 2-") != std::string::npos);
            assert(f.capture.str().find("Depth 50-") == std::string::npos);
        }
}

void searchMain_ampleOrDoubleThreat_normalDispatch()
{
    PoolSearch ample(4);
    TimeCfg.onePassBlock   = true;
    ample.opts.gameBalance = ample.opts.timeLeft = 1000000;
    ample.run();
    assert(ample.sd().gameClock && !ample.sd().onePassBlock && ample.tc().isAmple());
    assert(ample.everyoneEntered() && ample.sd().completedDepth > 2 && ample.replies == 1);

    PoolSearch two(4);
    TimeCfg.onePassBlock = true;
    two.play({{7, 7}, {3, 0}, {3, 6}, {4, 0}, {9, 9}, {5, 0}, {12, 6}, {6, 0}});
    assert(two.board.p4Count(WHITE, A_FIVE) == 2);
    two.run();
    assert(two.sd().gameClock && !two.sd().onePassBlock && two.everyoneEntered());
    assert(two.replies == 1);

    PoolSearch own(4);
    TimeCfg.onePassBlock = true;
    own.play({{3, 0}, {7, 7}, {4, 0}, {3, 6}, {5, 0}, {9, 9}, {6, 0}, {12, 6}});
    own.run();
    assert(own.entries == std::vector<int>(4, 0) && own.replies == 1);
    assert(own.board.pattern4(own.engine.ctx.bestMove, BLACK) == A_FIVE);

    // One empty square and no threat: a single root, but not a block.
    PoolSearch last(4);
    TimeCfg.onePassBlock = true;
    std::vector<Pos> cells[SIDE_NB];
    for (int y = 0; y < 15; ++y)
        for (int x = 0; x < 15; ++x)
            cells[(x + 2 * y) % 4 < 2 ? BLACK : WHITE].emplace_back(x, y);
    assert(cells[BLACK].size() == 113 && cells[WHITE].size() == 112);
    last.board.newGame(STANDARD);
    for (int i = 0; i < 112; ++i) {
        last.board.move(STANDARD, cells[BLACK][i]);
        last.board.move(STANDARD, cells[WHITE][i]);
    }
    last.run();
    assert(last.engine.main()->rootMoves.size() == 1 && last.sd().gameClock);
    assert(!last.sd().onePassBlock && last.everyoneEntered() && last.replies == 1);
    assert(last.engine.ctx.bestMove == cells[BLACK].back());
}

void searchMain_reorderedBalance_preservesOriginAndBudget()
{
    PoolSearch f(4);
    f.plan();
    f.quiet();
    f.opts.gameBalance = 800;  // The timeouts arrived later and reset the legacy balance.
    f.clock            = 180;
    f.stopAt(3);

    f.run(100);

    assert(f.opts.timeLeft == 10000 && f.engine.ctx.playOrigin == 100);
    assert(f.tc().optimum() == 188 && f.tc().maximum() == 630 && f.tc().elapsed() == 80);
    assert(f.tc().isPlanned() && f.everyoneEntered() && f.replies == 1);
}

void searchMain_expiredDuringSetup_noWorkerSearch()
{
    for (bool block : {false, true}) {
        PoolSearch f(4);
        TimeCfg.onePassBlock = block;
        if (!block) {
            f.plan();
            f.quiet();
        }
        f.clock = 100 + (block ? 1398 : 3552);

        f.run(100);

        assert(f.sd().gameClock && f.tc().elapsed() == f.tc().maximum());
        assert(f.entries == std::vector<int>(4, 0) && !f.engine.nodesSearched());
        assert(!f.sd().completedDepth && f.replies == 1);
        assert(f.engine.ctx.bestMove == f.engine.main()->rootMoves.front().pv.front());
        assert(f.board.isLegal(f.engine.ctx.bestMove));
    }
}

void searchMain_workerWithoutNativeEvaluator_legacy()
{
    for (int missing : {-1, 2}) {  // Counted in creation order. The main thread comes first.
        PoolSearch       f(4);
        std::atomic<int> made {0};
        TimeCfg.onePassBlock = true;
        f.engine.setupEvaluator(
            [&](int size, Rule rule, auto) -> std::unique_ptr<Evaluation::Evaluator> {
                if (made++ == missing)
                    return nullptr;
                return std::make_unique<UniformEvaluator>(size, rule);
            });

        f.run();

        assert(made == 4 && bool(f.engine.main()->evaluator));
        assert(f.sd().gameClock == (missing < 0) && f.sd().onePassBlock == (missing < 0));
        assert(missing < 0 ? f.onlyMainEntered() : f.everyoneEntered());
    }
}

/// Finish a block through its depth cap, or through the soft limit at the end of the pass.
void finishBlock(PoolSearch &f, bool soft)
{
    TimeCfg.onePassBlock = true;
    f.step               = [&f, soft](uint32_t, Depth) {
        if (soft)
            f.clock = 1300;  // Past every soft target of this 1398 ms cap.
    };
    f.run();
    assert(f.sd().onePassBlock && f.sd().completedDepth == 2 && f.onlyMainEntered());
    f.step  = nullptr;
    f.clock = 0;
    f.syncs = f.continues = 0;
    f.nextTurn();
    f.stopAt(3);
    f.run();
}
void searchMain_poolBlockEnd_nextRootResyncs()
{
    for (size_t workers : {2, 4})
        for (bool soft : {false, true}) {
            PoolSearch f(workers);
            finishBlock(f, soft);
            assert(f.continues == 0 && f.syncs == int(workers) && f.everyoneEntered());
            assert(f.replies == 2);
        }
}
void searchMain_oneWorkerBlockEnd_nextRootContinues()
{
    for (bool soft : {false, true}) {
        PoolSearch f(1);
        finishBlock(f, soft);
        assert(f.continues == 1 && f.syncs == 0 && f.replies == 2);
    }
}

void search_interruptedBlock_noCompletionOrFeedback()
{
    PoolSearch f(4);
    TimeCfg.onePassBlock         = true;
    f.ab().previousBestValue     = Value(11);
    f.ab().previousTimeReduction = 1.25f;
    f.step                       = [&](uint32_t, Depth) { f.engine.stopThinking(); };

    f.run();

    assert(f.sd().onePassBlock && !f.sd().completedDepth && f.onlyMainEntered());
    assert(f.ab().previousBestValue == Value(11) && f.ab().previousTimeReduction == 1.25f);
    assert(f.engine.ctx.bestMove == Pos(4, 0) && f.replies == 1);
    assert(!f.engine.ctx.startPonderAfterThinking);
}

void search_halfPlyMain_wholePlyHelpers()
{
    for (size_t workers : {2, 4, 8}) {
        PoolSearch f(workers);
        f.plan(true);
        f.step = [&](uint32_t id, Depth depth) {
            if (id == 0 && depth == 3)
                f.await(2);
        };

        f.run();

        assert(f.depths[0] == std::vector<Depth>({2, 2.5f, 3}) && f.sd().completedDepth == 3);
        for (size_t i = 1; i < workers; ++i) {
            const auto &own = f.depths[i];
            assert(!f.sd(i).halfPly && own.front() == 2);
            for (size_t j = 1; j < own.size(); ++j) {
                assert(own[j] == std::floor(own[j]) && own[j] > own[j - 1]);
                assert(workers > 2 || own[j] == own[j - 1] + 1);  // Two workers never skip.
            }
        }
    }
}

void search_planFallback_keepsMainCadence()
{
    PoolSearch f(4);
    f.plan(true);
    f.opts.maxMoves = f.board.nonPassMoveCount() + 2;
    f.step          = [&](uint32_t id, Depth depth) {
        if (id == 0 && depth == 3)
            f.await(2);
    };

    f.run();

    assert(f.sd().gameClock && !f.tc().isPlanned() && !f.sd().poolNodeShare);
    assert(f.depths[0] == std::vector<Depth>({2, 2.5f, 3}) && f.everyoneEntered());
    for (size_t i = 0; i < 4; ++i)
        assert(!f.sd(i).pvNodeCounters);
}

void search_nextTurnAfterBlock_allWorkersResume()
{
    PoolSearch f(4);
    f.plan(true);
    TimeCfg.onePassBlock = true;
    f.run();
    assert(f.sd().onePassBlock && f.onlyMainEntered());

    f.nextTurn();
    f.stopAt(3);
    f.run();

    assert(f.sd().gameClock && !f.sd().onePassBlock && f.everyoneEntered() && f.replies == 2);
    assert(f.sd().completedDepth == 2 && f.sd().halfPly && f.sd().poolNodeShare);
    for (auto &th : f.engine)
        assert(th->numNodes > 0);
}

void clearData_afterBlockOrResize_noClockStateLeaks()
{
    PoolSearch f(4);
    f.plan(true);
    TimeCfg.onePassBlock = true;
    f.opts.infoMode      = SearchOptions::INFO_DETAIL;
    auto expectLegacy    = [&] {
        for (size_t i = 0; i < f.engine.size(); ++i)
            assert(!f.sd(i).gameClock && !f.sd(i).onePassBlock && !f.sd(i).halfPly
                   && !f.sd(i).poolNodeShare);
        assert(!f.tc().isPlanned() && f.everyoneEntered());
    };
    f.run();
    assert(f.sd().onePassBlock && f.sd().halfPly);

    f.opts.gameBalance = 0;  // A stale report.
    f.run();
    expectLegacy();

    f.opts.gameBalance = 10000;
    f.quiet();
    f.stopAt(3);
    f.run();
    assert(f.sd().poolNodeShare && f.sd(3).pvNodeCounters);
    f.resize(2);
    f.opts.gameBalance = 0;
    f.run();
    expectLegacy();

    auto &data     = f.sd(1);
    data.gameClock = data.onePassBlock = data.halfPly = data.poolNodeShare = true;
    data.clearData(*f.engine[1]);
    assert(!data.gameClock && !data.onePassBlock && !data.halfPly && !data.poolNodeShare
           && !data.pvNodeCounters);
}

/// An idle pool with ten root moves, ready for synthetic node counts.
struct RowPool : PoolSearch
{
    explicit RowPool(size_t workers, SearchOptions::InfoMode infoMode = SearchOptions::INFO_NONE)
        : PoolSearch(workers)
    {
        opts.infoMode = infoMode;
        engine.ctx.reset(opts, false);
        for (auto &th : engine) {
            th->clear();
            for (int i = 0; i < 10; ++i)
                th->rootMoves.emplace_back(Pos(i, i));
        }
        sd().poolNodeShare = workers > 1;
    }
    void prepare() { SearcherProbe::prepareRows(ab(), *engine.main()); }
    void set(size_t worker, uint32_t node, uint64_t count)
    {
        assert(sd(worker).pvNodeCounters);
        sd(worker).pvNodeCounters[node / 8].values[node % 8] = count;
    }
    /// The last iteration as the main thread reports it: depth six, four stable plies.
    Iter iteration()
    {
        const auto [leader, total] = SearcherProbe::share(ab(), *engine.main());
        return {6, 2, VALUE_ZERO, VALUE_ZERO, 1, 0, leader, total};
    }
};
constexpr Time PlainStop    = 570;  // An 888 ms target after that iteration.
constexpr Time DominantStop = 485;  // The same with one dominant move.

void preparePvNodeCounters_briefClock_assignsStableIds()
{
    RowPool f(4);
    f.prepare();
    for (size_t i = 0; i < 4; ++i) {
        assert(f.sd(i).pvNodeCounters);
        for (uint32_t j = 0; j < 10; ++j) {
            assert(f.engine[i]->rootMoves[j].nodeId == j);
            assert(f.sd(i).pvNodeCounters[j / 8].values[j % 8] == 0);
        }
    }
}
void preparePvNodeCounters_partialFailure_clearsAllRows()
{
    for (auto mode : {SearchOptions::INFO_NONE, SearchOptions::INFO_DETAIL}) {
        RowPool f(4, mode);
        f.sd(2).failPvNodeCounters = true;
        f.prepare();
        for (size_t i = 0; i < 4; ++i)
            assert(!f.sd(i).pvNodeCounters);
        const bool told = f.capture.str().find("out of memory") != std::string::npos;
        assert(told == (mode == SearchOptions::INFO_DETAIL));  // It explains the NODES field.

        f.sd(2).failPvNodeCounters = false;
        f.prepare();
        assert(f.sd(0).pvNodeCounters && f.sd(3).pvNodeCounters);
    }
}
void preparePvNodeCounters_blockOrLegacyBrief_noRows()
{
    enum { Planned, Block, Fallback, SwitchOff };
    for (int mode : {Planned, Block, Fallback, SwitchOff}) {
        PoolSearch f(4);
        f.plan(true);
        TimeCfg.onePassBlock     = mode == Block;
        TimeCfg.multiThreadClock = mode != SwitchOff;
        if (mode == Fallback)
            f.opts.maxMoves = f.board.nonPassMoveCount() + 2;
        f.run();
        for (size_t i = 0; i < 4; ++i)
            assert(bool(f.sd(i).pvNodeCounters) == (mode == Planned));
    }
}
void pvNodesSearched_differentRootOrders_sumsSameMove()
{
    RowPool f(4);
    f.prepare();
    for (size_t i = 0; i < 4; ++i)
        for (uint32_t j = 0; j < 10; ++j)
            f.set(i, j, (j + 1) * (i == 0 ? 1000 : i));
    std::reverse(f.engine.main()->rootMoves.begin(), f.engine.main()->rootMoves.end());
    std::rotate(f.engine[2]->rootMoves.begin(),
                f.engine[2]->rootMoves.begin() + 3,
                f.engine[2]->rootMoves.end());

    for (const RootMove &move : f.engine.main()->rootMoves)
        assert(SearcherProbe::pvNodes(f.ab(), *f.engine.main(), move)
               == uint64_t(move.pv.front().x() + 1) * 1006);
}

void leaderShare_zeroOrInconsistentSample_notDominant()
{
    RowPool f(4);
    f.prepare();
    f.engine.main()->rootMoves.front().numNodes = 40;
    expectStop(planned(STANDARD), f.iteration(), PlainStop);  // No node counted yet.

    for (size_t i = 0; i < 4; ++i) {
        f.set(i, 0, 25 + i / 3);  // 101 of 100 cannot be one consistent sample.
        f.engine[i]->numNodes = 25;
    }
    expectStop(planned(STANDARD), f.iteration(), PlainStop);
}
void leaderShare_legacyPoolWithRows_mainOnly()
{
    RowPool f(4, SearchOptions::INFO_DETAIL);
    f.sd().poolNodeShare = false;
    f.prepare();
    f.engine.main()->rootMoves.front().numNodes = 30;
    for (size_t i = 0; i < 4; ++i) {
        f.set(i, 0, 30);
        f.engine[i]->numNodes = 50 + i;
    }
    assert(SearcherProbe::share(f.ab(), *f.engine.main()) == std::make_pair(30ul, 50ul));
}
void leaderShare_oneWorker_mainOnly()
{
    RowPool f(1);
    f.prepare();
    f.engine.main()->rootMoves.front().numNodes = 30;
    f.engine.main()->numNodes                   = 50;
    assert(!f.sd().pvNodeCounters);
    assert(SearcherProbe::share(f.ab(), *f.engine.main()) == std::make_pair(30ul, 50ul));
}

void checkStop_poolDominanceExactly88Percent_noBonus()
{
    RowPool f(4);
    f.prepare();
    const int leader[] = {40, 30, 10, 8}, total[] = {40, 30, 15, 15};
    for (size_t i = 0; i < 4; ++i) {
        f.set(i, 0, leader[i]);
        f.engine[i]->numNodes = total[i];
    }
    f.engine.main()->rootMoves.front().numNodes = 40;

    expectStop(planned(STANDARD), f.iteration(), PlainStop);  // 88 of 100
    f.set(3, 0, 9);
    expectStop(planned(STANDARD), f.iteration(), DominantStop);  // 89 of 100
}
void checkStop_changedLeader_usesNewMoveAcrossWorkers()
{
    RowPool f(4);
    f.prepare();
    for (size_t i = 0; i < 4; ++i) {
        f.set(i, 0, 23);
        f.set(i, 1, i ? 1 : 24);
        f.engine[i]->numNodes = 25;
    }
    expectStop(planned(STANDARD), f.iteration(), DominantStop);  // 92 of 100

    // Only the main thread changes its mind. Its own 24 of 25 nodes would look dominant.
    auto &roots       = f.engine.main()->rootMoves;
    roots[1].numNodes = 24;
    std::swap(roots[0], roots[1]);
    expectStop(planned(STANDARD), f.iteration(), PlainStop);  // 27 of 100
}
void checkStop_missingCounters_noMixedTotals()
{
    RowPool f(4);
    f.sd(3).failPvNodeCounters = true;
    f.prepare();
    for (size_t i = 0; i < 4; ++i)
        f.engine[i]->numNodes = i ? 1000 : 100;

    f.engine.main()->rootMoves.front().numNodes = 89;
    expectStop(planned(STANDARD), f.iteration(), DominantStop);
    f.engine.main()->rootMoves.front().numNodes = 88;
    expectStop(planned(STANDARD), f.iteration(), PlainStop);
}
void checkStop_detailToggle_sameSyntheticDecision()
{
    for (auto mode : {SearchOptions::INFO_NONE, SearchOptions::INFO_DETAIL})
        for (int count : {88, 89}) {
            RowPool f(2, mode);
            f.prepare();
            f.set(0, 0, 40);
            f.set(1, 0, count - 40);
            f.engine[0]->numNodes = 60;
            f.engine[1]->numNodes = 40;
            expectStop(planned(STANDARD), f.iteration(), count == 88 ? PlainStop : DominantStop);
        }
}

void pickNextDepth_twoAndEightWorkers_preservesStaggering()
{
    PoolSearch two(2);
    two.sd(0).completedDepth = 6;
    two.sd(1).completedDepth = 2;
    assert(SearcherProbe::nextDepth(two.ab(), two.engine, 1, 2) == 3);

    PoolSearch eight(8);
    for (size_t i = 0; i < 8; ++i)
        eight.sd(i).completedDepth = 2;
    assert(SearcherProbe::nextDepth(eight.ab(), eight.engine, 0, 2) == 3);
    assert(SearcherProbe::nextDepth(eight.ab(), eight.engine, 7, 2) == 4);
    for (size_t i = 0; i < 3; ++i)  // Four others at depth 2 are not more than half.
        eight.sd(i).completedDepth = 1;
    assert(SearcherProbe::nextDepth(eight.ab(), eight.engine, 7, 2) == 3);
}
void pickBestThread_partialHalfStep_noInventedDepth()
{
    PoolSearch f(2);
    f.plan(true);
    f.stopAt(2.5f);
    f.run();
    assert(f.depths[0] == std::vector<Depth>({2, 2.5f}) && f.sd().completedDepth == 2);
    const int reported =
        SearcherProbe::vote(f.ab(), f.engine)->searchDataAs<ABSearchData>()->completedDepth;
    assert(f.capture.str().find(" | Depth " + std::to_string(reported) + "-") != std::string::npos);

    // With equal scores, a helper that completed depth 3 must win over an unfinished 2.5.
    for (size_t i = 0; i < 2; ++i) {
        f.engine[i]->rootMoves          = RootMoves {Pos(int(i) + 5, 5)};
        f.engine[i]->rootMoves[0].value = Value(100);
    }
    f.sd(1).completedDepth = 3;
    assert(SearcherProbe::vote(f.ab(), f.engine) == f.engine[1].get());
    f.sd(1).completedDepth = 2;
    assert(SearcherProbe::vote(f.ab(), f.engine) == f.engine.main());
}
void pickBestThread_idleHelper_cannotOverrideBlock()
{
    for (bool interrupted : {false, true}) {
        PoolSearch f(4);
        TimeCfg.onePassBlock = true;
        if (interrupted)
            f.step = [&](uint32_t, Depth) { f.engine.stopThinking(); };
        f.run();
        assert(f.onlyMainEntered() && bool(f.sd().completedDepth) != interrupted);
        assert(SearcherProbe::vote(f.ab(), f.engine) == f.engine.main());
    }
}

void stopAfterIteration_multiWorker_drainsHelpers()
{
    for (size_t workers : {2, 4, 8}) {
        PoolSearch f(workers);
        f.plan();
        f.quiet();
        std::atomic<int> late {0};
        int              lateAtReply = -1;
        f.step                       = [&](uint32_t id, Depth depth) {
            if (id == 0) {
                if (depth == 3) {
                    f.await(1);
                    f.clock = 3000;  // Over every soft target here, under the 3552 ms cap.
                }
                return;
            }
            // Stay behind the main thread until it has asked for the stop, and a little longer.
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!f.engine.isTerminating() && std::chrono::steady_clock::now() < limit)
                std::this_thread::yield();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            ++late;
        };

        f.start();
        f.engine.main()->runTask([&](SearchThread &) { lateAtReply = late; });
        f.engine.waitForIdle();

        assert(f.tc().isPlanned() && f.tc().maximum() == 3552);
        assert(f.sd().completedDepth == 3 && f.depths[0] == std::vector<Depth>({2, 3}));
        assert(lateAtReply == int(workers) - 1 && f.replies == 1 && f.everyoneEntered());
        for (size_t i = 1; i < workers; ++i)
            assert(f.depths[i].size() == 1 && !f.sd(i).completedDepth);
    }
}

/// Calls `fire` once, on the writing thread, when std::cout has received `text`.
struct CoutTrigger : std::streambuf
{
    std::string           text, seen;
    std::function<void()> fire;
    std::streambuf       *saved;

    CoutTrigger(std::string text, std::function<void()> fire)
        : text(std::move(text))
        , fire(std::move(fire))
        , saved(std::cout.rdbuf(this))
    {}
    ~CoutTrigger() override { std::cout.rdbuf(saved); }
    int overflow(int c) override
    {
        if (c == traits_type::eof())
            return traits_type::not_eof(c);
        seen += char(c);
        if (fire && seen.size() >= text.size()
            && seen.compare(seen.size() - text.size(), text.size(), text) == 0) {
            fire();
            fire = nullptr;
        }
        return saved->sputc(char(c));
    }
};

void runSearch_stopDuringPublication_noContinuationOrSecondReply()
{
    for (size_t workers : {1, 2, 4})
        for (bool block : {false, true}) {
            PoolSearch f(workers);
            f.plan(true);
            TimeCfg.onePassBlock = block;
            {
                CoutTrigger stop("Bestline", [&] { f.engine.stopThinking(); });
                f.run();
                assert(!stop.fire);
            }
            assert(f.replies == 1 && f.engine.ctx.bestMove == Pos(4, 0));
            assert(f.sd().gameClock && f.sd().completedDepth >= 2);

            f.syncs = f.continues = 0;
            f.nextTurn();
            f.stopAt(3);
            f.run();
            assert(f.continues == 0 && f.syncs == int(workers) && f.everyoneEntered());
            assert(f.sd().completedDepth == 2 && f.replies == 2);
        }
}

void runSearch_resizeRestartAndPonder_noStaleState()
{
    PoolSearch f(8);
    f.plan(true);
    TimeCfg.onePassBlock = true;
    int  replies         = 0;
    auto expectBlock     = [&] {
        f.run();
        assert(f.sd().onePassBlock && f.sd().completedDepth == 2 && f.onlyMainEntered());
        assert(f.engine.ctx.bestMove == Pos(4, 0) && f.replies == ++replies);
    };
    expectBlock();
    for (size_t workers : {1, 4}) {
        f.resize(workers);
        expectBlock();
    }

    f.engine.clear(true);  // RESTART
    expectBlock();

    f.opts.rule = {FREESTYLE, GameRule::FREEOPEN};
    f.block();
    f.run();
    assert(!f.sd().gameClock && f.everyoneEntered() && f.replies == ++replies);

    f.opts.rule = {STANDARD, GameRule::FREEOPEN};
    f.block();
    f.start(true);
    f.await(1, 0);
    f.engine.stopThinking();
    f.engine.waitForIdle();
    assert(f.everyoneEntered() && !f.sd().gameClock && f.replies == replies);
    expectBlock();

    f.quiet();
    f.opts.maxNodes = 5000;
    f.run();
    assert(!f.sd().gameClock && !f.tc().isPlanned() && f.everyoneEntered());
    assert(f.engine.nodesSearched() >= 5000 && f.replies == ++replies);
}

#endif  // MULTI_THREADING

}  // namespace

void runGameClockTests()
{
    RUN_TEST(elapsed_injectedNow_measuresFromOrigin);
    RUN_TEST(reset_nextRequest_clearsOrigin);
    RUN_TEST(setBoardAndEvaluator_firstRuleLoad_chargedOnce);
    RUN_TEST(startThinking_lateCallback_nextRequestUsesFreshOrigin);
    RUN_TEST(startThinking_fixedNodes_ignoresPlayOrigin);
    RUN_TEST(runSearch_expiredWithBlockedRoot_usesFilteredList);
    RUN_TEST(searchMain_expiredAfterReplan_noCompletedScore);
    RUN_TEST(runSearch_interrupted_noStalePV);
    RUN_TEST(runSearch_trivialMove_singleReply);
    RUN_TEST(setBoardAndEvaluator_ruleOrSizeChange_reloadsCorrectWeights);
    RUN_TEST(setBoardAndEvaluator_warmContinuation_keepsState);
    RUN_TEST(begin_restart_freshOrigin);
    RUN_TEST(turn_afterTakeback_freshOrigin);
    RUN_TEST(getPosition_swap_noPlayOrigin);
    RUN_TEST(readSearch_chargeSetup_defaultsOff);
    RUN_TEST(init_setupBelowCap_preservesResidual);
    RUN_TEST(init_setupAtOrAboveCap_noUnderflow);
    RUN_TEST(init_zeroTurn_keepsExistingSemantics);
    RUN_TEST(planIncrement_bankBelowReserve_noPhantomCredit);
    RUN_TEST(planIncrement_reinitialization_keepsOriginalOrigin);
    RUN_TEST(runSearch_expiredDuringSetup_legalRootReply);
    RUN_TEST(startThinking_delayedWorkerSetup_includesDispatchDelay);
    RUN_TEST(startThinking_ponder_doesNotReusePlayOrigin);
    RUN_TEST(think_analysis_preservesExistingMode);
    RUN_TEST(think_newPlay_capturesFreshOrigin);
    RUN_TEST(getOption_incrementBeforeSetup_survivesUntilFirstSearch);
    RUN_TEST(getOption_zeroIncrement_disablesPlan);
    RUN_TEST(getOption_negativeIncrement_disablesPlan);
    RUN_TEST(getOption_malformedClock_keepsPreviousSetting);
    RUN_TEST(getOption_balanceBeforeTimeouts_preservedForPlanning);
    RUN_TEST(start_activeIncrement_cleared);
    RUN_TEST(restart_pendingIncrement_survives);
    RUN_TEST(restart_consumedBalance_notFresh);
    RUN_TEST(getOption_ruleOrOpeningChange_resetsActiveIncrement);
    RUN_TEST(think_freshBalance_consumedOnce);
    RUN_TEST(think_deductedBalance_notFresh);
    RUN_TEST(think_unlimitedBalance_keepsSentinel);
    RUN_TEST(think_explicitDefaultDepthOrCandidate_excluded);
    RUN_TEST(begin_freshReport_marksPlay);
    RUN_TEST(turn_previousSwap_usesCurrentIntent);
    RUN_TEST(getPosition_boardKeepsFreshBalance);
    RUN_TEST(nbest_singlePv_stillAnalysis);
    RUN_TEST(analyzeMoves_timedWhitelist_stillAnalysis);
    RUN_TEST(searchDefend_timed_stillAnalysis);
    RUN_TEST(balance_timed_stillAnalysis);
    RUN_TEST(searchVCN_timed_stillAnalysis);
    RUN_TEST(swap2board_swapDecision_stillAnalysis);
    RUN_TEST(useGameClock_ordinaryMove_true);
    RUN_TEST(useGameClock_analysisOrExplicitLimits_false);
    RUN_TEST(useGameClock_nonstandardSearch_false);
    RUN_TEST(clearData_newRoot_clearsGameClock);
    RUN_TEST(searchMain_freshBalance_preservesLegacyBudget);
    RUN_TEST(readSearch_blockSwitch_defaultsOff);
    RUN_TEST(search_uniqueForcedBlockWithOrWithoutIncrement_oneScoredPass);
    RUN_TEST(search_uniqueForcedBlockFixedTurn_unchanged);
    RUN_TEST(search_uniqueForcedBlockVcn_unchanged);
    RUN_TEST(search_ownFiveOrTwoOpponentFives_unchanged);
    RUN_TEST(search_singleRootWithoutFive_unchanged);
    RUN_TEST(isUniqueBlock_wrongSquareOrMultipleRoots_false);
    RUN_TEST(isAmple_horizonBoundary_strictComparison);
    RUN_TEST(search_ampleClock_noBlockShortcut);
    RUN_TEST(search_interruptedPass_noFabricatedCompletion);
    RUN_TEST(search_block_followingTurnFeedbackValid);
    RUN_TEST(init_lowBalance_integerCutoff);
    RUN_TEST(readSearch_incrementSwitch_defaultsOff);
    RUN_TEST(readSearch_openingClock_defaultsOff);
    RUN_TEST(boostOpening_earlyAndLate_tapersWithinCap);
    RUN_TEST(searchMain_openingClock_onlyEligibleTurns);
    RUN_TEST(planIncrement_eachRule_matchesReference);
    RUN_TEST(planIncrement_rounding_exactMillisecond);
    RUN_TEST(planIncrement_noIncrementOrAmple_fallsBack);
    RUN_TEST(planIncrement_reserveBoundary_safe);
    RUN_TEST(planIncrement_twoAndThreePlies_capsCredits);
    RUN_TEST(planIncrement_aboveBase_capsTurn);
    RUN_TEST(planIncrement_extremeInputs_noOverflow);
    RUN_TEST(init_unlimitedOrLargeTimes_noOverflow);
    RUN_TEST(clockBudget_extremeTimes_saturates);
    RUN_TEST(searchMain_maxMovesBeforeFullBoard_limitsCredits);
    RUN_TEST(searchMain_reportBeforeTimeouts_usesReportedBank);
    RUN_TEST(init_afterIncrement_resetsSchedule);
    RUN_TEST(checkStop_mctsAfterReset_usesOptimum);
    RUN_TEST(checkStop_missingOrMateScore_neutralFallingFactor);
    RUN_TEST(checkStop_dominantMoveAtThreshold_strictComparison);
    RUN_TEST(checkStop_stabilityAndChanges_matchReference);
    RUN_TEST(checkStop_softTarget_neverAboveMaximum);
    RUN_TEST(checkStop_simulatedClock_noOverdraft);
    RUN_TEST(init_ordinaryNegativeReserve_preservesConfiguredOffset);
    RUN_TEST(readSearch_halfPlySwitch_defaultsOff);
    RUN_TEST(aspirationSearch_halfStep_observesFraction);
    RUN_TEST(search_halfPlySteps_passesFractionalDepthToAspiration);
    RUN_TEST(search_halfPlySteps_reportsCompletedWholeDepths);
    RUN_TEST(search_halfStepInterrupted_keepsLastCompletion);
    RUN_TEST(elapsedPlies_halfStart_truncatesDifference);
    RUN_TEST(search_halfPlyChange_countsStableWholePlies);
    RUN_TEST(search_mateAndSingularStops_useElapsedPlies);
    RUN_TEST(search_planFallback_keepsEligibleRootCadence);
    RUN_TEST(search_ineligibleClock_wholeSteps);
    RUN_TEST(elapsed_copiedClock_sharesInjectedNow);
    RUN_TEST(isPlanned_planFallbackOrInit_reportsActiveRule);
    RUN_TEST(readSearch_multiThreadClockAbsent_defaultsOff);
    RUN_TEST(readSearch_multiThreadClockAlone_noSliceEnabled);
    RUN_TEST(useGameClock_oneWorker_unchanged);
    RUN_TEST(useGameClock_standardWorkersOptIn_eligible);
    RUN_TEST(useGameClock_otherRuleOrSize_legacy);
    RUN_TEST(useGameClock_multiWorkerExcludedOptions_false);
#ifdef MULTI_THREADING
    RUN_TEST(searchMain_forcedBlockOnlyMainScores_noHelperVote);
    RUN_TEST(searchMain_ampleOrDoubleThreat_normalDispatch);
    RUN_TEST(searchMain_reorderedBalance_preservesOriginAndBudget);
    RUN_TEST(searchMain_expiredDuringSetup_noWorkerSearch);
    RUN_TEST(searchMain_workerWithoutNativeEvaluator_legacy);
    RUN_TEST(searchMain_poolBlockEnd_nextRootResyncs);
    RUN_TEST(searchMain_oneWorkerBlockEnd_nextRootContinues);
    RUN_TEST(search_interruptedBlock_noCompletionOrFeedback);
    RUN_TEST(search_halfPlyMain_wholePlyHelpers);
    RUN_TEST(search_planFallback_keepsMainCadence);
    RUN_TEST(search_nextTurnAfterBlock_allWorkersResume);
    RUN_TEST(clearData_afterBlockOrResize_noClockStateLeaks);
    RUN_TEST(preparePvNodeCounters_briefClock_assignsStableIds);
    RUN_TEST(preparePvNodeCounters_partialFailure_clearsAllRows);
    RUN_TEST(preparePvNodeCounters_blockOrLegacyBrief_noRows);
    RUN_TEST(pvNodesSearched_differentRootOrders_sumsSameMove);
    RUN_TEST(leaderShare_zeroOrInconsistentSample_notDominant);
    RUN_TEST(leaderShare_legacyPoolWithRows_mainOnly);
    RUN_TEST(leaderShare_oneWorker_mainOnly);
    RUN_TEST(checkStop_poolDominanceExactly88Percent_noBonus);
    RUN_TEST(checkStop_changedLeader_usesNewMoveAcrossWorkers);
    RUN_TEST(checkStop_missingCounters_noMixedTotals);
    RUN_TEST(checkStop_detailToggle_sameSyntheticDecision);
    RUN_TEST(pickNextDepth_twoAndEightWorkers_preservesStaggering);
    RUN_TEST(pickBestThread_partialHalfStep_noInventedDepth);
    RUN_TEST(pickBestThread_idleHelper_cannotOverrideBlock);
    RUN_TEST(stopAfterIteration_multiWorker_drainsHelpers);
    RUN_TEST(runSearch_stopDuringPublication_noContinuationOrSecondReply);
    RUN_TEST(runSearch_resizeRestartAndPonder_noStaleState);
#endif
}
