// Isolated AVX-512 cost screen. Only the geometry comes from the engine.
// Old/new feature vectors are pre-scaled. No mapping, queue or search runs here.
#include "../perf10/window.h"
#include "core/math.h"
#include "core/pos.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <immintrin.h>
#include <iostream>
#include <random>
#include <vector>

#include "plan.inc"  // frozen MovePlan definition and constructor

enum Mode { Clear, Bits, Dispatch };
using V = __m512i;
struct Inputs
{
    V old[41], next[41], weight[9], parent[MaxOuterCells];
};
struct State
{
    V scratch[MaxOuterCells], output[145], sums[9][2];
};
struct Masks
{
    uint16_t first[40];
};
constexpr int patterns[] =
    {0, 1, 4, 7, 27, 38, 63, 64, 73, 216, 219, 256, 292, 295, 416, 448, 484, 511};

template <Mode mode>
void update(State &, const Inputs &, const MovePlan &, const Masks &, int, int);

void scatter_dirtyAndZero_matchesClean(const MovePlan &p,
                                       const Masks    &bits,
                                       const Masks    &ids,
                                       int             center,
                                       int             stride,
                                       const Inputs   &in)
{
    State ref {}, dirty;
    update<Clear>(ref, in, p, bits, center, stride);
    for (Mode mode : {Bits, Dispatch}) {
        std::memset(&dirty, 0xa5, sizeof dirty);
        if (mode == Bits)
            update<Bits>(dirty, in, p, bits, center, stride);
        else
            update<Dispatch>(dirty, in, p, ids, center, stride);
        assert(!std::memcmp(ref.output, dirty.output, p.end[8] * sizeof(V)));
        // pool_groupSums_matchBaseline
        assert(!std::memcmp(ref.sums, dirty.sums, sizeof ref.sums));
    }
}

void scatter_missingBit_detectsPoison(const MovePlan &p, Masks bits)
{
    State dirty;
    std::memset(&dirty, 0xa5, sizeof dirty);
    Inputs zero {};
    bits.first[0] &= ~1;  // (2,7) writes padded destination (2,7) first
    update<Bits>(dirty, zero, p, bits, 7 * 17 + 7, 17);
    const auto i = std::find(p.outputs, p.outputs + p.end[8], 7 * 17 + 2) - p.outputs;
    assert(i < p.end[8]
           && _mm512_cmpeq_epi16_mask(dirty.output[i], _mm512_set1_epi16(0xa5a5)) == ~0u);
}

template <Mode mode>
__attribute__((noinline)) void update(State          &state,
                                      const Inputs   &in,
                                      const MovePlan &p,
                                      const Masks    &masks,
                                      int             center,
                                      int             stride)
{
    V weights[9];
    std::copy_n(in.weight, 9, weights);
    auto scatter = [&](int slot, int first, V old, V next) __attribute__((always_inline)) {
#pragma clang loop unroll(full)
        for (int k = 0; k < 9; ++k) {
            V &dst   = state.scratch[slot + (k / 3) * stride + k % 3];
            V  delta = _mm512_sub_epi16(_mm512_mulhi_epi16(weights[8 - k], next),
                                       _mm512_mulhi_epi16(weights[8 - k], old));
            dst      = first & (1 << k) ? delta : _mm512_add_epi16(dst, delta);
        }
    };
    scatter(center, mode == Clear ? 0 : 511, in.old[0], in.next[0]);
    for (int i = 0; i < p.count; ++i) {
        int slot = p.line[i].slot;
        V   old = in.old[i + 1], next = in.next[i + 1];
        if constexpr (mode == Dispatch) {
            // A dense ID gives one indirect dispatch per point, with constant masks.
            switch (masks.first[i]) {
#define CASE(i) \
    case i: scatter(slot, patterns[i], old, next); break
                CASE(0);
                CASE(1);
                CASE(2);
                CASE(3);
                CASE(4);
                CASE(5);
                CASE(6);
                CASE(7);
                CASE(8);
                CASE(9);
                CASE(10);
                CASE(11);
                CASE(12);
                CASE(13);
                CASE(14);
                CASE(15);
                CASE(16);
                CASE(17);
#undef CASE
            default: __builtin_unreachable();
            }
        }
        else
            scatter(slot, mode == Bits ? masks.first[i] : 0, old, next);
    }

    int     i    = 0;
    const V zero = _mm512_setzero_si512();
#pragma clang loop unroll(disable)
    for (int g = 0; g < 9; ++g) {
        V lo = zero, hi = zero;
        for (; i < p.end[g]; ++i) {
            int o    = p.outputs[i];
            V   old  = in.parent[o];
            V   next = _mm512_add_epi16(old, state.scratch[o]);
            if constexpr (mode == Clear)
                state.scratch[o] = zero;
            state.output[i] = next;
            V diff = _mm512_sub_epi16(_mm512_max_epi16(next, zero), _mm512_max_epi16(old, zero));
            lo     = _mm512_add_epi32(lo, _mm512_cvtepi16_epi32(_mm512_castsi512_si256(diff)));
            hi = _mm512_add_epi32(hi, _mm512_cvtepi16_epi32(_mm512_extracti64x4_epi64(diff, 1)));
        }
        state.sums[g][0] = lo;
        state.sums[g][1] = hi;
    }
}

