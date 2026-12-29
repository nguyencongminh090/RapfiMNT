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

#ifdef AB_TUNING

    #include "tuning.h"

    #include "../searchconfig.h"
    #include "parameter.h"
    #include "searcher.h"

    #include <cmath>
    #include <sstream>
    #include <stdexcept>

namespace Search::AB {

namespace {

    constexpr const char *RuleNames[RULE_NB] = {"freestyle", "standard", "renju"};

    /// Exactly one of the two fields is set. Float fields hold value / 100, which division rounds
    /// to the same float as the decimal literal in parameter.h.
    struct Parameter
    {
        const char *name;
        float ABTuning::*hundredths;
        int ABTuning::*integer;
    };
    constexpr Parameter Parameters[] = {
        {"policy_reduction_scale", &ABTuning::policyReductionScale, nullptr},
        {"policy_reduction_bias", &ABTuning::policyReductionBias, nullptr},
        {"policy_prune_bias", nullptr, &ABTuning::policyPruneBias},
        {"policy_prune_scale", nullptr, &ABTuning::policyPruneScale},
    };
    constexpr int MinValue = 0, MaxValue = 1000;

    constexpr bool defaultsMatch()
    {
        for (int r = 0; r < RULE_NB; r++)
            if (ABTuningDefaults[r].policyReductionScale != PolicyReductionScale[r]
                || ABTuningDefaults[r].policyReductionBias != PolicyReductionBias[r]
                || ABTuningDefaults[r].policyPruneBias != PPBias[r]
                || ABTuningDefaults[r].policyPruneScale != PPScale[r])
                return false;
        return true;
    }
    static_assert(defaultsMatch(), "ABTuningDefaults must repeat the tables in parameter.h");

    int readBack(const ABTuning &values, const Parameter &p)
    {
        return p.integer ? values.*p.integer : int(std::lround(values.*p.hundredths * 100.0f));
    }

}  // namespace

Rule tuningRule(const std::string &name)
{
    for (int r = 0; r < RULE_NB; r++)
        if (name == RuleNames[r])
            return Rule(r);
    throw std::runtime_error("unknown rule in search.ab_tuning: " + name);
}

void setTuningValue(SearchConfig &cfg, Rule rule, const std::string &name, int64_t value)
{
    for (const Parameter &p : Parameters) {
        if (name != p.name)
            continue;
        if (value < MinValue || value > MaxValue)
            throw std::runtime_error("search.ab_tuning value out of range: " + name + " = "
                                     + std::to_string(value));
        if (p.integer)
            cfg.abTuning[rule].*p.integer = int(value);
        else
            cfg.abTuning[rule].*p.hundredths = float(value) / 100.0f;
        return;
    }
    throw std::runtime_error("unknown parameter in search.ab_tuning: " + name);
}

std::string describeTuning(const SearchConfig &cfg)
{
    std::ostringstream out;
    for (int r = 0; r < RULE_NB; r++)
        for (const Parameter &p : Parameters)
            out << "TUNING " << RuleNames[r] << ' ' << p.name << ' ' << readBack(cfg.abTuning[r], p)
                << ' ' << readBack(ABTuningDefaults[r], p) << ' ' << MinValue << ' ' << MaxValue
                << '\n';
    return out.str();
}

}  // namespace Search::AB

#endif
