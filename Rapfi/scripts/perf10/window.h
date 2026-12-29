// Linux only. Included by the archived BENCH driver, never by shipping builds.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <linux/perf_event.h>
#include <stdexcept>
#include <sys/syscall.h>
#include <unistd.h>

namespace Perf10 {

struct Reading
{
    uint64_t nr, enabled, running, cycles, second, third, fourth;
};

inline Reading delta(Reading a, Reading b)
{
    if (b.running - a.running != b.enabled - a.enabled)
        throw std::runtime_error("PERF10 multiplexed group");
    return {b.nr, b.enabled - a.enabled, b.running - a.running, b.cycles - a.cycles,
            b.second - a.second, b.third - a.third, b.fourth - a.fourth};
}

class Group
{
    int fd[4] = {-1, -1, -1, -1};

public:
    explicit Group(int tid, bool cache)
    {
        // Tiger Lake MEM_LOAD_RETIRED.{L1,L2,L3}_MISS. Check 'perf list --details'
        // before using these encodings on another processor.
        const uint64_t events[2][4] = {
            {PERF_COUNT_HW_CPU_CYCLES, PERF_COUNT_HW_INSTRUCTIONS,
             PERF_COUNT_HW_BRANCH_MISSES, PERF_COUNT_HW_BRANCH_INSTRUCTIONS},
            {PERF_COUNT_HW_CPU_CYCLES, 0x08d1, 0x10d1, 0x20d1}};
        for (int i = 0; i < 4; ++i) {
            perf_event_attr attr{};
            attr.size           = sizeof(attr);
            attr.type           = cache && i ? PERF_TYPE_RAW : PERF_TYPE_HARDWARE;
            attr.config         = events[cache][i];
            attr.exclude_kernel = attr.exclude_hv = 1;
            attr.read_format    = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED
                               | PERF_FORMAT_TOTAL_TIME_RUNNING;
            fd[i] = syscall(SYS_perf_event_open, &attr, tid, -1, fd[0], PERF_FLAG_FD_CLOEXEC);
            if (fd[i] < 0)
                throw std::runtime_error(std::strerror(errno));
        }
    }

    Group(const Group &) = delete;
    ~Group()
    {
        for (int f : fd)
            close(f);
    }

    Reading read() const
    {
        Reading r{};
        if (::read(fd[0], &r, sizeof(r)) != sizeof(r) || r.nr != 4)
            throw std::runtime_error("PERF10 short group read");
        return r;
    }
};

inline uint64_t timestamp()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

}  // namespace Perf10
