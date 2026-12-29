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
#include "../eval/mix9svqnnue.h"
#include "../game/board.h"
#include "../search/ab/searcher.h"
#include "../search/compact.h"
#include "../search/hashtable.h"
#include "../search/searchconfig.h"
#include "../search/searchengine.h"
#include "testutil.h"

#include <cmath>
#include <set>

namespace {
using namespace Search;
using namespace Search::AB;
using Args = MovePicker::ExtraArgs<MovePicker::MAIN>;
using Net  = Evaluation::mix9svq::Evaluator;

void readSearch_invalidRange_rejected()
{
    std::istringstream in("[search]\ncompact_candidates = 3\n");
    bool               loaded = Config::loadConfig(in);
    assert(!loaded);
}

void readSearch_missingFlag_legacy()
{
    std::istringstream in("[search]\n");
    bool               loaded = Config::loadConfig(in);
    assert(loaded && !SearchCfg.compactCandidates && !SearchConfig {}.compactCandidates);
}

void readSearch_enabledThenOmitted_resets()
{
    std::istringstream on("[search]\ncompact_candidates = true\n"), off("[general]\n");
    bool               enabled = Config::loadConfig(on) && SearchCfg.compactCandidates;
    bool               reset   = Config::loadConfig(off);
    assert(enabled && reset && !SearchCfg.compactCandidates);
}

void fullBoardCandidates_explicitRange_matchesConstruction()
{
    Board full(15, CandidateRange::FULL_BOARD), local(15, CandidateRange::SQUARE3_LINE4);
    full.newGame(STANDARD);
    local.newGame(STANDARD);
    Board copy(full, nullptr);
    assert(copy.fullBoardCandidates() && !local.fullBoardCandidates());
}

struct Fixture
{
    Board         board {15, CandidateRange::FULL_BOARD};
    SearchOptions opts;
    Fixture()
    {
        board.newGame(STANDARD);
        board.move(STANDARD, Pos(7, 7));
        opts.rule.rule = STANDARD;
        opts.maxNodes  = 1000;
    }
    bool eligible() const { return compactSearch(opts, board, typeid(Net), false, false); }
};

void compactSearch_normalPlay_enabled()
{
    Fixture f;
    assert(f.eligible());
}

void compactSearch_wrongEvaluator_disabled()
{
    Fixture f;
    assert(!compactSearch(f.opts, f.board, typeid(Evaluation::Evaluator), false, false));
}

void compactSearch_restrictedModes_disabled()
{
    Fixture f;
    auto    excluded = [&](auto modify) {
        auto opts = f.opts;
        modify(opts);
        return !compactSearch(opts, f.board, typeid(Net), false, false);
    };
    Board small(14, CandidateRange::FULL_BOARD), local(15, CandidateRange::SQUARE2);
    small.newGame(STANDARD);
    local.newGame(STANDARD);
    assert(!compactSearch(f.opts, small, typeid(Net), false, false));
    assert(!compactSearch(f.opts, local, typeid(Net), false, false));
    assert(!compactSearch(f.opts, f.board, typeid(Net), true, false));
    assert(excluded([](auto &o) { o.rule.rule = FREESTYLE; }));
    assert(excluded([](auto &o) { o.maxNodes = 0; }));
    assert(excluded([](auto &o) { o.blockMoves.push_back(Pos(3, 3)); }));
    assert(excluded([](auto &o) { o.rootMovesWhitelist.push_back(Pos(3, 3)); }));
    assert(excluded([](auto &o) { o.multiPV = 2; }));
    assert(excluded([](auto &o) { o.pondering = true; }));
    assert(excluded([](auto &o) { o.balanceMode = SearchOptions::BALANCE_ONE; }));
}

void useCompactCandidates_rootPvOrDeep_false()
{
    Fixture f;
    assert(!useCompactCandidates(f.board, true, 1, Pos::NONE));
    assert(!useCompactCandidates(f.board, false, 3, Pos::NONE));
}

void useCompactCandidates_standardShallow_true()
{
    Fixture f;
    assert(useCompactCandidates(f.board, false, 1, Pos::NONE));
}

void useCompactCandidates_fractionalBoundary_exact()
{
    Fixture f;
    assert(useCompactCandidates(f.board, false, 2, Pos::NONE));
    assert(!useCompactCandidates(f.board, false, std::nextafter(2.f, 3.f), Pos::NONE));
    assert(!useCompactCandidates(f.board, false, 0, Pos::NONE));
}

void useCompactCandidates_tacticalOrSpecial_false()
{
    Fixture f;
    for (Pos p : {Pos(0, 1), Pos(8, 7), Pos(1, 0), Pos(9, 7)})
        f.board.move(STANDARD, p);
    assert(f.board.p4Count(BLACK, B_FLEX4));
    assert(!useCompactCandidates(f.board, false, 1, Pos::NONE));
}

void search_singularAndDatabase_legacy()
{
    Fixture f;
    assert(!useCompactCandidates(f.board, false, 1, Pos(1, 1)));
    assert(!compactSearch(f.opts, f.board, typeid(Net), false, true));
}

void search_renjuForbiddenFallback_legacy()
{
    Fixture f;
    f.opts.rule.rule = RENJU;
    assert(!f.eligible());
}

void search_vcnPass_unchanged()
{
    Fixture f;
    f.opts.vcnMode = {BLACK, VCNLevel::VC2};
    f.board.move(STANDARD, Pos::PASS);
    assert(!f.eligible());
    assert(!useCompactCandidates(f.board, false, 1, Pos::NONE));
}

void checkMask(const Board &b)
{
    auto full = b.candidateIterSet();
    for (int r : {3, 2}) {
        auto actual = r == 3 ? compactCandidates<3>(b, full) : compactCandidates<2>(b, full);
        int  count  = 0;
        FOR_EVERY_EMPTY_POS(&b, p)
        {
            bool expected = false;
            for (int i = 0; i < b.ply(); ++i) {
                auto s  = b.getHistoryMove(i);
                int  dx = std::abs(p.x() - s.x()), dy = std::abs(p.y() - s.y());
                int  d = std::max(dx, dy);
                expected |= d <= r || (d == r + 1 && (!dx || !dy || dx == dy));
            }
            expected &= full.test(p);
            count += expected;
            assert(expected == actual.test(p));
            for (Color side : {BLACK, WHITE}) {
                auto pattern = b.pattern4(p, side);
                if (full.test(p) && (pattern == K_BLOCK3 || pattern >= I_BLOCK3_PLUS))
                    assert(actual.test(p));
            }
        }
        assert(count == actual.count());
    }
}

void compactCandidates_cornerAndEdge_clipped()
{
    Board b(15, CandidateRange::FULL_BOARD);
    b.newGame(STANDARD);
    for (Pos p : {Pos(0, 0), Pos(14, 0), Pos(0, 14), Pos(14, 14), Pos(0, 7)})
        b.move(STANDARD, p);
    checkMask(b);
}

void compactCandidates_radiusAndRay_matchOracle()
{
    Board b(15, CandidateRange::FULL_BOARD);
    for (int y = 0; y < 15; ++y)
        for (int x = 0; x < 15; ++x) {
            b.newGame(STANDARD);
            b.move(STANDARD, Pos(x, y));
            checkMask(b);
        }
}

void compactCandidates_bothSidesThreats_kept()
{
    Board b(15, CandidateRange::FULL_BOARD);
    b.newGame(STANDARD);
    for (int x = 3; x <= 6; ++x) {
        b.move(STANDARD, Pos(x, 2));
        b.move(STANDARD, Pos(x, 11));
        checkMask(b);
    }
    assert(b.p4Count(BLACK, A_FIVE) && b.p4Count(WHITE, A_FIVE));
}

void compactCandidates_undoAndSibling_matchesOracle()
{
    Fixture f;
    for (Pos p : {Pos(0, 0), Pos(3, 13), Pos(14, 12)}) {
        f.board.move(STANDARD, p);
        checkMask(f.board);
        f.board.undo(STANDARD);
        checkMask(f.board);
    }
}

void compactCandidates_configuredSubset_neverExpanded()
{
    Board b(15, CandidateRange::SQUARE2);
    b.newGame(STANDARD);
    b.move(STANDARD, Pos(7, 7));
    checkMask(b);
}

// Use the same neutral history with and without the vectorized scoring path.
struct Policy : Evaluation::Evaluator
{
    int      calls    = 0;
    bool     negative = false, interrupt = false;
    Bitboard flags {};
    Policy() : Evaluator(15, STANDARD) {}
    void                  initEmptyBoard() override {}
    Evaluation::ValueType evaluateValue(const Board &, Evaluation::AccLevel) override
    {
        return Evaluation::ValueType(VALUE_ZERO);
    }
    void
    evaluatePolicy(const Board &b, Evaluation::PolicyBuffer &buf, Evaluation::AccLevel) override
    {
        ++calls;
        flags = {};
        FOR_EVERY_EMPTY_POS(&b, p) if (buf.getComputeFlag(p.x(), p.y()))
        {
            flags.set(p);
            buf[p] = float((int(p) % 19) - (negative ? 21 : 7));
        }
        if (interrupt && calls == 2)
            b.thisThread()->engine.stopThinking();
    }
};

struct Picker
{
    SearchEngine  engine;
    Policy       *net;
    SearchThread *thread;
    Args          args {};
    Picker(bool empty = false)
    {
        SearchOptions opts;
        opts.rule.rule = STANDARD;
        opts.maxNodes  = 10000;
        engine.ctx.reset(opts, false);
        engine.setNumThreads(1);
        engine.waitForIdle();
        thread = engine.main();
        thread->clear();
        thread->evaluator = std::make_unique<Policy>();
        net               = static_cast<Policy *>(thread->evaluator.get());
        Board b(15, CandidateRange::FULL_BOARD);
        b.newGame(STANDARD);
        if (!empty)
            b.move(STANDARD, Pos(7, 7));
        thread->board          = std::make_unique<Board>(b, thread);
        args.compactCandidates = true;
    }
    Board &board() { return *thread->board; }
    using List = std::vector<std::pair<Pos, Score>>;
    List drain(bool expand = false)
    {
        MovePicker mp(STANDARD, board(), args);
        List       list;
        while (Pos p = mp())
            list.emplace_back(p, mp.curMoveScore());
        if (expand && mp.expandCandidates(mated_in(8)))
            while (Pos p = mp())
                list.emplace_back(p, mp.curMoveScore());
        return list;
    }
};

void generateEvaluatorMain_sameMask_scalarEqualsSimd()
{
    Picker          f;
    MainPolicyCache cache;
    cache.allocate(1, 64);
    auto scalar = f.drain();
    auto mask   = compactCandidates<3>(f.board(), f.board().candidateIterSet());
    f.args.historyScoring.mainHistory = &f.thread->searchDataAs<ABSearchData>()->mainHistory;
    f.args.policyCache                = &cache;
    auto cold = f.drain(), warm = f.drain();
    f.args.historyScoring.mainHistory = nullptr;
    auto scalarHit                    = f.drain();
    assert(scalar.size() == 56 && cold == scalar && warm == cold && scalarHit == cold);
    assert(cache.hits == 2 && f.net->calls == 2);
    for (auto [p, s] : cold)
        assert(mask.test(p) && f.net->flags.test(p) && s == 32 * ((int(p) % 19) - 7));
}

void generateEvaluatorMain_compactAndFull_distinctCacheKeys()
{
    Picker          f;
    MainPolicyCache cache;
    cache.allocate(1, 64);
    f.args.policyCache       = &cache;
    auto compact             = f.drain();
    f.args.compactCandidates = false;
    auto full                = f.drain();
    f.args.compactCandidates = true;
    auto again               = f.drain();
    assert(cache.probes == 3 && cache.hits == 0 && f.net->calls == 3);
    assert(full.size() == 224 && compact.size() == 56 && again == compact);
}

void generateEvaluatorMain_negativeTail_orderPreserved()
{
    Picker f;
    f.net->negative        = true;
    auto             moves = f.drain();
    auto             mask  = compactCandidates<3>(f.board(), f.board().candidateIterSet());
    Bitboard::Cursor cursor(mask);
    for (auto [p, s] : moves)
        assert(p == cursor.next() && s < 0);
    assert(!cursor.next());
}

void operatorCall_emptyShortAndMaximum_exactScores()
{
    for (int n : {0, 1, 15, 16, 17, 225}) {
        Picker f(true);
        f.args.compactCandidates = false;
        // Two-by-one alternating bands, with no four in any direction.
        for (int i = 0; i < 225 - n; i++) {
            Pos   p(i % 15, i / 15);
            Color side = Color(((p.x() + 2 * p.y()) % 4) / 2);
            if (f.board().sideToMove() != side)
                f.board().flipSide();
            f.board().move(STANDARD, p);
        }
        auto            scalar = f.drain();
        MainPolicyCache cache;
        cache.allocate(1, 64);
        f.args.policyCache                = &cache;
        f.args.historyScoring.mainHistory = &f.thread->searchDataAs<ABSearchData>()->mainHistory;
        auto cold = f.drain(), warm = f.drain();
        assert(int(cold.size()) == n && cold == scalar && warm == scalar);
        assert(cache.hits == size_t(n != 0));
    }
}

void pickNextMove_outsideTT_onceAndFirst()
{
    Picker f;
    f.args.ttMove       = Pos(0, 0);
    auto          moves = f.drain(true);
    std::set<Pos> seen;
    for (auto m : moves)
        seen.insert(m.first);
    assert(moves.front().first == Pos(0, 0) && moves.front().second == 0);
    assert(seen.size() == 224 && moves.size() == 224 && f.net->calls == 2);
}

void pickNextMove_skippedTT_notReintroduced()
{
    Picker f;
    f.args.ttMove = Pos(6, 6);
    auto moves    = f.drain(true);
    assert(moves.size() == 224 && moves.front().first == f.args.ttMove);
    for (size_t i = 1; i < moves.size(); ++i)
        assert(moves[i].first != f.args.ttMove);
}

void operatorCall_defenceOrNormalized_legacy()
{
    Picker f;
    f.args.useNormalizedPolicy = true;
    auto normalized            = f.drain();
    f.args.useNormalizedPolicy = false;
    for (Pos p : {Pos(0, 0), Pos(8, 7), Pos(0, 1), Pos(9, 7), Pos(1, 1), Pos(10, 7)})
        f.board().move(STANDARD, p);
    auto defence             = f.drain(true);
    f.args.compactCandidates = false;
    auto legacy              = f.drain();
    assert(normalized.size() == 224 && !defence.empty() && defence == legacy);
}

void expandCandidates_noneLegal_restoresOriginal()
{
    Picker f(true);
    auto   moves = f.drain(true);
    assert(moves.size() == 225 && f.net->calls == 1);
}

void expandCandidates_allLosing_searchesOmittedOnce()
{
    Picker        f;
    MovePicker    mp(STANDARD, f.board(), f.args);
    std::set<Pos> seen;
    while (Pos p = mp())
        assert(seen.insert(p).second);
    assert(seen.size() == 56 && mp.expandCandidates(VALUE_MATED_IN_MAX_PLY));
    while (Pos p = mp())
        assert(seen.insert(p).second);
    assert(seen.size() == 224 && !mp.expandCandidates(mated_in(10)));
}

void expandCandidates_quietCutoff_noExpansion()
{
    Picker     f;
    MovePicker mp(STANDARD, f.board(), f.args);
    auto       first = mp();
    assert(first && !mp.expandCandidates(VALUE_ZERO) && f.net->calls == 1);
}

// Synthetic TT leaves isolate recovery from the child search. Every local
// move loses. The only escape, when present, is outside the stencil.
struct Recovery
{
    Picker  f;
    HashKey key = f.board().zobristKey();
    Value   run(Pos escape, bool compact = true, bool interrupt = false)
    {
        TT.clear();
        f.net->interrupt                                      = interrupt;
        auto &b                                               = f.board();
        f.thread->searchDataAs<ABSearchData>()->compactSearch = compact;
        TT.store(key, VALUE_NONE, VALUE_ZERO, false, BOUND_NONE, Pos::NONE, 0, 1);
        FOR_EVERY_EMPTY_POS(&b, p)
        TT.store(b.zobristKeyAfter(p),
                 p == escape ? Value(-10) : mate_in(10),
                 VALUE_ZERO,
                 false,
                 BOUND_EXACT,
                 Pos::NONE,
                 8,
                 2);
        return searchCompactNode(b);
    }
    ~Recovery() { TT.clear(); }
};

void search_farOnlyDefence_escapesFalseMate()
{
    Recovery compact, full;
    auto     got       = compact.run(Pos(14, 14));
    auto     tt        = TT.peek(compact.key, 1);
    auto     reference = full.run(Pos(14, 14), false);
    assert(got == Value(10) && got == reference && tt && tt->move == Pos(14, 14));
    assert(compact.f.net->calls == 2 && full.f.net->calls == 1);
}

void search_allLosing_exhaustsLegalMoves()
{
    Recovery r;
    auto     value = r.run(Pos::NONE);
    assert(value == mated_in(10) && r.f.net->calls == 2 && r.f.thread->numNodes == 225);
}

void expandCandidates_interrupted_noPublication()
{
    Recovery r;
    auto     value = r.run(Pos::NONE, true, true);
    auto     tt    = TT.peek(r.key, 1);
    assert(r.f.net->calls == 2 && value == VALUE_NONE && tt && tt->bound == BOUND_NONE);
    assert(r.f.board().zobristKey() == r.key);
}

void useCompactCandidates_afterEightyStones_false()
{
    Board b(15, CandidateRange::FULL_BOARD);
    b.newGame(STANDARD);
    for (int i = 0; i < 81; i++) {
        Pos p(i % 15, i / 15);
        if (b.sideToMove() != Color(((p.x() + 2 * p.y()) % 4) / 2))
            b.flipSide();
        b.move(STANDARD, p);
    }
    bool after = useCompactCandidates(b, false, 1, Pos::NONE);
    b.undo(STANDARD);
    assert(!after && useCompactCandidates(b, false, 1, Pos::NONE));
}

}  // namespace
void runCompactCandidatesTests()
{
    RUN_TEST(readSearch_invalidRange_rejected);
    RUN_TEST(readSearch_missingFlag_legacy);
    RUN_TEST(readSearch_enabledThenOmitted_resets);
    RUN_TEST(fullBoardCandidates_explicitRange_matchesConstruction);
    RUN_TEST(compactSearch_normalPlay_enabled);
    RUN_TEST(compactSearch_wrongEvaluator_disabled);
    RUN_TEST(compactSearch_restrictedModes_disabled);
    RUN_TEST(useCompactCandidates_rootPvOrDeep_false);
    RUN_TEST(useCompactCandidates_standardShallow_true);
    RUN_TEST(useCompactCandidates_fractionalBoundary_exact);
    RUN_TEST(useCompactCandidates_tacticalOrSpecial_false);
    RUN_TEST(search_singularAndDatabase_legacy);
    RUN_TEST(search_renjuForbiddenFallback_legacy);
    RUN_TEST(search_vcnPass_unchanged);
    RUN_TEST(compactCandidates_cornerAndEdge_clipped);
    RUN_TEST(compactCandidates_radiusAndRay_matchOracle);
    RUN_TEST(compactCandidates_bothSidesThreats_kept);
    RUN_TEST(compactCandidates_undoAndSibling_matchesOracle);
    RUN_TEST(compactCandidates_configuredSubset_neverExpanded);
    RUN_TEST(generateEvaluatorMain_sameMask_scalarEqualsSimd);
    RUN_TEST(generateEvaluatorMain_compactAndFull_distinctCacheKeys);
    RUN_TEST(generateEvaluatorMain_negativeTail_orderPreserved);
    RUN_TEST(operatorCall_emptyShortAndMaximum_exactScores);
    RUN_TEST(pickNextMove_outsideTT_onceAndFirst);
    RUN_TEST(pickNextMove_skippedTT_notReintroduced);
    RUN_TEST(operatorCall_defenceOrNormalized_legacy);
    RUN_TEST(expandCandidates_noneLegal_restoresOriginal);
    RUN_TEST(expandCandidates_allLosing_searchesOmittedOnce);
    RUN_TEST(expandCandidates_quietCutoff_noExpansion);
    RUN_TEST(search_farOnlyDefence_escapesFalseMate);
    RUN_TEST(search_allLosing_exhaustsLegalMoves);
    RUN_TEST(expandCandidates_interrupted_noPublication);
    RUN_TEST(useCompactCandidates_afterEightyStones_false);
}
