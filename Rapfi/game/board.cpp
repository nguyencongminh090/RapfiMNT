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

#include "board.h"

#include "../config.h"
#include "../core/iohelper.h"
#include "../core/math.h"
#include "../core/pos.h"
#include "../eval/evaluator.h"
#include "../eval/scoretables.h"
#include "../search/searchthread.h"
#include "scopedmove.h"

#ifdef USE_AVX512
    #include "linebatch.h"
#endif

#include <algorithm>
#include <cstddef>
#include <cstring>  // for std::memset
#include <iomanip>
#include <simde/x86/avx2.h>
#include <sstream>

namespace {

// Compare the packed pair against all bins at once. The low half classifies black's low
// nibble, and the high half classifies white's high nibble. A match contributes -1.
simde__m256i patternMatches(uint8_t pair)
{
    const auto masks = simde_mm256_set_m128i(simde_mm_set1_epi8(-16), simde_mm_set1_epi8(15));
    alignas(32) static constexpr uint8_t bins[32] = {
        0, 1,  2,  3,  4,  5,  6,  7,   8,   9,   10,  11,  12,  13,  14,  15,
        0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240,
    };
    return simde_mm256_cmpeq_epi8(
        simde_mm256_and_si256(simde_mm256_set1_epi8(int8_t(pair)), masks),
        simde_mm256_load_si256(reinterpret_cast<const simde__m256i *>(bins)));
}

void publishPatternCounts(uint16_t (&counts)[PATTERN4_NB],
                          const uint16_t (&parent)[PATTERN4_NB],
                          simde__m128i delta)
{
    // Widen the two ends of the array separately.
    // The overlapping lanes read the immutable parent and therefore produce identical totals.
    static_assert(8 <= PATTERN4_NB && PATTERN4_NB <= 16);
    constexpr int tail  = PATTERN4_NB - 8;
    const auto    first = simde_mm_cvtepi8_epi16(delta);
    const auto    last  = simde_mm_cvtepi8_epi16(simde_mm_srli_si128(delta, tail));
    const auto    add   = [](uint16_t *out, const uint16_t *in, simde__m128i d) {
        const auto previous = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i *>(in));
        simde_mm_storeu_si128(reinterpret_cast<simde__m128i *>(out),
                              simde_mm_add_epi16(previous, d));
    };
    add(counts, parent, first);
    add(counts + tail, parent + tail, last);
}

/// Recompute the Pattern4 histogram by scanning every empty cell and check it against the
/// incrementally-maintained p4Count in the current StateInfo. Also cross-checks the empty-cell
/// bitboard against the move counters. Debug-only consistency assertion.
bool checkP4(const Board *board)
{
    // Every playable cell is either empty or holds a stone (passes occupy none), so the empty
    // bitboard's population must equal the playable cells minus the stones placed.
    if (board->emptyCells().count() != board->cellCount() - board->nonPassMoveCount())
        return false;

    int p4[SIDE_NB][PATTERN4_NB] = {0};
    FOR_EVERY_EMPTY_POS(board, pos)
    {
        p4[BLACK][board->pattern4(pos, BLACK)]++;
        p4[WHITE][board->pattern4(pos, WHITE)]++;
    }
    for (Color c : {BLACK, WHITE})
        for (Pattern4 i = FORBID; i < PATTERN4_NB; i = Pattern4(i + 1)) {
            if (p4[c][i] != board->stateInfo().p4Count[c][i])
                return false;
        }
    return true;
}

}  // namespace

Board::Board(int boardSize) : Board(boardSize, Config::GeneralCfg.defaultCandidateRange) {}

Board::Board(int boardSize, CandidateRange candRange)
    : boardSize(boardSize)
    , boardCellCount(boardSize * boardSize)
    , moveCount(0)
    , passCount {0, 0}
    , currentSide(BLACK)
    , currentZobristKey(0)
    , candidateRange(nullptr)
    , candidateRangeSize(0)
    , evaluator_(nullptr)
    , thisThread_(nullptr)
{
    assert(0 < boardSize && boardSize <= MAX_BOARD_SIZE);
    // One extra slot for the initial (pre-move) ply; *2 leaves room for pass moves on top of the
    // at-most-boardCellCount stone moves.
    stateInfos   = std::make_unique<StateInfo[]>(1 + boardCellCount * 2);
    moveRestores = std::make_unique<MoveRestore[]>(1 + boardCellCount * 2);
    candJournal  = std::make_unique<CandJournalEntry[]>(CAND_JOURNAL_CAPACITY);
    journalTop   = 0;

    // Set candidate range of the board. FULL_BOARD yields a null table (every empty cell is a
    // candidate, seeded once in newGame).
    CandidateRangeInfo info = candidateRangeInfo(candRange);
    candidateRange          = info.offsets;
    candidateRangeSize      = info.offsetCount;
    candAreaExpandDist      = info.expandDist;
    candStencil.build(candidateRange, candidateRangeSize);
}

Board::Board(const Board &other, Search::SearchThread *thread, const Board *previous)
    : boardSize(other.boardSize)
    , boardCellCount(other.boardCellCount)
    , stateInfos(std::make_unique<StateInfo[]>(1 + boardCellCount * 2))
    , moveRestores(std::make_unique<MoveRestore[]>(1 + boardCellCount * 2))
    , candJournal(std::make_unique<CandJournalEntry[]>(CAND_JOURNAL_CAPACITY))
    , evaluator_(thread ? thread->evaluator.get() : nullptr)
    , thisThread_(thread)
{
    copyPositionData(other);
    if (evaluator_
        && !(previous && previous->evaluator() == evaluator_
             && evaluator_->tryContinueRoot(*previous, *this)))
        evaluator_->syncWithBoard(*this);
}

