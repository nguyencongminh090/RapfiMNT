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

// TTEntry::readSnapshot/writeSnapshot and probe_readonly (peek) adapted for Rapfi on 2026-12-26
// from Momoku src/tt.cpp (ec762459). The following notice applies to that code.
// SPDX-License-Identifier: GPL-3.0-only
//
// Copyright (C) 2024-2026 Momoku contributors
//
// This file is part of Momoku.
//
// Momoku is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 3 of the License.
//
// Momoku is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with Momoku. If not, see <https://www.gnu.org/licenses/>.

#include "hashtable.h"

#include "../core/compressor.h"
#include "../core/iohelper.h"
#include "../core/platform.h"
#include "../core/utils.h"
#include "searchthread.h"

#include <algorithm>
#include <cassert>
#include <climits>
#include <cstring>
#include <new>
#include <type_traits>
#include <vector>
#ifdef MULTI_THREADING
    #include <thread>
#endif

static const char HashDumpMagicString[32] = "RAPFI HASH DUMP VER 001";

namespace Search {

static constexpr int ENTRIES_PER_BUCKET = 5;

/// VER 001 uses native byte order. Move + 1 occupies the low ten bits
/// (PASS = 0, NONE = 1), bound bits 13-14 and PV bit 15.
static constexpr int MoveMask = 0x3ff;
static_assert(Pos(MAX_BOARD_SIZE - 1, MAX_BOARD_SIZE - 1) + 1 <= MoveMask);

struct TTWords
{
    uint32_t key, values, metadata;
};

struct TTEntrySnapshot
{
    uint32_t key32;
    int16_t  value16;
    int16_t  eval16;
    uint16_t pvBoundBest16;
    uint8_t  depth8;
    uint8_t  generation8;

    TTWords words() const
    {
        TTWords result;
        std::memcpy(&result, this, sizeof(result));
        return result;
    }

    uint32_t encodedKey(uint32_t tag) const
    {
        const TTWords w = words();
        return tag ^ w.values ^ w.metadata;
    }

    // A cleared slot also decodes to tag zero. Only occupied slots can match.
    bool matches(uint32_t tag) const { return depth8 && key32 == encodedKey(tag); }
    Pos  move() const { return Pos((pvBoundBest16 & MoveMask) - 1); }

    TTData decode(int ply) const
    {
        return {storedValueToSearchValue(value16, ply),
                Value(eval16),
                bool(pvBoundBest16 >> 15),
                Bound((pvBoundBest16 >> 13) & 0x3),
                move(),
                int(depth8) + int(DEPTH_LOWER_BOUND)};
    }
};

static_assert(sizeof(TTWords) == 12 && sizeof(TTEntrySnapshot) == 12);
static_assert(std::is_trivially_copyable_v<TTEntrySnapshot>);

// The three words can come from different writers. The XOR tag rejects many
// such snapshots, but neither a hit nor a refresh implies 96-bit atomicity.
struct TTEntry
{
    std::atomic<uint32_t> key, values, metadata;

    TTEntrySnapshot readSnapshot() const
    {
        const TTWords   w {key.load(std::memory_order_relaxed),
                         values.load(std::memory_order_relaxed),
                         metadata.load(std::memory_order_relaxed)};
        TTEntrySnapshot snapshot;
        std::memcpy(&snapshot, &w, sizeof(snapshot));
        return snapshot;
    }

    void writeSnapshot(const TTEntrySnapshot &snapshot)
    {
        const TTWords w = snapshot.words();
        key.store(w.key, std::memory_order_relaxed);
        values.store(w.values, std::memory_order_relaxed);
        metadata.store(w.metadata, std::memory_order_relaxed);
    }
};

static_assert(std::atomic<uint32_t>::is_always_lock_free);
static_assert(sizeof(TTEntry) == 12 && alignof(TTEntry) == 4);

struct DumpBucket
{
    TTEntrySnapshot entry[ENTRIES_PER_BUCKET];
    char            padding[4];
};

static_assert(sizeof(DumpBucket) == 64);

/// One cache line per probe/store (MEM-01 / MEM-05).
struct alignas(MemAlloc::CacheLineSize) TTBucket
{
    TTEntry entry[ENTRIES_PER_BUCKET];
    char    _padding[4];

