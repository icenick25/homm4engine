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

#include "game_guard_zones.h"

#include <array>
#include <cstdlib>

namespace
{
    using Game::GuardZones::Mark;

    // FUN_004972E0 / FUN_00497380: whether a tile keeps the mark it has - a clean mark beats an unclean one, else the shorter
    // distance wins and an equal one keeps the first.
    bool keepsMark( const Mark & old, const Mark & next )
    {
        if ( !old.on )
            return false;
        if ( old.clean != next.clean )
            return old.clean;
        return old.distance <= next.distance;
    }

    struct Item
    {
        int32_t row{};
        int32_t col{};
        Mark mark;
        int32_t parentRow{ -1 };
        int32_t parentCol{ -1 };
    };

    // FUN_004979F0: one guard's flood into one set.
    void flood( Game::GuardZones::Zones & zones, const Game::GuardZones::Guard & guard, const bool seenSet, const int32_t moverStealth,
                const Game::GuardZones::Rules & rules )
    {
        using Game::GuardZones::Step;
        const auto markOf = [seenSet]( Game::GuardZones::Cell & cell ) -> Mark & { return seenSet ? cell.seen : cell.plain; };
        Game::GuardZones::Cell * own = zones.at( guard.row, guard.col );
        if ( own == nullptr )
            return;
        // The guard's own tile is written first, without a test; then the stealth test (the scouting level + 1 below the mover's
        // stealth: slipped past).
        const Mark origin{ true, true, 0, 0, 0 };
        markOf( *own ) = origin;
        if ( guard.scouting + 1 < moverStealth )
            return;

        // The flood's own best per cell of the 5x5 square (dx, dy in -2..2).
        std::array<Mark, 25> local{};
        const auto localAt = [&local]( const int32_t offRow, const int32_t offCol ) -> Mark & { return local[static_cast<size_t>( ( offRow + 2 ) * 5 + offCol + 2 )]; };
        localAt( 0, 0 ) = origin;

        // The open list in heroes4.exe is kept sorted by distance and the shortest taken first; equal distances come out in the order
        // they went in.
        std::vector<Item> open{ Item{ guard.row, guard.col, origin } };
        constexpr std::array<std::pair<int32_t, int32_t>, 8> directions{ { { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, -1 }, { 0, 1 }, { 1, -1 }, { 1, 0 }, { 1, 1 } } };
        while ( !open.empty() ) {
            size_t best = 0;
            for ( size_t i = 1; i < open.size(); ++i )
                if ( open[i].mark.distance < open[best].mark.distance )
                    best = i;
            const Item current = open[best];
            open.erase( open.begin() + static_cast<std::ptrdiff_t>( best ) );
            const int32_t reach = std::abs( current.row - guard.row ) + std::abs( current.col - guard.col );
            for ( const auto & [dRow, dCol] : directions ) {
                const Step step = rules.step( current.row, current.col, dRow, dCol );
                if ( step == Step::None )
                    continue;
                const bool diagonal = dRow != 0 && dCol != 0;
                bool clean = true;
                if ( step == Step::Other ) {
                    clean = !( diagonal && rules.cutsCorner( current.row, current.col, dRow, dCol ) );
                    // A blocked straight step counts only onto something it would activate.
                    if ( !diagonal && !rules.activates( current.row, current.col, dRow, dCol ) )
                        continue;
                }
                const int32_t row = current.row + dRow;
                const int32_t col = current.col + dCol;
                const int32_t offRow = row - guard.row;
                const int32_t offCol = col - guard.col;
                // Inside the 5x5 square, and never back inwards.
                if ( std::abs( offRow ) > 2 || std::abs( offCol ) > 2 || std::abs( offRow ) + std::abs( offCol ) < reach )
                    continue;
                Mark next{ true, clean, static_cast<int8_t>( -dRow ), static_cast<int8_t>( -dCol ), static_cast<uint8_t>( current.mark.distance + ( diagonal ? 3 : 2 ) ) };
                int32_t parentRow = current.row;
                int32_t parentCol = current.col;
                // An inner-ring cell reached by a straight step across from another inner-ring cell of the guard is taken as the guard's
                // direct diagonal: distance 3, pointing at the guard.
                if ( clean && std::abs( offRow ) < 2 && std::abs( offCol ) < 2 && !( current.row == guard.row && current.col == guard.col )
                     && current.parentRow == guard.row && current.parentCol == guard.col && !diagonal
                     && ( current.mark.dRow != 0 ) != ( current.mark.dCol != 0 ) && next.dRow * current.mark.dRow + next.dCol * current.mark.dCol == 0 ) {
                    next.dRow = static_cast<int8_t>( -offRow );
                    next.dCol = static_cast<int8_t>( -offCol );
                    next.distance = 3;
                    parentRow = guard.row;
                    parentCol = guard.col;
                }
                Mark & seenBefore = localAt( offRow, offCol );
                const bool better = !seenBefore.on || ( seenBefore.clean != next.clean ? next.clean : next.distance < seenBefore.distance );
                if ( !better )
                    continue;
                // A guard on land marks no water, one at sea no land.
                if ( rules.water( row, col ) != guard.onWater )
                    continue;
                Game::GuardZones::Cell * cell = zones.at( row, col );
                if ( cell == nullptr || keepsMark( markOf( *cell ), next ) )
                    continue;
                seenBefore = next;
                markOf( *cell ) = next;
                if ( step == Step::Plain )
                    open.push_back( Item{ row, col, next, parentRow, parentCol } );
            }
        }
    }
}

