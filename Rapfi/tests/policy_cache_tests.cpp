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

// PERF-13 experiment, 2026-12-28.
#include "../config.h"
#include "../eval/mix10nnue.h"
#include "../eval/mix9svqnnue.h"
#include "../game/board.h"
#include "../search/ab/memory.h"
#include "../search/ab/searcher.h"
#include "../search/hashtable.h"
#include "../search/movepick.h"
#include "../search/searchconfig.h"
#include "../search/searchengine.h"
#include "testutil.h"

#include <algorithm>
#include <cassert>
#include <sstream>

std::unique_ptr<Evaluation::Evaluator> makeCacheEvaluator(int, Rule);
namespace Command::GomocupProtocol {
extern Search::SearchOptions  options;
extern std::unique_ptr<Board> board;
void                          start(std::istream &);
void                          getOption(std::istream &);
}  // namespace Command::GomocupProtocol

namespace {
using namespace Search;
using namespace Search::AB;
using Cache = MainPolicyCache;
using Net   = Evaluation::mix9svq::Evaluator;

struct Table
{
    Board      b {MAX_BOARD_SIZE};
    Cache      cache;
    Bitboard   bits {};
    ScoredMove list[MAX_MOVES];
    Table(int count = 2, size_t entries = Cache::Capacity)
    {
        b.newGame(FREESTYLE);
        cache.allocate(1, entries);
        for (int i = 0; i < count; i++) {
            Pos p(i % MAX_BOARD_SIZE, i / MAX_BOARD_SIZE);
            bits.set(p);
            list[i].pos      = p;
            list[i].rawScore = Score(i * 255 - 32768);
        }
    }
    void          save(int n = 2) { cache.store(b, bits, list, n); }
    const Score  *find() { return cache.lookup(b, bits); }
    Cache::Entry &slot() { return cache.entries[b.zobristKey() & cache.mask]; }
};

void horizontalRows_lastRow_preservesColors()
{
    Board b(22);
    b.newGame(FREESTYLE);
    b.move(FREESTYLE, Pos(0, 21));
    b.move(FREESTYLE, Pos(21, 21));
    auto row = b.horizontalRows()[21] >> (2 * BOARD_BOUNDARY);
    assert((row & 3) == 2 && ((row >> 42) & 3) == 1);
}

void lookup_samePositionAndList_returnsStoredScores()
{
    Table t;
    t.save();
    auto s = t.find();
    assert(s && s[0] == -32768 && s[1] == -32513);
}

void lookup_collidingKeyOtherSide_misses()
{
    for (size_t entries : {size_t(64), Cache::Capacity}) {
        Table t(2, entries);
        t.save();
        t.slot().side = WHITE;
        assert(!t.find());
    }
}

void lookup_collidingKeyOtherStones_misses()
{
    for (size_t entries : {size_t(64), Cache::Capacity}) {
        Table t(2, entries);
        t.b.move(FREESTYLE, Pos(21, 21));
        t.save();
        t.slot().rows[21] ^= uint64_t(3) << 52;
        assert(!t.find());
    }
}

void lookup_changedMask_miss()
{
    for (size_t entries : {size_t(64), Cache::Capacity}) {
        Table t(2, entries);
        t.save();
        t.bits.clear(Pos(0, 0));
        t.bits.set(Pos(21, 21));
        assert(!t.find());
    }
}

void lookup_differentKeySameSlot_misses()
{
    for (size_t entries : {size_t(64), Cache::Capacity}) {
        Table t(2, entries);
        t.save();
        t.slot().key ^= Cache::Capacity;
        assert(!t.find());
    }
}

void store_replacement_invalidatesOldList()
{
    Table t;
    t.save();
    auto old = t.bits;
    t.bits.clear(Pos(1, 0));
    t.bits.set(Pos(2, 0));
    t.list[1].pos = Pos(2, 0);
    t.save();
    assert(!t.cache.lookup(t.b, old) && t.find());
}

void store_maximumList_roundTripsScores()
{
    Table t(Cache::MaxMoves);
    t.save(Cache::MaxMoves);
    auto s = t.find();
    assert(s);
    for (int i = 0; i < Cache::MaxMoves; i++)
        assert(s[i] == t.list[i].rawScore);
}

void store_over256_skipped()
{
    for (size_t entries : {size_t(64), Cache::Capacity}) {
        Table t(Cache::MaxMoves + 1, entries);
        t.save(Cache::MaxMoves + 1);
        assert(!t.find());
    }
}

void store_shortTail_noStaleRead()
{
    for (size_t entries : {size_t(64), Cache::Capacity}) {
        Table t(Cache::MaxMoves, entries);
        t.save(Cache::MaxMoves);
        auto old = t.bits;
        t.bits   = {};
        t.bits.set(t.list[0].pos);
        t.list[0].rawScore = 17;
        t.save(1);
        auto scores = t.find();
        assert(scores && scores[0] == 17 && t.slot().count == 1 && !t.cache.lookup(t.b, old));
    }
}

void allocate_manyWorkers_respectsTotalBudget()
{
    for (size_t n : {0u, 1u, 2u, 3u, 7u, 8u, 256u, 65536u}) {
        Cache c;
        c.allocate(n);
        if (!n || n > Cache::Capacity)
            assert(!c.entries);
        else
            assert(c.entries && (c.mask + 1) * n <= Cache::Capacity && !(c.mask & (c.mask + 1)));
    }
}

void allocate_allocationFailure_safeFallback()
{
    Table t;
    t.save();
    t.cache.allocate(1, Cache::Capacity, [](size_t) -> Cache::Entry * { return nullptr; });
    assert(!t.cache.entries && t.cache.mask == 0);
}

constexpr size_t MiB = 1024 * 1024;

void planAbMemory_tinyBudget_cacheOff()
{
    for (size_t bytes : {size_t(1), size_t(1023), 8 * MiB, 40 * MiB}) {
        auto p = planAbMemory(bytes, 0, 1, STANDARD, 15);
        assert(!p.cacheEntries && p.ttKB == 1);
    }
}

void planAbMemory_largeInputs_noOverflow()
{
    auto huge    = planAbMemory(SIZE_MAX, 0, 1, STANDARD, 15);
    auto reserve = planAbMemory(SIZE_MAX, SIZE_MAX, 1, STANDARD, 15);
    auto workers = planAbMemory(SIZE_MAX, 0, SIZE_MAX, STANDARD, 15);
    auto empty   = planAbMemory(128 * MiB, 0, 0, STANDARD, 15);
    assert(huge.ttKB <= SIZE_MAX / 2 / 1024 && huge.ttKB >= 8192);
    assert(huge.cacheEntries == Cache::Capacity);
    for (auto p : {reserve, workers, empty})
        assert(!p.cacheEntries && p.ttKB == 1);
}

void planAbMemory_nonPowerWorkers_bounded()
{
    for (size_t n : {1u, 3u, 7u, 8u}) {
        auto   p     = planAbMemory(256 * MiB, 0, n, STANDARD, 15);
        size_t share = p.cacheEntries / n;
        assert(share && !(share & (share - 1)) && share * n == p.cacheEntries);
        assert(p.cacheEntries <= Cache::Capacity && 2 * p.cacheEntries > Cache::Capacity);
        assert(p.reserveBytes + p.ttKB * 1024 + p.cacheEntries * sizeof(Cache::Entry) <= 256 * MiB);
    }
}

void planAbMemory_dualRenju_reservesBoth()
{
    auto single = planAbMemory(128 * MiB, 0, 1, STANDARD, 15);
    auto dual   = planAbMemory(128 * MiB, 0, 1, RENJU, 15);
    assert(dual.reserveBytes == single.reserveBytes + 18 * MiB);
    assert(dual.ttKB + 18 * 1024 == single.ttKB);
}

void planAbMemory_roundingAndReserve_chargedOnce()
{
    auto p = planAbMemory(128 * MiB - 1, 80, 1, STANDARD, 15);
    assert(p.reserveBytes == 80 * MiB && p.cacheEntries == Cache::Capacity);
    size_t left = 128 * MiB - 1 - p.reserveBytes - sizeof(Cache::Entry) * p.cacheEntries;
    assert(p.ttKB == left / (2 * MiB) * 2048);
}

void planAbMemory_lastByte_boundsCache()
{
    size_t edge  = 80 * MiB + 8 * MiB + sizeof(Cache::Entry);
    auto   below = planAbMemory(edge - 1, 80, 1, STANDARD, 15);
    auto   exact = planAbMemory(edge, 80, 1, STANDARD, 15);
    assert(!below.cacheEntries && below.ttKB == 8192);
    assert(exact.cacheEntries == 1 && exact.ttKB == 8192);
}

void planAbMemory_unsupportedShape_uncached()
{
    auto large = planAbMemory(256 * MiB, 0, 1, FREESTYLE, 20);
    auto many  = planAbMemory(512 * MiB, 0, 9, STANDARD, 15);
    assert(!large.cacheEntries && !many.cacheEntries);
}

void workerSlots_extremes_safe()
{
    assert(!Cache::workerSlots(0, SIZE_MAX));
    assert(!Cache::workerSlots(SIZE_MAX, SIZE_MAX));
    assert(!Cache::workerSlots(3, 2));
    assert(Cache::workerSlots(1, SIZE_MAX) == Cache::Capacity);
    assert(Cache::workerSlots(3, 191) == 32);
}

void allocate_zeroSlots_uncached()
{
    Table t;
    t.cache.allocate(1, 0);
    assert(!t.cache.entries && !t.cache.mask);
}

void allocate_threeWorkers_bounded()
{
    Cache c;
    c.allocate(3, 192);
    assert(c.entries && c.mask == 63 && 3 * (1 + c.mask) == 192);
}

namespace GP = Command::GomocupProtocol;

struct Budget
{
    ScopedCoutCapture      output;
    SearchOptions          saved   = GP::options;
    SearchConfig           cfg     = SearchCfg;
    Config::GeneralConfig  general = Config::GeneralCfg;
    size_t                 tt = TT.hashSizeKB(), threads = Engine.size();
    std::unique_ptr<Board> board = std::move(GP::board);

