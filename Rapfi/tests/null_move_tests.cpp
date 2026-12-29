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

#include "../game/board.h"
#include "../search/ab/searchstack.h"
#include "../search/searchengine.h"
#include "../search/searchthread.h"
#include "testutil.h"

#include <cassert>

using namespace Search;
using Search::AB::SearchStack;

namespace {

struct Observation
{
    bool seedFour;
    int  attempts = 0;
    int  reused   = 0;
    int  passes[5] {};
    int  stale[5] {};
};

thread_local Observation *observer = nullptr;

Observation runSearch(bool seedFour, VCNLevel level = VCNLevel::None)
{
    Board board(15, CandidateRange::SQUARE3_LINE4);
    board.newGame(FREESTYLE);
    for (Pos move : {Pos(7, 7), Pos(6, 6), Pos(5, 5), Pos(6, 7), Pos(6, 8)})
        board.move(FREESTYLE, move);

    SearchOptions options;
    options.disableOpeningQuery = true;
    options.infoMode            = SearchOptions::INFO_NONE;
    options.maxDepth            = 15;
    options.vcnMode             = {board.sideToMove(), level};

    Observation       result {seedFour};
    ScopedCoutCapture capture;
    SearchEngine      engine;
    engine.setNumThreads(1);
    engine.clear(true);
    engine.main()->runTask([&](SearchThread &) { observer = &result; });
    engine.startThinking(board, options);
    engine.waitForIdle();
    engine.main()->runTask([](SearchThread &) { observer = nullptr; });
    engine.waitForIdle();
    return result;
}

void search_nullMoveAfterFourSibling_clearsBothPatterns()
{
    const auto result = runSearch(true);

    assert(result.reused > 0);
    assert(result.passes[1] == result.attempts);
    assert(result.stale[1] == 0);
}

void search_nullMoveAfterQuietSibling_keepsNone()
{
    const auto result = runSearch(false);

    assert(result.reused > 0);
    assert(result.passes[1] == result.attempts);
    assert(result.stale[1] == 0);
}

void search_nullMove_twoPlyLookbackSeesNoFour()
{
    const auto result = runSearch(true);

    assert(result.passes[2] > 0);
    assert(result.stale[2] == 0);
}

void search_nullMove_fourPlyLookbackSeesNoThreat()
{
    const auto result = runSearch(true);

    assert(result.passes[4] > 0);
    assert(result.stale[4] == 0);
}

void search_vcnEnabled_skipsNullMove()
{
    const auto result = runSearch(true, VCNLevel::VC2);

    assert(result.passes[1] > 0);  // The defender still passes through the move picker.
    assert(result.attempts == 0);
    assert(result.stale[1] == 0);
}

}  // namespace

namespace Search::AB {

void seedNullMove(SearchStack *ss)
{
    if (!observer)
        return;

    ++observer->attempts;
    if (ss->currentMove > Pos::NONE) {
        ++observer->reused;
        ss->moveP4[BLACK] = observer->seedFour ? E_BLOCK4 : NONE;
        ss->moveP4[WHITE] = observer->seedFour ? D_BLOCK4_PLUS : NONE;
    }
}

void observeNullHistory(const SearchStack *ss)
{
    if (!observer)
        return;

    for (int distance : {1, 2, 4}) {
        const auto &frame = ss[-distance];
        if (frame.currentMove == Pos::PASS) {
            ++observer->passes[distance];
            if (frame.moveP4[BLACK] != NONE || frame.moveP4[WHITE] != NONE)
                ++observer->stale[distance];
        }
    }
}

}  // namespace Search::AB

void runNullMoveTests()
{
    RUN_TEST(search_nullMoveAfterFourSibling_clearsBothPatterns);
    RUN_TEST(search_nullMoveAfterQuietSibling_keepsNone);
    RUN_TEST(search_nullMove_twoPlyLookbackSeesNoFour);
    RUN_TEST(search_nullMove_fourPlyLookbackSeesNoThreat);
    RUN_TEST(search_vcnEnabled_skipsNullMove);
}
