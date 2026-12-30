// Private Linux/x86 observer, one worker. Keep trace I/O out of timed runs.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <linux/perf_event.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <x86intrin.h>

namespace Search {
struct CandidateProfile
{
    using Count                         = unsigned long long;
    const char                    *path = std::getenv("SEARCH29_PROFILE");
    volatile perf_event_mmap_page *page = nullptr;
    Count total = 0, overhead = 0, start = 0, tt = 0, eligible = 0, rejected = 0, gate = 0,
          lists = 0;
    Count cells = 0, hits = 0, recovery = 0, masks = 0, mask = 0, policy = 0, picker = 0;
    bool  measuring = false;

    Count now() const
    {
        // perf's seqlock and signed counter width handle rescheduling and wrap.
        for (;;) {
            unsigned seq = page->lock;
            _mm_lfence();
            unsigned index = page->index, shift = 64 - page->pmc_width;
            Count    base = page->offset;
            if (!index)
                std::abort();
            _mm_lfence();
            Count raw = __rdpmc(index - 1);
            _mm_lfence();
            if (page->lock == seq)
                return base + (int64_t(raw << shift) >> shift);
        }
    }

    Count elapsed(Count t) const
    {
        Count n = now() - t;
        return n > overhead ? n - overhead : 0;
    }

    CandidateProfile()
    {
        if (!path)
            return;
        perf_event_attr attr {};
        attr.size           = sizeof(attr);
        attr.type           = PERF_TYPE_HARDWARE;
        attr.config         = PERF_COUNT_HW_CPU_CYCLES;
        attr.exclude_kernel = attr.exclude_hv = attr.pinned = 1;
        int fd = syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
        page   = static_cast<perf_event_mmap_page *>(
            mmap(nullptr, getpagesize(), PROT_READ, MAP_SHARED, fd, 0));
        if (page == MAP_FAILED || !page->cap_user_rdpmc)
            std::abort();
        close(fd);
        Count best = ~Count(0);
        for (int i = 0; i < 1000; ++i) {
            Count t = now(), delta = now() - t;
            if (delta < best)
                best = delta;
        }
        overhead = best;
    }

    ~CandidateProfile()
    {
        if (!path)
            return;
        auto *out = std::fopen(path, "a");
        if (!out)
            std::abort();
        std::fprintf(out,
                     "%llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
                     total,
                     overhead,
                     tt,
                     eligible,
                     rejected,
                     gate,
                     lists,
                     cells,
                     hits,
                     recovery,
                     masks,
                     mask,
                     policy,
                     picker);
        std::fclose(out);
        munmap(const_cast<perf_event_mmap_page *>(page), getpagesize());
    }
};
inline thread_local CandidateProfile profile29;
}  // namespace Search