    Budget()
    {
        Engine.waitForIdle();
        Engine.setNumThreads(1);
        GP::options                                   = {};
        GP::options.rule                              = {STANDARD, GameRule::FREEOPEN};
        Config::GeneralCfg.memoryReservedMB[STANDARD] = 0;
        Config::GeneralCfg.memoryReservedMB[RENJU]    = 0;
        SearchCfg.budgetedPolicyCache                 = true;
    }
    ~Budget()
    {
        Engine.waitForIdle();
        GP::board          = std::move(board);
        GP::options        = saved;
        SearchCfg          = cfg;
        Config::GeneralCfg = general;
        Engine.setNumThreads(threads);
        TT.resize(tt);
    }
    void option(const char *line)
    {
        std::istringstream in(line);
        GP::getOption(in);
    }
};

void planAbMemory_zeroProtocolValue_usesDocumentedBudget()
{
    Budget b;
    b.option("MAX_MEMORY 0");
    assert(GP::options.maxMemoryBytes == 350 * MiB);
    assert(TT.hashSizeKB() == planAbMemory(350 * MiB, 0, 1, STANDARD, 15).ttKB);
}

void setSearcherMemoryLimit_repeatedOptions_idempotent()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    TT.store(123, Value(1), Value(2), false, BOUND_EXACT, Pos(7, 7), 3, 0);
    b.option("MAX_MEMORY 134217728");
    assert(TT.peek(123, 0) && TT.hashSizeKB() == planAbMemory(128 * MiB, 0, 1, STANDARD, 15).ttKB);
}

