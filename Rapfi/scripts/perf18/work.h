// Only included in the private PERF-18 diagnostic tree. Reset and read with the worker parked.
#pragma once
#include <cstdint>

namespace Perf18 {
struct Counts
{
    uint64_t physical, values, groups, quads, groupZeros, quadZeros;
    uint64_t policies, cells, candidates, cached;
    bool     quadrant;
};
inline thread_local Counts local {};
}  // namespace Perf18