    // Exclusive initialization only. Construct the atomics with actual
    // values, including on first touch (C++17 default construction doesn't).
    void initialize(const DumpBucket &bucket)
    {
        for (int i = 0; i < ENTRIES_PER_BUCKET; ++i) {
            const TTWords w = bucket.entry[i].words();
            ::new (&entry[i]) TTEntry {w.key, w.values, w.metadata};
        }
        std::memcpy(_padding, bucket.padding, sizeof(_padding));
    }
};

static_assert(std::is_trivially_destructible_v<TTBucket>);

// Enforce both halves of "one bucket occupies exactly one cache line" plus exact padding
// accounting.
static_assert(sizeof(TTBucket) == MemAlloc::CacheLineSize,
              "TTBucket must be exactly one cache line");
static_assert(alignof(TTBucket) == MemAlloc::CacheLineSize, "TTBucket must be cache-line aligned");
static_assert(ENTRIES_PER_BUCKET * sizeof(TTEntry) + sizeof(TTBucket::_padding) == sizeof(TTBucket),
              "TTBucket has padding beyond the explicit _padding member");

/// Runtime half of the cache-line alignment invariant for memory returned via `void *` allocator.
static void assertTableIsCacheLineAligned(const TTBucket *table)
{
    assert((!table || reinterpret_cast<uintptr_t>(table) % alignof(TTBucket) == 0)
           && "alignedLargePageAlloc returned memory a TTBucket cannot be placed at");
    (void)table;
}

/// Global shared transposition table
HashTable TT {16 * 1024};  // default size is 16 MB

HashTable::HashTable(size_t hashSizeKB) : table(nullptr), numBuckets(0)
{
    resize(hashSizeKB);
}

HashTable::~HashTable()
{
    MemAlloc::alignedLargePageFree(table);
}

static TTBucket *allocateBuckets(size_t count)
{
    void *storage = MemAlloc::alignedLargePageAlloc(count * sizeof(TTBucket));
    if (!storage)
        return nullptr;

    assertTableIsCacheLineAligned(static_cast<TTBucket *>(storage));
    // Start the array lifetime without serially zeroing all pages.
    return ::new (storage) TTBucket[count];
}

void HashTable::resize(size_t hashSizeKB)
{
    constexpr size_t BucketsPerKB = 1024 / sizeof(TTBucket);
    const size_t     requested =
        std::max<size_t>(std::min(hashSizeKB, SIZE_MAX / 2 / 1024) * BucketsPerKB, 1);
    if (requested == numBuckets)
        return;

    // Global TT construction can precede construction of Engine.
    const bool initial = !table;
    if (!initial) {
        Engine.waitForIdle();
        MemAlloc::alignedLargePageFree(table);
    }

    numBuckets = requested;
    while (numBuckets && !(table = allocateBuckets(numBuckets)))
        numBuckets /= 2;

    if (numBuckets != requested) {
        ERRORL("Failed to allocate " << hashSizeKB << " KB for transposition table.");
        if (!numBuckets)
            std::exit(EXIT_FAILURE);

        MESSAGEL("Allocated " << (numBuckets * sizeof(TTBucket) >> 10)
                              << " KB for transposition table.");
    }

    reset(initial ? 1 : Engine.size());
}

void HashTable::clear()
{
    Engine.waitForIdle();
    reset(Engine.size());
}

void HashTable::reset(size_t numThreads)
{
    auto clearRange = [this](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i)
            table[i].initialize({});
    };

#if defined(MULTI_THREADING) && !defined(__EMSCRIPTEN__)
    numThreads = std::min(numThreads, numBuckets);
    if (numThreads > 1) {
        std::vector<std::thread> threads;
        const size_t             stride = numBuckets / numThreads;
        for (size_t idx = 0; idx < numThreads; ++idx) {
            threads.emplace_back([=]() {
                if (numThreads > 8)
                    Numa::bindThisThread(idx);
                clearRange(stride * idx, idx + 1 == numThreads ? numBuckets : stride * (idx + 1));
            });
        }
        for (auto &th : threads)
            th.join();
    }
    else
#endif
        clearRange(0, numBuckets);

