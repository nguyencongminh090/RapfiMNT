// SEARCH-22 (2026-12-28). Replaces game/wincheck.h in the comparison tree made by build.sh. Every
// caller in the engine then asks all three versions, and the search follows `WinChecks::driver`.

#pragma once

#include "../core/pos.h"
#include "../core/types.h"
#include "board.h"
#include "scopedmove.h"

#include <array>
#include <cassert>

namespace base {
#include "wincheck_base.h"
}
namespace narrow {
#include "wincheck_narrow.h"
}
namespace fallback {
#include "wincheck_fallback.h"
}

namespace WinChecks {

using Values = std::array<Value, 3>;

inline constexpr std::array Names {"base", "narrow", "fallback"};
inline int                  driver                                                = 0;
inline void (*record)(Rule, const Board &, int ply, bool vcfOnly, const Values &) = nullptr;

template <Rule R>
Values ask(const Board &board, int ply, Value beta, bool vcfOnly)
{
    return {base::quickWinCheck<R>(board, ply, beta, vcfOnly),
            narrow::quickWinCheck<R>(board, ply, beta, vcfOnly),
            fallback::quickWinCheck<R>(board, ply, beta, vcfOnly)};
}

inline Values ask(Rule rule, const Board &board, int ply, Value beta, bool vcfOnly)
{
    return rule == FREESTYLE  ? ask<FREESTYLE>(board, ply, beta, vcfOnly)
           : rule == STANDARD ? ask<STANDARD>(board, ply, beta, vcfOnly)
                              : ask<RENJU>(board, ply, beta, vcfOnly);
}

}  // namespace WinChecks

template <Rule R>
Value quickWinCheck(const Board &board, int ply, Value beta = VALUE_INFINITE, bool vcfOnly = false)
{
    const auto values = WinChecks::ask<R>(board, ply, beta, vcfOnly);
    if (WinChecks::record)
        WinChecks::record(R, board, ply, vcfOnly, values);
    return values[WinChecks::driver];
}

inline Value quickWinCheck(Rule         rule,
                           const Board &board,
                           int          ply,
                           Value        beta    = VALUE_MATE_IN_MAX_PLY,
                           bool         vcfOnly = false)
{
    return rule == FREESTYLE  ? quickWinCheck<FREESTYLE>(board, ply, beta, vcfOnly)
           : rule == STANDARD ? quickWinCheck<STANDARD>(board, ply, beta, vcfOnly)
                              : quickWinCheck<RENJU>(board, ply, beta, vcfOnly);
}

// For movegen.cpp. Declared last, so the versions above keep calling their own copy.
using base::freestyleFourCompletionOffset;
