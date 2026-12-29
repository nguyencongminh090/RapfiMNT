#include "../eval/eval.h"
#include "../eval/mixcommon.h"
#include "../game/board.h"
#include "../search/hashtable.h"
#include "../search/movepick.h"
#include "../search/searchthread.h"
#include "../work.h"
#include "testutil.h"

#ifdef NDEBUG
    #error Assertions must be enabled
#endif

namespace {
using namespace Perf10;
using Search::MovePicker;

void recordNode_mainHandsOffToVcf_countsBothEntriesOnce()
{
    beginPosition();
    {
        Node search(&Counts::main);
        Node handoff(&Counts::attack);
    }
    assert(local.nodes.main == 1 && local.nodes.attack == 1 && local.nodes.defence == 0);
    assert(&current() == &local.outside);
}

void recordOutcome_ttHitWithoutCutoff_doesNotCountCutoff()
{
    Search::HashTable table(16);
    table.store(0xacab, Value(8), Value(5), false, BOUND_LOWER, Pos(4, 4), 3, 0);
    Value v, e;
    Pos   m;
    Bound bound;
    int   depth;
    bool  pv;
    beginPosition();

    bool hit = table.probe(0xacab, v, e, pv, bound, m, depth, 0);

    assert(hit && current().hits == 1 && current().probes == 1 && current().ttCut == 0);
}

void recordOutcome_counterCheck_keepsDefenceEntryDistinct()
{
    auto      &engine   = Search::Engine;
    const auto original = engine.size();
    engine.setNumThreads(1);
    Thread *worker;
    engine.main()->runTask([&](auto &) { worker = &Perf10::local; });
    engine.waitForIdle();
    Board board(15, CandidateRange::SQUARE3_LINE4);
    board.newGame(FREESTYLE);
    for (Pos m : {Pos(7, 7), Pos(6, 6), Pos(5, 5), Pos(6, 7), Pos(6, 8)})
        board.move(FREESTYLE, m);
    Search::SearchOptions options;
    options.rule                = {FREESTYLE, GameRule::FREEOPEN};
    options.infoMode            = Search::SearchOptions::INFO_NONE;
    options.disableOpeningQuery = true;
    options.maxDepth            = 10;
    engine.clear(true);
    beginPosition(*worker);

    engine.startThinking(board, options, true);
    engine.waitForIdle();
    const auto c     = worker->nodes;
    const auto nodes = engine.nodesSearched();
    engine.setNumThreads(original);

    assert(c.counter > 0 && c.counter <= c.block && c.block <= c.defence);
    assert(c.main + c.attack + c.defence == nodes);
}

void recordList_ttOnly_noGeneratedList()
{
    Board board(15);
    board.newGame(FREESTYLE);
    board.move(FREESTYLE, Pos(7, 7));
    Pos tt(6, 7);
    beginPosition();
    MovePicker picker(FREESTYLE, board, MovePicker::ExtraArgs<MovePicker::MAIN> {tt, {}});

    Pos first = picker();

    const auto &stage = current().list[Main];
    assert(first == tt && stage.tt == 1 && !stage.lists && !stage.scored && !stage.sorts);
}

void recordList_sparseMask_countsScoredCellsOnce()
{
    Board board(20, CandidateRange::SQUARE3_LINE4);
    board.newGame(FREESTYLE);
    board.move(FREESTYLE, Pos(17, 3));
    auto history = std::make_unique<Search::MainHistory>();
    history->clear(FREESTYLE);
    auto count = board.candidateIterSet().count();
    beginPosition();
    MovePicker picker(FREESTYLE,
                      board,
                      MovePicker::ExtraArgs<MovePicker::MAIN> {Pos::NONE, {history.get()}});

    Pos first = picker();

    const auto &stage = current().list[Main];
    assert(first && count && stage.lists == 1 && stage.scored == count
           && current().historyReads == count);
}

void recordEvaluation_classicalSkip_noNetworkCall()
{
    struct Mock : Evaluation::Evaluator
    {
        Mock() : Evaluator(15, FREESTYLE) {}
        void                  initEmptyBoard() override {}
        Evaluation::ValueType evaluateValue(const Board &, Evaluation::AccLevel) override
        {
            assert(false);
            return Evaluation::ValueType(VALUE_ZERO);
        }
        void
        evaluatePolicy(const Board &, Evaluation::PolicyBuffer &, Evaluation::AccLevel) override
        {}
    };
    auto *thread      = Search::Engine.main();
    auto  saved       = std::move(thread->evaluator);
    thread->evaluator = std::make_unique<Mock>();
    Board source(15);
    source.newGame(FREESTYLE);
    source.move(FREESTYLE, Pos(7, 7));
    Board board(source, thread);
    beginPosition();

    Evaluation::evaluate<FREESTYLE>(board, VALUE_MATE_IN_MAX_PLY, VALUE_MATE);

    assert(current().skips == 1 && !current().classical && !current().value);
    thread->evaluator = std::move(saved);
}

void recordFlush_multiplePendingMoves_countsEachAppliedMove()
{
    using namespace Evaluation::mixnet;
    struct Mock
    {
        int  applied = 0;
        void move(int, Color, int, int) { ++applied; }
        void undo() {}
    } acc;
    std::vector<MoveCache> pending {{EMPTY, BLACK, 1, 1},
                                    {EMPTY, WHITE, 1, 2},
                                    {WHITE, EMPTY, 1, 2}};
    beginPosition();

    applyMoveCache(WHITE, pending, acc, 0);
    applyMoveCache(BLACK, pending, acc, 0);

    assert(acc.applied == 2 && current().black == 0 && current().white == 2);
}

void finishPosition_twoSearches_excludesMoveBenchAndResetsCounts()
{
    Thread             worker;
    std::ostringstream out;
    current().moves = 2000000;
    beginPosition(worker);
    worker.nodes.main = 8;
    finishPosition(out, worker);
    beginPosition(worker);
    worker.nodes.attack = 3;
    finishPosition(out, worker);
    assert(out.str().find(" main=8") != std::string::npos);
    assert(out.str().find(" main=0 attack=3") != std::string::npos);
    assert(out.str().find("2000000") == std::string::npos);
}
}  // namespace

void runWorkTests()
{
    RUN_TEST(recordNode_mainHandsOffToVcf_countsBothEntriesOnce);
    RUN_TEST(recordOutcome_ttHitWithoutCutoff_doesNotCountCutoff);
    RUN_TEST(recordList_ttOnly_noGeneratedList);
    RUN_TEST(recordList_sparseMask_countsScoredCellsOnce);
    RUN_TEST(recordEvaluation_classicalSkip_noNetworkCall);
    RUN_TEST(recordFlush_multiplePendingMoves_countsEachAppliedMove);
    RUN_TEST(finishPosition_twoSearches_excludesMoveBenchAndResetsCounts);
    RUN_TEST(recordOutcome_counterCheck_keepsDefenceEntryDistinct);
}
