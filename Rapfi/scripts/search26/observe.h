// SEARCH-26. Only included in the private observer build. Run one worker per process.
#pragma once
#include "../../game/movegen.h"
#include "../../search/compact.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace Search {
struct CandidateTrace
{
    std::string history, scores, searched;
    Bitboard    wide, narrow;
    int         ply, full, wideNs, narrowNs;
    Depth       depth;
    Pos         tt;
    bool        hit = false;

    CandidateTrace(const Board &b, int ply, Depth depth, Pos tt) : ply(ply), depth(depth), tt(tt)
    {
        using namespace std::chrono;
        auto all = b.candidateIterSet();
        full     = all.count();
        if (full != b.movesLeft())
            std::abort();
        auto start = steady_clock::now();
        wide       = compactCandidates<3>(b, all);
        auto mid   = steady_clock::now();
        narrow     = compactCandidates<2>(b, all);
        auto end   = steady_clock::now();
        wideNs     = duration_cast<nanoseconds>(mid - start).count();
        narrowNs   = duration_cast<nanoseconds>(end - mid).count();
        for (int i = 0; i < b.ply(); ++i)
            history += std::to_string(int(b.getHistoryMove(i))) + ",";
        for (Bitboard::Cursor c(all); Pos p = c.next();) {
            for (Color side : {BLACK, WHITE}) {
                auto pat = b.pattern4(p, side);
                if ((pat == K_BLOCK3 || pat >= I_BLOCK3_PLUS) && (!wide.test(p) || !narrow.test(p)))
                    std::abort();
            }
        }
    }

    void generated(ScoredMove *begin, ScoredMove *end)
    {
        for (auto *m = begin; m < end; ++m)
            scores += std::to_string(int(m->pos)) + ":" + std::to_string(m->rawScore) + ":"
                      + std::to_string(m->score) + ",";
    }

    void result(Pos p, Value v, Value alpha, Value beta)
    {
        searched += std::to_string(int(p)) + ":" + std::to_string(v) + ":"
                    + std::to_string(v > alpha) + ":" + std::to_string(v >= beta) + ",";
    }

    void finish()
    {
        static const char *path = std::getenv("SEARCH26_TRACE");
        static FILE       *out = path ? std::fopen(path, "w") : nullptr;
        if (!out)
            std::abort();
        std::fprintf(out,
                     "%d %.9g %d %d %d %d %d %d %d %s %s %s\n",
                     ply,
                     depth,
                     int(tt),
                     full,
                     wide.count(),
                     narrow.count(),
                     wideNs,
                     narrowNs,
                     hit,
                     history.c_str(),
                     scores.c_str(),
                     searched.c_str());
    }
};
inline thread_local CandidateTrace *observing = nullptr;
}  // namespace Search
