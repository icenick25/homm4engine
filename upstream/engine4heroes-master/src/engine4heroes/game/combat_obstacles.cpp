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

#include "combat_obstacles.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <utility>

#include "adv_object_model.h"
#include "game_assets.h"
#include "terrain_transition_builder.h"

namespace
{
    constexpr int32_t typeCount = 38;
    constexpr int32_t firstCastleType = 34; // castle_gate, castle_tower, castle_wall, special: never removed

    // The obstacle types, heroes4.exe's {id, name} table at 0x0098D960 (COMBAT.md 9b).
    constexpr std::array<const char *, typeCount> typeNames{ "autumn_tree",   "black_rock",  "bones",      "burnt_log",   "cactus",      "crack",
                                                             "crate",         "dead_tree",   "decidous_tree", "desert_tree", "dry_shrub",  "evergreen_tree",
                                                             "geyser",        "gray_rock",   "green_log",  "green_rock",  "lava_crack",  "log",
                                                             "mushroom",      "rope",        "sack",       "sandy_rock",  "shrub",       "snow_log",
                                                             "snow_rock",     "snow_shrub",  "snow_tree",  "sparkles",    "stalagmite",  "stump",
                                                             "swamp_log",     "swamp_shrub", "swamp_tree", "tan_rock",    "castle_gate", "castle_tower",
                                                             "castle_wall",   "special" };

    // The adventure terrain names (0x009958D8), by which the table names its terrain rows.
    constexpr std::array<const char *, 9> terrainNames{ "water", "grass", "rough", "swamp", "volcanic", "snow", "sand", "dirt", "subterranean" };

    // FUN_00884830: the base family of a terrain (the ground holds only families and river water).
    constexpr std::array<int32_t, 19> familyOf{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 4, 5, 1, 1, 1, 4, 4, 1, 1 };

    bool sameNoCase( const std::string & a, const char * b )
    {
        size_t i = 0;
        for ( ; i < a.size() && b[i] != '\0'; ++i )
            if ( std::tolower( static_cast<unsigned char>( a[i] ) ) != std::tolower( static_cast<unsigned char>( b[i] ) ) )
                return false;
        return i == a.size() && b[i] == '\0';
    }

    // FUN_007C8830: an obstacle type by name, -1 for none.
    int32_t typeOf( const std::string & name )
    {
        for ( int32_t type = 0; type < typeCount; ++type )
            if ( sameNoCase( name, typeNames[static_cast<size_t>( type )] ) )
                return type;
        return -1;
    }

    // The game's int arithmetic, which wraps.
    int32_t wrapAdd( const int32_t a, const int32_t b )
    {
        return static_cast<int32_t>( static_cast<uint32_t>( a ) + static_cast<uint32_t>( b ) );
    }

    int32_t wrapMul( const int32_t a, const int32_t b )
    {
        return static_cast<int32_t>( static_cast<uint32_t>( a ) * static_cast<uint32_t>( b ) );
    }

    // table.combat_obstacles (FUN_00608DB0, record DAT_00AA7110 + type * 0x154): the weight of the
    // type on each ground family and next to / on top of each other type.
    struct Weights
    {
        std::array<int32_t, 9> terrain{};
        std::array<int32_t, typeCount> adjacent{};
        std::array<int32_t, typeCount> overlap{};
    };

    using WeightTable = std::array<Weights, typeCount>;

