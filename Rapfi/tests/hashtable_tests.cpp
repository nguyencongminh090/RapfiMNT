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

#include "../core/compressor.h"
#include "../game/board.h"
#include "../search/hashtable.h"
#include "../search/searchengine.h"
#include "../search/vcn.h"
#include "testutil.h"

#include <cassert>
#include <cstring>
#include <sstream>
#ifdef MULTI_THREADING
    #include <thread>
    #include <vector>
#endif

namespace {

using Search::HashTable;

constexpr HashKey ZeroTag     = 0xa1b2c3d400000000ULL;
constexpr HashKey OrdinaryTag = 0xa1b2c3d4e5f6beefULL;
constexpr Pos     Best {7, 7};

struct Probe
{
    Value value, eval;
    bool  pv;
    Bound bound;
    Pos   move;
    int   depth;

    bool read(HashTable &table, HashKey key)
    {
        return table.probe(key, value, eval, pv, bound, move, depth, 0);
    }
};

void probe_clearedZeroTag_returnsMiss()
{
    for (HashKey key : {ZeroTag, OrdinaryTag}) {
        HashTable table(1);
        Probe     result;
        assert(!result.read(table, key));
    }
}

void probe_emptySlot_doesNotRefreshGeneration()
{
    HashTable table(1);
    table.incGeneration();
    // hashUsage skips empty slots, so compare the actual serialized table.
    std::ostringstream before, after;
    table.dump(before);

    Probe result;
    result.read(table, ZeroTag);
    table.dump(after);

    assert(before.str() == after.str());
}

void probe_occupiedZeroTag_refreshesGeneration()
{
    // Key zero maps to the only bucket sampled by hashUsage on this small table.
    HashTable table(1);
    table.store(0, Value(137), Value(-21), true, BOUND_EXACT, Best, 9, 0);
    table.incGeneration();
    const int before = table.hashUsage();
    Probe     result;

    const bool hit = result.read(table, 0);

    assert(hit && before == 0 && table.hashUsage() == 200);
}

void probe_storedZeroTag_returnsPayload()
{
    for (HashKey key : {ZeroTag, OrdinaryTag}) {
        HashTable table(1);
        table.store(key, Value(137), Value(0), true, BOUND_EXACT, Pos::PASS, DEPTH_QVCF, 0);
        Probe result;

        assert(result.read(table, key));
        assert(result.value == 137 && result.eval == 0);
        assert(result.pv && result.bound == BOUND_EXACT);
        assert(result.move == Pos::PASS && result.depth == DEPTH_QVCF);
    }
}

void store_firstZeroTagNone_keepsNone()
{
    HashTable table(1);
    Probe     result;

    table.store(ZeroTag, VALUE_NONE, Value(0), false, BOUND_NONE, Pos::NONE, DEPTH_NONE, 0);

    assert(result.read(table, ZeroTag));
    assert(result.move == Pos::NONE && result.depth == DEPTH_NONE);
}

void store_zeroTagAfterGenerationWrap_usesReplacementScore()
{
    HashTable table(1);
    table.incGeneration();
    table.store(OrdinaryTag, Value(137), Value(-21), true, BOUND_EXACT, Best, 9, 0);
    // After wrap, the old entry scores below its empty neighbours in the same bucket.
    // Treating any empty slot as a zero-tag match would bypass that replacement.
    for (int i = 0; i < 255; ++i)
        table.incGeneration();
    Probe result;

    table.store(ZeroTag, Value(42), Value(0), false, BOUND_EXACT, Pos::NONE, 1, 0);

    assert(!result.read(table, OrdinaryTag));
    assert(result.read(table, ZeroTag) && result.move == Pos::NONE);
}

void store_matchingOccupiedTag_retainsBestMove()
{
    HashTable table(1);
    table.store(ZeroTag, Value(137), Value(-21), true, BOUND_EXACT, Best, 9, 0);
    Probe result;

    table.store(ZeroTag, Value(42), Value(0), false, BOUND_EXACT, Pos::NONE, 1, 0);

    assert(result.read(table, ZeroTag));
    assert(result.move == Best && result.depth == 1 && result.value == 42);
}

void store_shallowUpdate_preservesDeepEntry()
{
    HashTable table(1);
    table.store(ZeroTag, Value(137), Value(-21), true, BOUND_EXACT, Best, 9, 0);
    Probe result;

    table.store(ZeroTag, Value(42), Value(0), false, BOUND_LOWER, Pos::NONE, 6, 0);

    assert(result.read(table, ZeroTag));
    assert(result.depth == 9 && result.value == 137 && result.eval == -21);
    assert(result.pv && result.bound == BOUND_EXACT);
}

void store_shallowNonExactUpdate_keepsExistingMove()
{
    HashTable table(1);
    table.store(ZeroTag, Value(137), Value(-21), true, BOUND_EXACT, Best, 9, 0);
    Probe result;

    table.store(ZeroTag, Value(42), Value(0), false, BOUND_UPPER, Pos(5, 5), 6, 0);

    assert(result.read(table, ZeroTag));
    assert(result.move == Best);
}

void clear_storedZeroTag_restoresMiss()
{
    for (HashKey key : {ZeroTag, OrdinaryTag}) {
        HashTable table(1);
        table.store(key, Value(137), Value(-21), true, BOUND_EXACT, Best, 9, 0);
        Probe result;

        table.clear();

        assert(!result.read(table, key));
    }
}

void probe_freestyleH7G5J7K5L9D6_coldTableMisses()
{
    Board board(15);
    board.newGame<FREESTYLE>();
    for (Pos move : {Pos(7, 6), Pos(6, 4), Pos(9, 6), Pos(10, 4), Pos(11, 8), Pos(3, 5)})
        board.move<FREESTYLE>(move);
    HashTable table(1);
    Probe     result;

    assert(!result.read(table, board.zobristKey()));
}

// Independent VER 001 record, including the native header types and bucket padding.
struct LegacyEntry
{
    uint32_t key;
    int16_t  value, eval;
    uint16_t flags;
    uint8_t  depth, generation;
};
struct LegacyBucket
{
    LegacyEntry entries[5];
    char        padding[4];
};
static_assert(sizeof(LegacyEntry) == 12 && sizeof(LegacyBucket) == 64);

constexpr char Magic[32] = "RAPFI HASH DUMP VER 001";

LegacyBucket legacyBucket()
{
    LegacyBucket bucket {};
    bucket.entries[4] = {0, -819, 17, uint16_t(0xc000 | (Best + 1)), 255, 193};
    bucket.padding[3] = 'x';
    uint32_t words[3];
    std::memcpy(words, &bucket.entries[4], sizeof(words));
    bucket.entries[4].key = uint32_t(OrdinaryTag) ^ words[1] ^ words[2];
    return bucket;
}

std::string legacyDump(const LegacyBucket &bucket, size_t count = 1)
{
    std::ostringstream bytes;
    {
        Compressor compressor(bytes, Compressor::Type::LZ4_DEFAULT);
        auto      &out = *compressor.openOutputStream();
        out.write(Magic, sizeof(Magic));
        out.write(reinterpret_cast<const char *>(&count), sizeof(count));
        out.put(char(193));
        out.write(reinterpret_cast<const char *>(&bucket), sizeof(bucket));
    }
    return bytes.str();
}

std::string dump(const HashTable &table)
{
    std::ostringstream bytes;
    table.dump(bytes);
    return bytes.str();
}

void dump_newTable_readableByLegacyReader()
{
    HashTable table(1);
    table.incGeneration();
    table.store(0, Value(-231), Value(42), true, BOUND_UPPER, Pos::PASS, DEPTH_NONE, 0);

    std::istringstream bytes(dump(table));
    Compressor         compressor(bytes, Compressor::Type::LZ4_CHECKED);
    auto              &in = *compressor.openInputStream();
    char               magic[32];
    size_t             count = 0;
    LegacyBucket       buckets[16];
    in.read(magic, sizeof(magic));
    in.read(reinterpret_cast<char *>(&count), sizeof(count));
    int generation = in.get();
    in.read(reinterpret_cast<char *>(buckets), sizeof(buckets));

    assert(in && count == 16 && generation == 1 && !std::memcmp(magic, Magic, sizeof(magic)));
    assert(in.peek() == EOF && !in.bad());
    LegacyBucket expected[16] {};
    expected[0].entries[0] = {0, -231, 42, 0xa000, 17, 1};
    uint32_t words[3];
    std::memcpy(words, expected, sizeof(words));
    expected[0].entries[0].key = words[1] ^ words[2];
    assert(!std::memcmp(buckets, expected, sizeof(expected)));
}

void load_legacyDump_restoresFields()
{
    HashTable          table(1);
    const auto         bytes = legacyDump(legacyBucket());
    std::istringstream in(bytes);
    Probe              result;

    const bool loaded = table.load(in);

    assert(loaded && table.hashUsage() == 200 && dump(table) == bytes);
    assert(result.read(table, OrdinaryTag));
    assert(result.value == -819 && result.eval == 17 && result.move == Best);
    assert(result.depth == DEPTH_UPPER_BOUND && result.pv && result.bound == BOUND_LOWER);
}

void readSnapshot_changedPayload_rejectsMismatchedTag()
{
    LegacyBucket bucket = legacyBucket();
    bucket.entries[4].eval ^= 1;
    std::istringstream in(legacyDump(bucket));
    HashTable          table(1);
    Probe              result;

    const bool loaded = table.load(in);

    assert(loaded && !result.read(table, OrdinaryTag));
}

void expectRejected(const std::string &bytes)
{
    HashTable table(2);
    table.incGeneration();
    table.store(0, Value(12), Value(55), false, BOUND_UPPER, Best, 23, 0);
    const auto         before = dump(table);
    std::istringstream in(bytes);

    const bool loaded = table.load(in);

    assert(!loaded && table.hashSizeKB() == 2 && dump(table) == before);
}

void load_truncatedDump_preservesLiveTable()
{
    // A complete frame with only one of the two promised buckets.
    expectRejected(legacyDump(legacyBucket(), 2));
}

void load_missingFooter_preservesLiveTable()
{
    auto bytes = legacyDump(legacyBucket());
    bytes.pop_back();
    expectRejected(bytes);
}

void load_extraPayload_preservesLiveTable()
{
    expectRejected(legacyDump(legacyBucket()) + legacyDump({}));
}

void load_invalidCount_preservesLiveTable()
{
    expectRejected(legacyDump({}, 0));
    expectRejected(legacyDump({}, SIZE_MAX));
}

void writeSnapshot_packedFields_roundTripsExtremes()
{
    constexpr Pos corner(MAX_BOARD_SIZE - 1, MAX_BOARD_SIZE - 1);
    for (bool high : {false, true}) {
        HashTable   table(1);
        const int   depth = high ? int(DEPTH_UPPER_BOUND) : int(DEPTH_LOWER_BOUND) + 1;
        const auto  bound = high ? BOUND_EXACT : BOUND_NONE;
        const auto  move  = high ? corner : Pos::PASS;
        const Value value = high ? VALUE_INFINITE : VALUE_NONE;
        const Value eval  = high ? VALUE_NONE : VALUE_INFINITE;
        Probe       result;

        table.store(OrdinaryTag, value, eval, high, bound, move, depth, 0);

        assert(result.read(table, OrdinaryTag));
        assert(result.depth == depth && result.bound == bound && result.pv == high);
        assert(result.move == move && result.value == value && result.eval == eval);
    }
}

void hashUsage_currentGeneration_countsOccupiedOnly()
{
    HashTable table(1);
    table.store(0, Value(15), VALUE_NONE, true, BOUND_EXACT, Best, 3, 0);
    table.incGeneration();
    table.store(1, Value(23), VALUE_NONE, true, BOUND_EXACT, Best, 2, 0);
    table.store(2, Value(55), VALUE_NONE, true, BOUND_EXACT, Best, 1, 0);

    assert(table.hashUsage() == 400);
}

// Adapted generation boundary scenarios from Momoku tests/search_tests.cpp
// (ec762459) on 2026-12-26 for Rapfi's 8-bit age and integer depth.
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2024-2026 Momoku contributors. Original tests are part of Momoku.
void incGeneration_crosses63_keepsEightBitAge()
{
    HashTable table(1);
    table.store(0, Value(11), Value(0), false, BOUND_EXACT, Best, 20, 0);
    for (int i = 0; i < 63; ++i)
        table.incGeneration();
    for (int i = 1; i < 5; ++i)
        table.store(i, Value(22), Value(0), false, BOUND_EXACT, Best, 1, 0);
    Probe result;

    table.incGeneration();
    const int usage = table.hashUsage();
    table.store(5, Value(33), Value(0), false, BOUND_EXACT, Best, 1, 0);

    assert(usage == 0 && !result.read(table, 0));
    for (int i = 1; i <= 5; ++i)
        assert(result.read(table, i));
}

void incGeneration_wrap_preservesLookup()
{
    HashTable table(1);
    for (int i = 0; i < 255; ++i)
        table.incGeneration();
    table.store(0, Value(88), Value(12), true, BOUND_EXACT, Best, DEPTH_UPPER_BOUND, 0);
    Probe first, again;

    table.incGeneration();
    const int  before = table.hashUsage();
    const bool hit    = first.read(table, 0);

    assert(before == 0 && hit && table.hashUsage() == 200 && again.read(table, 0));
    assert(again.depth == DEPTH_UPPER_BOUND && again.value == 88 && again.eval == 12);
    assert(again.pv && again.bound == BOUND_EXACT && again.move == Best);
}

void clear_parallelRanges_emptiesEveryBucket()
{
    const size_t saved = Search::Engine.size();
    Search::Engine.setNumThreads(3);
    HashTable  table(1);
    const auto empty = dump(table);
    table.incGeneration();
    // Sixteen buckets split over three workers leaves a nonempty tail.
    for (HashKey bucket = 0; bucket < 16; ++bucket)
        for (int i = 0; i < 5; ++i)
            table.store((bucket << 60) | i, Value(i), VALUE_NONE, true, BOUND_EXACT, Best, 1, 0);

    table.clear();
    Search::Engine.setNumThreads(saved);

    assert(dump(table) == empty);
}

void resize_newStorage_keepsAlignmentAndCapacity()
{
    HashTable table(1);
    table.store(0, Value(23), VALUE_NONE, true, BOUND_EXACT, Best, 1, 0);

    table.resize(2048);  // Exercises the large-page path and runtime alignment assert.

    assert(table.hashSizeKB() == 2048 && table.hashUsage() == 0);
}

void probe_vcnAndSkipKeys_separatesSameBoard()
{
    Board board(15);
    board.newGame<STANDARD>();
    board.move<STANDARD>(Best);
    Search::SearchOptions options;
    options.vcnMode.n        = Search::VCNLevel::VC2;
    options.vcnMode.attacker = WHITE;
    const HashKey key        = board.zobristKey();
    const HashKey keys[]     = {key,
                                key ^ Hash::LCHash(Pos(7, 8)),
                                key ^ Search::Vcn::hashXor(options, Search::VCNLevel::VC2),
                                key ^ Search::Vcn::hashXor(options, Search::VCNLevel::VC3)};
    HashTable     table(1);

    for (int i = 0; i < 4; ++i)
        table.store(keys[i], Value(i), VALUE_NONE, true, BOUND_EXACT, Best, 1, 0);

    Probe result;
    for (int i = 0; i < 4; ++i)
        assert(result.read(table, keys[i]) && result.value == i);
}

#ifdef MULTI_THREADING
void probe_competingWriters_survivesBucketContention()
{
    HashTable                table(1);
    std::atomic<int>         ready {0};
    std::vector<std::thread> workers;
    for (int id = 0; id < 4; ++id) {
        workers.emplace_back([&, id] {
            ++ready;
            while (ready.load() < 4)
                std::this_thread::yield();
            Probe result;
            for (int i = 0; i < 5000; ++i) {
                const HashKey key = (i + id) % 7;
                if (id < 2)
                    table.store(key, Value(i), Value(-i), true, BOUND_EXACT, Best, 1, 0);
                if (id == 2 && i % 64 == 0)
                    table.incGeneration();
                if (result.read(table, key)) {
                    // Each payload word must be intact, even across a mixed read.
                    assert(result.value == -result.eval);
                    assert(result.move == Best && result.depth == 1);
                }
                if (id == 3 && i % 256 == 0) {
                    assert(table.hashUsage() <= 1000);
                    assert(!dump(table).empty());
                }
            }
        });
    }
    for (auto &worker : workers)
        worker.join();

    table.clear();
    table.store(0, Value(99), VALUE_NONE, false, BOUND_EXACT, Best, 1, 0);
    Probe result;
    assert(result.read(table, 0) && result.value == 99);
}
#endif

}  // namespace

