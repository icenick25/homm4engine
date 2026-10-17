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
#include <vector>

// G1 (docs/GUARD_PLAN.md, ADVENTURE_MAP.md 64): the guarded zones round hostile armies - heroes4.exe's enemy marker
// (adventure_enemy_marker.cpp, FUN_00498460 / FUN_004979F0). The zones are worked out for one moving army: every army not on its
// team marks the tiles round it (at most the 5x5 square) unless the mover's stealth slips past it, and the guards the mover's team
// sees are marked a second time (the seen set - the threat area the attack cursor shows). Tiles are TileGrid row / col.
namespace Game::GuardZones
{
    // One set's mark on a tile (cell word 0 bits 0x100, 9-13, 14-18, 0x80000; the seen set 0x200000, 22-26, 27-31, word 1 bit 0).
    struct Mark
    {
        bool on{ false };
        bool clean{ false }; // reached without cutting a blocked corner
        int8_t dRow{ 0 }; // the step towards the guard (0, 0 on the guard's own tile)
        int8_t dCol{ 0 };
        uint8_t distance{ 0 }; // 2 a straight step, 3 a diagonal one; 0 the guard's tile
    };

    struct Cell
    {
        Mark plain;
        Mark seen;
    };

    struct Guard
    {
        int32_t row{};
        int32_t col{};
        int32_t scouting{ -1 }; // the army's scouting level (its best member's)
        bool seen{ false }; // the moving army's team sees it
        bool onWater{ false }; // a guard at sea marks only water, one on land only land
    };

    enum class Step
    {
        None, // off the map
        Plain, // the guard can take it: the flood goes on from there
        Other // blocked ground, an army, an object's entrance - marked only as FUN_004979F0 allows, never flooded from
    };

    struct Rules
    {
        // The guard's step from (row, col) by (dRow, dCol) - heroes4.exe FUN_00497810 for the guard's own army.
        std::function<Step( int32_t row, int32_t col, int32_t dRow, int32_t dCol )> step;
        // A diagonal step that cuts the corner of a blocked tile (FUN_004D7950).
        std::function<bool( int32_t row, int32_t col, int32_t dRow, int32_t dCol )> cutsCorner;
        // A straight step onto something it would activate - an army, an object's entrance (FUN_004D7300).
        std::function<bool( int32_t row, int32_t col, int32_t dRow, int32_t dCol )> activates;
        std::function<bool( int32_t row, int32_t col )> water;
    };

    class Zones
    {
    public:
        Zones() = default;
        explicit Zones( const int32_t size )
            : _size( size )
            , _cells( static_cast<size_t>( size ) * static_cast<size_t>( size ) )
        {}

        int32_t size() const
        {
            return _size;
        }
        const Cell * at( const int32_t row, const int32_t col ) const
        {
            if ( row < 0 || col < 0 || row >= _size || col >= _size )
                return nullptr;
            return &_cells[static_cast<size_t>( row ) * static_cast<size_t>( _size ) + static_cast<size_t>( col )];
        }
        Cell * at( const int32_t row, const int32_t col )
        {
            return const_cast<Cell *>( static_cast<const Zones *>( this )->at( row, col ) );
        }
        // Whether stopping on the tile means a fight (0x100) / whether the team sees that threat (0x200000).
        bool guarded( const int32_t row, const int32_t col ) const
        {
            const Cell * cell = at( row, col );
            return cell != nullptr && cell->plain.on && cell->plain.distance > 0;
        }
        bool seen( const int32_t row, const int32_t col ) const
        {
            const Cell * cell = at( row, col );
            return cell != nullptr && cell->seen.on && cell->seen.distance > 0;
        }
        // The guard's tile, following the marks' directions to distance 0 (FUN_004FDF80). False when the tile is not in that set.
        bool guardOf( int32_t row, int32_t col, bool seenSet, int32_t & guardRow, int32_t & guardCol ) const;

    private:
        int32_t _size{ 0 };
        std::vector<Cell> _cells;
    };

    // All guards' zones for a mover with `moverStealth` (FUN_006428A0: its living members' lowest Stealth, -1 none) on a level of
    // `size` tiles. The guards are marked in the given order; a guard with scouting + 1 < moverStealth marks only its own tile.
    Zones build( int32_t size, const std::vector<Guard> & guards, int32_t moverStealth, const Rules & rules );

    // `zones` as build made them, marked again after an army stepped off or onto `tiles` with nothing else changed (the played
    // army's walk). A guard's flood reads and writes only its 5x5 square, so only the guards whose squares overlap those tiles -
    // and, chained, every guard whose square overlaps theirs - can mark differently: their squares are cleared and they are
    // flooded again in order. The result is what build gives.
    void rebuildAround( Zones & zones, const std::vector<Guard> & guards, int32_t moverStealth, const Rules & rules,
                        const std::vector<std::pair<int32_t, int32_t>> & tiles );
}