namespace Game::GuardZones
{
    bool Zones::guardOf( int32_t row, int32_t col, const bool seenSet, int32_t & guardRow, int32_t & guardCol ) const
    {
        for ( int32_t steps = 0; steps < 8; ++steps ) {
            const Cell * cell = at( row, col );
            if ( cell == nullptr )
                return false;
            const Mark & mark = seenSet ? cell->seen : cell->plain;
            if ( !mark.on )
                return false;
            if ( mark.distance == 0 ) {
                guardRow = row;
                guardCol = col;
                return true;
            }
            row += mark.dRow;
            col += mark.dCol;
        }
        return false;
    }

    Zones build( const int32_t size, const std::vector<Guard> & guards, const int32_t moverStealth, const Rules & rules )
    {
        Zones zones( size );
        for ( const Guard & guard : guards ) {
            flood( zones, guard, false, moverStealth, rules );
            if ( guard.seen )
                flood( zones, guard, true, moverStealth, rules );
        }
        return zones;
    }

    void rebuildAround( Zones & zones, const std::vector<Guard> & guards, const int32_t moverStealth, const Rules & rules,
                        const std::vector<std::pair<int32_t, int32_t>> & tiles )
    {
        // The guards to flood again: those whose square holds one of the tiles, then those whose square overlaps one of theirs.
        std::vector<bool> again( guards.size(), false );
        std::vector<size_t> added;
        for ( size_t i = 0; i < guards.size(); ++i )
            for ( const auto & [row, col] : tiles )
                if ( !again[i] && std::abs( guards[i].row - row ) <= 2 && std::abs( guards[i].col - col ) <= 2 ) {
                    again[i] = true;
                    added.push_back( i );
                }
        for ( size_t next = 0; next < added.size(); ++next ) {
            const Guard & from = guards[added[next]];
            for ( size_t i = 0; i < guards.size(); ++i )
                if ( !again[i] && std::abs( guards[i].row - from.row ) <= 4 && std::abs( guards[i].col - from.col ) <= 4 ) {
                    again[i] = true;
                    added.push_back( i );
                }
        }
        // No other guard marks inside their squares: cleared, they come out as build leaves them.
        for ( const size_t i : added )
            for ( int32_t row = guards[i].row - 2; row <= guards[i].row + 2; ++row )
                for ( int32_t col = guards[i].col - 2; col <= guards[i].col + 2; ++col )
                    if ( Cell * cell = zones.at( row, col ) )
                        *cell = Cell{};
        for ( size_t i = 0; i < guards.size(); ++i ) {
            if ( !again[i] )
                continue;
            flood( zones, guards[i], false, moverStealth, rules );
            if ( guards[i].seen )
                flood( zones, guards[i], true, moverStealth, rules );
        }
    }
}