    // A text table: u32 row count, per row a u16 cell count and u16-length cells.
    std::vector<std::vector<std::string>> readTextTable( const std::vector<uint8_t> & data )
    {
        std::vector<std::vector<std::string>> rows;
        size_t at = 4;
        const auto u16 = [&data, &at]( int32_t & value ) {
            if ( at + 2 > data.size() )
                return false;
            value = data[at] | ( data[at + 1] << 8 );
            at += 2;
            return true;
        };
        const uint32_t count = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
        for ( uint32_t r = 0; r < count; ++r ) {
            int32_t cells = 0;
            if ( !u16( cells ) )
                break;
            std::vector<std::string> row;
            for ( int32_t c = 0; c < cells; ++c ) {
                int32_t length = 0;
                if ( !u16( length ) || at + static_cast<size_t>( length ) > data.size() )
                    return rows;
                row.emplace_back( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                at += static_cast<size_t>( length );
            }
            rows.push_back( std::move( row ) );
        }
        return rows;
    }

    const WeightTable & weights()
    {
        static const WeightTable table = [] {
            WeightTable result{};
            const std::vector<std::vector<std::string>> rows = readTextTable( Assets::getRawResource( "table.combat_obstacles.h4d" ) );
            if ( rows.empty() )
                return result;
            // Row 0 names the columns; a cell that names no type ("fungal tree", "snow logs") is ignored.
            std::array<int32_t, typeCount> column;
            column.fill( -1 );
            for ( size_t c = 0; c < rows.front().size(); ++c ) {
                const int32_t type = typeOf( rows.front()[c] );
                if ( type >= 0 )
                    column[static_cast<size_t>( type )] = static_cast<int32_t>( c );
            }
            // DAT_00982AB8 / ACC / AE0: never, rare, seldom, common, usually.
            constexpr std::array<const char *, 5> words{ "never", "rare", "seldom", "common", "usually" };
            constexpr std::array<std::array<int32_t, 5>, 3> values{ { { 0, 5, 10, 20, 30 }, { -5000, 0, 10, 30, 100 }, { -5000, 0, 10, 30, 30 } } };
            constexpr std::array<const char *, 3> sections{ "terrain", "adjacent", "overlap" };
            int32_t section = 0;
            for ( size_t r = 1; r < rows.size(); ++r ) {
                const std::vector<std::string> & row = rows[r];
                const auto cell = [&row]( const int32_t c ) {
                    return c >= 0 && static_cast<size_t>( c ) < row.size() ? row[static_cast<size_t>( c )] : std::string();
                };
                // Column 0 opens a section, kept until the next one.
                if ( !cell( 0 ).empty() )
                    for ( int32_t s = 0; s < 3; ++s )
                        if ( sameNoCase( cell( 0 ), sections[static_cast<size_t>( s )] ) ) {
                            section = s;
                            break;
                        }
                int32_t target = -1;
                if ( section == 0 ) {
                    for ( int32_t t = 0; t < static_cast<int32_t>( terrainNames.size() ); ++t )
                        if ( sameNoCase( cell( 1 ), terrainNames[static_cast<size_t>( t )] ) )
                            target = t;
                }
                else {
                    target = typeOf( cell( 1 ) );
                }
                if ( target < 0 )
                    continue;
                for ( int32_t type = 0; type < typeCount; ++type ) {
                    if ( column[static_cast<size_t>( type )] < 0 )
                        continue;
                    const std::string word = cell( column[static_cast<size_t>( type )] );
                    for ( size_t w = 0; w < words.size(); ++w ) {
                        if ( !sameNoCase( word, words[w] ) )
                            continue;
                        const int32_t value = values[static_cast<size_t>( section )][w];
                        Weights & record = result[static_cast<size_t>( type )];
                        if ( section == 0 )
                            record.terrain[static_cast<size_t>( target )] = value;
                        else if ( section == 1 )
                            record.adjacent[static_cast<size_t>( target )] = value;
                        else
                            record.overlap[static_cast<size_t>( target )] = value;
                        break;
                    }
                }
            }
            return result;
        }();
        return table;
    }

    // The catalog the placer chooses from (FUN_00608A70): every record of
    // combat_header_table_cache, in its order.
    struct CatalogEntry
    {
        std::string resource;
        AdvObject::CombatHeader header;
        int32_t type{ 37 };
    };

    const std::vector<CatalogEntry> & catalog()
    {
        static const std::vector<CatalogEntry> entries = [] {
            std::vector<CatalogEntry> list;
            const std::vector<uint8_t> data = Assets::getRawResource( "combat_header_table_cache.combat_header.h4d" );
            const auto u32 = [&data]( const size_t at ) {
                return at + 4 > data.size() ? 0u
                                            : static_cast<uint32_t>( data[at] | ( data[at + 1] << 8 ) | ( data[at + 2] << 16 ) | ( static_cast<uint32_t>( data[at + 3] ) << 24 ) );
            };
            const uint32_t count = u32( 20 );
            size_t pos = 24;
            for ( uint32_t i = 0; i < count; ++i ) {
                const uint32_t length = u32( pos );
                pos += 4;
                if ( pos + length > data.size() )
                    break;
                std::string name( reinterpret_cast<const char *>( data.data() + pos ), length );
                pos += length;
                CatalogEntry entry;
                if ( !AdvObject::readCombatHeader( data.data(), data.size(), pos, entry.header ) )
                    break;
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                entry.resource = "combat_object." + name + ".h4d";
                // FUN_00606AA0: a type name other than the type's own names the type.
                entry.type = entry.header.type;
                if ( !sameNoCase( entry.header.typeName, typeNames[static_cast<size_t>( entry.type )] ) ) {
                    const int32_t named = typeOf( entry.header.typeName );
                    if ( named >= 0 )
                        entry.type = named;
                }
                list.push_back( std::move( entry ) );
            }
            return list;
        }();
        return entries;
    }

    // FUN_005FC770: the footprint of size s - the cells of the s x s square inside a disk.
    std::vector<uint8_t> disk( const int32_t s )
    {
        std::vector<uint8_t> mask( static_cast<size_t>( s ) * s );
        for ( int32_t i = 0; i < s; ++i )
            for ( int32_t j = 0; j < s; ++j ) {
                const int32_t di = 2 * i + 1 - s, dj = 2 * j + 1 - s;
                mask[static_cast<size_t>( i ) * s + j] = di * di + dj * dj <= s * s + 2;
            }
        return mask;
    }

    // The combat grid (COMBAT.md 9a): FUN_0074DCF0( 102, 16, {1180, 1024} ).
    struct Grid
    {
        std::vector<std::pair<int32_t, int32_t>> rows;
        std::vector<int32_t> start;
        int32_t n{ 0 };
        int32_t cells{ 0 };

        Grid()
            : rows( Battlefield::gridRows( Battlefield::fieldWidth, Battlefield::fieldHeight, CombatObstacles::gridHalfHeight, CombatObstacles::gridRowCount ) )
            , n( static_cast<int32_t>( rows.size() ) )
        {
            for ( const auto & [first, last] : rows ) {
                start.push_back( cells );
                cells += last - first;
            }
        }

        bool inside( const int32_t r, const int32_t c ) const
        {
            return r >= 0 && r < n && c >= rows[static_cast<size_t>( r )].first && c < rows[static_cast<size_t>( r )].second;
        }

        size_t index( const int32_t r, const int32_t c ) const
        {
            return static_cast<size_t>( start[static_cast<size_t>( r )] + c - rows[static_cast<size_t>( r )].first );
        }
    };

    // K9: the current battle's deck mask (Battlefield::Field::presetCells; empty off ships), set by CombatObstacles::place.
    std::vector<uint8_t> & presetCellsNow()
    {
        static std::vector<uint8_t> cells;
        return cells;
    }
    // C16f: the current battle is on a bridge (untouched cells blocked).
    bool & bridgeNow()
    {
        static bool bridge = false;
        return bridge;
    }

    // The armies' formation slots (FUN_006246F0, DAT_00AAE8B8): seven {row, column} a side, then each
    // side's hero.
    constexpr std::array<std::array<std::pair<int32_t, int32_t>, 7>, 2> formationSlots{ {
        { { { 76, 51 }, { 85, 55 }, { 76, 60 }, { 85, 64 }, { 76, 69 }, { 85, 73 }, { 76, 78 } } },
        { { { 33, 32 }, { 24, 37 }, { 33, 41 }, { 24, 46 }, { 33, 50 }, { 24, 55 }, { 33, 59 } } },
    } };
    constexpr std::array<std::pair<int32_t, int32_t>, 2> heroSlots{ { { 91, 64 }, { 18, 46 } } };

    class Placer
    {
    public:
        Placer( const Battlefield::Field & field, const uint32_t seed )
            : _random( seed )
        {
            const size_t count = static_cast<size_t>( _grid.cells );
            _terrain.assign( count, 1 );
            _edge.assign( count, false );
            _cells.assign( count, {} );
            _objectsOn.assign( count, {} );
            // FUN_005634C0: each cell takes the ground cell it lies on (every one lies on one).
            const H4Map::TileGrid & ground = field.map.levels.front();
            for ( int32_t r = 0; r < _grid.n; ++r ) {
                const auto [first, last] = _grid.rows[static_cast<size_t>( r )];
                for ( int32_t c = first; c < last; ++c ) {
                    const H4Map::Tile & tile = ground.at( ( r >> 1 ) + 1, ( c >> 1 ) + 1 );
                    if ( tile.exists )
                        _terrain[_grid.index( r, c )] = tile.terrainCode & 0x1F;
                    // FUN_00562E90: the first and last cell of every row and the band along the top
                    // (r + c < 55) are blocked.
                    _edge[_grid.index( r, c )] = c == first || c == last - 1 || r + c < 55;
                }
            }
            // K9, FUN_00562C80 (before FUN_00562E90): a ship battle's deck masks - 1 a deck cell on the battle area (terrain 1,
            // FUN_00583AA0), 2 the same off the area, 0xFF blocked and off the area; 0 leaves the river water under it.
            _sea = field.sea;
            _offArea.assign( count, false );
            if ( field.presetCells.size() == count )
                for ( size_t at = 0; at < count; ++at ) {
                    const uint8_t mask = field.presetCells[at];
                    if ( mask == 1 || mask == 2 )
                        _terrain[at] = 1;
                    // C16f: on a bridge the deck (1) is off the battle area too (no obstacles on it) and the untouched cells (0) are blocked
                    // (0x1C) - obstacles may still stand there as scenery.
                    _offArea[at] = mask == 2 || mask == 0xFF || ( field.bridge && mask == 1 );
                    if ( mask == 0xFF || ( field.bridge && mask == 0 ) )
                        _edge[at] = true;
                }
            // C16a (COMBAT.md 30c), FUN_00562620: a siege's castle pieces stand first and are never removed; the cells under each
            // take terrain 1 (FUN_00583AA0). The placer's flag +0x34 and castle row +4 (FUN_006092D0's arguments).
            _siege = !field.castle.empty();
            if ( _siege ) {
                _castleRow = field.castle.row;
                _gate = { field.castle.gateRow, field.castle.gateCol };
                for ( const CombatSiege::Piece & piece : field.castle.pieces ) {
                    CombatObstacles::Obstacle obstacle;
                    obstacle.resource = piece.resource;
                    obstacle.x16 = piece.x16;
                    obstacle.y16 = piece.y16;
                    obstacle.row = piece.x16 >> 4;
                    obstacle.col = piece.y16 >> 4;
                    obstacle.width = piece.width;
                    obstacle.height = piece.height;
                    obstacle.type = piece.type;
                    obstacle.blocking = piece.blocking;
                    obstacle.flat = piece.flat;
                    const size_t object = _placed.size();
                    _placed.push_back( obstacle );
                    _removed.push_back( false );
                    forObstacle( obstacle, [this, object]( const size_t at ) {
                        _objectsOn[at].push_back( object );
                        _terrain[at] = 1;
                    } );
                }
                _castlePieces = _placed.size();
            }
        }

        CombatObstacles::Placement run()
        {
            CombatObstacles::Placement result;
            keepArmiesFree();
            // FUN_00609B20 (not a ship battle): two corridors 4 cells wide and one 7 wide; in a siege (C16a) the two narrow ones end
            // 4 rows past the castle row and the wide one leads from the attacker's front to the gate.
            if ( !_sea ) {
                corridor( 4 );
                corridor( 4 );
                if ( _siege ) {
                    const auto & attacker = formationSlots[0];
                    const int32_t fromCol = _random( 0, 0, 0x21 ) % ( attacker[6].second - attacker[0].second + 1 ) + attacker[0].second;
                    walk( 7, { attacker[0].first, fromCol }, { _castleRow + 3, _gate.second + 3 } );
                }
                else
                    corridor( 7 );
            }
            spread();
            result.placed = static_cast<int32_t>( _placed.size() - _castlePieces );
            // K9: no passability pass in a ship battle (COMBAT.md 9d step 4).
            result.passages = _sea ? 0 : clearPassages();
            for ( size_t i = 0; i < _placed.size(); ++i ) {
                if ( _removed[i] )
                    ++result.clearedForPassage;
                else
                    result.obstacles.push_back( _placed[i] );
            }
            return result;
        }

    private:
        // The placer's record per cell (FUN_006092D0, 0x138 bytes).
        struct Cell
        {
            bool allowed{ true };
            bool queued{ false };
            int32_t chance{ 20 }; // in 1000
            std::array<int32_t, typeCount> adjacent{};
            std::array<int32_t, typeCount> overlap{};
        };

        Cell & cell( const int32_t r, const int32_t c )
        {
            return _cells[_grid.index( r, c )];
        }

        // FUN_00563A50: the cells an object of size s anchored at (r, c) stands on.
        template <typename Visit>
        void forFootprint( const int32_t r, const int32_t c, const int32_t s, Visit visit ) const
        {
            const std::vector<uint8_t> mask = disk( s );
            for ( int32_t i = 0; i < s; ++i )
                for ( int32_t j = 0; j < s; ++j )
                    if ( mask[static_cast<size_t>( i ) * s + j] && _grid.inside( r + i, c + j ) )
                        visit( _grid.index( r + i, c + j ) );
        }

        // The cells an obstacle stands on (CombatObstacles::cellsOf).
        template <typename Visit>
        void forObstacle( const CombatObstacles::Obstacle & obstacle, Visit visit ) const
        {
            for ( const auto & [r, c] : CombatObstacles::cellsOf( obstacle ) )
                visit( _grid.index( r, c ) );
        }

        void remove( const size_t object )
        {
            _removed[object] = true;
            const CombatObstacles::Obstacle & o = _placed[object];
            forObstacle( o, [this, object]( const size_t at ) {
                std::vector<size_t> & list = _objectsOn[at];
                list.erase( std::remove( list.begin(), list.end(), object ), list.end() );
            } );
        }

        // FUN_00583D30: a cell no creature may stand on.
        bool blocked( const size_t at ) const
        {
            if ( _edge[at] )
                return true;
            for ( const size_t object : _objectsOn[at] )
                if ( _placed[object].blocking && !_placed[object].flat )
                    return true;
            return false;
        }

        // FUN_00609450: the cells of [r0, r1) x [c0, c1) take no blocking obstacle any more, and lose
        // the blocking ones (not castle parts) standing there.
        void keepFree( const int32_t r0, const int32_t c0, const int32_t r1, const int32_t c1 )
        {
            for ( int32_t r = r0; r < r1; ++r )
                for ( int32_t c = c0; c < c1; ++c ) {
                    if ( !_grid.inside( r, c ) )
                        continue;
                    const size_t at = _grid.index( r, c );
                    _cells[at].allowed = false;
                    const std::vector<size_t> standing = _objectsOn[at];
                    for ( const size_t object : standing )
                        if ( !_removed[object] && _placed[object].blocking && _placed[object].type < firstCastleType )
                            remove( object );
                }
        }

        // FUN_006095A0: each army's formation, the gap between its two rows and its hero's place.
        void keepArmiesFree()
        {
            for ( size_t side = 0; side < 2; ++side ) {
                // C16a: in a siege only the attacker's ground; the defenders stand inside the walls.
                if ( _siege && side == 1 )
                    continue;
                const auto & slots = formationSlots[side];
                std::array<int32_t, 4> a{ slots[0].first - 3, slots[0].second - 3, slots[6].first + 4, slots[6].second + 4 };
                std::array<int32_t, 4> b{ slots[1].first - 3, slots[1].second - 3, slots[5].first + 4, slots[5].second + 4 };
                keepFree( a[0], a[1], a[2], a[3] );
                keepFree( b[0], b[1], b[2], b[3] );
                if ( a[0] < b[0] )
                    std::swap( a, b );
                // Row by row from the upper rectangle's last row to the lower one's first, the column
                // bounds sliding one a row towards the lower one's.
                const auto sign = []( const int32_t v ) { return v < 0 ? -1 : v > 0 ? 1 : 0; };
                const int32_t stepFirst = sign( a[1] - b[1] ), stepLast = sign( a[3] - b[3] );
                int32_t first = b[1], last = b[3];
                for ( int32_t r = b[2] - 1; r <= a[0]; ++r ) {
                    keepFree( r, first, r + 1, last );
                    first += stepFirst;
                    last += stepLast;
                }
                const auto [hr, hc] = heroSlots[side];
                keepFree( hr - 3, hc - 3, hr + 4, hc + 4 );
            }
            // C16a: and a 7x7 square from (castle row, gate column) - the ground before the gate.
            if ( _siege )
                keepFree( _castleRow, _gate.second, _castleRow + 7, _gate.second + 7 );
        }

        // FUN_00609A60 / FUN_00609800: a winding way `width` cells wide from a random cell of side 0's
        // front row to one of side 1's - the river walk of the ground (COMBAT.md 8c) with purpose 0x1E.
        void corridor( const int32_t width )
        {
            const auto & attacker = formationSlots[0];
            const auto & defender = formationSlots[1];
            const int32_t fromCol = _random( 0, 0, 0x1F ) % ( attacker[6].second - attacker[0].second + 1 ) + attacker[0].second;
            const int32_t toCol = _random( 0, 0, 0x20 ) % ( defender[6].second - defender[0].second + 1 ) + defender[0].second;
            // C16a, FUN_00609A60: in a siege it ends 4 rows past the castle row.
            walk( width, { attacker[0].first, fromCol }, { _siege ? _castleRow + 4 : defender[0].first, toCol } );
        }

        // FUN_00609800: the walk itself, clearing a width x width square at every point.
        void walk( const int32_t width, std::pair<int32_t, int32_t> from, const std::pair<int32_t, int32_t> to )
        {
            std::vector<std::pair<int32_t, int32_t>> targets{ to };
            const int32_t half = ( width - 1 ) / 2;
            while ( !targets.empty() ) {
                const auto target = targets.back();
                const int32_t dr = target.first - from.first, dc = target.second - from.second;
                if ( std::abs( dc ) < 2 && std::abs( dr ) < 2 ) {
                    keepFree( from.first - half, from.second - half, from.first - half + width, from.second - half + width );
                    from = target;
                    targets.pop_back();
                    continue;
                }
                int32_t hr = dr / 2, hc = dc / 2;
                const int32_t length = static_cast<int32_t>( std::sqrt( static_cast<double>( hc * hc + hr * hr ) ) );
                const int32_t limit = length / 2;
                const int32_t push = limit > 0 ? _random( 0, 0, 0x1E ) % ( limit * 2 + 1 ) - limit : 0;
                if ( push != 0 ) {
                    const int32_t sideC = hr * push / length;
                    const int32_t sideR = hc * push / length;
                    hc += sideC;
                    hr -= sideR;
                }
                targets.emplace_back( from.first + hr, from.second + hc );
            }
        }

        // FUN_00609BD0: queues the cells of [r0, r1) x [c0, c1) grown by `grow` that are not queued yet.
        void enqueue( const int32_t r0, const int32_t c0, const int32_t r1, const int32_t c1, const int32_t grow )
        {
            for ( int32_t r = r0 - grow; r < r1 + grow; ++r )
                for ( int32_t c = c0 - grow; c < c1 + grow; ++c )
                    if ( _grid.inside( r, c ) && !cell( r, c ).queued ) {
                        _queue.emplace_back( r, c );
                        cell( r, c ).queued = true;
                    }
        }

        // FUN_00609D10: how well a catalog entry fits with its footprint centred on (r, c); 0 = not.
        int32_t score( const CatalogEntry & entry, const int32_t r, const int32_t c )
        {
            const int32_t w = entry.header.width, h = entry.header.height;
            const Weights & record = weights()[static_cast<size_t>( entry.type )];
            int32_t lowest = 100, sum = 5;
            for ( int32_t i = 0; i < w; ++i )
                for ( int32_t j = 0; j < h; ++j ) {
                    const int32_t rr = r - ( w - 1 ) / 2 + i, cc = c - ( h - 1 ) / 2 + j;
                    if ( !_grid.inside( rr, cc ) )
                        return 0;
                    const size_t at = _grid.index( rr, cc );
                    const Cell & here = _cells[at];
                    if ( entry.header.blocking && !here.allowed )
                        return 0;
                    if ( _terrain[at] == 9 || _offArea[at] )
                        return 0;
                    // C16a: nothing above the castle row in a siege.
                    if ( _siege && rr < _castleRow )
                        return 0;
                    // K9, FUN_00609D10: in a ship battle (battle +0x36C) every cell scores as water (family 0).
                    const int32_t weight = record.terrain[static_cast<size_t>( _sea ? 0 : familyOf[static_cast<size_t>( std::clamp( _terrain[at], 0, 18 ) )] )];
                    if ( weight < 1 )
                        return 0;
                    lowest = std::min( lowest, weight );
                    sum = wrapAdd( sum, wrapAdd( here.overlap[static_cast<size_t>( entry.type )], here.adjacent[static_cast<size_t>( entry.type )] ) );
                    if ( sum < -4999 )
                        return 0;
                }
            return wrapMul( sum, lowest );
        }

        // FUN_00609F50: puts the entry's footprint centred on (r, c) and lets it weigh on its neighbours.
        void put( const CatalogEntry & entry, const int32_t r, const int32_t c )
        {
            const int32_t w = entry.header.width, h = entry.header.height;
            const int32_t r0 = r - ( w - 1 ) / 2, c0 = c - ( h - 1 ) / 2;
            CombatObstacles::Obstacle obstacle;
            obstacle.resource = entry.resource;
            obstacle.row = r0;
            obstacle.col = c0;
            obstacle.width = w;
            obstacle.height = h;
            obstacle.type = entry.type;
            obstacle.blocking = entry.header.blocking;
            obstacle.flat = entry.header.flat;
            const size_t object = _placed.size();
            _placed.push_back( obstacle );
            _removed.push_back( false );
            forObstacle( obstacle, [this, object]( const size_t at ) { _objectsOn[at].push_back( object ); } );

            enqueue( r0, c0, r0 + w, c0 + h, 2 );
            const Weights & record = weights()[static_cast<size_t>( entry.type )];
            for ( int32_t i = 0; i < w; ++i )
                for ( int32_t j = 0; j < h; ++j )
                    if ( _grid.inside( r0 + i, c0 + j ) )
                        for ( size_t t = 0; t < typeCount; ++t )
                            cell( r0 + i, c0 + j ).overlap[t] = wrapAdd( cell( r0 + i, c0 + j ).overlap[t], record.overlap[t] );
            for ( int32_t i = -3; i < w + 3; ++i )
                for ( int32_t j = -3; j < h + 3; ++j )
                    if ( _grid.inside( r0 + i, c0 + j ) )
                        for ( size_t t = 0; t < typeCount; ++t )
                            cell( r0 + i, c0 + j ).adjacent[t] = wrapAdd( cell( r0 + i, c0 + j ).adjacent[t], record.adjacent[t] );
            // Obstacles come in clumps: around a larger one the chance grows to 20%.
            const int32_t reach = ( h - 2 + w ) / 3;
            if ( reach >= 1 )
                for ( int32_t i = -reach; i < w + reach; ++i )
                    for ( int32_t j = -reach; j < h + reach; ++j )
                        if ( _grid.inside( r0 + i, c0 + j ) )
                            cell( r0 + i, c0 + j ).chance = 200;
        }

        // FUN_0060A3B0: maybe an obstacle on this cell, chosen among the fitting ones with every type
        // equally likely in total; then the cells around go into the queue.
        void visit( const int32_t r, const int32_t c )
        {
            const Cell & here = cell( r, c );
            if ( _random( r, c, 0x23 ) % 1000 < here.chance && here.allowed ) {
                const std::vector<CatalogEntry> & entries = catalog();
                std::vector<std::pair<size_t, int32_t>> candidates;
                std::array<int32_t, typeCount> perType{};
                for ( size_t e = 0; e < entries.size(); ++e ) {
                    const int32_t value = score( entries[e], r, c );
                    if ( value > 0 ) {
                        ++perType[static_cast<size_t>( entries[e].type )];
                        candidates.emplace_back( e, value );
                    }
                }
                const int32_t most = *std::max_element( perType.begin(), perType.end() );
                int32_t total = 0;
                for ( auto & [e, weight] : candidates ) {
                    weight = wrapMul( weight, most ) / perType[static_cast<size_t>( entries[e].type )];
                    if ( weight < 1 )
                        weight = 1;
                    total = wrapAdd( total, weight );
                }
                if ( !candidates.empty() && total != 0 ) {
                    int32_t left = _random( r, c, 0x22 ) % total;
                    size_t chosen = candidates.front().first;
                    for ( const auto & [e, weight] : candidates ) {
                        chosen = e;
                        left -= weight;
                        if ( left < 1 )
                            break;
                    }
                    put( entries[chosen], r, c );
                    return;
                }
            }
            enqueue( r, c, r + 1, c + 1, 1 );
        }

        // FUN_0060A680's spread: breadth first from the last row's first cell.
        void spread()
        {
            const int32_t last = _grid.n - 1;
            _queue.emplace_back( last, _grid.rows[static_cast<size_t>( last )].first );
            cell( last, _grid.rows[static_cast<size_t>( last )].first ).queued = true;
            while ( !_queue.empty() ) {
                const auto [r, c] = _queue.front();
                _queue.pop_front();
                visit( r, c );
            }
        }

        // The passability pass (FUN_0060B890 .. FUN_0060C100, COMBAT.md 9d step 4): a cost search for a
        // creature of size 7 that crosses obstacles at a price, then a way cleared into every spot it
        // cannot reach for free. Returns the number of ways cleared.
        int32_t clearPassages()
        {
            constexpr int32_t big = 7;
            const std::vector<uint8_t> bigDisk = disk( big );
            const size_t count = static_cast<size_t>( _grid.cells );
            _search.assign( count, {} );

            // FUN_0060ECB0: under every blocking obstacle 1, on the blocked cells 3 more.
            std::vector<uint8_t> marks( count, 0 );
            for ( size_t object = 0; object < _placed.size(); ++object ) {
                const CombatObstacles::Obstacle & o = _placed[object];
                if ( !_removed[object] && o.blocking )
                    forObstacle( o, [&marks]( const size_t at ) { marks[at] = 1; } );
            }
            for ( size_t at = 0; at < count; ++at )
                if ( _edge[at] )
                    marks[at] |= 3;
            // FUN_0060E380: per cell, where the big creature's disk would stand.
            for ( int32_t r = 0; r < _grid.n; ++r ) {
                const auto [first, last] = _grid.rows[static_cast<size_t>( r )];
                for ( int32_t c = first; c < last; ++c ) {
                    Record & record = _search[_grid.index( r, c )];
                    if ( !diskFitsRows( r, c, big, bigDisk ) ) {
                        record.flags = notFit | costly;
                        continue;
                    }
                    uint8_t under = 0;
                    for ( int32_t i = 0; i < big; ++i )
                        for ( int32_t j = 0; j < big; ++j )
                            if ( bigDisk[static_cast<size_t>( i ) * big + j] )
                                under |= _grid.inside( r + i, c + j ) ? marks[_grid.index( r + i, c + j )] : 3;
                    record.flags = static_cast<uint8_t>( ( under & 1 ? costly : 0 ) | ( under & 2 ? closed : 0 ) );
                }
            }

            // FUN_0060B8C0: the first cell without 4, from the last row up. C16a: in a siege only below row 53 (outside the moat).
            for ( int32_t r = _grid.n - 1; r >= 0 && _heap.empty() && ( !_siege || r > 53 ); --r )
                for ( int32_t c = _grid.rows[static_cast<size_t>( r )].first; c < _grid.rows[static_cast<size_t>( r )].second; ++c )
                    if ( ( _search[_grid.index( r, c )].flags & costly ) == 0 ) {
                        seed( r, c );
                        break;
                    }

            int32_t passages = 0;
            std::pair<int32_t, int32_t> previous{ -1, -1 };
            std::pair<int32_t, int32_t> target;
            while ( true ) {
                search( bigDisk );
                if ( !findUnreachable( target ) || target == previous )
                    break;
                previous = target;
                // FUN_0060C020: back along the cheapest way while it costs.
                std::vector<std::pair<int32_t, int32_t>> path{ target };
                for ( const Record * record = &_search[_grid.index( target.first, target.second )]; record->cost != 0;
                      record = &_search[_grid.index( record->previous.first, record->previous.second )] )
                    path.push_back( record->previous );
                for ( const auto & [r, c] : path )
                    keepFree( r, c, r + big, c + big );
                ++passages;
                // FUN_0060C100: search on from the way's free end, the cells near obstacles re-checked.
                seed( path.back().first, path.back().second );
                for ( int32_t r = _grid.n - 1; r >= 0; --r )
                    for ( int32_t c = _grid.rows[static_cast<size_t>( r )].first; c < _grid.rows[static_cast<size_t>( r )].second; ++c ) {
                        Record & record = _search[_grid.index( r, c )];
                        if ( ( record.flags & ( closed | notFit ) ) == 0 && ( record.flags & costly ) != 0 && diskFree( r, c, big, bigDisk ) )
                            record.flags &= static_cast<uint8_t>( ~costly );
                    }
            }
            return passages;
        }

        // The search's record per cell (0x1C bytes, the record of FUN_0060E600's grid).
        static constexpr uint8_t reached = 1;
        static constexpr uint8_t owned = 2;
        static constexpr uint8_t costly = 4; // the disk would touch an obstacle
        static constexpr uint8_t closed = 8; // ... or a blocked cell
        static constexpr uint8_t notFit = 0x10; // ... or leave the rows

        struct Record
        {
            uint32_t cost{ 0 };
            uint8_t flags{ 0 };
            std::pair<int32_t, int32_t> previous{ -1, -1 };
            std::pair<int32_t, int32_t> owner{ -1, -1 }; // the reached cell whose disk covers this one
        };

        struct Step
        {
            uint32_t cost{ 0 };
            std::pair<int32_t, int32_t> at;
            std::pair<int32_t, int32_t> previous;
        };

        // FUN_005652B0: each row of the disk has its first and last cell inside the grid's rows.
        bool diskFitsRows( const int32_t r, const int32_t c, const int32_t s, const std::vector<uint8_t> & mask ) const
        {
            for ( int32_t i = 0; i < s; ++i ) {
                int32_t first = 0, last = s - 1;
                while ( !mask[static_cast<size_t>( i ) * s + first] )
                    ++first;
                while ( !mask[static_cast<size_t>( i ) * s + last] )
                    --last;
                if ( !_grid.inside( r + i, c + first ) || !_grid.inside( r + i, c + last ) )
                    return false;
            }
            return true;
        }

        // FUN_005653C0: every cell of the disk inside the grid and not blocked.
        bool diskFree( const int32_t r, const int32_t c, const int32_t s, const std::vector<uint8_t> & mask ) const
        {
            for ( int32_t i = 0; i < s; ++i )
                for ( int32_t j = 0; j < s; ++j )
                    if ( mask[static_cast<size_t>( i ) * s + j] && ( !_grid.inside( r + i, c + j ) || blocked( _grid.index( r + i, c + j ) ) ) )
                        return false;
            return true;
        }

        // FUN_0060E900's heap: the cheapest step on top; FUN_0060C580 pops it as the CRT's pop_heap.
        void push( const Step & step )
        {
            _heap.push_back( step );
            size_t hole = _heap.size() - 1;
            while ( hole > 0 ) {
                const size_t parent = ( hole - 1 ) / 2;
                if ( _heap[parent].cost <= step.cost )
                    break;
                _heap[hole] = _heap[parent];
                hole = parent;
            }
            _heap[hole] = step;
        }

        Step pop()
        {
            const Step top = _heap.front();
            const Step value = _heap.back();
            const size_t length = _heap.size() - 1;
            size_t hole = 0;
            size_t child = 2;
            for ( ; child < length; child = hole * 2 + 2 ) {
                if ( _heap[child - 1].cost < _heap[child].cost )
                    --child;
                _heap[hole] = _heap[child];
                hole = child;
            }
            if ( child == length ) {
                _heap[hole] = _heap[child - 1];
                hole = child - 1;
            }
            while ( hole > 0 ) {
                const size_t parent = ( hole - 1 ) / 2;
                if ( _heap[parent].cost <= value.cost )
                    break;
                _heap[hole] = _heap[parent];
                hole = parent;
            }
            _heap[hole] = value;
            _heap.pop_back();
            return top;
        }

        // FUN_0060E7A0: a free start.
        void seed( const int32_t r, const int32_t c )
        {
            Record & record = _search[_grid.index( r, c )];
            record = Record{};
            record.flags = reached | owned;
            record.owner = { r, c };
            push( { 0, { r, c }, { -1, -1 } } );
        }

        // FUN_0060BA80: the cheapest cost of every cell, then FUN_0060E9F0's owners.
        void search( const std::vector<uint8_t> & bigDisk )
        {
            if ( _heap.empty() )
                return;
            while ( !_heap.empty() ) {
                const Step current = pop();
                for ( size_t d = 0; d < 8; ++d ) {
                    const int32_t r = current.at.first + TerrainTransitionBuilder::directions[d].first;
                    const int32_t c = current.at.second + TerrainTransitionBuilder::directions[d].second;
                    if ( !_grid.inside( r, c ) )
                        continue;
                    Record & record = _search[_grid.index( r, c )];
                    if ( ( record.flags & ( closed | notFit ) ) != 0 )
                        continue;
                    // From the first obstacle on every step costs 2, a corner step 3.
                    uint32_t step = ( ( record.flags & costly ) != 0 || current.cost != 0 ) ? 2 : 0;
                    if ( d & 1 )
                        step += step >> 1;
                    const uint32_t cost = current.cost + step;
                    if ( ( record.flags & reached ) != 0 && cost >= record.cost )
                        continue;
                    push( { cost, { r, c }, current.at } );
                    record.cost = cost;
                    record.previous = current.at;
                    record.owner = { r, c };
                    record.flags = static_cast<uint8_t>( reached | ( record.flags & costly ) | ( ( record.flags & costly ) == 0 ? owned : 0 ) );
                }
            }
            for ( int32_t r = _grid.n - 1; r >= 0; --r )
                for ( int32_t c = _grid.rows[static_cast<size_t>( r )].first; c < _grid.rows[static_cast<size_t>( r )].second; ++c ) {
                    const Record & record = _search[_grid.index( r, c )];
                    if ( ( record.flags & reached ) == 0 || ( record.flags & costly ) != 0 )
                        continue;
                    for ( int32_t i = 0; i < 7; ++i )
                        for ( int32_t j = 0; j < 7; ++j ) {
                            if ( !bigDisk[static_cast<size_t>( i ) * 7 + j] || !_grid.inside( r + i, c + j ) )
                                continue;
                            Record & covered = _search[_grid.index( r + i, c + j )];
                            if ( ( covered.flags & owned ) == 0 || record.cost < _search[_grid.index( covered.owner.first, covered.owner.second )].cost ) {
                                covered.owner = { r, c };
                                covered.flags |= owned;
                            }
                        }
                }
        }

        // FUN_0060BE70 / FUN_0060BD00: a spot a small creature fits on that no free disk covers - the
        // cheapest record around it is the way's far end.
        bool findUnreachable( std::pair<int32_t, int32_t> & target ) const
        {
            const std::vector<uint8_t> small = disk( 2 );
            for ( int32_t r = _grid.n - 1; r >= 0; --r )
                for ( int32_t c = _grid.rows[static_cast<size_t>( r )].first; c < _grid.rows[static_cast<size_t>( r )].second; ++c ) {
                    const Record & record = _search[_grid.index( r, c )];
                    if ( ( record.cost == 0 && ( record.flags & ( closed | notFit ) ) == 0 ) || !diskFree( r, c, 2, small ) )
                        continue;
                    std::pair<int32_t, int32_t> best{ r, c };
                    bool found = false;
                    uint32_t bestCost = 0;
                    for ( int32_t i = 0; i < 4 && !( found && bestCost == 0 ); ++i )
                        for ( int32_t j = 0; j < 4; ++j ) {
                            std::pair<int32_t, int32_t> at{ r - 1 + i, c - 1 + j };
                            if ( !_grid.inside( at.first, at.second ) )
                                continue;
                            const Record * candidate = &_search[_grid.index( at.first, at.second )];
                            if ( ( candidate->flags & owned ) != 0 ) {
                                at = candidate->owner;
                                candidate = &_search[_grid.index( at.first, at.second )];
                            }
                            if ( ( candidate->flags & ( closed | notFit ) ) == 0 && ( !found || candidate->cost < bestCost ) ) {
                                found = true;
                                bestCost = candidate->cost;
                                best = at;
                                if ( bestCost == 0 )
                                    break;
                            }
                        }
                    if ( _search[_grid.index( best.first, best.second )].cost != 0 ) {
                        target = best;
                        return true;
                    }
                }
            return false;
        }

        Battlefield::BattleRandom _random;
        Grid _grid;
        std::vector<int32_t> _terrain;
        std::vector<bool> _edge;
        std::vector<bool> _offArea; // K9: off the battle area (no 0x10) - a ship deck mask of 2 or 0xFF
        bool _sea{ false };
        // C16a: a siege - the castle row (battlefield +0x64), the gate's cell and how many of _placed are castle pieces.
        bool _siege{ false };
        int32_t _castleRow{ 0 };
        std::pair<int32_t, int32_t> _gate{ -1, -1 };
        size_t _castlePieces{ 0 };
        std::vector<Cell> _cells;
        std::deque<std::pair<int32_t, int32_t>> _queue;
        std::vector<CombatObstacles::Obstacle> _placed;
        std::vector<bool> _removed;
        std::vector<std::vector<size_t>> _objectsOn;
        std::vector<Record> _search;
        std::vector<Step> _heap;
    };

    const AdvObject::Model * combatModel( const std::string & resource )
    {
        static std::map<std::string, std::unique_ptr<AdvObject::Model>> cache;
        const auto found = cache.find( resource );
        if ( found != cache.end() )
            return found->second.get();
        std::unique_ptr<AdvObject::Model> model;
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        if ( !data.empty() ) {
            auto candidate = std::make_unique<AdvObject::Model>();
            AdvObject::CombatHeader header;
            std::string error;
            if ( AdvObject::parseCombat( data, header, *candidate, error ) )
                model = std::move( candidate );
        }
        const AdvObject::Model * result = model.get();
        cache.emplace( resource, std::move( model ) );
        return result;
    }

    void drawImage( TerrainRaster::Surface & surface, const AdvObject::Image & image, const int32_t left, const int32_t top, const int32_t opacity = 15 )
    {
        const int32_t x0 = std::max( -left, 0 ), y0 = std::max( -top, 0 );
        const int32_t x1 = std::min( image.width, surface.width - left ), y1 = std::min( image.height, surface.height - top );
        for ( int32_t y = y0; y < y1; ++y ) {
            const size_t row = static_cast<size_t>( y ) * static_cast<size_t>( image.width );
            uint16_t * out = surface.pixels.data() + static_cast<size_t>( top + y ) * static_cast<size_t>( surface.width ) + left;
            for ( int32_t x = x0; x < x1; ++x ) {
                const uint8_t a = static_cast<uint8_t>( image.alpha[row + static_cast<size_t>( x )] * opacity / 15 );
                if ( a == 0 )
                    continue;
                const uint16_t color = image.color[row + static_cast<size_t>( x )];
                out[x] = a >= 15 ? color : TerrainRaster::blendAlpha4( out[x], color, a );
            }
        }
    }
}

namespace CombatObstacles
{
    Placement place( const Battlefield::Field & field, const uint32_t seed )
    {
        // K9: the battle's deck mask, for every later question about blocked cells (edgeCell).
        presetCellsNow() = field.presetCells;
        bridgeNow() = field.bridge;
        if ( field.map.levels.empty() || catalog().empty() )
            return {};
        Placer placer( field, seed );
        return placer.run();
    }

