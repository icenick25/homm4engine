/***************************************************************************
 *   engine4heroes: https://github.com/ihhub/engine4heroes                 *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// The parchment scroll that unrolls with a list of choices ("layers.scroll_menu.h4d"): the
// adventure panel's system and game menus, and the town screen's town menu.
namespace Game
{
    struct ScrollMenuEntry
    {
        std::string first;
        std::string second; // a second line, or empty
        int32_t y{ -1 }; // top of the row, relative to the scroll; -1 lays the rows out one after another
        int32_t height{ 0 }; // 0: 28 for one line, 44 for two
    };

    // Unrolls the scroll with its top-left corner at (x, y) - the body is `bodyHeight` pixels
    // tall, 0 to fit the entries - waits for a choice and rolls it back up. Returns the chosen
    // row, or -1 when dismissed (Escape, or a click outside every row). `updateBackground`, when
    // given, repaints what lies under the scroll (animated maps) without presenting.
    int32_t showScrollMenu( std::vector<ScrollMenuEntry> entries, int32_t x, int32_t y, int32_t bodyHeight = 0,
                            const std::function<void()> & updateBackground = {} );
}
