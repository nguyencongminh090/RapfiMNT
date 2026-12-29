// Only included by the isolated diagnostic copy. BENCH parks the worker
// before resetting or reading its counters.
#pragma once
#include <cstdint>

namespace Perf11 {
struct Counts
{
    uint64_t moves, values, hits;
    uint64_t lengths[65];  // at most ceil(22 / 3)^2 outputs in one group
};

inline thread_local Counts local;
}  // namespace Perf11