    const std::vector<std::pair<int32_t, int32_t>> & gridRows()
    {
        static const Grid grid;
        return grid.rows;
    }

    bool insideGrid( const int32_t row, const int32_t col )
    {
        const auto & rows = gridRows();
        return row >= 0 && row < static_cast<int32_t>( rows.size() ) && col >= rows[static_cast<size_t>( row )].first && col < rows[static_cast<size_t>( row )].second;
    }

    bool edgeCell( const int32_t row, const int32_t col )
    {
        if ( !insideGrid( row, col ) )
            return false;
        const auto [first, last] = gridRows()[static_cast<size_t>( row )];
        if ( col == first || col == last - 1 || row + col < 55 )
            return true;
        // K9: a ship battle's deck mask - 0xFF blocked (2 is off the battle area but walkable: the boarding planks and the deck by the rail).
        static const Grid grid;
        const std::vector<uint8_t> & preset = presetCellsNow();
        const size_t at = grid.index( row, col );
        return at < preset.size() && ( preset[at] == 0xFF || ( bridgeNow() && preset[at] == 0 ) );
    }

    std::vector<uint8_t> footprint( const int32_t size )
    {
        return disk( size );
    }

    std::vector<std::pair<int32_t, int32_t>> cellsOf( const Obstacle & obstacle )
    {
        std::vector<std::pair<int32_t, int32_t>> cells;
        if ( obstacle.x16 >= 0 ) {
            const int32_t r1 = ( obstacle.x16 + obstacle.width * 16 + 15 ) >> 4, c1 = ( obstacle.y16 + obstacle.height * 16 + 15 ) >> 4;
            for ( int32_t r = obstacle.x16 >> 4; r < r1; ++r )
                for ( int32_t c = obstacle.y16 >> 4; c < c1; ++c )
                    if ( insideGrid( r, c ) )
                        cells.emplace_back( r, c );
            return cells;
        }
        const std::vector<uint8_t> mask = disk( obstacle.width );
        for ( int32_t i = 0; i < obstacle.width; ++i )
            for ( int32_t j = 0; j < obstacle.width; ++j )
                if ( mask[static_cast<size_t>( i * obstacle.width + j )] && insideGrid( obstacle.row + i, obstacle.col + j ) )
                    cells.emplace_back( obstacle.row + i, obstacle.col + j );
        return cells;
    }

