// PERF-10. Only the historical work builds include this header.
#pragma once
#include <cstdint>
#include <ostream>

namespace Perf10 {

enum Stage { Root, Main, Five, Four, FourThree, Qvcf, NumStages };

struct List
{
    uint64_t lists, generated, scored, picks, tt, sorts, examined;

    // 'size' is the compacted output length, even on the 16-lane path.
    void generate(uint64_t size, bool score, bool history = false);
};

#define PERF10_FIELDS(X)                                                                          \
    X(main) X(attack) X(defence) X(probes) X(hits) X(ttCut) X(stores) X(block) X(mainBlock) X(attackBlock)        \
    X(counter) X(futility) X(veto) X(stand) X(moves) X(undos) X(classical) X(skips) X(value)       \
    X(policy) X(cells) X(black) X(white) X(historyReads) X(updates) X(replyWrites) X(followWrites)

struct Counts
{
#define FIELD(name) uint64_t name;
    PERF10_FIELDS(FIELD)
#undef FIELD
    List list[NumStages];

    void applied(int side) { ++(side == 0 ? black : white); }

    void write(std::ostream &out, const char *prefix) const
    {
#define FIELD(name) out << ' ' << prefix << #name "=" << name;
        PERF10_FIELDS(FIELD)
#undef FIELD
        const char *names[] = {"root", "main", "five", "four", "fourThree", "qvcf"};
        for (int i = 0; i < NumStages; ++i) {
#define FIELD(name) out << ' ' << prefix << names[i] << "." #name "=" << list[i].name;
            FIELD(lists)
            FIELD(generated)
            FIELD(scored)
            FIELD(picks)
            FIELD(tt)
            FIELD(sorts)
            FIELD(examined)
#undef FIELD
        }
    }
};
#undef PERF10_FIELDS

struct Thread
{
    Counts nodes{}, outside{};
    int    nesting = 0;
};

inline thread_local Thread local;
inline Counts &current() { return local.nesting ? local.nodes : local.outside; }

// Mirror entries, including same-ply transfers. Restore the parent's bucket on every exit.
struct Node
{
    explicit Node(uint64_t Counts::*entry)
    {
        ++local.nesting;
        ++(local.nodes.*entry);
    }
    ~Node() { --local.nesting; }
};

inline void List::generate(uint64_t size, bool score, bool history)
{
    ++lists;
    generated += size;
    scored += score ? size : 0;
    if (history)
        current().historyReads += size;
}

// BENCH owns one worker. Access its TLS only while parked, between dispatches.
inline void beginPosition(Thread &worker = local)
{
    local = {};
    worker = {};
}

inline void finishPosition(std::ostream &out, const Thread &worker)
{
    out << " work";
    worker.nodes.write(out, "");
    worker.outside.write(out, "outside.");
    local.outside.write(out, "setup.");
}

}  // namespace Perf10
