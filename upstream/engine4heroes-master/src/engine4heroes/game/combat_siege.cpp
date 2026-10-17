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

#include "combat_siege.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <iostream>
#include <map>
#include <set>

#include "adv_object_model.h"
#include "combat_armies.h"
#include "combat_obstacles.h"
#include "game_assets.h"

namespace
{
    constexpr std::array<const char *, 6> factions{ "life", "order", "death", "chaos", "nature", "might" }; // 0x00996634
    constexpr std::array<const char *, 4> levels{ "village", "fort", "citadel", "castle" }; // FUN_0059FF70, 0x00A5B5C8

    // COMBAT.md 30b: byte version (1), u16 count, then per piece a u16-length model name (a combat_object resource without
    // the prefix) and its i32 x, i32 y in 1/16 cell.
    CombatSiege::Castle load( const int32_t faction, const int32_t level )
    {
        CombatSiege::Castle castle;
        castle.faction = faction;
        castle.level = level;
        // C16e: faction -1, a garrison object's walls - the one layout FUN_0057EC90 loads.
        const std::string name = faction < 0 ? std::string( "castle.garrison.garrison.h4d" )
                                             : std::string( "castle." ) + factions[static_cast<size_t>( faction )] + "." + levels[static_cast<size_t>( level )] + ".h4d";
        const std::vector<uint8_t> data = Assets::getRawResource( name );
        if ( data.size() < 3 ) {
            std::cerr << "Siege layout " << name << " not found" << std::endl;
            return castle;
        }
        const auto u16 = [&data]( const size_t at ) { return at + 2 > data.size() ? 0 : data[at] | data[at + 1] << 8; };
        const auto i32 = [&data]( const size_t at ) {
            return at + 4 > data.size() ? 0 : static_cast<int32_t>( data[at] | data[at + 1] << 8 | data[at + 2] << 16 | static_cast<uint32_t>( data[at + 3] ) << 24 );
        };
        const int32_t count = u16( 1 );
        size_t pos = 3;
        for ( int32_t i = 0; i < count; ++i ) {
            const size_t length = static_cast<size_t>( u16( pos ) );
            pos += 2;
            if ( pos + length + 8 > data.size() )
                break;
            std::string model( reinterpret_cast<const char *>( data.data() + pos ), length );
            pos += length;
            std::transform( model.begin(), model.end(), model.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            CombatSiege::Piece piece;
            piece.resource = "combat_object." + model + ".h4d";
            piece.x16 = i32( pos );
            piece.y16 = i32( pos + 4 );
            pos += 8;
            // The model's header (FUN_00607360): its footprint, blocking, flat and type.
            const std::vector<uint8_t> object = Assets::getRawResource( piece.resource );
            AdvObject::CombatHeader header;
            size_t at = 0;
            if ( object.empty() || !AdvObject::readCombatHeader( object.data(), object.size(), at, header ) ) {
                std::cerr << "Siege piece " << piece.resource << " not found" << std::endl;
                continue;
            }
            piece.width = std::max( header.width, 1 );
            piece.height = std::max( header.height, 1 );
            piece.blocking = header.blocking;
            piece.flat = header.flat;
            piece.raise = header.unknown08;
            piece.type = CombatObstacles::obstacleType( header );
            castle.pieces.push_back( piece );
        }
        // FUN_005617C0: battlefield +0x64 (the castle row) and +0x5C; FUN_00577D00: the gate (type 0x22).
        for ( const CombatSiege::Piece & piece : castle.pieces ) {
            castle.row = std::max( castle.row, ( piece.x16 >> 4 ) + piece.width );
            castle.front = std::max( castle.front, piece.x16 >> 4 );
            if ( piece.type == 34 && castle.gateRow < 0 ) {
                castle.gateRow = piece.x16 >> 4;
                castle.gateCol = piece.y16 >> 4;
            }
        }
        return castle;
    }
}

namespace CombatSiege
{
    int32_t factionIndex( const std::string & faction )
    {
        for ( size_t i = 0; i < factions.size(); ++i )
            if ( faction == factions[i] )
                return static_cast<int32_t>( i );
        return -1;
    }

    const Castle & castle( const int32_t faction, const int32_t level )
    {
        static const Castle none;
        static std::map<std::pair<int32_t, int32_t>, Castle> cache;
        if ( faction < -1 || faction >= static_cast<int32_t>( factions.size() ) || level < 1 || level > 3 )
            return none;
        const auto key = std::make_pair( faction, level );
        auto found = cache.find( key );
        if ( found == cache.end() )
            found = cache.emplace( key, load( faction, level ) ).first;
        return found->second;
    }

    int32_t defenderFormation( const int32_t level, const int32_t own )
    {
        return level == 1 || level == 2 ? 3 : level == 3 ? 4 : own;
    }