    generation.store(0, std::memory_order_relaxed);
}

TTEntry *HashTable::firstEntry(HashKey key) const
{
    return table[mulhi64(key, numBuckets)].entry;
}

void HashTable::prefetch(HashKey key) const
{
    ::prefetch(firstEntry(key));
}

// Keep the checked snapshot for both decoding and any generation refresh.
static FORCE_INLINE TTEntry *findEntry(TTEntry *entries, uint32_t tag, TTEntrySnapshot &snapshot)
{
    for (int i = 0; i < ENTRIES_PER_BUCKET; ++i) {
        snapshot = entries[i].readSnapshot();
        if (snapshot.matches(tag))
            return &entries[i];
    }
    return nullptr;
}

std::optional<TTData> HashTable::peek(HashKey hashKey, int ply) const
{
    TTEntrySnapshot snapshot;
    if (findEntry(firstEntry(hashKey), uint32_t(hashKey), snapshot))
        return snapshot.decode(ply);
    return std::nullopt;
}

bool HashTable::probe(HashKey hashKey,
                      Value  &ttValue,
                      Value  &ttEval,
                      bool   &ttIsPv,
                      Bound  &ttBound,
                      Pos    &ttMove,
                      int    &ttDepth,
                      int     ply)
{
    TTEntrySnapshot tte;
    TTEntry        *entry = findEntry(firstEntry(hashKey), uint32_t(hashKey), tte);
    if (!entry)
        return false;

    // A racing store can be lost. Never combine a later live read
    // with the payload whose tag we just checked.
    tte.generation8 = generation.load(std::memory_order_relaxed);
    tte.key32       = tte.encodedKey(uint32_t(hashKey));
    entry->writeSnapshot(tte);

    const auto data = tte.decode(ply);
    ttValue         = data.value;
    ttEval          = data.eval;
    ttIsPv          = data.isPv;
    ttBound         = data.bound;
    ttMove          = data.move;
    ttDepth         = data.depth;
    return true;
}

void HashTable::store(HashKey hashKey,
                      Value   value,
                      Value   eval,
                      bool    isPv,
                      Bound   bound,
                      Pos     move,
                      int     depth,
                      int     ply)
{
    TTEntry        *entry    = firstEntry(hashKey);
    const uint32_t  newKey32 = uint32_t(hashKey);
    const uint8_t   current  = generation.load(std::memory_order_relaxed);
    int             replace  = 0;
    int             lowest   = INT_MAX;
    TTEntrySnapshot previous {};
    bool            sameKey = false;

    // Compare each slot once. Use the same matching snapshot for depth
    // protection and move inheritance, even if the live entry changes.
    for (int i = 0; i < ENTRIES_PER_BUCKET; ++i) {
        const TTEntrySnapshot candidate = entry[i].readSnapshot();
        if (candidate.matches(newKey32)) {
            replace  = i;
            previous = candidate;
            sameKey  = true;
            break;
        }
        const uint8_t relativeAge = current - candidate.generation8;
        const int     score       = int(candidate.depth8) - int(relativeAge);
        if (score < lowest) {
            lowest  = score;
            replace = i;
        }
    }

    if (bound != BOUND_EXACT && sameKey && depth + 2 < previous.depth8 + (int)DEPTH_LOWER_BOUND)
        return;

    assert(value >= VALUE_NONE && value <= VALUE_INFINITE);
    assert(depth > (int)DEPTH_LOWER_BOUND && depth < (int)DEPTH_LOWER_BOUND + 256);

    if (move == Pos::NONE && sameKey)
        move = previous.move();

    TTEntrySnapshot newEntry {};
    newEntry.value16       = int16_t(searchValueToStoredValue(value, ply));
    newEntry.eval16        = int16_t(eval);
    newEntry.pvBoundBest16 = uint16_t(isPv) << 15 | uint16_t(bound) << 13 | uint16_t((int)move + 1);
    newEntry.depth8        = uint8_t(depth - (int)DEPTH_LOWER_BOUND);
    newEntry.generation8   = current;
    newEntry.key32         = newEntry.encodedKey(newKey32);
    entry[replace].writeSnapshot(newEntry);
}

