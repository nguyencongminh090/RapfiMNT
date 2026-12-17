/*
 *  Rapfi, a Gomoku/Renju playing engine supporting piskvork protocol.
 *  Copyright (C) 2026  Rapfi developers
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

// MEM-01 tests (docs/todo/MEM-01-linux-hugetlb-and-alignment.md):
// - MemAlloc::alignedLargePageAlloc / alignedLargePageFree / make_unique_large_page:
//   2 MiB alignment on Linux (cache-line alignment everywhere), writable across page
//   boundaries, zero-size safety, non-LIFO multi-allocation tracking across sub-threshold
//   and hugepage-eligible sizes, oversized fallback without returning null, and destructor
//   invocation through LargePagePtr.
// - TTBucket & HashTable alignment:
//   compile-time static_asserts in search/hashtable.cpp, runtime hashSizeKB/dump/load
//   round-trip, and live assertTableIsCacheLineAligned() coverage in resize() and load().
// - SearchThread alignment:
//   compile-time alignof/sizeof cache-line guarantees plus runtime multi-thread alignment,
//   per-thread numNodes cache-line isolation, and SearchEngine::nodesSearched() summation.

#include "testutil.h"

#include "../core/platform.h"
#include "../core/pos.h"
#include "../core/types.h"
#include "../search/hashtable.h"
#include "../search/searchengine.h"
#include "../search/searchthread.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <unordered_set>
#include <vector>

namespace {

constexpr size_t KiB = 1024;
constexpr size_t MiB = 1024 * KiB;
#if defined(__linux__)
constexpr size_t ExpectedLargePageAlign = 2 * MiB;
#else
constexpr size_t ExpectedLargePageAlign = 4 * KiB;
#endif

/// Write and verify a deterministic byte pattern across every 4 KiB page boundary and the tail.
void writeAndVerifyPages(void *mem, size_t size, uint8_t seed)
{
    auto *bytes = static_cast<uint8_t *>(mem);
    for (size_t offset = 0; offset < size; offset += 4 * KiB) {
        bytes[offset] = static_cast<uint8_t>((offset / (4 * KiB) * 31 + seed) & 0xff);
    }
    bytes[size - 1] = static_cast<uint8_t>(seed ^ 0xA5);

    for (size_t offset = 0; offset < size; offset += 4 * KiB) {
        assert(bytes[offset] == static_cast<uint8_t>((offset / (4 * KiB) * 31 + seed) & 0xff));
    }
    assert(bytes[size - 1] == static_cast<uint8_t>(seed ^ 0xA5));
}

// ----------------------------------------------------------------------------------------------
// MemAlloc::alignedLargePageAlloc / alignedLargePageFree / make_unique_large_page

void alignedLargePageAlloc_validSize_returns2MiBAlignedWritableMemoryAndFreesCleanly()
{
    // Arrange
    const size_t sizes[] = {2 * MiB, 4 * MiB, 18 * MiB};

    // Act & Assert
    for (size_t idx = 0; idx < std::size(sizes); ++idx) {
        const size_t size = sizes[idx];
        void        *mem  = MemAlloc::alignedLargePageAlloc(size);

        assert(mem != nullptr);
        assert(reinterpret_cast<uintptr_t>(mem) % MemAlloc::CacheLineSize == 0);
        assert(reinterpret_cast<uintptr_t>(mem) % ExpectedLargePageAlign == 0);
        writeAndVerifyPages(mem, size, static_cast<uint8_t>(0x11 + idx * 17));

        MemAlloc::alignedLargePageFree(mem);
    }
}

void alignedLargePageAlloc_zeroSize_handledSafelyWithoutCrash()
{
    // Arrange & Act
    void *mem = MemAlloc::alignedLargePageAlloc(0);

    // Assert
    if (mem != nullptr)
        assert(reinterpret_cast<uintptr_t>(mem) % MemAlloc::CacheLineSize == 0);
    MemAlloc::alignedLargePageFree(mem);
    MemAlloc::alignedLargePageFree(nullptr);
}

void alignedLargePageAlloc_multipleLiveAllocations_registryTracksAndFreesIndependently()
{
    // Arrange: mix sub-threshold (< 1 MiB) and hugepage-eligible (>= 1 MiB) sizes,
    // matching 4 KiB fallback, 2 MiB single huge page, and 18 MiB VQMapping weight size.
    const std::array<size_t, 3>  sizes = {4 * KiB, 2 * MiB, 18 * MiB};
    const std::array<uint8_t, 3> seeds = {0x31, 0x62, 0x93};
    std::array<void *, 3>        ptrs  = {nullptr, nullptr, nullptr};

    // Act: allocate all three concurrently live blocks and populate each with a distinct pattern.
    for (size_t i = 0; i < sizes.size(); ++i) {
        ptrs[i] = MemAlloc::alignedLargePageAlloc(sizes[i]);
        assert(ptrs[i] != nullptr);
        assert(reinterpret_cast<uintptr_t>(ptrs[i]) % ExpectedLargePageAlign == 0);
        writeAndVerifyPages(ptrs[i], sizes[i], seeds[i]);
    }

    // Assert: free in non-LIFO order (middle -> first -> last) while verifying remaining live
    // blocks keep their contents intact.
    const size_t freeOrder[] = {1, 0, 2};
    bool         alive[3]    = {true, true, true};
    for (size_t idx : freeOrder) {
        MemAlloc::alignedLargePageFree(ptrs[idx]);
        alive[idx] = false;
        for (size_t j = 0; j < sizes.size(); ++j) {
            if (alive[j]) {
                auto *bytes = static_cast<uint8_t *>(ptrs[j]);
                assert(bytes[0] == seeds[j]);
                assert(bytes[sizes[j] - 1] == static_cast<uint8_t>(seeds[j] ^ 0xA5));
            }
        }
    }

    // Repeated alloc/free round-trips must not exhaust the pool or leak registry entries.
    for (int round = 0; round < 32; ++round) {
        void *mem = MemAlloc::alignedLargePageAlloc(4 * MiB);
        assert(mem != nullptr);
        static_cast<uint8_t *>(mem)[0] = static_cast<uint8_t>(round);
        assert(static_cast<uint8_t *>(mem)[0] == static_cast<uint8_t>(round));
        MemAlloc::alignedLargePageFree(mem);
    }
}

void alignedLargePageAlloc_oversizedAndSubThreshold_fallsBackAndMaintainsAlignment()
{
    // Arrange & Act 1: oversized request larger than any typical hugetlb pool must fall back
    // cleanly rather than returning null.
    const size_t hugeRequest = 512 * MiB;
    void        *big         = MemAlloc::alignedLargePageAlloc(hugeRequest);

    // Assert 1: touch only ends to keep test fast while proving the full range is mapped.
    assert(big != nullptr);
    assert(reinterpret_cast<uintptr_t>(big) % ExpectedLargePageAlign == 0);
    auto *bigBytes            = static_cast<uint8_t *>(big);
    bigBytes[0]               = 0xAB;
    bigBytes[hugeRequest - 1] = 0xCD;
    assert(bigBytes[0] == 0xAB);
    assert(bigBytes[hugeRequest - 1] == 0xCD);
    MemAlloc::alignedLargePageFree(big);

    // Arrange & Act 2: sub-1 MiB and sub-cache-line requests (including degraded resize sizes).
    const size_t smallSizes[] = {1, 64, 4 * KiB, 64 * KiB, 512 * KiB};
    for (size_t sz : smallSizes) {
        void *mem = MemAlloc::alignedLargePageAlloc(sz);
        assert(mem != nullptr);
        assert(reinterpret_cast<uintptr_t>(mem) % MemAlloc::CacheLineSize == 0);
        assert(reinterpret_cast<uintptr_t>(mem) % ExpectedLargePageAlign == 0);
        auto *bytes      = static_cast<uint8_t *>(mem);
        bytes[0]         = 0x5A;
        bytes[sz - 1]    = 0xA5;
        assert(bytes[0] == (sz == 1 ? 0xA5 : 0x5A));
        assert(bytes[sz - 1] == 0xA5);
        MemAlloc::alignedLargePageFree(mem);
    }
}

void makeUniqueLargePage_largeNonTrivialObject_constructsAlignedAndRunsDestructor()
{
    // Arrange
    struct LargeTrackedObject
    {
        int    *dtorCounter;
        uint8_t payload[3 * MiB];

        explicit LargeTrackedObject(int *counter) : dtorCounter(counter)
        {
            payload[0]               = 0x42;
            payload[sizeof(payload) - 1] = 0x99;
        }
        ~LargeTrackedObject() { ++(*dtorCounter); }
    };
    int dtorCount = 0;

    // Act
    {
        LargePagePtr<LargeTrackedObject> obj = make_unique_large_page<LargeTrackedObject>(&dtorCount);

        // Assert while live
        assert(obj != nullptr);
        assert(reinterpret_cast<uintptr_t>(obj.get()) % MemAlloc::CacheLineSize == 0);
        assert(reinterpret_cast<uintptr_t>(obj.get()) % ExpectedLargePageAlign == 0);
        assert(obj->payload[0] == 0x42);
        assert(obj->payload[sizeof(obj->payload) - 1] == 0x99);
        assert(dtorCount == 0);
    }

    // Assert after release
    assert(dtorCount == 1);
}

// ----------------------------------------------------------------------------------------------
// TTBucket & HashTable alignment

void ttBucket_typeLayout_alignedToAndDividesCacheLineSize()
{
    // Compile-time half lives in search/hashtable.cpp:
    //   static_assert(sizeof(TTBucket) == MemAlloc::CacheLineSize);
    //   static_assert(alignof(TTBucket) == MemAlloc::CacheLineSize);
    //   static_assert(ENTRIES_PER_BUCKET * sizeof(TTEntry) + sizeof(TTBucket::_padding) == sizeof(TTBucket));
    static_assert(MemAlloc::CacheLineSize == 64, "MemAlloc::CacheLineSize must be 64");

    // Arrange: isolated HashTable instance so global Search::TT is untouched.
    Search::HashTable localTT(64);
    const HashKey     key   = 0x123456789ABCDEF0ULL;
    const Value       val   = Value(321);
    const Value       ev    = Value(-123);
    const Pos         move  = Pos(7, 7);
    const int         depth = 8;

    // Act: store an entry, dump, and reload into a fresh table.
    localTT.store(key, val, ev, true, BOUND_EXACT, move, depth, 0);
    std::ostringstream dumped;
    localTT.dump(dumped);

    Search::HashTable restoredTT(16);
    std::istringstream in(dumped.str());
    const bool         loaded = restoredTT.load(in);

    // Assert: size arithmetic (depends on sizeof(TTBucket) == 64) and entry payload round-trip.
    assert(loaded);
    assert(restoredTT.hashSizeKB() == 64);

    Value outVal = VALUE_NONE, outEval = VALUE_NONE;
    bool  outPv    = false;
    Bound outBound = BOUND_NONE;
    Pos   outMove  = Pos::NONE;
    int   outDepth = 0;
    const bool hit = restoredTT.probe(key, outVal, outEval, outPv, outBound, outMove, outDepth, 0);
    assert(hit);
    assert(outVal == val);
    assert(outEval == ev);
    assert(outPv == true);
    assert(outBound == BOUND_EXACT);
    assert(outMove == move);
    assert(outDepth == depth);
}

void hashTable_resize_bucketsLandOnCacheLineBoundary()
{
    // Arrange: isolated HashTable. Every resize() executes the live
    // assertTableIsCacheLineAligned(table) check inside search/hashtable.cpp.
    Search::HashTable localTT(16);
    const size_t      sizesKB[] = {1, 4, 64, 1024, 2048, 4096, 16};

    // Act & Assert
    for (size_t sizeKB : sizesKB) {
        localTT.resize(sizeKB);
        assert(localTT.hashSizeKB() == sizeKB);
    }
}

// ----------------------------------------------------------------------------------------------
// SearchThread alignment

void searchThread_typeAlignment_atLeastCacheLineSize()
{
    // Compile-time invariants
    static_assert(alignof(Search::SearchThread) >= MemAlloc::CacheLineSize,
                  "SearchThread must be aligned to at least MemAlloc::CacheLineSize");
    static_assert(sizeof(Search::SearchThread) % MemAlloc::CacheLineSize == 0,
                  "SearchThread must span a whole number of cache lines");

    // Arrange: save existing thread count and allocate multiple SearchThread instances via
    // SearchEngine::setNumThreads (which uses std::make_unique<SearchThread>).
    Search::Engine.waitForIdle();
    const size_t prevThreads = std::max<size_t>(Search::Engine.size(), 1);
#ifdef MULTI_THREADING
    constexpr size_t targetThreads = 8;
#else
    constexpr size_t targetThreads = 1;
#endif

    // Act
    Search::Engine.setNumThreads(targetThreads);
    Search::Engine.waitForIdle();

    // Assert: runtime alignment of every instance + distinct cache line for every numNodes +
    // accurate nodesSearched() summation across all threads.
    assert(Search::Engine.size() == targetThreads);
    std::unordered_set<uintptr_t> nodeCounterLines;
    uint64_t                      expectedNodes = 0;

    for (size_t i = 0; i < Search::Engine.size(); ++i) {
        Search::SearchThread *th = Search::Engine[i].get();
        assert(th != nullptr);
        assert(reinterpret_cast<uintptr_t>(th) % MemAlloc::CacheLineSize == 0);

        const uintptr_t lineIdx =
            reinterpret_cast<uintptr_t>(&th->numNodes) / MemAlloc::CacheLineSize;
        assert(nodeCounterLines.insert(lineIdx).second);

        th->clear();
        for (size_t k = 0; k < i + 1; ++k)
            th->incrementNodes();
        expectedNodes += i + 1;
    }

    assert(Search::Engine.nodesSearched() == expectedNodes);

    // Restore original thread pool size for test isolation.
    Search::Engine.setNumThreads(prevThreads);
    Search::Engine.waitForIdle();
}

}  // namespace

void runMemAlignmentTests()
{
    RUN_TEST(alignedLargePageAlloc_validSize_returns2MiBAlignedWritableMemoryAndFreesCleanly);
    RUN_TEST(alignedLargePageAlloc_zeroSize_handledSafelyWithoutCrash);
    RUN_TEST(alignedLargePageAlloc_multipleLiveAllocations_registryTracksAndFreesIndependently);
    RUN_TEST(alignedLargePageAlloc_oversizedAndSubThreshold_fallsBackAndMaintainsAlignment);
    RUN_TEST(makeUniqueLargePage_largeNonTrivialObject_constructsAlignedAndRunsDestructor);
    RUN_TEST(ttBucket_typeLayout_alignedToAndDividesCacheLineSize);
    RUN_TEST(hashTable_resize_bucketsLandOnCacheLineBoundary);
    RUN_TEST(searchThread_typeAlignment_atLeastCacheLineSize);
}