    Gate makeGate( const Castle & castle, const std::vector<CombatObstacles::Obstacle> & obstacles )
    {
        Gate gate;
        for ( size_t i = 0; i < obstacles.size(); ++i )
            if ( obstacles[i].type == 34 && obstacles[i].x16 >= 0 ) {
                gate.obstacle = static_cast<int32_t>( i );
                break;
            }
        if ( !gate.exists() )
            return gate;
        gate.faction = castle.faction;
        gate.level = std::clamp( castle.level, 0, 3 );
        static constexpr std::array<int32_t, 4> hitPoints{ 0, 50, 100, 150 }; // 0x0097EC20
        gate.hitPoints = hitPoints[static_cast<size_t>( gate.level )];
        return gate;
    }

    std::string gateArt( const Gate & gate )
    {
        static constexpr std::array<const char *, 4> states{ "destroyed", "heavy_damage", "light_damage", "intact" };
        // FUN_005C0140: faction -1 - "garrison.gate." and the state.
        if ( gate.faction < 0 )
            return std::string( "combat_object.garrison.gate." ) + states[static_cast<size_t>( std::clamp( gate.state, 0, 3 ) )] + ".h4d";
        if ( gate.faction >= static_cast<int32_t>( factions.size() ) )
            return {};
        return std::string( "combat_object.castle." ) + factions[static_cast<size_t>( gate.faction )] + "." + levels[static_cast<size_t>( gate.level )]
               + ".gate." + states[static_cast<size_t>( std::clamp( gate.state, 0, 3 ) )] + ".h4d";
    }

    std::string gateSound( const Gate & gate, const char * name )
    {
        // FUN_005BFB70: a garrison's gate sounds are "castle.garrison.<name>".
        if ( gate.faction < 0 )
            return std::string( "sound.castle.garrison." ) + name + ".h4d";
        if ( gate.faction >= static_cast<int32_t>( factions.size() ) )
            return {};
        return std::string( "sound." ) + levels[static_cast<size_t>( gate.level )] + "." + factions[static_cast<size_t>( gate.faction )] + "." + name + ".h4d";
    }

    int32_t hitGate( Gate & gate, const int32_t damage, bool & changed )
    {
        changed = false;
        if ( !gate.exists() || gate.destroyed() || gate.hitPoints <= 0 )
            return 0;
        // FUN_00555EF0 then FUN_005BFF70: at most what is left, at most 50 a blow (0x0097EC30).
        const int32_t taken = std::max( 0, std::min( { damage, gate.hitPoints - gate.damage, 50 } ) );
        if ( taken == 0 )
            return 0;
        const int32_t before = ( gate.hitPoints * 4 - gate.damage * 3 - 1 ) / gate.hitPoints;
        gate.damage += taken;
        gate.state = ( gate.hitPoints * 4 - gate.damage * 3 - 1 ) / gate.hitPoints;
        changed = gate.state != before;
        return taken;
    }

    bool animateGate( Gate & gate, const int32_t frames, const int32_t frameMs, const uint32_t timeMs )
    {
        if ( gate.mode == 0 || frames <= 0 )
            return false;
        const int32_t steps = static_cast<int32_t>( ( timeMs - gate.modeStart ) / static_cast<uint32_t>( std::max( frameMs, 1 ) ) );
        if ( gate.mode == 2 ) {
            gate.frame = std::max( 0, gate.fromFrame - steps );
            if ( gate.frame == 0 )
                gate.mode = 0;
        }
        else {
            gate.frame = std::min( frames - 1, gate.fromFrame + steps );
            if ( gate.frame == frames - 1 )
                gate.mode = 0;
        }
        return gate.mode != 0;
    }

    bool gateOpen( const Gate & gate, const int32_t frames )
    {
        return gate.exists() && ( gate.destroyed() || ( frames > 0 && gate.frame == frames - 1 ) );
    }
}

namespace
{
    struct Walls
    {
        int32_t level{ 0 };
        std::set<std::pair<int32_t, int32_t>> wall;
        std::set<std::pair<int32_t, int32_t>> gate;
        bool gateClosed{ true };
        int32_t front{ 0 };
    };

    Walls & walls()
    {
        static Walls current;
        return current;
    }
}

namespace CombatSiege
{
    void setWalls( const int32_t level, const std::vector<std::pair<int32_t, int32_t>> & wallCells, const std::vector<std::pair<int32_t, int32_t>> & gateCells )
    {
        Walls & w = walls();
        w.level = std::clamp( level, 0, 3 );
        w.wall = { wallCells.begin(), wallCells.end() };
        w.gate = { gateCells.begin(), gateCells.end() };
        w.gateClosed = !gateCells.empty();
    }

    void setGateClosed( const bool closed )
    {
        walls().gateClosed = closed;
    }

    bool gateClosed()
    {
        return walls().gateClosed;
    }

    void setFront( const int32_t front )
    {
        walls().front = front;
    }

    bool inside( const int32_t row )
    {
        return walls().level > 0 && row < walls().front;
    }

    bool wallAt( const int32_t row, const int32_t col )
    {
        const Walls & w = walls();
        return w.wall.count( { row, col } ) != 0 || ( w.gateClosed && w.gate.count( { row, col } ) != 0 );
    }