void setSearcherMemoryLimit_ruleSwitch_replansFromOriginal()
{
    Budget b;
    Config::GeneralCfg.memoryReservedMB[RENJU] = 140;
    b.option("MAX_MEMORY 134217728");
    size_t original = TT.hashSizeKB();
    b.option("RULE 4");
    size_t small = TT.hashSizeKB();
    b.option("RULE 1");
    assert(small == 1 && original > 8192 && TT.hashSizeKB() == original);
}

void setSearcherMemoryLimit_hashSizeAfterCap_obeysContract()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    size_t original = TT.hashSizeKB();
    b.option("HASH_SIZE 8193");
    size_t exact = TT.hashSizeKB();
    b.option("HASH_SIZE 262144");
    assert(exact == 8193 && TT.hashSizeKB() == original && GP::options.maxMemoryBytes == 128 * MiB);
}

void getOption_hashOnly_keepsUncappedControl()
{
    Budget b;
    b.option("HASH_SIZE 8193");
    assert(!GP::options.maxMemoryBytes && TT.hashSizeKB() == 8193);
}

void getOption_workerChange_replansFromCap()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    b.option("THREAD_NUM 3");
    auto p = planAbMemory(128 * MiB, 0, Engine.size(), STANDARD, 15);
    assert(TT.hashSizeKB() == p.ttKB && GP::options.policyCacheEntries == p.cacheEntries);
}