void Board::copyPositionFrom(const Board &other)
{
    if (this == &other)
        return;
    copyPositionData(other);
    if (evaluator_)
        evaluator_->syncWithBoard(*this);
}

void Board::copyPositionData(const Board &other)
{
    assert(boardSize == other.boardSize);

    moveCount          = other.moveCount;
    passCount[BLACK]   = other.passCount[BLACK];
    passCount[WHITE]   = other.passCount[WHITE];
    currentSide        = other.currentSide;
    currentZobristKey  = other.currentZobristKey;
    candidateRange     = other.candidateRange;
    candidateRangeSize = other.candidateRangeSize;
    candAreaExpandDist = other.candAreaExpandDist;
    candStencil        = other.candStencil;
    std::copy_n(&other.pattern2xs[0][0], FULL_BOARD_CELL_COUNT * 4, &pattern2xs[0][0]);
    std::copy_n(other.pattern4x2, FULL_BOARD_CELL_COUNT, pattern4x2);
    std::copy_n(other.bitKey0, arraySize(bitKey0), bitKey0);
    std::copy_n(other.bitKey1, arraySize(bitKey1), bitKey1);
    std::copy_n(other.bitKey2, arraySize(bitKey2), bitKey2);
    std::copy_n(other.bitKey3, arraySize(bitKey3), bitKey3);
    onBoardBB = other.onBoardBB;
    emptyBB   = other.emptyBB;

    // Only copy stateinfo in [0, moveCount]
    std::copy_n(other.stateInfos.get(), 1 + moveCount, stateInfos.get());
    std::copy_n(other.moveRestores.get(), 1 + moveCount, moveRestores.get());

    candidatesBB = other.candidatesBB;
    journalTop   = other.journalTop;
    std::copy_n(other.candJournal.get(), other.journalTop, candJournal.get());
}

template <Rule R>
void Board::newGame()
{
    // Reset to an empty board, then compute every empty cell's patterns from scratch once;
    // all later positions are reached incrementally through move()/undo(). Wall cells' array
    // entries stay zero forever — required for the pre-legality frozen reads.
    std::memset(pattern2xs, 0, sizeof(pattern2xs));
    std::memset(pattern4x2, 0, sizeof(pattern4x2));
    std::fill_n(bitKey0, arraySize(bitKey0), 0);
    std::fill_n(bitKey1, arraySize(bitKey1), 0);
    std::fill_n(bitKey2, arraySize(bitKey2), 0);
    std::fill_n(bitKey3, arraySize(bitKey3), 0);
    onBoardBB.zero();
    emptyBB.zero();
    candidatesBB.zero();
    journalTop = 0;

    // Init board state to empty
    moveCount         = 0;
    passCount[BLACK]  = 0;
    passCount[WHITE]  = 0;
    currentSide       = BLACK;
    currentZobristKey = Hash::zobrist[BLACK][FULL_BOARD_CELL_COUNT - 1];
    for (Pos i = Pos::FULL_BOARD_START; i < Pos::FULL_BOARD_END; i++) {
        if (!i.isInBoard(boardSize, boardSize))
            continue;

        // Seed empty cells with both color bits set (encoding 11); walls keep 00. Placing a stone
        // later toggles one bit, leaving the opposite color's bit set (black 10, white 01).
        setBitKey(i, BLACK);
        setBitKey(i, WHITE);
        onBoardBB.set(i);
        emptyBB.set(i);
    }

    // Initialize the first ply. The memset also anchors its empty candidate journal.
    StateInfo &st = stateInfos[moveCount];
    std::memset(&st, 0, sizeof(StateInfo));

    Value valueBlack = VALUE_ZERO;
    FOR_EVERY_POSITION(this, pos)
    {
        Pattern2x *p2x = pattern2xs[pos];
        for (int dir = 0; dir < 4; dir++) {
            p2x[dir] = PatternConfig::lookupPattern<R>(getKeyAt<R>(pos, dir));
            assert(p2x[dir].patBlack <= F1 && p2x[dir].patWhite <= F1);
        }

        PatternConfig::PCodeP4 cpBlack =
            PatternConfig::pcodeTable<R, BLACK>()[p2x[0].patBlack][p2x[1].patBlack][p2x[2].patBlack]
                                                 [p2x[3].patBlack];
        PatternConfig::PCodeP4 cpWhite =
            PatternConfig::pcodeTable<R, WHITE>()[p2x[0].patWhite][p2x[1].patWhite][p2x[2].patWhite]
                                                 [p2x[3].patWhite];
        Pattern4 p4Black = cpBlack.pattern4();
        Pattern4 p4White = cpWhite.pattern4();
        pattern4x2[pos]  = packP4Pair(p4Black, p4White);
        st.p4Count[BLACK][p4Black]++;
        st.p4Count[WHITE][p4White]++;
        valueBlack += Evaluation::getValueBlack(R, cpBlack.pcode(), cpWhite.pcode());
    }
    st.valueBlack = valueBlack;
    st.candArea   = CandArea();

    // For full board candidate range, we manually set all empty cells to candidates.
    if (candidateRangeSize == 0)
        expandCandArea(centerPos(), size() / 2, 0);

    assert(checkP4(this));

    // Reset evaluator state to empty board
    if (evaluator_)
        evaluator_->initEmptyBoard();
}

template void Board::newGame<FREESTYLE>();
template void Board::newGame<STANDARD>();
template void Board::newGame<RENJU>();

