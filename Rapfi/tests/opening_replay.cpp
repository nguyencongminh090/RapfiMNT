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

// Legality oracle for opening_books.py and paired_match.py. One rule and a
// sequence of integer x y pairs per line. Always stop at the first terminal ply.
#include "../game/board.h"

#include <iostream>
#include <sstream>
#include <string>

namespace {
std::string replayOpening(Board &board, std::istream &input, bool game)
{
    std::string name;
    input >> name;
    if (name != "freestyle" && name != "standard" && name != "renju")
        return "unknown rule";
    Rule rule = name == "renju" ? RENJU : name == "standard" ? STANDARD : FREESTYLE;
    board.newGame(rule);
    while (input >> std::ws && !input.eof()) {
        int x, y;
        if (!(input >> x >> y))
            return "invalid coordinate";
        auto at = " at ply " + std::to_string(board.ply() + 1);
        if (x < 0 || y < 0 || x >= board.size() || y >= board.size())
            return "off board" + at;
        Pos pos {x, y};
        if (!board.isEmpty(pos))
            return "occupied" + at;
        if (rule == RENJU && board.sideToMove() == BLACK && board.checkForbiddenPoint(pos))
            return "forbidden" + at;
        if (board.pattern4(pos, board.sideToMove()) == A_FIVE)
            return (game ? "five" : "terminal") + at;
        if (board.movesLeft() == 1)
            return (game ? "draw" : "terminal") + at;
        board.move(rule, pos);
    }
    if (!board.ply())
        return "empty opening";
    if (rule == RENJU && board.sideToMove() == BLACK) {
        for (int y = 0; y < board.size(); y++)
            for (int x = 0; x < board.size(); x++) {
                Pos pos {x, y};
                if (board.isEmpty(pos) && !board.checkForbiddenPoint(pos))
                    return "OK";
            }
        return "no legal black move";
    }
    return "OK";
}
}  // namespace

int checkOpenings(bool game)
{
    Board       board(15);
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream input(line);
        std::cout << "OPENING " << replayOpening(board, input, game) << '\n';
        if (game)
            std::cout.flush();  // The match driver waits for each ruling.
    }
    return std::cin.bad() || !std::cout ? 1 : 0;
}
