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

#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "h4c_map_data.h"

// heroes4.exe's transition calculator (FUN_008C1E90 and its helpers, 0x008C1xxx-0x008C3xxx;
// ADVENTURE_MAP.md 30b-30e, COMBAT.md 8d): the terrain borders a tile draws, worked out from its own
// terrain and its eight neighbours. A map's .h4c stores the result (the boundary records), so the
// adventure map only reads them; the battlefield has no such records and computes them this way, as
// the game does (FUN_00585C80).
namespace TerrainTransitionBuilder
{
    struct Cell
    {
        int32_t type{ 0 }; // terrain code 0..18 (ADVENTURE_MAP.md 43w)
        int32_t variant{ 0 }; // 0 / 1 (tile word bit 5, the .h4c terrain code's bit 8)

        bool operator==( const Cell & other ) const
        {
            return type == other.type && variant == other.variant;
        }

        bool operator!=( const Cell & other ) const
        {
            return !( *this == other );
        }
    };

    // FUN_00705B60: direction 0..7 as a (row, column) step - northeast, east, southeast, south,
    // southwest, west, northwest, north.
    constexpr std::array<std::pair<int32_t, int32_t>, 8> directions{ { { -1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 }, { 1, 0 }, { 1, -1 }, { 0, -1 }, { -1, -1 } } };

    // The boundary records of a tile with terrain `own` whose neighbour in direction i is
    // `neighbours[i]`, in the game's order: the side masks in draw order (FUN_008C1B10), then the
    // directly emitted corners. Each record: code = type | variant << 8, direction = the shape
    // descriptor 0..92, variation = the category 0..19. `random` stands in for the CRT rand() the
    // category chooser FUN_008C1780 rolls (0..32767).
    std::vector<H4Map::Boundary> build( const Cell & own, const std::array<Cell, 8> & neighbours, const std::function<int32_t()> & random );

    // The category window FUN_008C1780 rolls in, as its first value (0, 5 or 15; 5 wide each).
    int32_t categoryBase( const Cell & own, const Cell & neighbour );
}