void HashTable::dump(std::ostream &outStream) const
{
    Compressor    compressor(outStream, Compressor::Type::LZ4_DEFAULT);
    std::ostream *out = compressor.openOutputStream();
    assert(out);

    // Write hash dump magic
    out->write(HashDumpMagicString, sizeof(HashDumpMagicString));
    out->write(reinterpret_cast<const char *>(&numBuckets), sizeof(numBuckets));
    const uint8_t current = generation.load(std::memory_order_relaxed);
    out->write(reinterpret_cast<const char *>(&current), sizeof(current));

    for (size_t i = 0; i < numBuckets; i++) {
        DumpBucket bucket;
        for (int j = 0; j < ENTRIES_PER_BUCKET; ++j)
            bucket.entry[j] = table[i].entry[j].readSnapshot();
        std::memcpy(bucket.padding, table[i]._padding, sizeof(bucket.padding));
        out->write(reinterpret_cast<const char *>(&bucket), sizeof(bucket));
    }
}

bool HashTable::load(std::istream &inStream)
{
    Compressor    compressor(inStream, Compressor::Type::LZ4_CHECKED);
    std::istream *in = compressor.openInputStream();
    if (!in)
        return false;

    // Validate hash dump magic
    char magic[sizeof(HashDumpMagicString)];
    if (!in->read(magic, sizeof(HashDumpMagicString)))
        return false;
    if (std::memcmp(magic, HashDumpMagicString, sizeof(HashDumpMagicString)) != 0)
        return false;

    // Read the header into locals first: a malformed dump must not clobber
    // the live table's state before validation passes.
    size_t  newNumBuckets = 0;
    uint8_t newGeneration = 0;
    in->read(reinterpret_cast<char *>(&newNumBuckets), sizeof(newNumBuckets));
    in->read(reinterpret_cast<char *>(&newGeneration), sizeof(newGeneration));
    // Reject bucket counts whose allocation size could overflow size_t - a
    // wrapped allocSize could succeed as a tiny allocation and the fill loop
    // below would then write far past it. Capping at SIZE_MAX/2 also leaves
    // ample headroom for any page/alignment round-up inside the allocator.
    if (!*in || newNumBuckets == 0 || newNumBuckets > (SIZE_MAX / 2) / sizeof(TTBucket))
        return false;

    LargePagePtr<TTBucket> replacement(allocateBuckets(newNumBuckets));
    if (!replacement)
        return false;

    for (size_t i = 0; i < newNumBuckets; ++i) {
        DumpBucket bucket;
        if (!in->read(reinterpret_cast<char *>(&bucket), sizeof(bucket)))
            return false;
        replacement.get()[i].initialize(bucket);
    }

    // peek also returns EOF on a decompression error (including a missing
    // checksum). Only a clean end of frame can commit the replacement.
    if (in->peek() != std::istream::traits_type::eof() || in->bad())
        return false;

    Engine.waitForIdle();
    MemAlloc::alignedLargePageFree(table);
    table      = replacement.release();
    numBuckets = newNumBuckets;
    generation.store(newGeneration, std::memory_order_relaxed);
    return true;
}

int HashTable::hashUsage() const
{
    size_t cnt = 0;
    // Sample one bucket per 1024 buckets, clamped to at least one so tiny
    // tables (fewer than 1024 buckets, e.g. after a degraded resize) do not
    // divide by zero. numBuckets >= 1 is a class invariant kept by resize().
    size_t testCnt = std::max<size_t>(numBuckets >> 10, 1);

    const uint8_t current = generation.load(std::memory_order_relaxed);
    for (size_t i = 0; i < testCnt; ++i)
        for (const auto &entry : table[i].entry) {
            const auto snapshot = entry.readSnapshot();
            cnt += snapshot.depth8 && snapshot.generation8 == current;
        }

    return int(cnt * 1000 / (ENTRIES_PER_BUCKET * testCnt));
}

size_t HashTable::hashSizeKB() const
{
    return numBuckets / (1024 / sizeof(TTBucket));
}

}  // namespace Search