template <Rule R, Board::MoveType MT>
void Board::move(Pos pos)
{
    constexpr bool ComputeClassicalValue = (MT == MoveType::NORMAL || MT == MoveType::NO_EVALUATOR);
    constexpr bool NotifyEvaluator = (MT == MoveType::NORMAL || MT == MoveType::EVALUATOR_ONLY);

    // A pass copies the previous ply unchanged apart from the side to move and pass counter.
    if (UNLIKELY(pos == Pos::PASS)) {
        assert(passMoveCount() < cellCount());

        StateInfo &st   = stateInfos[++moveCount];
        st              = stateInfos[moveCount - 1];
        st.lastMove     = Pos::PASS;
        st.journalStart = journalTop;

        passCount[currentSide]++;
        currentSide = ~currentSide;

        // after move evaluator update
        if constexpr (NotifyEvaluator) {
            if (evaluator_)
                evaluator_->afterPass(*this);
        }
        return;
    }

    assert(pos.valid());
    assert(isEmpty(pos));

    // before move evaluator update
    if constexpr (NotifyEvaluator) {
        if (evaluator_)
            evaluator_->beforeMove(*this, pos);
    }

    MoveRestore &restore = moveRestores[moveCount];
    StateInfo   &st      = stateInfos[++moveCount];
    st                   = stateInfos[moveCount - 1];
    st.lastMove          = pos;
    st.journalStart      = journalTop;
    st.candArea.expand(pos, boardSize, candAreaExpandDist);

    currentZobristKey ^= Hash::zobrist[currentSide][pos];
    flipBitKey(pos, currentSide);
    emptyBB.clear(pos);

    static_assert(8 * PatternConfig::HalfLineLen<R> + 1 <= INT8_MAX);
    auto     histogram                  = simde_mm256_setzero_si256();
    Value    deltaValueBlack            = VALUE_ZERO;
    int      f4CountBeforeMove[SIDE_NB] = {p4Count(BLACK, B_FLEX4), p4Count(WHITE, B_FLEX4)};
    int      restoreIdx                 = 0;

    auto publish = [&](Pos p, uint8_t oldPair, Pattern4 black, Pattern4 white) {
        const uint8_t pair = packP4Pair(black, white);
        histogram          = simde_mm256_add_epi8(
            histogram,
            simde_mm256_sub_epi8(patternMatches(oldPair), patternMatches(pair)));
        pattern4x2[p] = pair;
        st.setLastPattern4(BLACK, black, p);
        st.setLastPattern4(WHITE, white, p);
    };

    // Only the four lines within L steps of pos can change. Align the first
    // window on each line to the cell at offset -L, with two bits per step.
    constexpr int L         = PatternConfig::HalfLineLen<R>;
    int           x         = pos.x() + BOARD_BOUNDARY;
    int           y         = pos.y() + BOARD_BOUNDARY;
    uint64_t      bitKey[4] = {
        rotr(bitKey0[y], 2 * (x - 2 * L)),
        rotr(bitKey1[x], 2 * (y - 2 * L)),
        rotr(bitKey2[x + y], 2 * (x - 2 * L)),
        rotr(bitKey3[FULL_BOARD_SIZE - 1 - x + y], 2 * (x - 2 * L)),
    };

#ifdef USE_AVX512
    // One lane per (distance, direction), in the scalar visitation order.
    // Compress into full-width scratch stores, overlapping only unused lanes.
    constexpr int Blocks = (2 * L + 3) / 4;
    static_assert(L == 4 || L == 5);
    static_assert(8 * L <= MAX_CELL_RESTORES && FULL_BOARD_CELL_COUNT * 4 <= 1u << 16);
    static_assert(BOARD_BOUNDARY >= 3);  // four-byte gather at an empty cell
    static_assert(sizeof(CellRestore) == 4 && offsetof(CellRestore, target) == 0
                  && offsetof(CellRestore, pattern2x) == 2
                  && offsetof(CellRestore, pattern4Pair) == 3);
    alignas(64) uint32_t updates[Blocks * 16], oldIndices[Blocks * 16], newIndices[Blocks * 16];
    int                  numUpdates = 0;

    const auto bits =
        _mm512_broadcast_i64x4(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(bitKey)));
    const auto dirs    = _mm512_broadcast_i32x4(_mm_setr_epi32(0, 1, 2, 3));
    const auto steps   = _mm512_setr_epi32(0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3);
    const auto strides = _mm512_broadcast_i32x4(
        _mm_setr_epi32(DIRECTION[0], DIRECTION[1], DIRECTION[2], DIRECTION[3]));
    const auto shift  = _mm512_slli_epi32(dirs, 3);
    const auto byte   = _mm512_set1_epi32(255);
    const auto center = _mm512_set1_epi32(3 << (2 * L));
    const auto zero   = _mm512_setzero_si512();

    #if defined(__clang__)
        #pragma clang loop unroll(full)
    #elif defined(__GNUC__)
        #pragma GCC unroll 3
    #endif
    for (int block = 0; block < Blocks; ++block) {
        // Freestyle skips offset zero between blocks. The longer rules
        // mask the occupied centre and the four lanes beyond offset +5.
        const int  start   = -L + 4 * block + (L == 4 && block == 1);
        const auto valid   = __mmask16(start + 3 > L ? 0x0fff : 0xffff);
        const auto windows = _mm512_srli_epi64(bits, (start + L) * 2);
        const auto base    = _mm512_permutexvar_epi32(_mm512_slli_epi32(dirs, 1), windows);
        const auto keys    = _mm512_srlv_epi32(base, _mm512_slli_epi32(steps, 1));
        const auto empty =
            _mm512_mask_cmpeq_epi32_mask(valid, _mm512_and_si512(keys, center), center);

        const auto offsets = _mm512_add_epi32(_mm512_set1_epi32(start), steps);
        const auto cells =
            _mm512_add_epi32(_mm512_set1_epi32(pos), _mm512_mullo_epi32(offsets, strides));
        const auto target = _mm512_add_epi32(_mm512_slli_epi32(cells, 2), dirs);
        const auto row    = _mm512_mask_i32gather_epi32(zero, empty, cells, pattern2xs, 4);
        const auto oldP2  = _mm512_srlv_epi32(row, shift);
        const auto oldP4  = _mm512_mask_i32gather_epi32(zero, empty, cells, pattern4x2, 1);

        const auto newP2   = PatternConfig::lookupPatterns<R>(keys);
        const auto diff    = _mm512_and_si512(_mm512_xor_si512(newP2, oldP2), byte);
        const auto changed = _mm512_mask_test_epi32_mask(empty, diff, diff);
        const auto updated = _mm512_xor_si512(row, _mm512_sllv_epi32(diff, shift));

        // An unchanged tactical cell still refreshes lastPattern4 in scan
        // order. Its value and histogram deltas cancel and undo can skip it.
        const auto tactical =
            _mm512_cmpge_epi32_mask(_mm512_and_si512(oldP4, _mm512_set1_epi32(15)),
                                    _mm512_set1_epi32(C_BLOCK4_FLEX3))
            | _mm512_cmpge_epi32_mask(_mm512_and_si512(oldP4, _mm512_set1_epi32(240)),
                                      _mm512_set1_epi32(C_BLOCK4_FLEX3 << 4));
        const auto keep = __mmask16(changed | (empty & tactical));
    #ifndef NDEBUG
        for (int lane = 0; lane < 16; ++lane) {
            const int offset = start + lane / 4;
            if (offset > L)
                break;
            const Pos p = pos + DIRECTION[lane % 4] * offset;
            assert(bool(empty & (1u << lane)) == emptyBB.test(p));
        }
    #endif

        // Low to high on x86: target, directional pattern, old Pattern4 pair.
        const auto common = _mm512_or_si512(target, _mm512_slli_epi32(oldP4, 24));
        const auto journal =
            _mm512_or_si512(common, _mm512_slli_epi32(_mm512_and_si512(oldP2, byte), 16));
        const auto update = _mm512_or_si512(common, _mm512_slli_epi32(newP2, 16));
        _mm512_mask_compressstoreu_epi32(restore.cells + restoreIdx, changed, journal);
        restoreIdx += _mm_popcnt_u32(changed);

        _mm512_storeu_si512(updates + numUpdates, _mm512_maskz_compress_epi32(keep, update));
        if constexpr (ComputeClassicalValue)
            _mm512_storeu_si512(
                oldIndices + numUpdates,
                _mm512_maskz_compress_epi32(keep, PatternConfig::patternCodeIndices(row)));
        _mm512_storeu_si512(
            newIndices + numUpdates,
            _mm512_maskz_compress_epi32(keep, PatternConfig::patternCodeIndices(updated)));
        numUpdates += _mm_popcnt_u32(keep);
    }

    // Keep the dependent PCODE and EVALS lookups scalar. Only selected
    // cells reach this loop, and the two colours share the same packed index.
    const auto lookup = [](const auto &table, uint16_t index) {
        PatternConfig::PCodeP4 entry;
        const auto            *bytes = reinterpret_cast<const unsigned char *>(&table);
        std::memcpy(&entry, bytes + sizeof(entry) * index, sizeof(entry));
        return entry;
    };
    const auto &blackTable = PatternConfig::pcodeTable<R, BLACK>();
    const auto &whiteTable = PatternConfig::pcodeTable<R, WHITE>();
    auto       *lineBytes  = reinterpret_cast<unsigned char *>(&pattern2xs);
    for (int n = 0; n < numUpdates; ++n) {
        const uint16_t target = uint16_t(updates[n]);
        const Pos      posi {int16_t(target >> 2)};
        lineBytes[target] = uint8_t(updates[n] >> 16);
        const auto black  = lookup(blackTable, uint16_t(newIndices[n]));
        const auto white  = lookup(whiteTable, uint16_t(newIndices[n] >> 16));
        if constexpr (ComputeClassicalValue) {
            const auto oldBlack = lookup(blackTable, uint16_t(oldIndices[n]));
            const auto oldWhite = lookup(whiteTable, uint16_t(oldIndices[n] >> 16));
            deltaValueBlack += Evaluation::getValueBlack(R, black.pcode(), white.pcode())
                               - Evaluation::getValueBlack(R, oldBlack.pcode(), oldWhite.pcode());
        }
        // AB training leaves the MCTS-only instantiation cold. Keep the
        // running histogram in a register across these updates too.
    #if __has_cpp_attribute(clang::always_inline)
        [[clang::always_inline]]
    #endif
        publish(posi, uint8_t(updates[n] >> 24), black.pattern4(), white.pattern4());
    }