    int32_t obstacleType( const AdvObject::CombatHeader & header )
    {
        // FUN_00606AA0: a type name other than the type's own names the type.
        const int32_t type = std::clamp( header.type, 0, typeCount - 1 );
        if ( !sameNoCase( header.typeName, typeNames[static_cast<size_t>( type )] ) ) {
            const int32_t named = typeOf( header.typeName );
            if ( named >= 0 )
                return named;
        }
        return type;
    }

    int32_t heightAt( const Battlefield::Field & field, const int32_t x, const int32_t y )
    {
        if ( field.map.vertices.empty() )
            return field.viewRaise;
        // FUN_00563580: the combat grid's vertices - the ground's on the even ones, the rounded mean of
        // the two or four around them on the others.
        const H4Map::VertexGrid & ground = field.map.vertices.front();
        const auto vertex = [&ground]( const int32_t vx, const int32_t vy ) {
            const int32_t i = vx >> 1, j = vy >> 1;
            if ( ( vx & 1 ) == 0 && ( vy & 1 ) == 0 )
                return ground.height( i, j );
            if ( ( vx & 1 ) == 0 )
                return ( ground.height( i, j ) + ground.height( i, j + 1 ) + 1 ) / 2;
            if ( ( vy & 1 ) == 0 )
                return ( ground.height( i, j ) + ground.height( i + 1, j ) + 1 ) / 2;
            return ( ground.height( i, j ) + ground.height( i, j + 1 ) + ground.height( i + 1, j ) + ground.height( i + 1, j + 1 ) + 2 ) >> 2;
        };
        // FUN_005632E0: bilinear within the point's cell.
        const int32_t cx = x >> 4, cy = y >> 4;
        if ( !insideGrid( cx, cy ) )
            return field.viewRaise;
        const int32_t fx = x & 15, fy = y & 15;
        const int32_t top = ( vertex( cx + 1, cy ) - vertex( cx, cy ) ) * fx / 16 + vertex( cx, cy );
        const int32_t bottom = ( vertex( cx + 1, cy + 1 ) - vertex( cx, cy + 1 ) ) * fx / 16 + vertex( cx, cy + 1 );
        return ( bottom - top ) * fy / 16 + top;
    }

