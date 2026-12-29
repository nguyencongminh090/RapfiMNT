#pragma once
#include "core/pos.h"
#include <vector>

namespace Perf16 {
struct Counts
{
    uint64_t moves;
    std::vector<uint16_t> trace;
    uint64_t centers[MAX_BOARD_SIZE + 1][MAX_BOARD_SIZE * MAX_BOARD_SIZE];
};

inline thread_local Counts local {};
}  // namespace Perf16