#else
    for (int i = -L; i <= L; i += 1 + (i == -1)) {
    #if defined(__clang__)
        #pragma clang loop unroll_count(4)
    #elif defined(__GNUC__)
        #pragma GCC unroll 4
    #endif
        for (int dir = 0; dir < 4; dir++) {
            Pos posi = pos + DIRECTION[dir] * i;
            // Current cell's 2-bit occupancy code sits at bit offset 2L of the pre-rotated
            // window; 0b11 = empty. The debug check keeps the register test aligned with
            // the empty-cell bitboard.
            assert((((bitKey[dir] >> (2 * L)) & 0b11) == 0b11) == emptyBB.test(posi));
            if (((bitKey[dir] >> (2 * L)) & 0b11) != 0b11)
                continue;

            Pattern2x      *p2x    = pattern2xs[posi];
            const Pattern2x oldP2x = p2x[dir];
            const Pattern2x newP2x = PatternConfig::lookupPattern<R>(bitKey[dir]);
            const uint8_t   p4Pair = pattern4x2[posi];

            if (newP2x == oldP2x) {
                // An unchanged two-color line pattern leaves pcode, Pattern4 and evaluation
                // unchanged, so it needs no restore entry. Preserve the full path's
                // lastPattern4Move refresh for tactical patterns.
                if (UNLIKELY((p4Pair & 0xF) >= C_BLOCK4_FLEX3 || (p4Pair >> 4) >= C_BLOCK4_FLEX3)) {
                    st.setLastPattern4(BLACK, Pattern4(p4Pair & 0xF), posi);
                    st.setLastPattern4(WHITE, Pattern4(p4Pair >> 4), posi);
                }
                continue;
            }

            // Save the destination with both old pattern bytes for a linear replay in undo.
            static_assert(FULL_BOARD_CELL_COUNT * 4 <= 1u << 16);
            restore.cells[restoreIdx++] = {uint16_t(int(posi) * 4 + dir), oldP2x, p4Pair};

            Pattern4 p4Black, p4White;
    #ifdef USE_BMI2
            // Load the 4-byte pattern2xs row BEFORE writing p2x[dir] to avoid a store-to-load
            // forwarding stall. PCODE and PCODERenjuBlack are order-independent across the four
            // directions, so two PEXTs extract both colors' 16-bit flat indices directly.
            uint32_t oldRow;
            std::memcpy(&oldRow, p2x, sizeof(oldRow));
            p2x[dir] = newP2x;

            const auto *flatBlack = reinterpret_cast<const PatternConfig::PCodeP4 *>(
                PatternConfig::pcodeTable<R, BLACK>());
            const auto *flatWhite = reinterpret_cast<const PatternConfig::PCodeP4 *>(
                PatternConfig::pcodeTable<R, WHITE>());

            if constexpr (ComputeClassicalValue) {
                const uint32_t oldBlackIdx = _pext_u32(oldRow, 0x0F0F0F0Fu);
                const uint32_t oldWhiteIdx = _pext_u32(oldRow, 0xF0F0F0F0u);
                const uint32_t newBlackIdx =
                    oldBlackIdx ^ (uint32_t(oldP2x.patBlack ^ newP2x.patBlack) << (4 * dir));
                const uint32_t newWhiteIdx =
                    oldWhiteIdx ^ (uint32_t(oldP2x.patWhite ^ newP2x.patWhite) << (4 * dir));

                const PatternConfig::PCodeP4 cpBlack = flatBlack[newBlackIdx];
                const PatternConfig::PCodeP4 cpWhite = flatWhite[newWhiteIdx];

                // Cell values are not cached: rebuild the pre-move value from the old
                // pcodes so the incremental sum stays bit-identical.
                deltaValueBlack +=
                    Evaluation::getValueBlack(R, cpBlack.pcode(), cpWhite.pcode())
                    - Evaluation::getValueBlack(R,
                                                flatBlack[oldBlackIdx].pcode(),
                                                flatWhite[oldWhiteIdx].pcode());

                p4Black = cpBlack.pattern4();
                p4White = cpWhite.pattern4();
            }
            else {
                uint8_t newByte;
                std::memcpy(&newByte, &newP2x, sizeof(newByte));
                const uint32_t newRow =
                    (oldRow & ~(0xFFu << (8 * dir))) | (uint32_t(newByte) << (8 * dir));
                p4Black = flatBlack[_pext_u32(newRow, 0x0F0F0F0Fu)].pattern4();
                p4White = flatWhite[_pext_u32(newRow, 0xF0F0F0F0u)].pattern4();
            }
    #else
            p2x[dir] = newP2x;

            // PCODE rows are order-independent, so index them with the changed direction
            // last: the three unchanged directions give one base row per color, and the old
            // and new entries are two loads from that same 16-entry row. The fused entries
            // already carry their Pattern4, so no dependent PATTERN4-by-pcode load is needed
            // (renju black reads the forbid-marking table variant).
            const int d1 = (dir + 1) & 3, d2 = (dir + 2) & 3, d3 = (dir + 3) & 3;
            const PatternConfig::PCodeP4 *rowBlack =
                PatternConfig::pcodeTable<R, BLACK>()[p2x[d1].patBlack][p2x[d2].patBlack]
                                                     [p2x[d3].patBlack];
            const PatternConfig::PCodeP4 *rowWhite =
                PatternConfig::pcodeTable<R, WHITE>()[p2x[d1].patWhite][p2x[d2].patWhite]
                                                     [p2x[d3].patWhite];

            PatternConfig::PCodeP4 cpBlack = rowBlack[newP2x.patBlack];
            PatternConfig::PCodeP4 cpWhite = rowWhite[newP2x.patWhite];

            if constexpr (ComputeClassicalValue) {
                // Cell values are not cached: rebuild the pre-move value from the old
                // pcodes (same-row loads) so the incremental sum stays bit-identical.
                deltaValueBlack += Evaluation::getValueBlack(R, cpBlack.pcode(), cpWhite.pcode())
                                   - Evaluation::getValueBlack(R,
                                                               rowBlack[oldP2x.patBlack].pcode(),
                                                               rowWhite[oldP2x.patWhite].pcode());
            }

            p4Black = cpBlack.pattern4();
            p4White = cpWhite.pattern4();
    #endif
            publish(posi, p4Pair, p4Black, p4White);
        }

        // Step past the occupied centre when moving from -1 to +1.
        const int shamt = 2 + 2 * (i == -1);
        bitKey[0] >>= shamt;
        bitKey[1] >>= shamt;
        bitKey[2] >>= shamt;
        bitKey[3] >>= shamt;
    }
