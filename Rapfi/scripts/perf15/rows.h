// Included only in the isolated rapfi_tests build.
#pragma once
#include <cstdint>

namespace Perf15 {
struct Bucket
{
    uint64_t equal, changed, skipped;
};

struct Counts
{
    struct Side
    {
        uint64_t moves, points;
        Bucket   distance[6];  // 1..5, never the center
    } side[2];
    int perspective;
};

inline thread_local Counts local;
}  // namespace Perf15
