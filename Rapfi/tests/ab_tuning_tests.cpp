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

// TUNE-01 tests (docs/todo/TUNE-01-spsa.md): the AB_TUNING build exposes four policy parameters per
// rule. At the default values both builds must compute what the engine computed before the option.

#include "../config.h"
#include "../search/ab/parameter.h"
#include "../search/ab/searcher.h"
#include "../search/searchconfig.h"
#include "testutil.h"
#ifdef AB_TUNING
    #include "../search/ab/tuning.h"
#endif

#include <algorithm>
#include <cassert>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

using namespace Search;

namespace {

/// Restores the live configuration, so that no case sees the values of another one.
struct ScopedSearchCfg
{
    SearchConfig saved = SearchCfg;
    ~ScopedSearchCfg() { SearchCfg = saved; }
};

bool load(const std::string &toml)
{
    std::istringstream in(toml);
    return Config::loadConfig(in);
}

// The tables as they were before TUNE-01, frozen here on purpose.
constexpr float FrozenScale[RULE_NB]      = {3.60f, 1.76f, 3.15f};
constexpr float FrozenBias[RULE_NB]       = {2.53f, 2.64f, 3.39f};
constexpr float FrozenMax[RULE_NB]        = {5.18f, 3.07f, 4.90f};
constexpr int   FrozenPruneBias[RULE_NB]  = {372, 363, 377};
constexpr int   FrozenPruneScale[RULE_NB] = {48, 63, 62};

template <Rule R>
std::vector<float> reductions()
{
    std::vector<float> out;
    for (int i = -300; i <= 300; i++)
        out.push_back(AB::policyReduction<R>(i * 0.01f));
    return out;
}

template <Rule R>
std::vector<int> pruningScores()
{
    std::vector<int> out;
    for (int i = -20; i <= 200; i++)
        out.push_back(AB::policyPruningScore<R>(i * 0.1f));
    return out;
}

template <Rule R>
void assertFrozenReductions()
{
    const std::vector<float> actual = reductions<R>();
    for (int i = -300; i <= 300; i++) {
        float r = FrozenBias[R] - FrozenScale[R] * (i * 0.01f);
        assert(actual[i + 300] == std::min(std::max(r, 0.0f), FrozenMax[R]));
    }
}

template <Rule R>
void assertFrozenPruningScores()
{
    const std::vector<int> actual = pruningScores<R>();
    for (int i = -20; i <= 200; i++)
        assert(actual[i + 20] == FrozenPruneBias[R] - int(i * 0.1f * FrozenPruneScale[R]));
}

void policyReduction_defaults_matchesFrozenTables()
{
    assertFrozenReductions<FREESTYLE>();
    assertFrozenReductions<STANDARD>();
    assertFrozenReductions<RENJU>();
    // One hand-worked value inside the clamp: 2.53 - 3.60 * 0.5 = 0.73.
    assert(std::abs(AB::policyReduction<FREESTYLE>(0.5f) - 0.73f) < 1e-6f);
}

void policyPruningScore_defaults_matchesFrozenTables()
{
    assertFrozenPruningScores<FREESTYLE>();
    assertFrozenPruningScores<STANDARD>();
    assertFrozenPruningScores<RENJU>();
    assert(AB::policyPruningScore<FREESTYLE>(2.0f) == 372 - 96);
}

#ifdef AB_TUNING

struct Curves
{
    std::vector<float> reduction[RULE_NB] = {reductions<FREESTYLE>(),
                                             reductions<STANDARD>(),
                                             reductions<RENJU>()};
    std::vector<int>   pruning[RULE_NB]   = {pruningScores<FREESTYLE>(),
                                             pruningScores<STANDARD>(),
                                             pruningScores<RENJU>()};
};

template <typename Function>
bool rejects(Function f)
{
    try {
        f();
    }
    catch (const std::exception &) {
        return true;
    }
    return false;
}

void tuningRule_configNames_mapsToRules()
{
    assert(AB::tuningRule("freestyle") == FREESTYLE);
    assert(AB::tuningRule("standard") == STANDARD);
    assert(AB::tuningRule("renju") == RENJU);
}

void tuningRule_unknownName_rejects()
{
    assert(rejects([] { AB::tuningRule("caro"); }));
    assert(rejects([] { AB::tuningRule("Freestyle"); }));
    assert(rejects([] { AB::tuningRule(""); }));
}

void setTuningValue_eachParameter_changesOnlyItsFunctionAndRule()
{
    const struct
    {
        const char *name;
        int         value;
        bool        movesReduction;
    } cases[] = {
        {"policy_reduction_scale", 410, true},
        {"policy_reduction_bias", 293, true},
        {"policy_prune_bias", 412, false},
        {"policy_prune_scale", 58, false},
    };
    for (Rule rule : {FREESTYLE, STANDARD, RENJU})
        for (const auto &c : cases) {
            // Arrange
            ScopedSearchCfg guard;
            const Curves    before;

            // Act
            AB::setTuningValue(SearchCfg, rule, c.name, c.value);

            // Assert
            const Curves after;
            for (Rule r : {FREESTYLE, STANDARD, RENJU}) {
                assert((after.reduction[r] != before.reduction[r])
                       == (r == rule && c.movesReduction));
                assert((after.pruning[r] != before.pruning[r]) == (r == rule && !c.movesReduction));
            }
        }

    // Hand-worked Freestyle values: 2.53 - 4.10 * 0.5, 2.93 - 3.60 * 0.5, 412 - 2 * 48, 372 - 2
    // * 58.
    ScopedSearchCfg guard;
    AB::setTuningValue(SearchCfg, FREESTYLE, "policy_reduction_scale", 410);
    assert(std::abs(AB::policyReduction<FREESTYLE>(0.5f) - 0.48f) < 1e-6f);
    AB::setTuningValue(SearchCfg, FREESTYLE, "policy_reduction_scale", 360);
    AB::setTuningValue(SearchCfg, FREESTYLE, "policy_reduction_bias", 293);
    assert(std::abs(AB::policyReduction<FREESTYLE>(0.5f) - 1.13f) < 1e-6f);
    AB::setTuningValue(SearchCfg, FREESTYLE, "policy_prune_bias", 412);
    assert(AB::policyPruningScore<FREESTYLE>(2.0f) == 316);
    AB::setTuningValue(SearchCfg, FREESTYLE, "policy_prune_bias", 372);
    AB::setTuningValue(SearchCfg, FREESTYLE, "policy_prune_scale", 58);
    assert(AB::policyPruningScore<FREESTYLE>(2.0f) == 256);
}

void setTuningValue_rangeLimits_accepted()
{
    SearchConfig cfg;
    AB::setTuningValue(cfg, RENJU, "policy_reduction_scale", 0);
    assert(cfg.abTuning[RENJU].policyReductionScale == 0.0f);
    AB::setTuningValue(cfg, RENJU, "policy_reduction_scale", 1000);
    assert(cfg.abTuning[RENJU].policyReductionScale == 10.0f);
}

void setTuningValue_outOfRange_rejectsAndKeepsValue()
{
    SearchConfig cfg;
    for (int64_t value : {int64_t(-1), int64_t(1001), int64_t(1) << 40})
        assert(rejects([&] { AB::setTuningValue(cfg, FREESTYLE, "policy_prune_bias", value); }));
    assert(cfg.abTuning[FREESTYLE].policyPruneBias == 372);
}

void setTuningValue_unknownName_rejects()
{
    SearchConfig cfg;
    assert(rejects([&] { AB::setTuningValue(cfg, FREESTYLE, "policy_prune", 1); }));
    assert(rejects([&] { AB::setTuningValue(cfg, FREESTYLE, "", 1); }));
}

void describeTuning_defaults_reportsEveryRuleAndParameter()
{
    const std::string text = AB::describeTuning(SearchConfig {});

    assert(std::count(text.begin(), text.end(), '\n') == 12);
    assert(text.find("TUNING freestyle policy_reduction_scale 360 360 0 1000\n") == 0);
    assert(text.find("TUNING standard policy_reduction_bias 264 264 0 1000\n") != text.npos);
    assert(text.find("TUNING renju policy_prune_scale 62 62 0 1000\n") != text.npos);
}

void describeTuning_changedValue_reportsLiveValue()
{
    SearchConfig cfg;
    for (int value = 0; value <= 1000; value++) {
        AB::setTuningValue(cfg, STANDARD, "policy_reduction_scale", value);
        const std::string line =
            "TUNING standard policy_reduction_scale " + std::to_string(value) + " 176 0 1000\n";
        assert(AB::describeTuning(cfg).find(line) != std::string::npos);
    }
}

void readSearch_tuningTable_appliesToNamedRule()
{
    ScopedSearchCfg guard;

    const bool ok = load("[search]\naspiration_window=true\n[search.ab_tuning.freestyle]\n"
                         "policy_reduction_scale=300\npolicy_prune_scale=40\n");

    assert(ok);
    assert(SearchCfg.abTuning[FREESTYLE].policyReductionScale == 3.0f);
    assert(SearchCfg.abTuning[FREESTYLE].policyPruneScale == 40);
    assert(SearchCfg.abTuning[FREESTYLE].policyPruneBias == 372);
    assert(SearchCfg.abTuning[STANDARD].policyReductionScale == 1.76f);
    assert(SearchCfg.abTuning[RENJU].policyPruneScale == 62);
}

void readSearch_invalidTuning_rejectsWholeConfig()
{
    ScopedSearchCfg   guard;
    const std::string before = AB::describeTuning(SearchCfg);

    for (const char *table : {
             "[search]\nab_tuning=1\n",
             "[search.ab_tuning]\nfreestyle=1\n",
             "[search.ab_tuning.caro]\npolicy_prune_bias=370\n",
             "[search.ab_tuning.freestyle]\npolicy_prune_bais=370\n",
             "[search.ab_tuning.freestyle]\npolicy_prune_bias=370.0\n",
             "[search.ab_tuning.freestyle]\npolicy_prune_bias=\"370\"\n",
             "[search.ab_tuning.freestyle]\npolicy_prune_scale=40\npolicy_prune_bias=1001\n",
         }) {
        assert(!load(table));
        assert(AB::describeTuning(SearchCfg) == before);
    }
}

#else

void readSearch_tuningTableInNormalBuild_rejectsConfig()
{
    ScopedSearchCfg guard;

    assert(!load("[search]\nmax_search_depth=7\n[search.ab_tuning.freestyle]\n"
                 "policy_prune_bias=372\n"));

    assert(SearchCfg.maxSearchDepth == guard.saved.maxSearchDepth);
}

#endif

}  // namespace

void runABTuningTests()
{
    RUN_TEST(policyReduction_defaults_matchesFrozenTables);
    RUN_TEST(policyPruningScore_defaults_matchesFrozenTables);
#ifdef AB_TUNING
    RUN_TEST(tuningRule_configNames_mapsToRules);
    RUN_TEST(tuningRule_unknownName_rejects);
    RUN_TEST(setTuningValue_eachParameter_changesOnlyItsFunctionAndRule);
    RUN_TEST(setTuningValue_rangeLimits_accepted);
    RUN_TEST(setTuningValue_outOfRange_rejectsAndKeepsValue);
    RUN_TEST(setTuningValue_unknownName_rejects);
    RUN_TEST(describeTuning_defaults_reportsEveryRuleAndParameter);
    RUN_TEST(describeTuning_changedValue_reportsLiveValue);
    RUN_TEST(readSearch_tuningTable_appliesToNamedRule);
    RUN_TEST(readSearch_invalidTuning_rejectsWholeConfig);
#else
    RUN_TEST(readSearch_tuningTableInNormalBuild_rejectsConfig);
#endif
}