void getOption_searcherSwitch_restoresBudget()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    size_t original = TT.hashSizeKB();
    b.option("SEARCH_TYPE MCTS");
    size_t graphAndTT = Engine.searcher()->getMemoryLimit();
    auto   entries    = GP::options.policyCacheEntries;
    b.option("SEARCH_TYPE ALPHABETA");
    assert(graphAndTT == 128 * 1024 && !entries);
    assert(TT.hashSizeKB() == original && GP::options.policyCacheEntries);
}

void start_boardResize_replans()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    std::istringstream size("20");
    GP::start(size);
    assert(!GP::options.policyCacheEntries);
    assert(TT.hashSizeKB() == planAbMemory(128 * MiB, 0, 1, STANDARD, 20).ttKB);
}

void loadConfig_optIn_requiresMix()
{
    Budget             b;
    std::istringstream in("[search]\nbudgeted_policy_cache=true\n");
    bool               ok = Config::loadConfig(in);
    assert(ok && !SearchCfg.budgetedPolicyCache && !SearchConfig {}.budgetedPolicyCache);
}

void loadConfig_cappedReload_keepsWarmEntry()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    std::istringstream in("[general]\ndefault_tt_size_kb=8192\n"
                          "[search]\ndefault_searcher='alphabeta'\nbudgeted_policy_cache=true\n"
                          "[model.evaluator]\ntype='mix9svq'\n"
                          "[[model.evaluator.weights]]\nweight_file='unused'\n");
    TT.store(123, Value(1), Value(2), false, BOUND_EXACT, Pos(7, 7), 3, 0);
    bool ok = Config::loadConfig(in, false, &GP::options);
    Engine.setupEvaluator(nullptr);
    assert(ok && SearchCfg.budgetedPolicyCache && TT.peek(123, 0));
}

void cacheEnabled_optOut_legacy()
{
    Budget b;
    SearchCfg.budgetedPolicyCache = false;
    b.option("MAX_MEMORY 67108864");
    assert(TT.hashSizeKB() == 65536);
    assert(!cacheEnabled(GP::options, typeid(Net), 65536, false, false, false));
}

void cacheEnabled_insufficientBudget_false()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    b.option("HASH_SIZE 8191");
    assert(!GP::options.policyCacheEntries);
    assert(!cacheEnabled(GP::options, typeid(Net), TT.hashSizeKB(), false, false, false));
}

void cacheEnabled_eligibleCappedMix_true()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    assert(cacheEnabled(GP::options, typeid(Net), TT.hashSizeKB(), false, false, false));
}

void cacheEnabled_mctsPonderDbTraining_false()
{
    Budget b;
    b.option("MAX_MEMORY 134217728");
    auto &o = GP::options;
    assert(!cacheEnabled(o, typeid(Net), 8192, true, false, false));
    assert(!cacheEnabled(o, typeid(Net), 8192, false, true, false));
    assert(!cacheEnabled(o, typeid(Net), 8192, false, false, true));
    assert(!cacheEnabled(o, typeid(Evaluation::mix10::Evaluator), 8192, false, false, false));
    o.vcnMode.n = VCNLevel::VC2;
    assert(!cacheEnabled(o, typeid(Net), 8192, false, false, false));
}

void getOption_maxMemory_marksLimited()
{
    namespace GP = Command::GomocupProtocol;
    auto saved   = GP::options;
    auto size    = Engine.searcher()->getMemoryLimit();
    GP::options  = {};
    std::istringstream hash("HASH_SIZE 8192"), capped("MAX_MEMORY 16777216"), zero("MAX_MEMORY 0");
    GP::getOption(hash);
    bool hashOnly = GP::options.maxMemoryBytes;
    GP::getOption(capped);
    bool               limited = GP::options.maxMemoryBytes;
    std::istringstream resize("HASH_SIZE 8192");
    GP::getOption(resize);
    bool stillLimited = GP::options.maxMemoryBytes;
    GP::options       = {};
    GP::getOption(zero);
    bool defaultCap = GP::options.maxMemoryBytes;
    GP::options     = saved;
    Engine.searcher()->setMemoryLimit(size);
    assert(!hashOnly && limited && stillLimited && defaultCap);
}