    Sprite standing( const Battlefield::Field & field, const AdvObject::Model * model, const int32_t row, const int32_t col, const int32_t size )
    {
        return standingAt( field, model, row * 16, col * 16, size );
    }

    Sprite standingAt( const Battlefield::Field & field, const AdvObject::Model * model, const int32_t x16, const int32_t y16, const int32_t size )
    {
        // FUN_00562B90: standing at the footprint's centre; the point is the anchor cell's top corner.
        const int32_t centreX = x16 + size * 8, centreY = y16 + size * 8;
        Sprite sprite;
        sprite.model = model;
        sprite.x = y16 - x16 + Battlefield::fieldWidth / 2;
        sprite.y = ( x16 + y16 ) / 2 - ( gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - heightAt( field, centreX, centreY ) + field.viewRaise;
        sprite.depth = centreX + centreY;
        return sprite;
    }

    Sprite standingAt( const Battlefield::Field & field, const AdvObject::Model * model, const int32_t x16, const int32_t y16, const int32_t width, const int32_t height )
    {
        // 🟡 FUN_00562B90 with a width x height footprint: at its centre.
        const int32_t centreX = x16 + width * 8, centreY = y16 + height * 8;
        Sprite sprite;
        sprite.model = model;
        sprite.x = y16 - x16 + Battlefield::fieldWidth / 2;
        sprite.y = ( x16 + y16 ) / 2 - ( gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - heightAt( field, centreX, centreY ) + field.viewRaise;
        sprite.depth = centreX + centreY;
        return sprite;
    }

    const AdvObject::Model * objectModel( const std::string & resource )
    {
        return combatModel( resource );
    }

    std::vector<Sprite> sprites( const Battlefield::Field & field, const std::vector<Obstacle> & obstacles, int32_t & missing )
    {
        std::vector<Sprite> result;
        missing = 0;
        for ( const Obstacle & obstacle : obstacles ) {
            const AdvObject::Model * model = combatModel( obstacle.resource );
            if ( model == nullptr ) {
                ++missing;
                continue;
            }
            Sprite sprite = obstacle.x16 >= 0 ? standingAt( field, model, obstacle.x16, obstacle.y16, obstacle.width, obstacle.height )
                                              : standing( field, model, obstacle.row, obstacle.col, obstacle.width );
            sprite.flat = obstacle.flat;
            result.push_back( sprite );
        }
        return result;
    }

    void drawSprites( TerrainRaster::Surface & surface, std::vector<Sprite> sprites, const uint32_t timeMs )
    {
        // 🟡 The order: flat ones (cracks) on the ground first, then every shadow, then the rest back to
        // front by their centres.
        std::stable_sort( sprites.begin(), sprites.end(), []( const Sprite & a, const Sprite & b ) { return a.depth < b.depth; } );
        const auto drawPass = [&]( const bool flat, const bool shadows ) {
            for ( const Sprite & s : sprites ) {
                if ( s.flat != flat || s.model == nullptr )
                    continue;
                const std::vector<int32_t> & slots = shadows ? s.model->shadowImages : s.model->frameImages;
                const int32_t frame = s.frame >= 0 ? s.frame : s.model->frameCount() > 1 ? s.model->frameAt( timeMs, s.phase ) : 0;
                if ( frame < 0 || frame >= static_cast<int32_t>( slots.size() ) )
                    continue;
                const auto drawOne = [&]( const int32_t index ) {
                    if ( const AdvObject::Image * picture = s.model->image( index ) )
                        drawImage( surface, *picture, s.x + s.model->offsetX + picture->left, s.y + s.model->offsetY + picture->top, s.alpha );
                };
                drawOne( shadows ? s.model->baseShadow : s.model->baseFrame );
                drawOne( slots[static_cast<size_t>( frame )] );
            }
        };
        drawPass( true, false );
        drawPass( false, true );
        drawPass( false, false );
    }

    bool bounds( const Sprite & s, const uint32_t timeMs, int32_t & left, int32_t & top, int32_t & right, int32_t & bottom )
    {
        if ( s.model == nullptr )
            return false;
        const int32_t frame = s.frame >= 0 ? s.frame : s.model->frameCount() > 1 ? s.model->frameAt( timeMs, s.phase ) : 0;
        bool any = false;
        const auto add = [&]( const int32_t index ) {
            const AdvObject::Image * picture = index >= 0 ? s.model->image( index ) : nullptr;
            if ( picture == nullptr || picture->width <= 0 || picture->height <= 0 )
                return;
            const int32_t l = s.x + s.model->offsetX + picture->left, t = s.y + s.model->offsetY + picture->top;
            if ( !any ) {
                left = l;
                top = t;
                right = l + picture->width;
                bottom = t + picture->height;
                any = true;
                return;
            }
            left = std::min( left, l );
            top = std::min( top, t );
            right = std::max( right, l + picture->width );
            bottom = std::max( bottom, t + picture->height );
        };
        add( s.model->baseFrame );
        if ( frame >= 0 && frame < static_cast<int32_t>( s.model->frameImages.size() ) )
            add( s.model->frameImages[static_cast<size_t>( frame )] );
        return any;
    }

    int32_t draw( TerrainRaster::Surface & surface, const Battlefield::Field & field, const std::vector<Obstacle> & obstacles )
    {
        int32_t missing = 0;
        drawSprites( surface, sprites( field, obstacles, missing ), 0 );
        return missing;
    }
}
