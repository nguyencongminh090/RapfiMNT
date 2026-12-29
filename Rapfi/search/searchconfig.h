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

#ifdef AB_TUNING
    #include "../core/types.h"
#endif

namespace Search {

#ifdef AB_TUNING
/// Live values of the alpha-beta parameters that a tuning build exposes for one rule. The config
/// holds integers (hundredths for the two depths); search/ab/tuning.cpp converts them once.
struct ABTuning
{
    float policyReductionScale;
    float policyReductionBias;
    int   policyPruneBias;
    int   policyPruneScale;
};
/// Startup values, checked at compile time against the tables in search/ab/parameter.h.
inline constexpr ABTuning ABTuningDefaults[RULE_NB] = {
    {3.60f, 2.53f, 372, 48},
    {1.76f, 2.64f, 363, 63},
    {3.15f, 3.39f, 377, 62},
};
#endif

/// SearchConfig groups every search knob read from the "[search]" TOML table
/// (AB knobs first, then MCTS knobs - one struct, mirroring the single table).
/// One mutable global instance (SearchCfg) holds the live configuration:
/// config.cpp's readSearch fills it, consumers read fields directly, and
/// runtime mutation (benchmark save/restore, opengen/selfplay overrides) is
/// plain field assignment. Default member initializers define the startup
/// state; per-key reload semantics live in readSearch.
struct SearchConfig
{
    // Parameters for alpha-beta search

    /// PERF-17 experiment for explicitly capped Mix9SVQ searches.
    bool budgetedPolicyCache = false;
    /// SEARCH-26 experiment, shallow Standard NonPV nodes only.
    bool compactCandidates = false;
    /// Whether to enable aspiration window.
    bool aspirationWindow = true;
    /// Credit TT threats and give decisive ordinary cutoffs an extra ply of history.
    bool ttAttackHistory   = false;
    bool strongCutoffBonus = false;
#ifdef AB_TUNING
    /// Set per rule by "[search.ab_tuning.<rule>]". Does not exist in a normal build.
    ABTuning abTuning[RULE_NB] = {ABTuningDefaults[0], ABTuningDefaults[1], ABTuningDefaults[2]};
#endif
    /// Whether to filter redundant symmetry moves at root.
    bool filterSymmetryRootMoves = true;
    /// Number of iterations after we found a mate.
    int numIterationAfterMate = 6;
    /// Number of iterations after we found a singular root.
    int numIterationAfterSingularRoot = 4;
    /// Max depth to search.
    int maxSearchDepth = 99;

    // Parameters for MCTS search

    /// Expand node (evaluating policy) when first evaluate a node (evaluating value).
    bool expandWhenFirstEvaluate = false;
    /// A leaf is expanded only after this many visits (1 = on its second visit, as before).
    /// Delays the edge-array allocation of rarely revisited nodes (SEARCH-02).
    int mctsExpandMinVisits = 1;
    /// Reclaim inside a search (SEARCH-16): when the graph closes, low-visit nodes are turned
    /// back into leaves and unreachable nodes are erased until the graph is at this percentage
    /// of its soft limit. 0 = off (the graph stays closed until the next search). 50 is the
    /// default: it wins self-play at small budgets and ran a 30 minute 8 GB search (SEARCH-16).
    int mctsReclaimTargetPercent = 50;
    /// Non-root nodes keep the leading edges until their cumulative policy reaches this
    /// mass; 1 keeps every edge (SEARCH-02). 0.99 is the default: it ties 1.0 where memory is
    /// not binding and wins where it is (SEARCH-05).
    float mctsEdgePolicyMass = 0.99f;
    /// Lower bound of the number of edges kept by the policy-mass cut (SEARCH-02).
    int mctsMinEdges = 8;
    /// Node budget of the bounded VCT solver that answers the VCN pass test at a VC2 defender
    /// leaf in MCTS (VCN-04 stage 2): the work it may do per leaf, counted as stones it places
    /// plus nodes of the VCF searches it runs. 0 = no solver, only the static rule (stage 1).
    /// Clamped to [0, 1000000].
    int mctsVcnPassTestNodes = 0;
    /// With no explicit memory limit, the MCTS graph budget is this percent of the available
    /// physical memory (plus what the graph already holds). 0 = unbounded (SEARCH-03).
    int mctsDefaultMemoryPercent = 40;
    /// The maximum number of visits per playout in MCTS search.
    int maxNumVisitsPerPlayout = 100;
    /// How many nodes to print root moves in MCTS search. (Positive number to enable)
    int nodesToPrintMCTSRootmoves = 0;
    /// How much milliseconds to print root moves in MCTS search. (Positive number to enable)
    int timeToPrintMCTSRootmoves = 1000;
    /// Maximum number of non-pv root moves to print in MCTS search.
    int maxNonPVRootmovesToPrint = 10;
    /// New visits before stopping at a single root move. Non-positive disables this limit.
    int numNodesAfterSingularRoot = 100;
    /// The power of two number of shards that the node table has.
    int numNodeTableShardsPowerOfTwo = 10;
    /// The ratio to decrase utility when child draw rate is high.
    float drawUtilityPenalty = 0.35f;
    /// Maximum size of the VCF TT slice carved from the MCTS memory budget, in KiB.
    int mctsVCFTTMaxSizeKB = 8192;
    /// Divisor of the MCTS memory budget offered to the VCF TT (slice = budget / divisor).
    int mctsVCFTTBudgetDivisor = 16;
};

/// TimeConfig groups the time-management knobs from "[search.timectl]".
struct TimeConfig
{
    bool chargeSetup = false;  ///< Include command receipt through dispatch in timed AB play.
    /// SEARCH-25 experiments are opt-in pending paired strength evidence.
    bool onePassBlock  = false;
    bool incrementPlan = false;
    bool halfPly       = false;  // Requires incrementPlan and a positive increment.
    /// SEARCH-28: let the three switches above work with more than one search thread (Standard
    /// 15x15 only). It enables none of them by itself.
    bool multiThreadClock = false;
    bool openingClock = false;  ///< SEARCH-30: spend more of a Standard game clock early.
    /// Time reserved for delay in communication between engine and GUI.
    int turnTimeReserved = 30;
    /// Number of moves spared for the rest of game
    float matchSpace = 22.0f;
    /// Minimum number of moves spared for the rest of game
    float matchSpaceMin = 7.0f;
    /// Average branch factor to whether next depth has enough time
    float averageBranchFactor = 1.7f;
    /// Exit search if turn time is used more than this ratio (even given ample match time)
    float advancedStopRatio = 0.9f;
    /// Plan time management at most this many moves ahead
    int moveHorizon = 64;
    /// Bias of time divisor factor to depth
    float timeDivisorBias = 1.25f;
    /// Scale of time divisor factor to depth
    float timeDivisorScale = 0.02f;
    /// Pow to depth in time divisor factor
    float timeDivisorDepthPow = 1.4f;
    /// Scale of score to falling factor
    float fallingFactorScale = 0.0032f;
    /// Offset of score to falling factor
    float fallingFactorBias = 0.544f;
    /// Scale of best move stable ply to reduction factor
    float bestmoveStableReductionScale = 0.0125f;
    /// Power of previous time reduction factor to get current factor
    float bestmoveStablePrevReductionPow = 0.528f;
};

/// The global live search/time configuration.
extern SearchConfig SearchCfg;
extern TimeConfig   TimeCfg;

}  // namespace Search