#endif
    restore.count = uint8_t(restoreIdx);

    // The placed cell is no longer empty: drop its own (now stale) value and p4 contributions
    // that were folded in above. Its pattern2x entries are frozen at their valid empty-cell
    // state (the walk skips i == 0), so the stale value is rebuilt from its pcodes.
    if constexpr (ComputeClassicalValue) {
        const auto [pcodeBlack, pcodeWhite] = pcodePair(pos);
        st.valueBlack += deltaValueBlack - Evaluation::getValueBlack(R, pcodeBlack, pcodeWhite);
    }
    const StateInfo &parent = stateInfos[moveCount - 1];
    histogram               = simde_mm256_add_epi8(histogram, patternMatches(pattern4x2[pos]));
    publishPatternCounts(st.p4Count[BLACK],
                         parent.p4Count[BLACK],
                         simde_mm256_castsi256_si128(histogram));
    publishPatternCounts(st.p4Count[WHITE],
                         parent.p4Count[WHITE],
                         simde_mm256_extracti128_si256(histogram, 1));

    if (MT != MoveType::NO_EVAL_MULTI)
        currentSide = ~currentSide;

    assert(checkP4(this));
    assert(restoreIdx <= int(arraySize(restore.cells)));

    // Mark the new stone's candidate neighborhood in the board-level candidate bitboard,
    // journaling the 0->1 transitions so undo() can rewind them.
    Bitboard::forEachStencilWord(candStencil, pos, [this](int w, uint64_t bits) {
        setCandidateBits(w, bits);
    });

    // If this move is what first created a flex four for a side, remember it as that side's
    // flex-four attack move (used by the four-defence move generator).
    for (Color c : {BLACK, WHITE}) {
        if (!f4CountBeforeMove[c] && p4Count(c, B_FLEX4))
            st.lastFlex4AttackMove[c] = pos;
    }

    // after move evaluator update
    if constexpr (NotifyEvaluator) {
        if (evaluator_)
            evaluator_->afterMove(*this, pos);
    }
}

