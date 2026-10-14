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

#include "terrain_transition_builder.h"

namespace
{
    using TerrainTransitionBuilder::Cell;

    // FUN_008C2300 (DAT_00996884): which terrain draws over which - a neighbour borders this tile
    // when its priority is higher.
    constexpr std::array<int32_t, 19> priorityBase{ 4, 6, 7, 5, 8, 9, 10, 11, 12, 1, 2, 3, 13, 14, 15, 16, 17, 18, 19 };
    // FUN_008C2320 (DAT_009968D0): the second ranking the corner handlers FUN_008C3710 / FUN_008C3920
    // compare with.
    constexpr std::array<int32_t, 19> rankBase{ 1, 3, 4, 2, 5, 6, 7, 8, 9, 17, 18, 19, 10, 11, 12, 13, 14, 15, 16 };
    // FUN_008C1B10: the order the side masks are emitted in - types from DAT_00996828, each with its
    // DAT_009709D8 variants (two for the nine base families).
    constexpr std::array<int32_t, 19> drawOrder{ 9, 10, 11, 0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17, 18 };

    // The shape codes of the 261 entries of DAT_00996924 (x, y, code; ends at x == -1). Each code's
    // four decimal digits are the 2-bit side masks of directions 6, 4, 2, 0 (units first); a digit 4
    // marks a corner piece instead (FUN_008C4C50).
    constexpr std::array<int32_t, 261> shapeCodes{
        33,   201,  30,   3333, 1233, 300,  300,  3000, 33,   1010, 212,  103,  1203, 300,  1030, 3300, 3102, 3023, 2310, 3,    3,    312,  1003, 3000, 2,
        2000, 21,   330,  3003, 3102, 20,   200,  330,  121,  3103, 3123, 2020, 31,   33,   210,  2101, 3003, 2000, 2121, 21,   30,   3000, 1000, 2010, 30,
        330,  2021, 31,   3000, 230,  1002, 3300, 330,  3300, 1,    30,   3000, 30,   310,  302,  103,  300,  1200, 300,  120,  3300, 3,    3003, 2000, 3003,
        33,   3,    12,   2301, 3,    300,  230,  30,   3330, 3000, 33,   300,  233,  3003, 1210, 300,  3020, 23,   3003, 210,  330,  1012, 233,  1,    330,
        21,   200,  30,   10,   3303, 3000, 1002, 310,  201,  33,   3310, 3000, 33,   120,  1202, 3003, 33,   1210, 1230, 2031, 3,    1212, 300,  3120, 3012,
        3033, 1012, 3300, 330,  212,  2001, 3300, 30,   3000, 30,   1033, 3300, 102,  1003, 210,  30,   333,  1000, 3030, 3000, 2,    2100, 3003, 100,  3302,
        1210, 3003, 1002, 3300, 30,   330,  2300, 2030, 3,    1012, 330,  202,  3100, 3,    3300, 30,   3033, 3000, 3002, 3,    2310, 300,  123,  1200, 300,
        3300, 330,  20,   330,  300,  33,   2001, 3,    12,   3,    301,  203,  1003, 3000, 30,   3000, 100,  33,   3003, 33,   210,  3002, 300,  20,   3100,
        2120, 3003, 3000, 1020, 10,   30,   233,  101,  2300, 2121, 20,   330,  121,  1002, 3300, 3100, 2100, 210,  2010, 3,    2331, 331,  2101, 3003, 2,
        2000, 3000, 330,  300,  3003, 2100, 20,   200,  30,   1002, 21,   330,  303,  1203, 300,  1023, 2330, 231,  33,   3010, 3,    3,    312,  301,  1202,
        3310, 3000, 30,   3,    3,    3312, 3330, 400,  4000, 40,   4 };

    struct Descriptors
    {
        std::array<int32_t, 256> bySideMask; // DAT_00AD0A4C: the first entry with that mask, -1 if none
        std::array<int32_t, 4> byCorner; // DAT_00AD0A44: per direction index / 2
    };

    // FUN_008C2360: every new side mask and every corner takes the next descriptor index, in table
    // order - 89 masks and 4 corners, the 93 entries of each transition set.
    const Descriptors & descriptors()
    {
        static const Descriptors table = []() {
            Descriptors d;
            d.bySideMask.fill( -1 );
            d.byCorner.fill( -1 );
            int32_t next = 0;
            for ( const int32_t code : shapeCodes ) {
                int32_t mask = 0;
                int32_t corner = -1;
                int32_t power = 1;
                for ( int32_t digit = 0; digit < 4; ++digit, power *= 10 ) {
                    const int32_t value = ( code / power ) % 10;
                    if ( value == 4 ) {
                        corner = 3 - digit; // 0x103 - digit, offset from 0x100
                        break;
                    }
                    mask = ( mask << 2 ) | value;
                }
                if ( corner >= 0 )
                    d.byCorner[static_cast<size_t>( corner )] = next++;
                else if ( d.bySideMask[static_cast<size_t>( mask )] < 0 )
                    d.bySideMask[static_cast<size_t>( mask )] = next++;
            }
            return d;
        }();
        return table;
    }

    int32_t priority( const Cell & cell )
    {
        return cell.type >= 0 && cell.type < 19 ? priorityBase[static_cast<size_t>( cell.type )] * 3 - cell.variant - 1 : 0;
    }