    int32_t wallBetween( const int32_t fromX16, const int32_t fromY16, const int32_t toX16, const int32_t toY16 )
    {
        const Walls & w = walls();
        if ( w.wall.empty() && w.gate.empty() )
            return 0;
        // FUN_00570350: a step a cell along the longer axis from the first point's cell, the other axis carried by an error term; the
        // cells visited after the first are looked at, at most (longer >> 4) of them.
        const int32_t dx = toX16 - fromX16, dy = toY16 - fromY16;
        const int32_t sx = dx >= 0 ? 1 : -1, sy = dy >= 0 ? 1 : -1;
        const int32_t ax = std::abs( dx ), ay = std::abs( dy ), n = std::max( ax, ay );
        int32_t r = fromX16 >> 4, c = fromY16 >> 4;
        int32_t ex = ( fromX16 - r * 16 ) * n >> 4, ey = ( fromY16 - c * 16 ) * n >> 4;
        for ( int32_t step = 0; step < n >> 4; ++step ) {
            ex += ax;
            ey += ay;
            if ( ex >= n ) {
                r += sx;
                ex -= n;
            }
            if ( ey >= n ) {
                c += sy;
                ey -= n;
            }
            if ( w.wall.count( { r, c } ) != 0 || ( w.gateClosed && w.gate.count( { r, c } ) != 0 ) )
                return sx < 0 ? 2 : 1;
        }
        return 0;
    }

    double wallFactor()
    {
        static constexpr std::array<double, 4> factor{ 1.0, 1.25, 1.5, 2.0 }; // 0x0097CB68
        return factor[static_cast<size_t>( walls().level )];
    }
}

namespace
{
    std::vector<CombatSiege::Piece> & towers()
    {
        static std::vector<CombatSiege::Piece> list;
        return list;
    }
}

namespace CombatSiege
{
    void setTowers( const Castle & castle )
    {
        towers().clear();
        for ( const Piece & piece : castle.pieces )
            if ( piece.type == 35 )
                towers().push_back( piece );
    }

    std::vector<std::pair<int32_t, int32_t>> towerCells( const int32_t tower )
    {
        if ( tower < 0 || static_cast<size_t>( tower ) >= towers().size() )
            return {};
        const Piece & piece = towers()[static_cast<size_t>( tower )];
        CombatObstacles::Obstacle obstacle;
        obstacle.x16 = piece.x16;
        obstacle.y16 = piece.y16;
        obstacle.width = piece.width;
        obstacle.height = piece.height;
        return CombatObstacles::cellsOf( obstacle );
    }

    std::pair<int32_t, int32_t> towerCentre( const int32_t tower )
    {
        if ( tower < 0 || static_cast<size_t>( tower ) >= towers().size() )
            return { 0, 0 };
        const Piece & piece = towers()[static_cast<size_t>( tower )];
        return { piece.x16 + piece.width * 8, piece.y16 + piece.height * 8 };
    }

    int32_t towerAt( const int32_t row, const int32_t col, const int32_t size )
    {
        if ( towers().empty() )
            return -1;
        static std::vector<uint8_t> disk;
        static int32_t diskSize = -1;
        if ( diskSize != size ) {
            disk = CombatObstacles::footprint( size );
            diskSize = size;
        }
        for ( size_t t = 0; t < towers().size(); ++t ) {
            // The tower's rectangle as CombatObstacles::cellsOf takes it.
            const Piece & p = towers()[t];
            const int32_t r0 = p.x16 >> 4, r1 = ( p.x16 + p.width * 16 + 15 ) >> 4, c0 = p.y16 >> 4, c1 = ( p.y16 + p.height * 16 + 15 ) >> 4;
            if ( row + size <= r0 || row >= r1 || col + size <= c0 || col >= c1 )
                continue;
            for ( int32_t i = 0; i < size; ++i )
                for ( int32_t j = 0; j < size; ++j )
                    if ( disk[static_cast<size_t>( i * size + j )] && row + i >= r0 && row + i < r1 && col + j >= c0 && col + j < c1 )
                        return static_cast<int32_t>( t );
        }
        return -1;
    }

    void settle( CombatArmies::Figure & figure )
    {
        // FUN_005F6AC0: raised by the tower's height (its vtable +0x30), +0x9BC set, and centred on the tower (position = tower +
        // its size x 8 + 1 - the stack's size x 8, in 1/16 cell); FUN_005640A0 moves it there, so its cell becomes that position >> 4.
        // The + 1 puts its centre a step in front of the tower's: sorted by centres, it is drawn after the tower.
        const int32_t tower = figure.stack.count > 0 ? towerAt( figure.row, figure.col, figure.size ) : -1;
        figure.raised = tower >= 0;
        figure.raise = tower >= 0 ? towers()[static_cast<size_t>( tower )].raise : 0;
        if ( tower >= 0 ) {
            const Piece & piece = towers()[static_cast<size_t>( tower )];
            figure.x16 = piece.x16 + piece.width * 8 + 1 - figure.size * 8;
            figure.y16 = piece.y16 + piece.height * 8 + 1 - figure.size * 8;
            figure.row = figure.x16 >> 4;
            figure.col = figure.y16 >> 4;
        }
    }
}