template void Board::move<FREESTYLE, Board::MoveType::NORMAL>(Pos pos);
template void Board::move<FREESTYLE, Board::MoveType::EVALUATOR_ONLY>(Pos pos);
template void Board::move<FREESTYLE, Board::MoveType::NO_EVAL>(Pos pos);
template void Board::move<STANDARD, Board::MoveType::NORMAL>(Pos pos);
template void Board::move<STANDARD, Board::MoveType::EVALUATOR_ONLY>(Pos pos);
template void Board::move<STANDARD, Board::MoveType::NO_EVAL>(Pos pos);
template void Board::move<RENJU, Board::MoveType::NORMAL>(Pos pos);
template void Board::move<RENJU, Board::MoveType::EVALUATOR_ONLY>(Pos pos);
template void Board::move<RENJU, Board::MoveType::NO_EVAL>(Pos pos);

template <Rule R, Board::MoveType MT>
void Board::undo()
{
    constexpr bool NotifyEvaluator = (MT == MoveType::NORMAL || MT == MoveType::EVALUATOR_ONLY);

    assert(moveCount > 0);
    Pos lastPos = getLastMove();

    // Rewind this ply's candidate-bit transitions (XOR clears exactly the bits that went
    // 0->1 at this ply; disjointness makes order irrelevant). Passes need this too:
    // expandCandArea may have appended entries on a pass ply.
    {
        const StateInfo &dying = stateInfos[moveCount];
        for (uint32_t j = journalTop; j-- > dying.journalStart;)
            candidatesBB.words[candJournal[j].wordIdx] ^= candJournal[j].delta;
        journalTop = dying.journalStart;
    }

    // Undoing a pass just restores the side to move and pass counter.
    if (UNLIKELY(lastPos == Pos::PASS)) {
        currentSide = ~currentSide;
        assert(passCount[currentSide] > 0);
        passCount[currentSide]--;
        moveCount--;

        // after undo evaluator update
        if constexpr (NotifyEvaluator) {
            if (evaluator_)
                evaluator_->afterUndoPass(*this);
        }
        return;
    }

    // before undo evaluator update
    if constexpr (NotifyEvaluator) {
        if (evaluator_)
            evaluator_->beforeUndo(*this, lastPos);
    }

    if (MT != MoveType::NO_EVAL_MULTI)
        currentSide = ~currentSide;
    assert(get(lastPos) == currentSide);

    flipBitKey(lastPos, currentSide);
    currentZobristKey ^= Hash::zobrist[currentSide][lastPos];
    emptyBB.set(lastPos);

    moveCount--;
    const MoveRestore &restore = moveRestores[moveCount];
    assert(restore.count <= arraySize(restore.cells));
    // The target is already a byte offset into the whole four-direction array.
    auto     *lineBytes = reinterpret_cast<unsigned char *>(&pattern2xs);
    const int count     = restore.count;
    for (int i = 0; i < count; ++i) {
        const CellRestore &cell = restore.cells[i];
        const Pos          posi {int16_t(cell.target >> 2)};
        assert(emptyBB.test(posi));
        std::memcpy(lineBytes + cell.target, &cell.pattern2x, sizeof(Pattern2x));
        pattern4x2[posi] = cell.pattern4Pair;
    }

    assert(checkP4(this));
    // Journal round-trip invariant: the rewind above restored the dying ply's anchor.
    assert(journalTop == stateInfos[moveCount + 1].journalStart);

    // after undo evaluator update
    if constexpr (NotifyEvaluator) {
        if (evaluator_)
            evaluator_->afterUndo(*this, lastPos);
    }
}