void cacheEnabled_explicitMemoryLimit_respectsBudget()
{
    SearchOptions o;
    o.maxMemoryBytes = 128 * MiB;
    assert(!cacheEnabled(o, typeid(Net), 32768, false, false, false));
}

void cacheEnabled_ordinaryMix9_true()
{
    assert(cacheEnabled({}, typeid(Net), 8192, false, false, false));
}

void cacheEnabled_ponderOrTraining_false()
{
    assert(!cacheEnabled({}, typeid(Net), 8192, true, false, false));
    assert(!cacheEnabled({}, typeid(Net), 8192, false, false, true));
}

void cacheEnabled_databaseOrSmallTable_false()
{
    assert(!cacheEnabled({}, typeid(Net), 8192, false, true, false));
    assert(!cacheEnabled({}, typeid(Net), 8191, false, false, false));
}

void cacheEnabled_mix10EvenWithSameBoard_false()
{
    assert(!cacheEnabled({}, typeid(Evaluation::mix10::Evaluator), 8192, false, false, false));
}

void cacheEnabled_vcn_false()
{
    SearchOptions o;
    o.vcnMode.n = VCNLevel::VC2;
    assert(!cacheEnabled(o, typeid(Net), 8192, false, false, false));
}

struct Picker
{
    SearchEngine                 engine;
    Board                        src {20, CandidateRange::SQUARE3_LINE4};
    std::unique_ptr<Board>       b;
    Cache                        cache;
    std::unique_ptr<MainHistory> hist = std::make_unique<MainHistory>();
    CounterMoveHistory           cm;
    Picker(bool empty = false, size_t entries = Cache::Capacity)
    {
        hist->clear(FREESTYLE);
        cm.init({Pos::NONE, NONE});
        cache.allocate(1, entries);
        engine.setNumThreads(1);
        engine.waitForIdle();
        engine.main()->evaluator = makeCacheEvaluator(20, FREESTYLE);
        src.newGame(FREESTYLE);
        if (!empty)
            src.move(FREESTYLE, Pos(16, 16));
        b = std::make_unique<Board>(src, engine.main());
    }
    auto drain(Cache *c, Pos tt = Pos::NONE, bool normalized = false)
    {
        MovePicker::ExtraArgs<MovePicker::MAIN> args {tt, {hist.get(), &cm, 127}};
        args.useNormalizedPolicy = normalized;
        args.policyCache         = c;
        MovePicker                         mp(FREESTYLE, *b, args);
        std::vector<std::pair<Pos, Score>> out;
        while (Pos p = mp()) {
            if (p != tt)
                assert(mp.hasPolicyScore());
            out.emplace_back(p, mp.curMoveScore());
        }
        return out;
    }
};

void cacheEnabled_traceOrNormalizedPolicy_false()
{
    Picker p;
    p.drain(&p.cache, Pos::NONE, true);
    assert(!p.cache.probes && !cacheEnabled({}, typeid(Net), 8192, false, false, true));
}

void generateEvaluatorMain_cacheHit_sameOrderAndScores()
{
    Picker p;
    auto   ref  = p.drain(nullptr);
    auto   miss = p.drain(&p.cache);
    auto   hit  = p.drain(&p.cache);
    assert(!ref.empty() && ref == miss && ref == hit && p.cache.hits == 1);
}

void lookup_sameRawDifferentHistory_rescored()
{
    for (size_t entries : {size_t(64), Cache::Capacity}) {
        Picker p(false, entries);
        auto   before = p.drain(&p.cache);
        p.hist->update(*p.b, before.back().first, HIST_QUIET, 10692);
        p.cm.init({before.front().first, NONE});
        auto ref   = p.drain(nullptr);
        auto after = p.drain(&p.cache);
        assert(after != before && after == ref && p.cache.hits == 1);
    }
}

void generateEvaluatorMain_priorTTMove_skipsDuplicate()
{
    Picker p;
    auto   all   = p.drain(&p.cache);
    Pos    tt    = all.back().first;
    auto   ref   = p.drain(nullptr, tt);
    auto   after = p.drain(&p.cache, tt);
    assert(after.size() == all.size() && after.front().first == tt && after == ref
           && p.cache.hits == 1);
}

void generateEvaluatorMain_emptyList_skipsLookup()
{
    Picker p(true);
    auto   out = p.drain(&p.cache);
    assert(out.empty() && !p.cache.probes);
}

