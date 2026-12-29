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

#pragma once

#include "../core/random.h"
#include "../game/board.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <vector>

/// Exact answer to "can the side to move force a five within five plies?", for checking
/// quickWinCheck. Stones, fives and fours are counted here, so a wrong pattern in Board cannot
/// hide itself. Only Renju foul legality comes from Board.
///
/// Terminal rules, applied before any reply is considered:
///  - A full board without a five is a draw.
///  - Black without a legal Renju move is a draw, as scripts/match_game.py rules. AB search can
///    score it as a loss.
class Mate5
{
public:
    Mate5(Rule rule, int size, const std::vector<Pos> &history)
        : rule(rule)
        , board(size, CandidateRange::FULL_BOARD)
    {
        grid.fill(WALL);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                grid[cells.emplace_back(x, y)] = EMPTY;
        replies = cells;

        board.newGame(rule);
        for (Pos move : history) {
            if (move != Pos::PASS) {
                assert(grid[move] == EMPTY);
                grid[move] = side;
            }
            board.move<Board::MoveType::NO_EVAL>(rule, move);
            side = ~side;
        }
    }

    bool wins() { return wins(side, 5); }

    /// The same question when the first move is already chosen.
    bool winsAfter(Pos attack)
    {
        const auto threats = fivePoints(~side);
        assert(fivePoints(side).empty());
        return (threats.empty() || threats == std::vector {attack}) && legal(attack, side)
               && winsWith(attack, side, 5);
    }

    /// Legal replies to `attack` that threaten a five. Against a four only its block counts.
    std::vector<Pos> counterFours(Pos attack)
    {
        Stone            stone(*this, attack, side);
        const auto       fives = fivesThrough(attack, side);
        std::vector<Pos> result;
        for (Pos p : fives.empty() ? cells : fives)
            if (legal(p, ~side) && makesFour(p, ~side))
                result.push_back(p);
        return result;
    }

private:
    /// Plays a stone here and, where fouls matter, on the board.
    struct Stone
    {
        Mate5 &m;
        Pos    p;

        Stone(Mate5 &m, Pos p, Color s) : m(m), p(p)
        {
            m.grid[p] = s;
            if (m.rule == RENJU) {
                assert(m.board.sideToMove() == s);
                m.board.move<RENJU, Board::MoveType::NO_EVAL>(p);
            }
        }
        ~Stone()
        {
            m.grid[p] = EMPTY;
            if (m.rule == RENJU)
                m.board.undo<RENJU, Board::MoveType::NO_EVAL>();
        }
    };

    bool legal(Pos p, Color s) const
    {
        return grid[p] == EMPTY && !(rule == RENJU && s == BLACK && board.checkForbiddenPoint(p));
    }

    bool canMove(Color s) const
    {
        return std::any_of(cells.begin(), cells.end(), [&](Pos p) { return legal(p, s); });
    }

    /// Number of stones of `s` in a row next to `p`.
    int run(Pos p, int step, Color s) const
    {
        int n = 0;
        while (grid[p += Direction(step)] == s)
            n++;
        return n;
    }

    bool completesFive(Pos p, int step, Color s) const
    {
        const int  length = 1 + run(p, step, s) + run(p, -step, s);
        const bool exact  = rule == STANDARD || rule == RENJU && s == BLACK;
        return exact ? length == 5 : length >= 5;
    }

    /// Every empty cell where `s` makes five.
    std::vector<Pos> fivePoints(Color s) const
    {
        std::vector<Pos> result;
        for (Pos p : cells)
            if (grid[p] == EMPTY && std::any_of(Steps.begin(), Steps.end(), [&](int step) {
                    return completesFive(p, step, s);
                }))
                result.push_back(p);
        return result;
    }

    /// Empty cells that complete a five together with the stone of `s` at `p`. On each ray only
    /// the first cell without a stone of `s` can.
    std::vector<Pos> fivesThrough(Pos p, Color s) const
    {
        std::vector<Pos> result;
        for (int step : Steps)
            for (int ray : {step, -step}) {
                Pos gap = p + Direction(ray * (1 + run(p, ray, s)));
                if (grid[gap] == EMPTY && completesFive(gap, step, s))
                    result.push_back(gap);
            }
        return result;
    }

