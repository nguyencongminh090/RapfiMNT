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

#pragma once

#include "../movepick.h"

#include <algorithm>
#include <cassert>

namespace Search::AB {

struct AbMemoryPlan
{
    size_t reserveBytes;
    size_t ttKB;
    size_t cacheEntries;  // Total across the worker pool.
};

// PERF-17. An allowance for the shipped 15x15 Mix9SVQ networks on one NUMA node.
// The configured reserve covers the same costs. See the PERF-17 measurement note.
// Even the uncached engine cannot honor every request. Retain its 1 KiB TT floor.
inline AbMemoryPlan planAbMemory(size_t maxBytes,
                                 size_t reserveMB,
                                 size_t workers,
                                 Rule   rule,
                                 int    boardSize,
                                 size_t hashLimitKB = SIZE_MAX)
{
    constexpr size_t MiB      = 1024 * 1024;
    constexpr size_t ttPage   = 2 * MiB;  // alignedLargePageAlloc on Linux
    constexpr size_t minTT    = 8 * MiB;  // PERF-13 admission threshold
    constexpr size_t entry    = sizeof(MainPolicyCache::Entry);
    const size_t     fixedMB  = 24 + (rule == RENJU ? 36 : 18);
    const size_t     workerMB = boardSize > 15 ? 20 : 10;
    if (!workers || workers > (SIZE_MAX / MiB - fixedMB) / workerMB || reserveMB > SIZE_MAX / MiB)
        return {SIZE_MAX, 1, 0};

    const size_t reserve = std::max(reserveMB, fixedMB + workers * workerMB) * MiB;
    if (maxBytes <= reserve || maxBytes - reserve < ttPage)
        return {reserve, 1, 0};

    const size_t available = maxBytes - reserve;
    size_t       entries   = 0;
    if (boardSize == 15 && workers <= 8 && available >= minTT && hashLimitKB >= minTT / 1024) {
        const size_t limit = (available - minTT) / entry;
        entries            = MainPolicyCache::workerSlots(workers, limit) * workers;
    }

    // The TT accepts arbitrary KiB, but its allocation rounds up. Round the
    // available space down first, then honor an exact smaller HASH_SIZE.
    const size_t wholePages = std::min(available - entries * entry, SIZE_MAX / 2) / ttPage;
    const size_t ttKB       = std::min(wholePages * (ttPage / 1024), hashLimitKB);
    assert(entries <= MainPolicyCache::Capacity && entries * entry <= available);
    assert(wholePages * ttPage <= available - entries * entry);
    return {reserve, std::max<size_t>(ttKB, 1), entries};
}

}  // namespace Search::AB