void generateEvaluatorMain_hitThenMoveUndoAndEval_matchesUncached()
{
    Picker    p;
    auto     &b  = *p.b;
    auto     &ev = *p.engine.main()->evaluator;
    const Pos a(14, 14), c(15, 16);
    b.move(FREESTYLE, a);
    b.move(FREESTYLE, c);
    auto ref = p.drain(&p.cache);
    b.undo(FREESTYLE);
    b.undo(FREESTYLE);
    ev.evaluateValue(b);
    b.move(FREESTYLE, a);
    b.move(FREESTYLE, c);
    auto                                 hit = p.drain(&p.cache);
    Evaluation::mix9svq::AccumulatorDump dump;
    bool ok = Evaluation::mix9svq::dumpAccumulator(ev, b.sideToMove(), dump);
    b.move(FREESTYLE, Pos(13, 14));
    b.undo(FREESTYLE);
    b.undo(FREESTYLE);
    b.move(FREESTYLE, Pos(14, 15));
    auto fresh = makeCacheEvaluator(20, FREESTYLE);
    fresh->syncWithBoard(b);
    auto                     v = ev.evaluateValue(b), vf = fresh->evaluateValue(b);
    Evaluation::PolicyBuffer policy(20), oracle(20);
    policy.setComputeFlagForAllEmptyCell(b);
    oracle.setComputeFlagForAllEmptyCell(b);
    ev.evaluatePolicy(b, policy);
    fresh->evaluatePolicy(b, oracle);
    assert(ref == hit && p.cache.hits == 1 && ok && dump.version == 1);
    assert(v.win() == vf.win() && v.draw() == vf.draw() && v.loss() == vf.loss());
    for (int i = 0; i < b.cellCount(); i++)
        if (policy.getComputeFlag(i))
            assert(policy(i) == oracle(i));
}

struct Roots
{
    ScopedCoutCapture capture;
    SearchEngine      engine;
    size_t            previous = Engine.searcher()->getMemoryLimit();
    int               clean    = 0;
    void              replace()
    {
        engine.setupEvaluator([](int n, Rule r, auto) { return makeCacheEvaluator(n, r); });
    }
    Roots()
    {
        engine.setNumThreads(1);
        engine.waitForIdle();
        engine.searcher()->setMemoryLimit(8192);
        replace();
        auto &sd             = *engine.main()->searchDataAs<ABSearchData>();
        sd.observeAspiration = [this, &sd](uint32_t, Depth d) {
            if (d != 1)
                return;
            auto &cache = sd.policyCache;
            if (cache.entries && !cache.entries[0].count)
                ++clean;
            if (cache.entries)
                cache.entries[0].count = 1;
        };
    }
    ~Roots() { engine.searcher()->setMemoryLimit(previous); }
    bool run(int size = 15, Rule rule = FREESTYLE)
    {
        Board b(size);
        b.newGame(rule);
        b.move(rule, Pos(7, 7));
        SearchOptions o;
        o.rule     = {rule, GameRule::FREEOPEN};
        o.maxDepth = o.startDepth = 1;
        o.disableOpeningQuery     = true;
        engine.startThinking(b, o);
        engine.waitForIdle();
        return !engine.main()->searchDataAs<ABSearchData>()->policyCache.entries;
    }
};
#ifndef POLICY_TRAINING
void search_cappedWorkers_obeyPlanAndRelease()
{
    Budget b;
    b.option("THREAD_NUM 3");
    b.option("MAX_MEMORY 134217728");
    Engine.setupEvaluator([](int n, Rule r, auto) { return makeCacheEvaluator(n, r); });
    Engine.clear(true);
    Board position(15);
    position.newGame(STANDARD);
    position.move(STANDARD, Pos(7, 7));
    GP::options.maxDepth            = 2;
    GP::options.disableOpeningQuery = true;

    Engine.startThinking(position, GP::options);
    Engine.waitForIdle();
    Engine.setupEvaluator(nullptr);
    for (auto &th : Engine) {
        auto &cache = th->searchDataAs<ABSearchData>()->policyCache;
        assert(!cache.entries
               && (cache.mask + 1) * Engine.size() == GP::options.policyCacheEntries);
    }
}

void search_newRootOrEvaluator_clearsEntries()
{
    Roots r;
    bool  first  = r.run();
    bool  second = r.run();
    r.replace();
    bool third = r.run();
    assert(first && second && third && r.clean == 3);
}

