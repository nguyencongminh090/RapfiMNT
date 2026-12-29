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

#include "../../core/pos.h"
#include "../../core/types.h"
#include "../movepick.h"
#include "../searcher.h"
#include "../searchoutput.h"
#include "../searchthread.h"
#include "../timecontrol.h"
#include "history.h"

#include <atomic>
#include <typeinfo>
#ifdef RAPFI_TESTS
    #include <functional>
#endif

namespace Search::AB {

struct ClockContext
{
    size_t workers;
    bool   nativeNNUE;
    bool   database;
    bool   inPonder;
    int    boardSize = 0;  ///< Checked only when workers > 1.
};

#ifdef RAPFI_TESTS
Value searchCompactNode(Board &board);
#endif

bool compactSearch(const SearchOptions  &opts,
                   const Board          &board,
                   const std::type_info &type,
                   bool                  ponder,
                   bool                  database);
bool useCompactCandidates(const Board &board, bool pv, Depth depth, Pos skipMove);

bool useGameClock(const SearchOptions &opts, ClockContext context);

bool isUniqueBlock(const Board &board, const RootMoves &moves);

/// Measure stability and stop distances in completed plies, even after a half-ply change.
inline int elapsedPlies(Depth depth, Depth start) { return int(depth - start); }

bool cacheEnabled(const SearchOptions  &options,
                  const std::type_info &type,
                  size_t                ttKB,
                  bool                  ponder,
                  bool                  database,
                  bool                  training);

struct ABSearchData : SearchData
{
    uint32_t         multiPv;          /// Current number of multi pv
    uint32_t         pvIdx;            /// Current searched pv index
    int              rootDepth;        /// Current searched depth
    Value            rootDelta;        /// Current window size of the root node
    Value            rootAlpha;        /// Current alpha value of the root node
    bool             compactSearch = false;  /// Eligibility shared by this worker's nodes.
    bool             gameClock;        /// Ordinary game with a fresh, finite report.
    bool             onePassBlock;     /// Complete just the first scored iteration.
    bool             halfPly;          /// Keep the cadence even on an allocation fallback.
    bool             poolNodeShare;    /// The planned stop rule counts nodes across the pool.
    bool             singularRoot;     /// Is there only a single response at root?
    std::atomic<int> completedDepth;   /// Previously completed depth
    std::atomic<int> bestMoveChanges;  /// How many time best move has changed in this search

#ifdef RAPFI_TESTS
    // Called on the owning worker. State shared between workers needs its own lock.
    std::function<void(uint32_t worker)>              observeSearch;
    std::function<void(uint32_t worker, Depth depth)> observeAspiration;
    bool failPvNodeCounters = false;  // Make this worker's row allocation throw.
#endif

    MainPolicyCache    policyCache;         // PERF-13 (2026-12-28), Rapfi 25c99b8.
    MainHistory        mainHistory;         /// Heuristic history table
    CounterMoveHistory counterMoveHistory;  /// Counter move history table

#ifdef MULTI_THREADING
    struct alignas(64) PvNodeCounterBlock
    {
        std::atomic<uint64_t> values[8];
    };
    std::unique_ptr<PvNodeCounterBlock[]> pvNodeCounters;
#endif

    ~ABSearchData() = default;

    /// Clear all search states between two search.
    void clearData(SearchThread &th) override;
};

class ABSearcher : public Searcher
{
public:
    // Time management information
    float previousTimeReduction;  // (keep for one game)
    Value previousBestValue;      // (keep for one game)

    /// Lookup tables used for reduction/pruning, where index is depth or moveCount.
    std::array<Depth, MAX_MOVES + 1> reductions[RULE_NB];

    ABSearcher() : Searcher(true) {}
    ~ABSearcher() = default;
    std::unique_ptr<SearchData> makeSearchData(SearchThread &th) override
    {
        return std::make_unique<ABSearchData>();
    }

    /// Set the memory size limit of the search.
    void setMemoryLimit(size_t memorySizeKB) override;

    /// Get the current memory size limit of the search.
    size_t getMemoryLimit() const override;

    /// Clear main thread states (and TT) between different games.
    void clear(SearchEngine &pool, bool clearAllMemory) override;

    /// The algorithm middle of one search session, called by the session
    /// driver on the main search thread. Launches the worker threads and
    /// returns the best thread's first root move (or nullptr on early-outs).
    const RootMove *searchMain(SearchThread &th) override;

    /// The main iterative deepening search loop. It calls search() repeatedly with increasing depth
    /// until the stop condition is reached. Results are updated to thread bounded with the board.
    void search(SearchThread &th) override;

    /// Checks if current search reaches timeup condition.
    bool checkTimeupCondition(const TimeControl &timectl) override;

private:
#ifdef RAPFI_TESTS
    friend struct SearcherProbe;  // tests/game_clock_tests.cpp
#endif

    struct NodeShare
    {
        uint64_t leader;
        uint64_t total;
    };

    void     preparePvNodeCounters(SearchThread &th);
    uint64_t pvNodesSearched(const SearchThread &th, const RootMove &move) const;
    /// Nodes of the main thread's leader and of the whole search, both from the same workers.
    NodeShare leaderShare(const SearchThread &th) const;

    /// Choose the next search depth by checking completed depth of all other
    /// threads and selecting the next depth with least working threads to
    /// avoid repeated searching.
    int pickNextDepth(SearchEngine &threads, uint32_t thisId, int lastDepth) const;

    /// Pick thread with the best result according to eval and completed depth.
    SearchThread *pickBestThread(SearchEngine &threads) const;
};

}  // namespace Search::AB