    int32_t rank( const Cell & cell )
    {
        return cell.type >= 0 && cell.type < 19 ? rankBase[static_cast<size_t>( cell.type )] * 3 - cell.variant - 1 : 0;
    }

    // FUN_008C2D10 (0xB, 0xA, 9, 3, 0): the terrains the category chooser treats as water.
    bool waterLike( const int32_t type )
    {
        return type == 0 || type == 3 || type == 9 || type == 10 || type == 11;
    }
}

namespace TerrainTransitionBuilder
{
    int32_t categoryBase( const Cell & own, const Cell & neighbour )
    {
        // FUN_008C1780.
        if ( own.type == neighbour.type )
            return neighbour.variant <= own.variant ? 0 : 5;
        if ( waterLike( own.type ) )
            return 5;
        if ( waterLike( neighbour.type ) )
            return 0;
        return 15;
    }

    std::vector<H4Map::Boundary> build( const Cell & own, const std::array<Cell, 8> & neighbours, const std::function<int32_t()> & random )
    {
        const Descriptors & table = descriptors();
        const auto record = [&]( const Cell & cell, const int32_t descriptor ) {
            H4Map::Boundary boundary;
            boundary.code = static_cast<uint16_t>( ( cell.type & 0xFF ) | ( ( cell.variant & 1 ) << 8 ) );
            boundary.direction = static_cast<uint8_t>( descriptor );
            boundary.variation = static_cast<uint8_t>( categoryBase( own, cell ) + random() % 5 );
            return boundary;
        };

        // The side masks per (type, variant), this+0x24; the corners the scan emits directly, this+0x50.
        std::array<std::array<uint8_t, 2>, 19> sides{};
        std::vector<H4Map::Boundary> corners;
        const auto side = [&sides]( const Cell & cell, const int32_t bits, const int32_t shift ) {
            if ( cell.type >= 0 && cell.type < 19 )
                sides[static_cast<size_t>( cell.type )][static_cast<size_t>( cell.variant & 1 )] |= static_cast<uint8_t>( bits << shift );
        };

        const int32_t ownPriority = priority( own );
        const int32_t ownRank = rank( own );
        for ( int32_t i = 1; i < 8; i += 2 ) {
            const int32_t shift = i - 1; // the direction index this+0x14: 0, 2, 4, 6
            const Cell & a = neighbours[static_cast<size_t>( ( i - 1 ) & 7 )];
            const Cell & b = neighbours[static_cast<size_t>( i )];
            const Cell & c = neighbours[static_cast<size_t>( ( i + 1 ) & 7 )];
            const int32_t pa = priority( a );
            const int32_t pb = priority( b );
            const int32_t pc = priority( c );
            // FUN_008C3640( b, 4 ): the corner piece of this direction, in the diagonal neighbour's terrain.
            const auto corner = [&]() {
                const int32_t descriptor = table.byCorner[static_cast<size_t>( shift / 2 )];
                if ( descriptor >= 0 )
                    corners.push_back( record( b, descriptor ) );
            };

            if ( a == own ) {
                // FUN_008C37F0
                if ( c != own && b != own ) {
                    if ( ownPriority < pc )
                        side( c, 2, shift );
                    if ( b != c && pc < pb && ownPriority < pb )
                        corner();
                }
            }
            else if ( c == own ) {
                // FUN_008C3A20
                if ( b != own ) {
                    if ( ownPriority < pa )
                        side( a, 1, shift );
                    if ( b != a && pa < pb && ownPriority < pb )
                        corner();
                }
            }
            else if ( b == own ) {
                // FUN_008C3710
                if ( ownRank <= rank( c ) || ownRank <= rank( a ) ) {
                    if ( a == c ) {
                        side( a, 3, shift );
                    }
                    else {
                        if ( ownPriority < pa )
                            side( a, 1, shift );
                        if ( ownPriority < pc )
                            side( c, 2, shift );
                    }
                }
            }
            else if ( a == c ) {
                // FUN_008C3920
                if ( a == b || ( ownRank < rank( a ) && rank( b ) < rank( a ) ) ) {
                    side( a, 3, shift );
                }
                else {
                    if ( ownPriority < pa )
                        side( a, 3, shift );
                    if ( ownPriority < pb && pa < pb )
                        corner();
                }
            }
            else {
                if ( ownPriority < pa )
                    side( a, 1, shift );
                if ( ownPriority < pc )
                    side( c, 2, shift );
                if ( ownPriority < pb && pa < pb && pc < pb )
                    corner();
            }
        }

        // FUN_008C3B30: the side masks in draw order, then the corners.
        std::vector<H4Map::Boundary> result;
        for ( const int32_t type : drawOrder ) {
            for ( int32_t variant = 0; variant < ( type < 9 ? 2 : 1 ); ++variant ) {
                const uint8_t mask = sides[static_cast<size_t>( type )][static_cast<size_t>( variant )];
                if ( mask == 0 )
                    continue;
                const int32_t descriptor = table.bySideMask[mask];
                if ( descriptor >= 0 ) // every mask the scan can produce is in the table
                    result.push_back( record( Cell{ type, variant }, descriptor ) );
            }
        }
        result.insert( result.end(), corners.begin(), corners.end() );
        return result;
    }
}