void search_newRuleOrSize_clearsEntries()
{
    Roots r;
    bool  first  = r.run();
    bool  second = r.run(15, STANDARD);
    bool  third  = r.run(20, STANDARD);
    assert(first && second && third && r.clean == 3);
}
#endif
}  // namespace

void runPolicyCacheTests()
{
    RUN_TEST(horizontalRows_lastRow_preservesColors);
    RUN_TEST(lookup_samePositionAndList_returnsStoredScores);
    RUN_TEST(lookup_collidingKeyOtherSide_misses);
    RUN_TEST(lookup_collidingKeyOtherStones_misses);
    RUN_TEST(lookup_changedMask_miss);
    RUN_TEST(lookup_differentKeySameSlot_misses);
    RUN_TEST(store_replacement_invalidatesOldList);
    RUN_TEST(store_maximumList_roundTripsScores);
    RUN_TEST(store_over256_skipped);
    RUN_TEST(store_shortTail_noStaleRead);
    RUN_TEST(allocate_manyWorkers_respectsTotalBudget);
    RUN_TEST(allocate_allocationFailure_safeFallback);
    RUN_TEST(planAbMemory_tinyBudget_cacheOff);
    RUN_TEST(planAbMemory_largeInputs_noOverflow);
    RUN_TEST(planAbMemory_nonPowerWorkers_bounded);
    RUN_TEST(planAbMemory_dualRenju_reservesBoth);
    RUN_TEST(planAbMemory_roundingAndReserve_chargedOnce);
    RUN_TEST(planAbMemory_lastByte_boundsCache);
    RUN_TEST(planAbMemory_unsupportedShape_uncached);
    RUN_TEST(workerSlots_extremes_safe);
    RUN_TEST(allocate_zeroSlots_uncached);
    RUN_TEST(allocate_threeWorkers_bounded);
    RUN_TEST(planAbMemory_zeroProtocolValue_usesDocumentedBudget);
    RUN_TEST(setSearcherMemoryLimit_repeatedOptions_idempotent);
    RUN_TEST(setSearcherMemoryLimit_ruleSwitch_replansFromOriginal);
    RUN_TEST(setSearcherMemoryLimit_hashSizeAfterCap_obeysContract);
    RUN_TEST(getOption_hashOnly_keepsUncappedControl);
    RUN_TEST(getOption_workerChange_replansFromCap);
    RUN_TEST(getOption_searcherSwitch_restoresBudget);
    RUN_TEST(start_boardResize_replans);
    RUN_TEST(loadConfig_optIn_requiresMix);
    RUN_TEST(loadConfig_cappedReload_keepsWarmEntry);
    RUN_TEST(cacheEnabled_optOut_legacy);
    RUN_TEST(cacheEnabled_insufficientBudget_false);
    RUN_TEST(cacheEnabled_eligibleCappedMix_true);
    RUN_TEST(cacheEnabled_mctsPonderDbTraining_false);
    RUN_TEST(getOption_maxMemory_marksLimited);
    RUN_TEST(cacheEnabled_explicitMemoryLimit_respectsBudget);
    RUN_TEST(cacheEnabled_ordinaryMix9_true);
    RUN_TEST(cacheEnabled_ponderOrTraining_false);
    RUN_TEST(cacheEnabled_databaseOrSmallTable_false);
    RUN_TEST(cacheEnabled_mix10EvenWithSameBoard_false);
    RUN_TEST(cacheEnabled_vcn_false);
    RUN_TEST(cacheEnabled_traceOrNormalizedPolicy_false);
    RUN_TEST(generateEvaluatorMain_cacheHit_sameOrderAndScores);
    RUN_TEST(lookup_sameRawDifferentHistory_rescored);
    RUN_TEST(generateEvaluatorMain_priorTTMove_skipsDuplicate);
    RUN_TEST(generateEvaluatorMain_emptyList_skipsLookup);
    RUN_TEST(generateEvaluatorMain_hitThenMoveUndoAndEval_matchesUncached);
#ifndef POLICY_TRAINING
    RUN_TEST(search_cappedWorkers_obeyPlanAndRelease);
    RUN_TEST(search_newRootOrEvaluator_clearsEntries);
    RUN_TEST(search_newRuleOrSize_clearsEntries);
#endif
}
