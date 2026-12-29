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

#include "../core/types.h"
#include "testutil.h"

#include <cassert>
#include <type_traits>

static_assert(std::is_same_v<std::underlying_type_t<Value>, int>);

namespace {

// Keep the loads observable so Clang's enum sanitizer checks the intermediate score.
void value_fullWindow_represents60002()
{
    volatile Value limit = VALUE_INFINITE;

    volatile Value width = limit - (-limit);

    assert(int(width) == 60002);
}

void value_negativeWindow_representsMinus60002()
{
    volatile Value limit = VALUE_INFINITE;

    volatile Value width = (-limit) - limit;

    assert(int(width) == -60002);
}

}  // namespace

void runValueTests()
{
    RUN_TEST(value_fullWindow_represents60002);
    RUN_TEST(value_negativeWindow_representsMinus60002);
}