template void Board::undo<FREESTYLE, Board::MoveType::NORMAL>();
template void Board::undo<FREESTYLE, Board::MoveType::EVALUATOR_ONLY>();
template void Board::undo<FREESTYLE, Board::MoveType::NO_EVAL>();
template void Board::undo<STANDARD, Board::MoveType::NORMAL>();
template void Board::undo<STANDARD, Board::MoveType::EVALUATOR_ONLY>();
template void Board::undo<STANDARD, Board::MoveType::NO_EVAL>();
template void Board::undo<RENJU, Board::MoveType::NORMAL>();
template void Board::undo<RENJU, Board::MoveType::EVALUATOR_ONLY>();
template void Board::undo<RENJU, Board::MoveType::NO_EVAL>();

bool Board::checkForbiddenPoint(Pos pos) const
{
    // Renju forbids black from playing an overline, a double-four, or a double-three. The pattern
    // tables flag candidates as FORBID, but some are false positives (e.g. a "double three" where
    // one three can only be completed via another forbidden point is not actually forbidden), so
    // overline and double-four are confirmed directly from the line patterns while double-three is
    // verified by placing the stone and counting threes that lead to a genuine win.
    if (pattern4(pos, BLACK) != FORBID)
        return false;

    int winByFour = 0;
    for (int dir = 0; dir < 4; dir++) {
        Pattern p = pattern(pos, BLACK, dir);
        // If this forbidden point is a Overline, it must be a true forbidden point.
        if (p == OL)
            return true;
        // Otherwise if it has at least two Four(B4/F4), it must be a true forbidden point.
        else if (p == B4 || p == B4S || p == F4) {
            if (++winByFour >= 2)
                return true;
        }
    }

    // Check the remaining false-forbidden cases by placing black at pos and recursing. The guards
    // restore the side to move and undo the stone on every exit path of this function. Reads of
    // the probe cell after the ScopedMove return its frozen placement-time patterns (the freeze
    // invariant), which is exactly the pre-placement state this check needs.
    ScopedSwitchSide                                        asBlack(*this, BLACK);
    ScopedMove<Rule::RENJU, Board::MoveType::NO_EVAL_MULTI> probe(*this, pos);

    constexpr int MaxFindDist = 4;
    int           winByThree  = 0;

    for (int dir = 0; dir < 4; dir++) {
        // Only look line that is possible to become a FLEX4 or FIVE
        Pattern p = pattern(pos, BLACK, dir);

        // double three forbidden type
        if (p != F3 && p != F3S)  // p must be one of F3, F3S
            continue;

        auto completesThree = [&](Direction step) {
            Pos posi = pos;
            for (int i = 0; i < MaxFindDist; i++) {
                posi += step;

                Color piece = get(posi);
                if (piece == EMPTY)
                    return pattern4(posi, BLACK) == B_FLEX4 || pattern(posi, BLACK, dir) == F5
                           || (pattern4(posi, BLACK) == FORBID && pattern(posi, BLACK, dir) == F4
                               && !checkForbiddenPoint(posi));
                if (piece != BLACK)
                    break;
            }
            return false;
        };

        if ((completesThree(-1 * DIRECTION[dir]) || completesThree(DIRECTION[dir]))
            && ++winByThree >= 2)
            break;
    }

    return winByThree >= 2;
}

Score Board::score(Rule rule, Pos pos, Color side) const
{
    const auto [pcodeBlack, pcodeWhite] = pcodePair(pos);
    MoveScorePair scoreBlack            = Evaluation::getMoveScorePair(rule, BLACK, pcodeBlack);
    MoveScorePair scoreWhite            = Evaluation::getMoveScorePair(rule, WHITE, pcodeWhite);
    int           score                 = side == BLACK ? scoreBlack.byOwner + scoreWhite.byOpponent
                                                        : scoreWhite.byOwner + scoreBlack.byOpponent;
    return Evaluation::clampMoveScore(score);
}

Pos Board::getLastActualMoveOfSide(Color side) const
{
    assert(side == BLACK || side == WHITE);

    for (int reverseIdx = 0; reverseIdx < moveCount; reverseIdx++) {
        Pos move = getRecentMove(reverseIdx);
        if (move == Pos::PASS)
            continue;
        if (get(move) == side)
            return move;
    }

    return Pos::NONE;
}

