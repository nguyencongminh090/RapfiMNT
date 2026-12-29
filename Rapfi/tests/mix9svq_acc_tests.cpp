/*
 *  Rapfi, a Gomoku/Renju playing engine supporting piskvork protocol.
 *  Copyright (C) 2022  Rapfi developers
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

// EVAL-03 unit tests: the versioned mix9svq accumulator.
//
// The evaluator is loaded from synthetic random weight files written by this test. Its state is
// compared bit for bit with a scalar recompute from the stones on the board (line shapes ->
// mapSum -> depthwise convolution -> value sums), which shares no code with move(). Values and
// policies are compared with a freshly synced evaluator.
//
// Compiled with -UNDEBUG regardless of build type so every assert() below is evaluated.

#include "../eval/mix9svqnnue.h"
#include "../eval/mixcommon.h"
#include "../game/board.h"
#include "testutil.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace Evaluation;
using mix9svq::AccumulatorDump;
using mixnet::ShapeNum;

constexpr int FeatureDim = 64;
constexpr int ConvDim    = 32;
constexpr int HeadBytes  = 153408;
constexpr int VQRows     = 65536;

/// splitmix64: fast and deterministic.
struct Rng
{
    uint64_t s;
    uint64_t next()
    {
        uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z          = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z          = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    int range(int lo, int hi) { return lo + int(next() % uint64_t(hi - lo + 1)); }
};

/// Raw weights of one synthetic network, kept unpacked for the oracle, and the file holding them.
struct SyntheticNet
{
    bool                  dense = false;
    std::vector<int16_t>  rows;     // [2][numRows][FeatureDim]
    std::vector<uint16_t> indices;  // [2][ShapeNum], VQ only
    int16_t               dwWeight[9][ConvDim];
    int16_t               dwBias[ConvDim];
    std::filesystem::path path;

    ~SyntheticNet()
    {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
            std::filesystem::remove(path.parent_path(), ec);
        }
    }

    size_t         numRows() const { return dense ? size_t(ShapeNum) : size_t(VQRows); }
    const int16_t *row(int mapping, uint32_t shape) const
    {
        size_t r = dense ? shape : indices[size_t(mapping) * ShapeNum + shape];
        return &rows[(mapping * numRows() + r) * FeatureDim];
    }
};

void writePacked(std::ofstream &out, const int16_t *values, size_t count)
{
    std::vector<uint8_t> packed(count * 10 / 8);
    for (size_t i = 0, o = 0; i < count; i += 4, o += 5) {
        uint32_t u[4];
        for (int k = 0; k < 4; ++k)
            u[k] = uint32_t(values[i + k]) & 1023;
        packed[o + 0] = uint8_t(u[0]);
        packed[o + 1] = uint8_t((u[0] >> 8) | (u[1] << 2));
        packed[o + 2] = uint8_t((u[1] >> 6) | (u[2] << 4));
        packed[o + 3] = uint8_t((u[2] >> 4) | (u[3] << 6));
        packed[o + 4] = uint8_t(u[3] >> 2);
    }
    out.write(reinterpret_cast<const char *>(packed.data()), packed.size());
}

/// Build random weights and write them as a raw (uncompressed) weight file. convRange bounds the
/// depthwise weights: a large range makes the int16 convolution sums wrap.
std::unique_ptr<SyntheticNet>
makeNet(bool dense, uint64_t seed, int convRange, int vqRows = VQRows, bool extremes = false)
{
    auto net   = std::make_unique<SyntheticNet>();
    net->dense = dense;
    Rng rng {seed};

    net->rows.resize(2 * net->numRows() * FeatureDim);
    for (auto &v : net->rows)
        v = int16_t(rng.range(-512, 511));
    if (!dense) {
        net->indices.resize(2 * size_t(ShapeNum));
        for (auto &v : net->indices)
            v = uint16_t(rng.next() % vqRows);
    }
    if (extremes) {
        // On an interior line an empty shape uses row 0 and a stone switches to row 1.
        // Alternating channels exercise the largest positive and negative deltas.
        for (int m = 0; m < 2; ++m) {
            auto *indices = net->indices.data() + m * ShapeNum;
            std::fill_n(indices, ShapeNum, 1);
            indices[0] = 0;
            for (int r = 0; r < 2; ++r)
                for (int c = ConvDim; c < FeatureDim; ++c)
                    net->rows[(m * VQRows + r) * FeatureDim + c] = (r ^ (c & 1)) ? 511 : -512;
        }
    }
    for (auto &r : net->dwWeight)
        for (auto &v : r)
            v = int16_t(rng.range(-convRange, convRange - 1));
    for (auto &v : net->dwBias)
        v = int16_t(rng.range(-convRange, convRange - 1));
    if (extremes) {
        // Channel zero is 32500 on empty interior cells. A single changed
        // line adds 1021 before wrapping. Adjacent ReLU deltas sum to -65000.
        for (int m = 0; m < 2; ++m) {
            net->rows[(m * VQRows + 0) * FeatureDim] = 0;
            net->rows[(m * VQRows + 1) * FeatureDim] = 511;
        }
        for (auto &kernel : net->dwWeight)
            kernel[0] = 0;
        net->dwWeight[4][0] = 32767;
        net->dwBias[0]      = 32500;
    }

    const uint32_t base     = dense ? 0x0ceabe4au : 0x84a071feu;
    const uint32_t archHash = base ^ ((4u << 20) | (8u << 14) | (4u << 8) | 8u);
    // Concurrent builds can run the same test suite, including the same seeds.
    for (unsigned id = 0;; ++id) {
        auto dir = std::filesystem::temp_directory_path() / ("rapfi_eval03_" + std::to_string(id));
        if (std::filesystem::create_directory(dir)) {
            net->path = dir / "network.bin";
            break;
        }
    }

    std::ofstream  out(net->path, std::ios::binary | std::ios::trunc);
    const uint32_t header[5] = {0xacd8cc6a, archHash, 7u, (1u << 22) - 1, 0u};
    out.write(reinterpret_cast<const char *>(header), sizeof(header));
    writePacked(out, net->rows.data(), net->rows.size());
    if (!dense)
        out.write(reinterpret_cast<const char *>(net->indices.data()),
                  net->indices.size() * sizeof(uint16_t));

    // Head: depthwise weight and bias first, then small non-negative bytes (finite floats).
    std::vector<uint8_t> head(HeadBytes);
    std::memcpy(head.data(), net->dwWeight, sizeof(net->dwWeight));
    std::memcpy(head.data() + sizeof(net->dwWeight), net->dwBias, sizeof(net->dwBias));
    for (size_t i = sizeof(net->dwWeight) + sizeof(net->dwBias); i < head.size(); ++i)
        head[i] = uint8_t(rng.range(0, 8));
    out.write(reinterpret_cast<const char *>(head.data()), head.size());
    out.close();
    assert(out);
    return net;
}

const SyntheticNet &vqNet()
{
    static auto net = makeNet(false, 3, 2048);
    return *net;
}

/// Same shapes, large depthwise weights: the convolution sums wrap around int16.
const SyntheticNet &wrapNet()
{
    static auto net = makeNet(false, 5, 32768);
    return *net;
}

const SyntheticNet &denseNet()
{
    static auto net = makeNet(true, 9, 4096);
    return *net;
}

const SyntheticNet &extremeNet()
{
    static auto net = makeNet(false, 119, 32768, 2, true);
    return *net;
}

std::unique_ptr<Evaluator> makeEvaluator(const SyntheticNet &net, int boardSize)
{
    if (net.dense)
        return mix9svq::makeDenseEvaluator(boardSize, FREESTYLE, 0, net.path, net.path);
    return std::make_unique<mix9svq::Evaluator>(boardSize, FREESTYLE, 0, net.path, net.path);
}

// ---------------------------------------------------------------------------------------------
// Scalar oracle

struct OracleState
{
    int                                  n = 0;
    std::vector<std::array<uint32_t, 4>> shape;  // [n*n]
    std::vector<std::array<int16_t, 64>> sum;    // [n*n]
    std::vector<std::array<int16_t, 32>> conv;   // [(n+2)^2], border unused
    int32_t                              global[64] {};
    int32_t                              group[3][3][64] {};
};

/// stones[y*n+x]: -1 empty, 0 black, 1 white, already in the perspective's colours.
OracleState oracle(const SyntheticNet &net, int n, const std::vector<int> &stones)
{
    constexpr int DX[4] = {1, 0, 1, 1}, DY[4] = {0, 1, -1, 1};
    const int     on = n + 2;
    OracleState   o;
    o.n = n;
    o.shape.resize(n * n);
    o.sum.resize(n * n);
    o.conv.assign(on * on, {});

    auto onBoard = [&](int x, int y) { return x >= 0 && y >= 0 && x < n && y < n; };
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            for (int d = 0; d < 4; ++d) {
                // Border distance along the line, capped at 5 on each side.
                int left = 0, right = 0;
                while (left < 5 && onBoard(x - (left + 1) * DX[d], y - (left + 1) * DY[d]))
                    ++left;
                while (right < 5 && onBoard(x + (right + 1) * DX[d], y + (right + 1) * DY[d]))
                    ++right;
                uint32_t code = mixnet::getBorderEncoding(left, right);
                // A stone at P - dist * D adds (colour + 1) * 3^(dist + 5) to the shape of P.
                int pow3 = 1;
                for (int dist = -5; dist <= 5; ++dist, pow3 *= 3) {
                    int sx = x - dist * DX[d], sy = y - dist * DY[d];
                    if (onBoard(sx, sy) && stones[sy * n + sx] >= 0)
                        code += uint32_t((stones[sy * n + sx] + 1) * pow3);
                }
                o.shape[y * n + x][d] = code;
            }
            for (int c = 0; c < FeatureDim; ++c) {
                int s = 0;
                for (int d = 0; d < 4; ++d)
                    s += net.row(d / 2, o.shape[y * n + x][d])[c];
                o.sum[y * n + x][c] = int16_t(s);
            }
        }

    for (int oy = 1; oy <= n; ++oy)
        for (int ox = 1; ox <= n; ++ox)
            for (int c = 0; c < ConvDim; ++c) {
                int v = net.dwBias[c];
                for (int dy = 0; dy <= 2; ++dy)
                    for (int dx = 0; dx <= 2; ++dx) {
                        int x = ox - dx, y = oy - dy;
                        if (!onBoard(x, y))
                            continue;
                        int16_t feature = int16_t(std::max<int>(o.sum[y * n + x][c], 0) * 4);
                        int16_t w       = net.dwWeight[8 - dy * 3 - dx][c];
                        v += int16_t((int32_t(w) * int32_t(feature)) >> 16);
                    }
                o.conv[oy * on + ox][c] = int16_t(v);
            }

    const int size1 = n / 3 + (n % 3 == 2), size2 = (n / 3) * 2 + (n % 3 > 0);
    auto      gi = [&](int i) { return (i >= size1) + (i >= size2); };
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            auto &g = o.group[gi(y)][gi(x)];
            for (int c = 0; c < ConvDim; ++c)
                g[c] += std::max<int>(o.conv[(y + 1) * on + x + 1][c], 0);
            for (int c = ConvDim; c < FeatureDim; ++c)
                g[c] += std::max<int>(o.sum[y * n + x][c], 0);
        }
    for (auto &row : o.group)
        for (auto &g : row)
            for (int c = 0; c < FeatureDim; ++c)
                o.global[c] += g[c];
    return o;
}

std::vector<int> stonesOf(const Board &board, Color side)
{
    const int        n = board.size();
    std::vector<int> stones(n * n, -1);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            Color c = board.get(Pos(x, y));
            if (c == BLACK || c == WHITE)
                stones[y * n + x] = side == WHITE ? 1 - int(c) : int(c);
        }
    return stones;
}

void assertValueSumEquals(const AccumulatorDump &d, const OracleState &o)
{
    assert(std::memcmp(d.global.data(), o.global, sizeof(o.global)) == 0);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            assert(std::memcmp(d.group[i][j].data(), o.group[i][j], sizeof(o.group[i][j])) == 0);
}

void assertMapsEqual(const AccumulatorDump &d, const OracleState &o)
{
    const int n = o.n, on = n + 2;
    assert(d.boardSize == n);
    for (int i = 0; i < n * n; ++i) {
        assert(d.indexTable[i] == o.shape[i]);
        assert(d.mapSum[i] == o.sum[i]);
    }
    for (int y = 1; y <= n; ++y)
        for (int x = 1; x <= n; ++x)
            assert(d.mapConv[y * on + x] == o.conv[y * on + x]);
}

/// Versioned maps equal bytewise (the border ring of mapConv is not part of the state).
void assertSameMaps(const AccumulatorDump &a, const AccumulatorDump &b)
{
    const int n = a.boardSize, on = n + 2;
    assert(a.boardSize == b.boardSize && a.version == b.version);
    assert(a.indexTable == b.indexTable && a.mapSum == b.mapSum);
    for (int y = 1; y <= n; ++y)
        for (int x = 1; x <= n; ++x)
            assert(a.mapConv[y * on + x] == b.mapConv[y * on + x]);
}

AccumulatorDump dump(const Evaluator &ev, Color side)
{
    AccumulatorDump d;
    const bool      ok = mix9svq::dumpAccumulator(ev, side, d);
    assert(ok);
    return d;
}

uint32_t bitsOf(float f)
{
    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

/// A board driven through the evaluator hooks the way the search drives it.
struct Line
{
    Board      board;
    Evaluator &ev;

    Line(int n, Evaluator &ev) : board(n, CandidateRange::FULL_BOARD), ev(ev)
    {
        board.newGame(FREESTYLE);
        ev.syncWithBoard(board);
    }
    void play(Pos p)
    {
        if (p == Pos::PASS) {
            board.move(FREESTYLE, p);
            ev.afterPass(board);
            return;
        }
        ev.beforeMove(board, p);
        board.move(FREESTYLE, p);
        ev.afterMove(board, p);
    }
    void undo()
    {
        Pos p = board.getLastMove();
        if (p == Pos::PASS) {
            board.undo(FREESTYLE);
            ev.afterUndoPass(board);
            return;
        }
        ev.beforeUndo(board, p);
        board.undo(FREESTYLE);
        ev.afterUndo(board, p);
    }
    Pos randomEmpty(Rng &rng) const
    {
        const int n = board.size();
        // Corners and edges are drawn often: they are where clipping can go wrong.
        static constexpr int Pick[4] = {0, 1, -2, -1};
        for (;;) {
            int x = rng.next() % 3 ? rng.range(0, n - 1) : (Pick[rng.range(0, 3)] + n) % n;
            int y = rng.next() % 3 ? rng.range(0, n - 1) : (Pick[rng.range(0, 3)] + n) % n;
            if (board.isEmpty(Pos(x, y)))
                return Pos(x, y);
        }
    }
};

/// Check value (and policy) at the current node against the oracle and a freshly synced evaluator.
void checkNode(Line &line, Evaluator &fresh, const SyntheticNet &net, bool withPolicy)
{
    const Board &board = line.board;
    const Color  side  = board.sideToMove();
    const auto   v     = line.ev.evaluateValue(board);

    AccumulatorDump d        = dump(line.ev, side);
    const auto      expected = oracle(net, board.size(), stonesOf(board, side));
    assert(d.version == board.nonPassMoveCount());
    assertValueSumEquals(d, expected);
    assertMapsEqual(d, expected);

    fresh.syncWithBoard(board);
    const auto vf = fresh.evaluateValue(board);
    assert(bitsOf(v.win()) == bitsOf(vf.win()));
    assert(bitsOf(v.loss()) == bitsOf(vf.loss()));
    assert(bitsOf(v.draw()) == bitsOf(vf.draw()));

    if (withPolicy) {
        PolicyBuffer p(board.size()), pf(board.size());
        p.setComputeFlagForAllEmptyCell(board);
        pf.setComputeFlagForAllEmptyCell(board);
        line.ev.evaluatePolicy(board, p);
        fresh.evaluatePolicy(board, pf);
        for (int i = 0; i < board.cellCount(); ++i)
            if (p.getComputeFlag(i))
                assert(bitsOf(p(i)) == bitsOf(pf(i)));

        AccumulatorDump c = dump(line.ev, side);
        assertSameMaps(c, d);
        assertValueSumEquals(c, expected);
    }
}

// ---------------------------------------------------------------------------------------------
// Star mask

void test_listTouchedOuterCells_centerStone_touches145Cells()
{
    const auto plans = mix9svq::listTouchedOuterCells(15);
    assert(plans[7 * 15 + 7].size() == 145);
}

void test_listTouchedOuterCells_allCellsAndSizes_equalClippedApronUnion()
{
    for (int n = 1; n <= MAX_BOARD_SIZE; ++n) {
        const auto plans = mix9svq::listTouchedOuterCells(n);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                // Arrange: check each output's possible inputs, independently of the scatter.
                std::set<int> expected;
                for (int oy = 1; oy <= n; ++oy)
                    for (int ox = 1; ox <= n; ++ox)
                        for (int yi = std::max(0, oy - 2); yi <= std::min(n - 1, oy); ++yi)
                            for (int xi = std::max(0, ox - 2); xi <= std::min(n - 1, ox); ++xi) {
                                int dx = std::abs(xi - x), dy = std::abs(yi - y);
                                if (std::max(dx, dy) <= 5 && (dx == 0 || dy == 0 || dx == dy))
                                    expected.insert(oy * (n + 2) + ox);
                            }

                // Act
                const auto &cells = plans[y * n + x];

                // Assert: every cell once, never a border cell
                assert(cells.size() == expected.size());
                assert(std::set<int>(cells.begin(), cells.end()) == expected);
            }
    }
}

// ---------------------------------------------------------------------------------------------
// Accumulator

void test_accumulator_randomMoveUndoTree_stateAndOutputsMatchOracle()
{
    for (const SyntheticNet *net : {&vqNet(), &wrapNet()})
        for (int n : {9, 13, 15, 19, 20, 22}) {
            // Arrange
            auto ev    = makeEvaluator(*net, n);
            auto fresh = makeEvaluator(*net, n);
            Line line(n, *ev);
            Rng  rng {uint64_t(1000 + n)};

            for (int step = 0; step < 200; ++step) {
                // Act: a jump of 0..4 undos and 1..4 moves (MCTS paths), then an evaluation
                int undos = std::min(line.board.ply(), rng.range(0, 4));
                for (int i = 0; i < undos; ++i)
                    line.undo();
                int moves = std::min(rng.range(1, 4), std::min(25, n * n - 3) - line.board.ply());
                for (int i = 0; i < moves; ++i)
                    line.play(line.randomEmpty(rng));

                // Assert
                checkNode(line, *fresh, *net, rng.range(0, 2) == 0);
            }
        }
}

void test_accumulator_longJump_matchesOracle()
{
    // Arrange: a deep path, as BoardPath::materialize builds it
    const int n     = 15;
    auto      ev    = makeEvaluator(vqNet(), n);
    auto      fresh = makeEvaluator(vqNet(), n);
    Line      line(n, *ev);
    Rng       rng {77};
    for (int i = 0; i < 30; ++i)
        line.play(line.randomEmpty(rng));
    checkNode(line, *fresh, vqNet(), true);

    // Act: undo 14, play 13 different moves
    for (int i = 0; i < 14; ++i)
        line.undo();
    for (int i = 0; i < 13; ++i)
        line.play(line.randomEmpty(rng));

    // Assert
    checkNode(line, *fresh, vqNet(), false);
}

void test_clear_afterMoves_restoresExactEmptyState()
{
    // Arrange
    const int n     = 15;
    auto      ev    = makeEvaluator(wrapNet(), n);
    auto      fresh = makeEvaluator(wrapNet(), n);
    Line      line(n, *ev);
    Rng       rng {11};
    for (int i = 0; i < 20; ++i) {
        line.play(line.randomEmpty(rng));
        checkNode(line, *fresh, wrapNet(), i % 3 == 0);
    }
    auto pristine = makeEvaluator(wrapNet(), n);
    pristine->initEmptyBoard();

    // Act
    ev->initEmptyBoard();

    // Assert
    const auto empty = oracle(wrapNet(), n, std::vector<int>(n * n, -1));
    for (Color side : {BLACK, WHITE}) {
        AccumulatorDump d = dump(*ev, side), p = dump(*pristine, side);
        assert(d.version == 0);
        assertMapsEqual(d, empty);
        assertValueSumEquals(d, empty);
        assertSameMaps(d, p);
    }
}

/// From a node with `side` to move, play two moves so that `side` is to move again.
struct PairFixture
{
    std::unique_ptr<Evaluator> ev, fresh;
    Line                       line;
    Rng                        rng;
    Color                      side;
    AccumulatorDump            parent;  // state before the two moves

    PairFixture(int stones, uint64_t seed)
        : ev(makeEvaluator(vqNet(), 15))
        , fresh(makeEvaluator(vqNet(), 15))
        , line(15, *ev)
        , rng {seed}
    {
        for (int i = 0; i < stones; ++i)
            line.play(line.randomEmpty(rng));
        checkNode(line, *fresh, vqNet(), true);
        side   = line.board.sideToMove();
        parent = dump(*ev, side);
        line.play(line.randomEmpty(rng));
        line.play(line.randomEmpty(rng));
    }
};

void test_evaluateValue_twoPendingMoves_materializesBothVersions()
{
    for (int stones : {6, 7}) {  // BLACK and WHITE perspective
        // Arrange
        PairFixture f(stones, 21 + stones);

        // Act
        f.ev->evaluateValue(f.line.board);

        // Assert
        AccumulatorDump d = dump(*f.ev, f.side);
        assert(d.version == f.parent.version + 2);
        const auto &board    = f.line.board;
        const auto  expected = oracle(vqNet(), 15, stonesOf(board, f.side));
        assertMapsEqual(d, expected);
        assertValueSumEquals(d, expected);
    }
}

void test_evaluateValue_twoUndos_restoresParentExactly()
{
    // Arrange
    PairFixture f(8, 31);
    f.ev->evaluateValue(f.line.board);

    // Act: unwind both moves in a single flush
    f.line.undo();
    f.line.undo();
    f.ev->evaluateValue(f.line.board);

    // Assert
    AccumulatorDump d = dump(*f.ev, f.side);
    assertSameMaps(d, f.parent);
    assert(d.global == f.parent.global);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            assert(d.group[i][j] == f.parent.group[i][j]);
}

void test_evaluateValue_siblingsAfterUndo_matchOracle()
{
    for (int stones : {6, 7}) {
        // Arrange
        PairFixture f(stones, 41 + stones);
        f.ev->evaluateValue(f.line.board);

        for (int sibling = 0; sibling < 10; ++sibling) {
            // Act: [undo, +sibling]
            f.line.undo();
            f.line.play(f.line.randomEmpty(f.rng));

            // Assert each sibling against its own board
            checkNode(f.line, *f.fresh, vqNet(), false);
        }
    }
}

void test_evaluatePolicy_afterValue_preservesVersionAndMatchesFresh()
{
    // Arrange
    PairFixture f(9, 51);
    f.ev->evaluateValue(f.line.board);
    const auto before = dump(*f.ev, f.side);

    // Act
    checkNode(f.line, *f.fresh, vqNet(), true);

    // Assert
    assertSameMaps(before, dump(*f.ev, f.side));
}

void test_evaluateValue_descendAndUnwind_restoresEarlierVersion()
{
    // Arrange
    PairFixture f(10, 61);
    f.ev->evaluateValue(f.line.board);

    // Act: two more plies, then unwind four moves
    f.line.play(f.line.randomEmpty(f.rng));
    f.line.play(f.line.randomEmpty(f.rng));
    checkNode(f.line, *f.fresh, vqNet(), false);
    for (int i = 0; i < 4; ++i)
        f.line.undo();

    // Assert
    checkNode(f.line, *f.fresh, vqNet(), true);
    AccumulatorDump d = dump(*f.ev, f.side);
    assertSameMaps(d, f.parent);
}

void test_evaluateValue_undoThenReplaySameMove_preservesVersion()
{
    // Arrange
    PairFixture f(8, 71);
    const auto  v0   = f.ev->evaluateValue(f.line.board);
    const auto  d0   = dump(*f.ev, f.side);
    const Pos   last = f.line.board.getLastMove();

    // Act: the undo and the replay cancel in the queue
    f.line.undo();
    f.line.play(last);
    const auto v1 = f.ev->evaluateValue(f.line.board);

    // Assert
    AccumulatorDump d = dump(*f.ev, f.side);
    assertSameMaps(d, d0);
    assert(d.global == d0.global);
    assert(bitsOf(v0.win()) == bitsOf(v1.win()) && bitsOf(v0.loss()) == bitsOf(v1.loss()));
    checkNode(f.line, *f.fresh, vqNet(), true);
}

/// Build a canonical board (black first, no pass) from a move list.
void playAll(Board &b, const std::vector<Pos> &moves)
{
    b.newGame(FREESTYLE);
    for (Pos p : moves)
        b.move(FREESTYLE, p);
}

void test_tryContinueRoot_pendingLeafUndos_acceptsExtensionAndMatchesFresh()
{
    // Arrange: previous search at root R evaluated leaves below it and unwound
    const int n     = 15;
    auto      ev    = makeEvaluator(vqNet(), n);
    auto      fresh = makeEvaluator(vqNet(), n);
    Line      line(n, *ev);
    Rng       rng {81};
    for (int i = 0; i < 10; ++i)
        line.play(line.randomEmpty(rng));
    ev->syncWithBoard(line.board);
    ev->evaluateValue(line.board);
    std::vector<Pos> history;
    for (int i = 0; i < line.board.ply(); ++i)
        history.push_back(line.board.getHistoryMove(i));
    line.play(line.randomEmpty(rng));
    line.play(line.randomEmpty(rng));
    ev->evaluateValue(line.board);
    line.undo();
    line.undo();

    for (int extra : {1, 2}) {
        Board previous(n, CandidateRange::FULL_BOARD), next(n, CandidateRange::FULL_BOARD);
        playAll(previous, history);
        std::vector<Pos> nextMoves = history;
        Rng              pick {uint64_t(90 + extra)};
        for (int i = 0; i < extra; ++i) {
            Board tmp(n, CandidateRange::FULL_BOARD);
            playAll(tmp, nextMoves);
            Pos p;
            do {
                p = Pos(pick.range(0, n - 1), pick.range(0, n - 1));
            } while (!tmp.isEmpty(p));
            nextMoves.push_back(p);
        }
        playAll(next, nextMoves);

        // Act
        const bool accepted = ev->tryContinueRoot(previous, next);

        // Assert
        assert(accepted);
        const Color side = next.sideToMove();
        const auto  v    = ev->evaluateValue(next);
        fresh->syncWithBoard(next);
        const auto vf = fresh->evaluateValue(next);
        assert(bitsOf(v.win()) == bitsOf(vf.win()) && bitsOf(v.draw()) == bitsOf(vf.draw()));
        AccumulatorDump d = dump(*ev, side);
        assertValueSumEquals(d, oracle(vqNet(), n, stonesOf(next, side)));

        // Back to the previous root for the next round: resync.
        ev->syncWithBoard(previous);
        ev->evaluateValue(previous);
    }
}

void test_tryContinueRoot_divergentPassOrLeafState_rejected()
{
    const int n  = 15;
    auto      ev = makeEvaluator(vqNet(), n);
    Rng       rng {91};
    Line      line(n, *ev);
    for (int i = 0; i < 8; ++i)
        line.play(line.randomEmpty(rng));
    std::vector<Pos> history;
    for (int i = 0; i < line.board.ply(); ++i)
        history.push_back(line.board.getHistoryMove(i));
    ev->syncWithBoard(line.board);
    ev->evaluateValue(line.board);
    Board previous(n, CandidateRange::FULL_BOARD);
    playAll(previous, history);

    // Divergent: an earlier move differs
    {
        std::vector<Pos> moves = history;
        Pos              p;
        do {
            p = Pos(rng.range(0, n - 1), rng.range(0, n - 1));
        } while (!previous.isEmpty(p));
        moves[3] = p;
        moves.push_back(history[3]);
        Board next(n, CandidateRange::FULL_BOARD);
        playAll(next, moves);
        assert(!ev->tryContinueRoot(previous, next));
    }
    // Pass in the next root
    {
        Board next(n, CandidateRange::FULL_BOARD);
        playAll(next, history);
        next.move(FREESTYLE, Pos::PASS);
        assert(!ev->tryContinueRoot(previous, next));
    }
    // Accumulator left at a leaf two plies below the root (not unwound)
    {
        line.play(line.randomEmpty(rng));
        line.play(line.randomEmpty(rng));
        ev->evaluateValue(line.board);
        Board            next(n, CandidateRange::FULL_BOARD);
        std::vector<Pos> moves = history;
        Pos              p;
        do {
            p = Pos(rng.range(0, n - 1), rng.range(0, n - 1));
        } while (!line.board.isEmpty(p) || !previous.isEmpty(p));
        moves.push_back(p);
        playAll(next, moves);
        assert(!ev->tryContinueRoot(previous, next));
    }
}

void test_accumulator_fullBoardThenRewind_matchesOracle()
{
    for (int n : {5, 15, MAX_BOARD_SIZE}) {
        // Arrange
        auto ev    = makeEvaluator(wrapNet(), n);
        auto fresh = makeEvaluator(wrapNet(), n);
        Line line(n, *ev);

        // Act and check both ends of the version stack.
        // Keep BLACK to move on both the full and empty boards.
        if (n % 2)
            line.play(Pos::PASS);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                line.play(Pos(x, y));
        checkNode(line, *fresh, wrapNet(), true);
        while (line.board.ply())
            line.undo();
        checkNode(line, *fresh, wrapNet(), true);
    }
}

void test_accumulator_sharedVqRows_shapesAndSumsMatchOracle()
{
    // Arrange: many distinct line codes select the same feature vector.
    auto net   = makeNet(false, 109, 32768, 2);
    auto ev    = makeEvaluator(*net, 15);
    auto fresh = makeEvaluator(*net, 15);
    Line line(15, *ev);

    // Act
    for (Pos p : {Pos(0, 0), Pos(7, 7), Pos(3, 3), Pos(7, 3), Pos(14, 14), Pos(2, 2)})
        line.play(p);

    // Assert
    checkNode(line, *fresh, *net, true);
}

void test_evaluateValue_passAndUndoPass_keepBothPerspectivesConsistent()
{
    // Arrange
    auto ev    = makeEvaluator(vqNet(), 15);
    auto fresh = makeEvaluator(vqNet(), 15);
    Line line(15, *ev);
    line.play(Pos(7, 7));
    line.play(Pos::PASS);
    line.play(Pos(7, 8));
    checkNode(line, *fresh, vqNet(), true);

    // Act
    line.undo();
    line.undo();

    // Assert
    checkNode(line, *fresh, vqNet(), true);
}

void test_accumulator_extremeDirectChannels_matchWideOracle()
{
    // Arrange
    const int n     = MAX_BOARD_SIZE;
    auto      ev    = makeEvaluator(extremeNet(), n);
    auto      fresh = makeEvaluator(extremeNet(), n);
    Line      line(n, *ev);

    // Act
    line.play(Pos(n / 2, n / 2));

    // Assert
    checkNode(line, *fresh, extremeNet(), true);
}

void test_accumulator_denseMapping_matchesOracle()
{
    // Arrange
    const auto *net   = &denseNet();
    const int   n     = 15;
    auto        ev    = makeEvaluator(*net, n);
    auto        fresh = makeEvaluator(*net, n);
    Line        line(n, *ev);
    Rng         rng {101};

    for (int step = 0; step < 40; ++step) {
        // Act
        int undos = std::min(line.board.ply(), rng.range(0, 3));
        for (int i = 0; i < undos; ++i)
            line.undo();
        int moves = std::min(rng.range(1, 3), 20 - line.board.ply());
        for (int i = 0; i < moves; ++i)
            line.play(line.randomEmpty(rng));

        // Assert
        checkNode(line, *fresh, *net, step % 4 == 0);
    }
}

// PERF-11. A pass flushes the opposite perspective without changing any stones.
void checkBoth(Line &line, const SyntheticNet &net, bool policy = false)
{
    for (int i = 0; i < 2; ++i) {
        auto fresh = makeEvaluator(net, line.board.size());
        checkNode(line, *fresh, net, policy);
        if (!i)
            line.play(Pos::PASS);
    }
    line.undo();
}

void move_emptyAndSingletonGroups_matchOracle()
{
    // At (0,0) the 19x19 plan has lengths 34,4,0,4,1,0,0,0,0.
    auto ev = makeEvaluator(vqNet(), 19);
    Line line(19, *ev);
    line.play(Pos(0, 0));
    checkBoth(line, vqNet());
}

void move_oddGroupTail_preservesNextGroup()
{
    // The 25-cell first group is followed immediately by a 7-cell group.
    auto ev = makeEvaluator(denseNet(), 15);
    Line line(15, *ev);
    line.play(Pos(0, 0));
    checkBoth(line, denseNet());
}

void move_pairedOutputs_wrapBeforeRelu()
{
    auto ev = makeEvaluator(extremeNet(), 22);
    Line line(22, *ev);
    line.play(Pos(11, 11));
    checkBoth(line, extremeNet());
    const auto d = dump(*ev, WHITE);
    for (int x : {8, 9})
        assert(d.mapConv[12 * 24 + x + 1][0] == 32500 + 1021 - 65536);
}

void move_pairSumExceedsInt16_matchesWideSum()
{
    auto       ev = makeEvaluator(extremeNet(), 22);
    Line       line(22, *ev);
    const auto parent = dump(*ev, BLACK);
    line.play(Pos(11, 11));
    checkBoth(line, extremeNet());

    // A full horizontal run in the central group contains consecutive pairs
    // regardless of parity. Check the actual pair from the ordered plan.
    const auto       child = dump(*ev, BLACK);
    const auto       plans = mix9svq::listTouchedOuterCells(22);
    std::vector<int> middle;
    for (int o : plans[11 * 22 + 11])
        if (o / 24 >= 8 && o / 24 <= 15 && o % 24 >= 8 && o % 24 <= 15)
            middle.push_back(o);
    auto diff = [&](int o) {
        return std::max<int>(child.mapConv[o][0], 0) - std::max<int>(parent.mapConv[o][0], 0);
    };
    int minimum = 0;
    for (size_t i = 1; i < middle.size(); i += 2)
        minimum = std::min(minimum, diff(middle[i - 1]) + diff(middle[i]));
    assert(minimum == -65000);
}

void move_siblingAfterUndo_restoresParentRows()
{
    auto ev = makeEvaluator(wrapNet(), 15);
    Line line(15, *ev);
    line.play(Pos(7, 7));
    line.play(Pos(0, 7));
    ev->evaluateValue(line.board);
    line.undo();
    line.play(Pos(14, 14));
    checkBoth(line, wrapNet());
}

void move_multiPlyFlush_preservesIntermediateVersions()
{
    auto ev = makeEvaluator(denseNet(), 15);
    Line line(15, *ev);
    for (Pos p : {Pos(0, 0), Pos(7, 7), Pos(14, 0), Pos(14, 14), Pos(7, 0)})
        line.play(p);
    ev->evaluateValue(line.board);
    line.undo();
    line.undo();
    checkBoth(line, denseNet());
}

void evaluateValue_siblingAfterUndo_matchesUncachedHead()
{
    for (const auto *net : {&vqNet(), &denseNet()}) {
        auto ev = makeEvaluator(*net, 15);
        Line line(15, *ev);
        line.play(Pos(7, 7));
        line.play(Pos(0, 0));
        checkBoth(line, *net);
        line.undo();
        line.play(Pos(14, 0));

        for (Color side : {BLACK, WHITE}) {
            if (side == WHITE)
                line.play(Pos::PASS);
            // A newly constructed evaluator has never populated a group.
            auto fresh = makeEvaluator(*net, 15);
            checkNode(line, *fresh, *net, false);
            assert(dump(*ev, side).groupOutput == dump(*fresh, side).groupOutput);
        }
    }
}

void evaluatePolicy_afterPairedUpdates_matchesFreshReplay()
{
    for (const auto *net : {&wrapNet(), &denseNet()}) {
        auto ev = makeEvaluator(*net, 15);
        Line line(15, *ev);
        for (Pos p : {Pos(0, 7), Pos(7, 7), Pos(14, 14)})
            line.play(p);
        checkBoth(line, *net, true);
    }
}

}  // namespace

void runMix9svqAccTests()
{
    RUN_TEST(move_emptyAndSingletonGroups_matchOracle);
    RUN_TEST(move_oddGroupTail_preservesNextGroup);
    RUN_TEST(move_pairedOutputs_wrapBeforeRelu);
    RUN_TEST(move_pairSumExceedsInt16_matchesWideSum);
    RUN_TEST(move_siblingAfterUndo_restoresParentRows);
    RUN_TEST(move_multiPlyFlush_preservesIntermediateVersions);
    RUN_TEST(evaluateValue_siblingAfterUndo_matchesUncachedHead);
    RUN_TEST(evaluatePolicy_afterPairedUpdates_matchesFreshReplay);
    RUN_TEST(test_listTouchedOuterCells_centerStone_touches145Cells);
    RUN_TEST(test_listTouchedOuterCells_allCellsAndSizes_equalClippedApronUnion);
    RUN_TEST(test_accumulator_randomMoveUndoTree_stateAndOutputsMatchOracle);
    RUN_TEST(test_accumulator_longJump_matchesOracle);
    RUN_TEST(test_clear_afterMoves_restoresExactEmptyState);
    RUN_TEST(test_evaluateValue_twoPendingMoves_materializesBothVersions);
    RUN_TEST(test_evaluateValue_twoUndos_restoresParentExactly);
    RUN_TEST(test_evaluateValue_siblingsAfterUndo_matchOracle);
    RUN_TEST(test_evaluatePolicy_afterValue_preservesVersionAndMatchesFresh);
    RUN_TEST(test_evaluateValue_descendAndUnwind_restoresEarlierVersion);
    RUN_TEST(test_evaluateValue_undoThenReplaySameMove_preservesVersion);
    RUN_TEST(test_tryContinueRoot_pendingLeafUndos_acceptsExtensionAndMatchesFresh);
    RUN_TEST(test_tryContinueRoot_divergentPassOrLeafState_rejected);
    RUN_TEST(test_accumulator_fullBoardThenRewind_matchesOracle);
    RUN_TEST(test_accumulator_sharedVqRows_shapesAndSumsMatchOracle);
    RUN_TEST(test_evaluateValue_passAndUndoPass_keepBothPerspectivesConsistent);
    RUN_TEST(test_accumulator_extremeDirectChannels_matchWideOracle);
    RUN_TEST(test_accumulator_denseMapping_matchesOracle);
}

std::unique_ptr<Evaluation::Evaluator> makeCacheEvaluator(int n, Rule rule)
{
    const auto &path = vqNet().path;
    return std::make_unique<Evaluation::mix9svq::Evaluator>(n, rule, 0, path, path);
}