void runHashTableTests()
{
#ifdef MULTI_THREADING
    RUN_TEST(probe_competingWriters_survivesBucketContention);
#endif
    RUN_TEST(dump_newTable_readableByLegacyReader);
    RUN_TEST(load_legacyDump_restoresFields);
    RUN_TEST(readSnapshot_changedPayload_rejectsMismatchedTag);
    RUN_TEST(load_truncatedDump_preservesLiveTable);
    RUN_TEST(load_missingFooter_preservesLiveTable);
    RUN_TEST(load_extraPayload_preservesLiveTable);
    RUN_TEST(load_invalidCount_preservesLiveTable);
    RUN_TEST(writeSnapshot_packedFields_roundTripsExtremes);
    RUN_TEST(hashUsage_currentGeneration_countsOccupiedOnly);
    RUN_TEST(incGeneration_crosses63_keepsEightBitAge);
    RUN_TEST(incGeneration_wrap_preservesLookup);
    RUN_TEST(clear_parallelRanges_emptiesEveryBucket);
    RUN_TEST(resize_newStorage_keepsAlignmentAndCapacity);
    RUN_TEST(probe_vcnAndSkipKeys_separatesSameBoard);
    RUN_TEST(store_firstZeroTagNone_keepsNone);
    RUN_TEST(probe_clearedZeroTag_returnsMiss);
    RUN_TEST(probe_emptySlot_doesNotRefreshGeneration);
    RUN_TEST(probe_occupiedZeroTag_refreshesGeneration);
    RUN_TEST(probe_storedZeroTag_returnsPayload);
    RUN_TEST(store_zeroTagAfterGenerationWrap_usesReplacementScore);
    RUN_TEST(store_matchingOccupiedTag_retainsBestMove);
    RUN_TEST(store_shallowUpdate_preservesDeepEntry);
    RUN_TEST(store_shallowNonExactUpdate_keepsExistingMove);
    RUN_TEST(clear_storedZeroTag_restoresMiss);
    RUN_TEST(probe_freestyleH7G5J7K5L9D6_coldTableMisses);
}