    bool makesFour(Pos p, Color s)
    {
        grid[p]         = s;
        const bool four = !fivesThrough(p, s).empty();
        grid[p]         = EMPTY;
        return four;
    }

    /// Whether `s`, to move, wins within `plies` plies (3 or 5).
    bool wins(Color s, int plies)
    {
        if (!fivePoints(s).empty())
            return true;
        const auto threats = fivePoints(~s);
        if (threats.size() > 1)
            return false;
        for (Pos p : threats.empty() ? cells : threats)
            if (grid[p] == EMPTY && (plies == 5 || makesFour(p, s)) && legal(p, s)
                && winsWith(p, s, plies))
                return true;
        return false;
    }

    /// Whether `s` wins by the legal move `p`. No five point is left for the opponent after it,
    /// and `s` had none before.
    bool winsWith(Pos p, Color s, int plies)
    {
        Stone       stone(*this, p, s);
        const Color oppo = ~s;
        if (!canMove(oppo))
            return false;

        const auto fives = fivesThrough(p, s);
        if (fives.size() > 1)
            return true;
        if (fives.size() == 1)
            return !legal(fives[0], oppo) || plies == 5 && !refutes(fives[0], oppo);
        if (plies == 3)
            return false;

        for (size_t i = 0; i < replies.size(); i++)
            if (legal(replies[i], oppo) && refutes(replies[i], oppo)) {
                // Likely to refute the next attack as well.
                std::rotate(replies.begin(), replies.begin() + i, replies.begin() + i + 1);
                return false;
            }
        return true;
    }

    /// Whether the legal reply `p` leaves the attacker without a win in three plies.
    bool refutes(Pos p, Color s)
    {
        Stone stone(*this, p, s);
        return !wins(~s, 3);
    }

    static constexpr std::array Steps {int(RIGHT), int(DOWN), int(DOWN_RIGHT), int(DOWN_LEFT)};

    Rule                                     rule;
    Board                                    board;
    Color                                    side = BLACK;
    std::array<Color, FULL_BOARD_CELL_COUNT> grid;
    std::vector<Pos>                         cells, replies;
};

/// Plays one seeded legal game after `moves` and calls `visit(board, moves)` after each new move. A
/// side always blocks a five, and the game stops before one is made. Other moves fall in a random
/// window, which often touches an edge, and prefer strong patterns of either side by a random
/// amount.
template <typename Visit>
void playSeededGame(Rule rule, int size, uint64_t seed, Visit &&visit, std::vector<Pos> moves = {})
{
    PRNG       prng(seed);
    const auto below = [&](int n) { return int(prng() % n); };
    const int  width = std::min(size, 7 + below(6));
    const int  x0 = below(size - width + 1), y0 = below(size - width + 1);
    const int  tries = 1 + below(12);

    Board board(size, CandidateRange::FULL_BOARD);
    board.newGame(rule);
    for (Pos move : moves)
        board.move<Board::MoveType::NO_EVAL>(rule, move);
    while (board.movesLeft() > 1) {
        const Color side      = board.sideToMove();
        const bool  mustBlock = board.p4Count(~side, A_FIVE) > 0;
        Pos         best      = Pos::NONE;
        int         bestScore = -1;
        if (board.p4Count(side, A_FIVE))
            return;
        if (mustBlock) {
            FOR_EVERY_EMPTY_POS(&board, p)
            if (board.pattern4(p, ~side) == A_FIVE)
                best = p;
        }
        else
            for (int i = 0; i < tries || best == Pos::NONE && i < 200; i++) {
                const Pos p(x0 + below(width), y0 + below(width));
                if (!board.isEmpty(p)
                    || rule == RENJU && side == BLACK && board.checkForbiddenPoint(p))
                    continue;
                const int score = 4 * board.pattern4(p, side) + board.pattern4(p, ~side) + below(9);
                if (score > bestScore)
                    bestScore = score, best = p;
            }
        if (best == Pos::NONE || rule == RENJU && side == BLACK && board.checkForbiddenPoint(best))
            return;
        board.move<Board::MoveType::NO_EVAL>(rule, best);
        moves.push_back(best);
        visit(board, moves);
    }
}