struct Table
{
    std::vector<MovePlan> plans;
    std::vector<Masks>    bits, ids;
};

// Read the independently checked plan file and check every slot and all nine group ends.
void load(std::istream &src, Table &table, int n, const Inputs &in)
{
    int8_t group[MAX_BOARD_SIZE], end[3] = {};
    for (int i = 0; i < n; ++i)
        group[i] = (3 * i + 1) / n;
    end[0] = 1 + (n + 1) / 3;
    end[1] = 1 + (2 * n + 1) / 3;
    end[2] = 1 + n;
    for (int c = 0; c < n * n; ++c) {
        int   x = c % n, y = c / n, slot = y * (n + 2) + x;
        auto &p    = table.plans.emplace_back(n, x, y, group, end);
        auto &bits = table.bits.emplace_back();
        auto &ids  = table.ids.emplace_back();
        int   count, o;
        src >> count;
        assert(count == p.count);
        for (int i = 0; i < p.count; ++i) {
            src >> o >> bits.first[i];
            assert(o == p.line[i].slot);
            ids.first[i] =
                std::find(std::begin(patterns), std::end(patterns), bits.first[i]) - patterns;
            assert(ids.first[i] < arraySize(patterns));
        }
        for (int g : p.end) {
            src >> o;
            assert(o == g);
        }
        for (int i = 0; i < p.end[8]; ++i) {
            src >> o;
            assert(o == p.outputs[i]);
        }
        assert(src);
        scatter_dirtyAndZero_matchesClean(p, bits, ids, slot, n + 2, in);
        if (n == 15 && c == 112) {
            scatter_dirtyAndZero_matchesClean(p, bits, ids, slot, n + 2, Inputs {});
            scatter_missingBit_detectsPoison(p, bits);
        }
    }
}

struct Root
{
    int                   size;
    std::vector<uint16_t> seq;
};

int main(int argc, char **argv)
{
    Inputs       in;
    std::mt19937 rng(16);
    for (auto &b : reinterpret_cast<unsigned char (&)[sizeof in]>(in))
        b = rng();
    std::ifstream plans("plans.txt");
    Table         tables[MAX_BOARD_SIZE + 1];
    for (int n = 1; n <= MAX_BOARD_SIZE; ++n)
        load(plans, tables[n], n, in);
    std::cerr << "Geometry and poison checks passed. Plan bytes " << sizeof(MovePlan) << " plus "
              << sizeof(Masks) << '\n';
    if (argc == 1)
        return 0;
    std::ifstream     trace(std::string(argv[1]) + ".trace", std::ios::binary);
    std::vector<Root> roots;
    int               n, physical;
    while (std::cin >> n >> physical) {
        Root r {n, std::vector<uint16_t>(physical)};
        trace.read(reinterpret_cast<char *>(r.seq.data()), 2 * physical);
        assert(trace && n > 0 && n <= MAX_BOARD_SIZE && physical > 0);
        assert(*std::max_element(r.seq.begin(), r.seq.end()) < n * n);
        roots.push_back(std::move(r));
    }
    assert(!roots.empty() && trace.peek() == EOF);
    Perf10::Group pmu(0, false);
    State         state {};
    std::cout << "trial,mode,root,cycles,instructions,misses,branches\n";
    for (int trial = 1; trial <= (argc > 2 ? 1 : 5); ++trial)
        for (int j = 0; j < 3; ++j) {
            int  mode = trial % 2 ? j : 2 - j;
            auto run  = std::array {update<Clear>, update<Bits>, update<Dispatch>}[mode];
            state     = {};
            int root  = 0;
            for (const auto &r : roots) {
                const auto &t      = tables[r.size];
                const auto &m      = mode == Dispatch ? t.ids : t.bits;
                const auto  before = pmu.read();
                for (int c : r.seq)
                    run(state, in, t.plans[c], m[c], c + 2 * (c / r.size), r.size + 2);
                const auto d = Perf10::delta(before, pmu.read());
                std::cout << trial << ',' << mode << ',' << ++root << ',' << d.cycles << ','
                          << d.second << ',' << d.third << ',' << d.fourth << '\n';
            }
        }
}
