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

    #include "../../core/types.h"

    #include <cstdint>
    #include <string>

namespace Search {
struct SearchConfig;
}

/// Runtime alpha-beta parameters for scripts/spsa.py (TUNE-01). Only in AB_TUNING builds.
namespace Search::AB {

/// Rule by its config name: "freestyle", "standard" or "renju". Throws on any other name.
Rule tuningRule(const std::string &name);

/// Set one parameter of one rule from its integer config value.
/// Throws std::runtime_error, leaving cfg unchanged, on an unknown name or a value outside the
/// accepted range. Values are never clamped.
void setTuningValue(SearchConfig &cfg, Rule rule, const std::string &name, int64_t value);

/// One line per rule and parameter: "TUNING <rule> <name> <value> <default> <min> <max>".
/// The value is read back from the field that the search reads.
std::string describeTuning(const SearchConfig &cfg);

}  // namespace Search::AB

#endif