void Board::expandCandArea(Pos pos, int fillDist, int lineDist)
{
    StateInfo &st = stateInfos[moveCount];
    int        x = pos.x(), y = pos.y();

    // Grow the bounding box too: FOR_EVERY_CAND_POS masks iteration by candArea, so candidate
    // bits set outside the box would never be visited.
    st.candArea.expand(pos, boardSize, std::max(fillDist, lineDist));

    auto markCandidate = [&](Pos p) {
        if (p >= 0 && p < FULL_BOARD_CELL_COUNT && isEmpty(p))
            setCandidateBits(p >> 6, uint64_t(1) << (p & 63));
    };

    // The four canonical line directions each have a positive and negative ray.
    for (int i = std::max(3, fillDist + 1); i <= lineDist; i++) {
        for (int dir = 0; dir < 4; dir++) {
            markCandidate(pos + DIRECTION[dir] * i);
            markCandidate(pos - DIRECTION[dir] * i);
        }
    }
    for (int xi = -fillDist; xi <= fillDist; xi++) {
        for (int yi = -fillDist; yi <= fillDist; yi++)
            markCandidate(Pos {x + xi, y + yi});
    }
}

std::string Board::positionString() const
{
    std::stringstream ss;
    for (int i = 0; i < ply(); i++) {
        Pos pos = getHistoryMove(i);
        if (pos == Pos::PASS)
            ss << "--";
        else
            ss << char('a' + pos.x()) << (1 + pos.y());
    }
    return ss.str();
}

std::string Board::trace(Rule rule) const
{
    std::stringstream ss;
    const StateInfo  &st = stateInfo();

    ss << "Hash: " << std::hex << zobristKey() << std::dec << '\n';
    ss << "Ply: " << ply() << "\n";
    ss << "NonPassCount: " << nonPassMoveCount() << "\n";
    ss << "PassCount[Black]: " << passMoveCountOfSide(BLACK)
       << "  PassCount[White]: " << passMoveCountOfSide(WHITE) << "\n";
    ss << "SideToMove: " << sideToMove() << "\n";
    ss << "LastPos: " << getLastMove() << '\n';
    ss << "Eval[Black]: " << st.valueBlack << '\n';
    ss << "LastP4[Black][A]: " << st.lastPattern4(BLACK, A_FIVE)
       << "  LastP4[White][A]: " << st.lastPattern4(WHITE, A_FIVE) << '\n';
    ss << "LastP4[Black][B]: " << st.lastPattern4(BLACK, B_FLEX4)
       << "  LastP4[White][B]: " << st.lastPattern4(WHITE, B_FLEX4) << '\n';
    ss << "LastP4[Black][C]: " << st.lastPattern4(BLACK, C_BLOCK4_FLEX3)
       << "  LastP4[White][C]: " << st.lastPattern4(WHITE, C_BLOCK4_FLEX3) << '\n';
    ss << "LastF4[Black]: " << st.lastFlex4AttackMove[BLACK]
       << "  LastF4[White]: " << st.lastFlex4AttackMove[WHITE] << '\n';

    auto printBoard = [&](auto &&posTextFunc, int textWidth = 1) {
        FOR_EVERY_POSITION(this, pos)
        {
            int x = pos.x(), y = pos.y();
            if (x != 0 || y != 0)
                ss << ' ';
            if (x == 0 && y != 0)
                ss << '\n';
            posTextFunc(pos);
            if (x == size() - 1)
                ss << ' ' << y + 1;
        }
        ss << '\n';
        for (int x = 0; x < size(); x++)
            ss << std::setw(textWidth) << char(x + 65) << " ";
        ss << '\n';
    };

    auto printPiece = [&](Pos pos) {
        switch (get(pos)) {
        case BLACK: ss << 'X'; break;
        case WHITE: ss << 'O'; break;
        case EMPTY: ss << (isCandidate(pos) ? '*' : '.'); break;
        default: ss << ' '; break;
        }
    };

    ss << "----------------Board----------------\n";
    printBoard(printPiece);

    ss << "----------Pattern4----Black----------\n";
    printBoard([&](Pos pos) {
        if (isEmpty(pos))
            ss << pattern4(pos, BLACK);
        else
            ss << '.';
    });

    ss << "----------Pattern4----White----------\n";
    printBoard([&](Pos pos) {
        if (isEmpty(pos))
            ss << pattern4(pos, WHITE);
        else
            ss << '.';
    });

    ss << "----------Score-------Black----------\n";
    printBoard(
        [&](Pos pos) {
            if (isEmpty(pos))
                ss << std::setw(3) << score(rule, pos, BLACK);
            else {
                ss << '[';
                printPiece(pos);
                ss << ']';
            }
        },
        3);

    ss << "----------Score-------White----------\n";
    printBoard(
        [&](Pos pos) {
            if (isEmpty(pos))
                ss << std::setw(3) << score(rule, pos, WHITE);
            else {
                ss << '[';
                printPiece(pos);
                ss << ']';
            }
        },
        3);

    if (evaluator_) {
        Evaluation::PolicyBuffer policyBuf(boardSize);
        policyBuf.setComputeFlagForAllEmptyCell(*this);

        // Calculate policy for the current side
        evaluator_->evaluatePolicy(*this, policyBuf);

        ss << "----------Policy------Self-----------\n";
        printBoard(
            [&](Pos pos) {
                if (isEmpty(pos))
                    ss << std::setw(4) << policyBuf.score(pos);
                else {
                    ss << " [";
                    printPiece(pos);
                    ss << "]";
                }
            },
            4);

        // Calculate for the opponent side
        {
            ScopedSwitchSide oppoSide(*this, ~sideToMove());
            evaluator_->evaluatePolicy(*this, policyBuf);
        }

        ss << "----------Policy------Oppo-----------\n";
        printBoard(
            [&](Pos pos) {
                if (isEmpty(pos))
                    ss << std::setw(4) << policyBuf.score(pos);
                else {
                    ss << " [";
                    printPiece(pos);
                    ss << "]";
                }
            },
            4);
    }

    return ss.str();
}
