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

#include "combat_battlefield.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <list>
#include <map>
#include <numeric>
#include <tuple>
#include <utility>
#include <vector>

#include "game_assets.h"
#include "h4d_file.h"
#include "terrain_renderer.h"
#include "terrain_transition_builder.h"

namespace
{
    constexpr int32_t cellHeight = 32; // the geometry's half-width; cells are 64x32 diamonds
    constexpr int32_t baseHeight = 30; // every vertex starts 30 px up (FUN_0062CE80)

    using TerrainTransitionBuilder::directions;
    using Battlefield::BattleRandom;

    // FUN_00884830: the base family (1 grass .. 8 subterranean, 0 water) of an adventure terrain -
    // rivers by their water, the magic ground as grass or lava.
    constexpr std::array<int32_t, 19> familyOf{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 4, 5, 1, 1, 1, 4, 4, 1, 1 };
    // DAT_009842E0, per family: the variant every cell gets, and the one FUN_0062C680 gives 15% of them.
    constexpr std::array<int32_t, 9> mainVariant{ 0, 1, 0, 1, 0, 0, 0, 0, 0 };
    constexpr std::array<int32_t, 9> otherVariant{ 0, 0, 0, 0, 0, 1, 0, 1, 1 };

    bool waterOrRiver( const int32_t type )
    {
        return type == 0 || type == 9 || type == 11;
    }

    // The adventure map around the battle.
    struct World
    {
        const H4Map::MapData & map;
        int32_t level;

        bool exists( const int32_t x, const int32_t y ) const
        {
            return level >= 0 && level < static_cast<int32_t>( map.levels.size() ) && map.levels[static_cast<size_t>( level )].at( x + 1, y + 1 ).exists;
        }

        int32_t type( const int32_t x, const int32_t y ) const
        {
            return map.levels[static_cast<size_t>( level )].at( x + 1, y + 1 ).terrainCode & 0x1F;
        }
    };

    using Histogram = std::array<int32_t, 9>;

    // FUN_0062C900: how much of each family lies under a one-tile window whose top corner is at
    // tile (x, y) plus (subX, subY) sixteenths. Water, the water and ice rivers and tiles off the map
    // take the most common family of the nearest ring of land around them.
    Histogram terrainUnder( const World & world, const int32_t x, const int32_t y, const int32_t subX, const int32_t subY )
    {
        Histogram histogram{};
        const int32_t ux = x * 16 + subX;
        const int32_t uy = y * 16 + subY;
        const int32_t x0 = ux >> 4, x1 = ( ux + 31 ) >> 4;
        const int32_t y0 = uy >> 4, y1 = ( uy + 31 ) >> 4;
        const int32_t firstWeightX = 16 - ( ux & 15 );
        const int32_t firstWeightY = 16 - ( uy & 15 );
        int32_t weightX = firstWeightX;
        for ( int32_t tx = x0; tx < x1; ++tx ) {
            int32_t weightY = firstWeightY;
            for ( int32_t ty = y0; ty < y1; ++ty ) {
                int32_t family = 0;
                if ( world.exists( tx, ty ) && !waterOrRiver( world.type( tx, ty ) ) ) {
                    family = familyOf[static_cast<size_t>( world.type( tx, ty ) )];
                }
                else {
                    Histogram around{};
                    int32_t found = 0;
                    for ( int32_t radius = 1; found == 0 && radius < 256; ++radius ) {
                        for ( int32_t dx = -radius; dx <= radius; ++dx )
                            for ( int32_t dy = -radius; dy <= radius; ++dy )
                                if ( world.exists( tx + dx, ty + dy ) && !waterOrRiver( world.type( tx + dx, ty + dy ) ) ) {
                                    ++around[static_cast<size_t>( familyOf[static_cast<size_t>( world.type( tx + dx, ty + dy ) )] )];
                                    ++found;
                                }
                    }
                    family = 1;
                    for ( int32_t f = 1; f < 9; ++f )
                        if ( around[static_cast<size_t>( family )] < around[static_cast<size_t>( f )] )
                            family = f;
                }
                histogram[static_cast<size_t>( family )] += weightX * weightY;
                weightY = ty + 2 == y1 ? 16 - ( firstWeightY & 15 ) : 16;
            }
            weightX = tx + 2 == x1 ? 16 - ( firstWeightX & 15 ) : 16;
        }
        return histogram;
    }

    // FUN_0062CC00: where to centre the field - on the battle tile, or, when a terrain border runs
    // through the battle tile or one next to it, on a random point of that border (in 1/80 tile).
    std::pair<int32_t, int32_t> borderShift( const World & world, const int32_t x, const int32_t y, BattleRandom & random )
    {
        const Histogram own = terrainUnder( world, x, y, 0, 0 );
        std::vector<std::pair<int32_t, int32_t>> candidates;
        for ( int32_t radius = 0; radius <= 1 && candidates.empty(); ++radius ) {
            for ( int32_t dx = -radius; dx <= radius; ++dx ) {
                for ( int32_t dy = -radius; dy <= radius; ++dy ) {
                    for ( size_t d = 0; d < 8; ++d ) {
                        const Histogram half = terrainUnder( world, x + dx, y + dy, directions[d].first * 8, directions[d].second * 8 );
                        // Only the first eight families are compared - a border with subterranean ground alone never counts.
                        if ( !std::equal( own.begin(), own.begin() + 8, half.begin() ) )
                            candidates.emplace_back( dx * 80 + directions[d].first * 25, dy * 80 + directions[d].second * 25 );
                    }
                }
            }
        }
        if ( candidates.empty() )
            return { 0, 0 };
        return candidates[static_cast<size_t>( random( 0, 0, 0x25 ) ) % candidates.size()];
    }

    // FUN_0062D760: (x, y) is water with a water neighbour flanked by land on both sides - a river
    // or a narrow channel.
    bool isRiverCrossing( const World & world, const int32_t x, const int32_t y )
    {
        if ( !waterOrRiver( world.type( x, y ) ) )
            return false;
        size_t direction = 0;
        int32_t tried = 0;
        for ( ; tried < 8; ++tried, direction = ( direction + 1 ) & 7 ) {
            const int32_t nx = x + directions[direction].first, ny = y + directions[direction].second;
            if ( !world.exists( nx, ny ) )
                return false;
            if ( waterOrRiver( world.type( nx, ny ) ) )
                break;
        }
        if ( tried == 8 )
            return false;
        const size_t after = ( direction + 1 ) & 7;
        const size_t before = ( after - 2 ) & 7;
        for ( const size_t side : { after, before } ) {
            const int32_t nx = x + directions[side].first, ny = y + directions[side].second;
            if ( !world.exists( nx, ny ) || waterOrRiver( world.type( nx, ny ) ) )
                return false;
        }
        return true;
    }

    struct Builder
    {
        int32_t n{ 0 };
        std::vector<std::pair<int32_t, int32_t>> rows; // tile columns per row
        std::vector<std::pair<int32_t, int32_t>> vertexRows; // FUN_0074E010: the corners of those tiles
        std::vector<TerrainTransitionBuilder::Cell> cells; // by row * n + column
        std::vector<int32_t> heights; // by row * (n + 1) + column, n + 1 rows

        bool tileExists( const int32_t x, const int32_t y ) const
        {
            return x >= 0 && x < n && y >= rows[static_cast<size_t>( x )].first && y < rows[static_cast<size_t>( x )].second;
        }

        bool vertexExists( const int32_t x, const int32_t y ) const
        {
            return x >= 0 && x <= n && y >= vertexRows[static_cast<size_t>( x )].first && y < vertexRows[static_cast<size_t>( x )].second;
        }

        TerrainTransitionBuilder::Cell & cell( const int32_t x, const int32_t y )
        {
            return cells[static_cast<size_t>( x ) * n + y];
        }

        int32_t & height( const int32_t x, const int32_t y )
        {
            return heights[static_cast<size_t>( x ) * ( n + 1 ) + y];
        }

        // FUN_0062C6C0: a rectangle of cells (clipped to the field) set to one terrain.
        void fill( const int32_t x, const int32_t y, const int32_t width, const int32_t height, const int32_t type, const int32_t variant )
        {
            for ( int32_t r = std::max( x, 0 ); r < std::min( x + width, n ); ++r )
                for ( int32_t c = std::max( y, rows[static_cast<size_t>( r )].first ); c < std::min( y + height, rows[static_cast<size_t>( r )].second ); ++c )
                    cell( r, c ) = { type, variant };
        }

        // FUN_0062C7A0: each cell of a 2x2 block takes a family at random, weighted by the histogram.
        void fillBlock( const int32_t x, const int32_t y, const Histogram & weights, BattleRandom & random )
        {
            const int32_t total = std::accumulate( weights.begin() + 1, weights.end(), 0 );
            for ( int32_t r = std::max( x, 0 ); r < std::min( x + 2, n ); ++r ) {
                for ( int32_t c = std::max( y, rows[static_cast<size_t>( r )].first ); c < std::min( y + 2, rows[static_cast<size_t>( r )].second ); ++c ) {
                    int32_t value = total > 0 ? random( r, c, 0x24 ) % total : 0;
                    int32_t family = 8;
                    while ( true ) {
                        value -= weights[static_cast<size_t>( family )];
                        if ( value < 0 )
                            break;
                        if ( --family <= 1 )
                            break;
                    }
                    cell( r, c ) = { family, mainVariant[static_cast<size_t>( family )] };
                }
            }
        }

        // FUN_0062BE40: the vertex halfway between two others, at their mean height, kept within 16 px
        // per vertex of the row's ends.
        void edgeMidpoint( const int32_t ax, const int32_t ay, const int32_t bx, const int32_t by )
        {
            const int32_t mx = ( ax + bx ) / 2, my = ( ay + by ) / 2;
            if ( !tileExists( mx, my ) )
                return;
            const int32_t room = std::min( vertexRows[static_cast<size_t>( mx )].second - my - 2, my - vertexRows[static_cast<size_t>( mx )].first - 2 );
            if ( room < 1 ) {
                height( mx, my ) = baseHeight;
                return;
            }
            const int32_t sum = ( tileExists( ax, ay ) ? height( ax, ay ) : baseHeight ) + ( tileExists( bx, by ) ? height( bx, by ) : baseHeight );
            height( mx, my ) = std::clamp( sum >> 1, baseHeight - room * 16, baseHeight + room * 16 );
        }

        // FUN_0062CE80: hills by midpoint subdivision. Every vertex starts at 30 (the last vertex
        // row stays 0: the loop only covers as many rows as there are tile rows); each rectangle sets
        // its edge midpoints and its centre, the centre with a random push of up to the rectangle's
        // amplitude (800, halved per level) - none on swamp, water or rivers - and every height stays
        // within 16 px per vertex of its corners and of the row's ends, and within 0..255.
        void hills( BattleRandom & random )
        {
            for ( int32_t r = 0; r < n; ++r )
                for ( int32_t c = vertexRows[static_cast<size_t>( r )].first; c < vertexRows[static_cast<size_t>( r )].second; ++c )
                    height( r, c ) = baseHeight;

            struct Area
            {
                int32_t x0, y0, x1, y1;
                double amplitude;
            };
            std::vector<Area> pending{ { 0, 0, n, n, 800.0 } };
            while ( !pending.empty() ) {
                const Area area = pending.back();
                pending.pop_back();
                const double childAmplitude = 0.5 * area.amplitude;
                int32_t spread = static_cast<int32_t>( area.amplitude );
                const int32_t mx = ( area.x0 + area.x1 ) / 2, my = ( area.y0 + area.y1 ) / 2;
                edgeMidpoint( area.x0, area.y0, area.x0, area.y1 );
                edgeMidpoint( area.x1, area.y0, area.x0, area.y0 );
                edgeMidpoint( area.x0, area.y1, area.x1, area.y1 );
                edgeMidpoint( area.x1, area.y1, area.x1, area.y0 );
                if ( mx != area.x0 && my != area.y0 && mx < n ) {
                    const auto [first, last] = vertexRows[static_cast<size_t>( mx )];
                    if ( first <= my && my < last ) {
                        const int32_t room = std::min( last - my - 2, my - first - 2 );
                        if ( room < 1 ) {
                            height( mx, my ) = baseHeight;
                        }
                        else {
                            int32_t low = baseHeight - room * 16, high = baseHeight + room * 16;
                            int32_t sum = 0;
                            // FUN_0062D450, per corner: its height, and the limits 16 px per vertex away from it.
                            for ( const auto & [cx, cy] : { std::pair{ area.x0, area.y0 }, std::pair{ area.x0, area.y1 }, std::pair{ area.x1, area.y0 },
                                                             std::pair{ area.x1, area.y1 } } ) {
                                const int32_t h = tileExists( cx, cy ) ? height( cx, cy ) : baseHeight;
                                const int32_t distance = std::max( std::abs( my - cy ), std::abs( mx - cx ) );
                                low = std::max( low, h - distance * 16 );
                                high = std::min( high, h + distance * 16 );
                                sum += h;
                            }
                            low = std::max( low, 0 );
                            high = std::min( high, 255 );
                            sum >>= 1;
                            spread = std::min( spread, high - low );
                            const int32_t type = tileExists( mx, my ) ? cell( mx, my ).type : -1;
                            const bool flat = type == 3 || type == 9 || type == 11 || type == 0;
                            if ( !flat && spread > 0 )
                                sum += random( mx, my, 0x26 ) % ( 2 * spread + 1 ) - spread;
                            height( mx, my ) = std::clamp( sum >> 1, low, high );
                        }
                    }
                }
                const auto add = [&pending, childAmplitude]( const int32_t x0, const int32_t y0, const int32_t x1, const int32_t y1 ) {
                    if ( x1 - x0 > 1 || y1 - y0 > 1 )
                        pending.push_back( { x0, y0, x1, y1, childAmplitude } );
                };
                add( area.x0, area.y0, mx, my );
                add( area.x0, my, mx, area.y1 );
                add( mx, my, area.x1, area.y1 );
                add( mx, area.y0, area.x1, my );
            }
        }

        // FUN_0062D4D0: a river from `from` to `to`: the straight line split in halves until the
        // steps are single cells, each halving pushed sideways at random by up to half its length;
        // every point of it a 2x2 block of river water.
        void river( std::pair<int32_t, int32_t> from, const std::pair<int32_t, int32_t> to, BattleRandom & random )
        {
            std::vector<std::pair<int32_t, int32_t>> targets{ to };
            std::vector<std::pair<int32_t, int32_t>> points;
            while ( !targets.empty() ) {
                const auto target = targets.back();
                const int32_t dx = target.first - from.first, dy = target.second - from.second;
                if ( std::abs( dy ) < 2 && std::abs( dx ) < 2 ) {
                    points.push_back( from );
                    from = target;
                    targets.pop_back();
                    continue;
                }
                int32_t hx = dx / 2, hy = dy / 2;
                const int32_t length = static_cast<int32_t>( std::sqrt( static_cast<double>( hx * hx + hy * hy ) ) );
                const int32_t limit = length / 2;
                const int32_t push = limit > 0 ? random( target.first, target.second, 0x2A ) % ( limit * 2 + 1 ) - limit : 0;
                if ( push != 0 ) {
                    const int32_t sideX = push * hy / length;
                    const int32_t sideY = push * hx / length;
                    hx -= sideX;
                    hy += sideY;
                }
                targets.emplace_back( from.first + hx, from.second + hy );
            }
            for ( const auto & [x, y] : points )
                fill( x, y, 2, 2, 9, 0 );
        }

        // FUN_00586060: sets a vertex and eases the slopes around it to at most 16 px (24 px
        // diagonally) per vertex.
        void flatten( const int32_t x, const int32_t y, const int32_t value )
        {
            if ( height( x, y ) == value )
                return;
            height( x, y ) = value;
            std::list<std::pair<int32_t, int32_t>> queue{ { x, y } };
            while ( !queue.empty() ) {
                const auto [cx, cy] = queue.front();
                queue.pop_front();
                const int32_t here = height( cx, cy );
                for ( size_t d = 0; d < 8; ++d ) {
                    const int32_t nx = cx + directions[d].first, ny = cy + directions[d].second;
                    if ( !vertexExists( nx, ny ) )
                        continue;
                    const int32_t difference = height( nx, ny ) - here;
                    const int32_t limit = ( ( d & 1 ) | 2 ) * 8;
                    if ( std::abs( difference ) > limit ) {
                        height( nx, ny ) = difference < 0 ? here - limit : here + limit;
                        queue.emplace_back( nx, ny );
                    }
                }
            }
        }

        // FUN_005862D0: the river's banks at the base height.
        void riverBanks()
        {
            for ( int32_t r = 0; r < n; ++r )
                for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c ) {
                    const int32_t type = cell( r, c ).type;
                    if ( type != 9 && type != 11 )
                        continue;
                    for ( int32_t dr = 0; dr < 2; ++dr )
                        for ( int32_t dc = 0; dc < 2; ++dc )
                            if ( tileExists( r + dr, c + dc ) )
                                flatten( r + dr, c + dc, baseHeight );
                }
        }

        // FUN_008C19F0: a point outside the field moved back inside the 1180x1024 rectangle.
        void pullInside( int32_t & x, int32_t & y ) const
        {
            const int32_t halfRows = ( n * 32 - Battlefield::fieldHeight ) / 2;
            const int32_t top = halfRows / 16 - 1;
            const int32_t across = y - x;
            if ( x + y < top ) {
                const int32_t step = ( top - ( x + y ) + 1 ) / 2;
                x += step;
                y += step;
            }
            else {
                const int32_t bottom = ( Battlefield::fieldHeight + 15 + halfRows ) / 16 - 1;
                if ( bottom < x + y ) {
                    const int32_t step = ( ( x + y ) - bottom + 1 ) / 2;
                    x -= step;
                    y -= step;
                }
            }
            const int32_t half = -( Battlefield::fieldWidth / 2 );
            const int32_t left = ( half - 31 ) / 32;
            const int32_t right = ( Battlefield::fieldWidth + 31 + half ) / 32;
            if ( across < left ) {
                const int32_t step = ( left - across + 1 ) / 2;
                x -= step;
                y += step;
            }
            else if ( across > right ) {
                const int32_t step = ( across - right + 1 ) / 2;
                x += step;
                y -= step;
            }
            x = std::clamp( x, 0, n - 1 );
            y = std::clamp( y, 0, n - 1 );
        }

        // FUN_008C1CC0: the neighbour of a cell in a direction; off the field, the nearest cell.
        TerrainTransitionBuilder::Cell neighbour( const int32_t x, const int32_t y, const size_t direction )
        {
            int32_t nx = x + directions[direction].first, ny = y + directions[direction].second;
            if ( !tileExists( nx, ny ) ) {
                pullInside( nx, ny );
                if ( !tileExists( nx, ny ) ) {
                    const auto [first, last] = rows[static_cast<size_t>( nx )];
                    if ( ny < first )
                        ny = first;
                    else if ( ny >= last )
                        ny = last - 1;
                }
            }
            return cell( nx, ny );
        }
    };
}

namespace Battlefield
{
    std::vector<std::pair<int32_t, int32_t>> gridRows( const int32_t width, const int32_t height, const int32_t h, int32_t n )
    {
        if ( n <= 0 )
            n = ( width + height * 2 - 1 + h * 2 ) / ( h * 2 );
        const int32_t a = ( n * h - height ) / 2;
        const int32_t b = ( h * 2 * n - width ) / 2 - ( h * 2 * n ) / 2;
        int32_t i4 = ( ( h - 1 ) + ( height + a ) * 2 ) / h;
        int32_t i10 = ( h * 2 - 1 + ( width + b ) * 2 ) / ( h * 2 ) + 1;
        const int32_t i3 = ( a * 2 ) / h - 1 - i4;
        const int32_t i11 = ( b * 2 - h * 2 + 1 ) / ( h * 2 ) - i10;
        std::vector<std::pair<int32_t, int32_t>> rows;
        for ( int32_t r = 0; r < n; ++r, ++i10, --i4 ) {
            int32_t first = i3 + i4;
            if ( first < 0 )
                first = std::max( i11 + i10, 0 );
            const int32_t last = n < i10 ? ( n < i4 ? n : i4 ) : i10;
            rows.emplace_back( first, last );
        }
        return rows;
    }

    // K9, t_battlefield_preset_map (FUN_00584930 / FUN_00584400 / FUN_0058E2E0): six ints (1, 1, 102 grid rows, 16, 1180, 1024), one
    // mask byte per combat-grid cell stored from the last row to the first, then a layers object whose "backdrop" image is the painted
    // field. Each mask is applied in turn (FUN_00562C80): 0 leaves a cell as it is.
    void loadPresets( const std::vector<std::string> & names, Field & field )
    {
        const std::vector<std::pair<int32_t, int32_t>> grid = gridRows( fieldWidth, fieldHeight, 16, 102 ); // the combat grid (COMBAT.md 9a)
        std::vector<int32_t> start;
        int32_t cells = 0;
        for ( const auto & [first, last] : grid ) {
            start.push_back( cells );
            cells += last - first;
        }
        field.presetCells.assign( static_cast<size_t>( cells ), 0 );
        for ( const std::string & name : names ) {
            const std::vector<uint8_t> data = Assets::getRawResource( name );
            const size_t maskEnd = 24 + static_cast<size_t>( cells );
            if ( data.size() < maskEnd || data[8] != grid.size() ) {
                std::cerr << "Battlefield preset " << name << " not found or not a 102-row grid" << std::endl;
                continue;
            }
            size_t at = 24;
            for ( int32_t r = static_cast<int32_t>( grid.size() ) - 1; r >= 0; --r )
                for ( int32_t c = grid[static_cast<size_t>( r )].first; c < grid[static_cast<size_t>( r )].second; ++c, ++at )
                    if ( data[at] != 0 )
                        field.presetCells[static_cast<size_t>( start[static_cast<size_t>( r )] + c - grid[static_cast<size_t>( r )].first )] = data[at];
            const std::vector<uint8_t> images( data.begin() + static_cast<std::ptrdiff_t>( maskEnd ), data.end() );
            for ( engine4heroes::Sprite & image : File::getImages( "layers." + name, images ) )
                field.backdrops.push_back( std::move( image ) );
        }
    }

    Field generate( const Site & site, const uint32_t seed )
    {
        Field field;
        Builder b;
        b.rows = gridRows( fieldWidth, fieldHeight, cellHeight );
        b.n = static_cast<int32_t>( b.rows.size() );
        const int32_t n = b.n;
        for ( int32_t x = 0; x <= n; ++x ) {
            const auto & below = b.rows[static_cast<size_t>( std::min( x, n - 1 ) )];
            const auto & above = b.rows[static_cast<size_t>( std::max( x - 1, 0 ) )];
            b.vertexRows.emplace_back( std::min( below.first, above.first ), std::max( below.second, above.second ) + 1 );
        }
        // FUN_00586960 / FUN_00586C00: every cell starts as grass, every vertex at 0.
        b.cells.assign( static_cast<size_t>( n ) * n, { 1, 0 } );
        b.heights.assign( static_cast<size_t>( n + 1 ) * ( n + 1 ), 0 );

        BattleRandom random( seed );
        // K9 (SKILLS.md 14), FUN_0062BF60: a ship battle (either army's ship alignment is not -1) generates no ground at all; the presets
        // FUN_0062AF00 loads are the field - painted ship decks (their "backdrop") with a combat-grid mask each. FUN_00561BC0 levels the
        // ground under the images at the base height (30) and FUN_00561C60 makes the rows between two ships river water; here the whole
        // ground is that flat water, showing only where no deck is painted.
        // C16f (COMBAT.md 30l, 8c): a bridge battle (the defender on a deck) over water (the battle tile water 0 or river 9) is that flat water
        // under the bridge preset; over land the ground is made as usual without a river or hills, the preset laid over it.
        bool waterBridge = false;
        if ( site.bridge && site.map != nullptr && static_cast<size_t>( site.level ) < site.map->levels.size() ) {
            const H4Map::Tile & under = site.map->levels[static_cast<size_t>( site.level )].at( site.x + 1, site.y + 1 );
            waterBridge = under.exists && ( ( under.terrainCode & 0x1F ) == 0 || ( under.terrainCode & 0x1F ) == 9 );
        }
        field.sea = !site.presets.empty() && !site.bridge;
        field.bridge = site.bridge;
        if ( field.sea || waterBridge ) {
            b.fill( 0, 0, n, n, 9, 0 );
            std::fill( b.heights.begin(), b.heights.end(), 30 );
            loadPresets( site.presets, field );
        }
        else if ( site.map != nullptr ) {
            const World world{ *site.map, site.level };
            // FUN_0062BF60: the field covers 0.625 of an adventure tile around the battle tile's top
            // corner (128 units a tile, 80 per cell row): every 2x2 block of cells takes the terrain
            // under the matching point, in sixteenths of a tile across a 16-unit band at 56..71 of each
            // tile, so a border shows as a blend.
            const auto [shiftX, shiftY] = borderShift( world, site.x, site.y, random );
            field.shiftX = shiftX;
            field.shiftY = shiftY;
            for ( int32_t r = 0; r < n; r += 2 ) {
                for ( int32_t c = b.rows[static_cast<size_t>( r )].first; c < b.rows[static_cast<size_t>( r )].second; c += 2 ) {
                    int32_t tx = ( ( r << 7 ) - ( n << 6 ) + 0x80 + ( shiftX << 7 ) ) / 80 + site.x * 128;
                    int32_t ty = ( ( c << 7 ) - ( n << 6 ) + 0x80 + ( shiftY << 7 ) ) / 80 + site.y * 128;
                    int32_t subX = ( tx & 0x7F ) - 0x38, subY = ( ty & 0x7F ) - 0x38;
                    tx >>= 7;
                    ty >>= 7;
                    if ( subY < 0 ) {
                        subY = 0;
                    }
                    else if ( subY > 15 ) {
                        ++ty;
                        subY = 0;
                    }
                    if ( subX < 0 ) {
                        subX = 0;
                    }
                    else if ( subX > 15 ) {
                        ++tx;
                        subX = 0;
                    }
                    b.fillBlock( r, c, terrainUnder( world, tx, ty, subX, subY ), random );
                }
            }
            // 15% of the cells take their family's other variant.
            for ( int32_t r = n - 1; r >= 0; --r )
                for ( int32_t c = b.rows[static_cast<size_t>( r )].first; c < b.rows[static_cast<size_t>( r )].second; ++c )
                    if ( random( r, c, 0x27 ) % 100 < 15 ) {
                        TerrainTransitionBuilder::Cell & cell = b.cell( r, c );
                        cell.variant = otherVariant[static_cast<size_t>( std::clamp( cell.type, 0, 8 ) )];
                    }

            // A river or channel next to the battle runs across the field, from a random row's
            // first cell to another's last (the second row at least a quarter of the field away
            // from the edge the first is near).
            // C16a: never in a battle against a town (FUN_0062BF60's third argument, battle +0xC4).
            for ( int32_t dx = -1; dx <= 1 && !field.river && !site.town && !site.bridge; ++dx )
                for ( int32_t dy = -1; dy <= 1 && !field.river; ++dy )
                    field.river = world.exists( site.x + dx, site.y + dy ) && isRiverCrossing( world, site.x + dx, site.y + dy );
            if ( field.river ) {
                const int32_t from = random( 0, 0, 0x28 ) % n;
                int32_t to;
                if ( from < n / 4 )
                    to = random( 0, 0, 0x29 ) % ( n - 1 - n / 4 + 1 ) + n / 4;
                else if ( from > n * 3 / 4 )
                    to = random( 0, 0, 0x29 ) % ( n * 3 / 4 + 1 );
                else
                    to = random( 0, 0, 0x29 ) % n;
                b.river( { from, b.rows[static_cast<size_t>( from )].first }, { to, b.rows[static_cast<size_t>( to )].second }, random );
            }
            if ( !site.bridge )
                b.hills( random );
            if ( field.river )
                b.riverBanks();
        }
        else {
            b.hills( random );
        }

        // C16f: a bridge over land - the bridge preset over the generated ground.
        if ( site.bridge && !waterBridge )
            loadPresets( site.presets, field );

        // C16a (COMBAT.md 30c), FUN_005617C0 with a layout, before the borders (FUN_00585C80): the ground cells under and around
        // every castle piece take the first cell of row 0's terrain (battlefield +0x50, FUN_00561BC0: the cells from x >> 5 to
        // (x + width * 16 + 31) >> 5, both ends taken, likewise y), and a citadel or castle has a moat - two rows of river water from
        // ground row (castle row + 1) / 2 (FUN_00561C60), their banks at the base height (FUN_005862D0).
        if ( !field.sea && site.castleLevel > 0 ) {
            field.castle = CombatSiege::castle( site.castleFaction, site.castleLevel );
            if ( !field.castle.empty() ) {
                const TerrainTransitionBuilder::Cell base = b.cell( 0, b.rows.front().first );
                for ( const CombatSiege::Piece & piece : field.castle.pieces )
                    for ( int32_t x = piece.x16 >> 5; x <= ( piece.x16 + piece.width * 16 + 31 ) >> 5; ++x )
                        for ( int32_t y = piece.y16 >> 5; y <= ( piece.y16 + piece.height * 16 + 31 ) >> 5; ++y )
                            if ( b.tileExists( x, y ) )
                                b.cell( x, y ) = base;
                if ( field.castle.level > 1 ) {
                    const int32_t first = ( field.castle.row + 1 ) >> 1;
                    for ( int32_t r = std::max( first, 0 ); r < std::min( first + 2, b.n ); ++r )
                        for ( int32_t c = b.rows[static_cast<size_t>( r )].first; c < b.rows[static_cast<size_t>( r )].second; ++c )
                            b.cell( r, c ) = { 9, 0 };
                    b.riverBanks();
                }
            }
        }

        // The field as a one-level map for the terrain renderer.
        H4Map::MapData & map = field.map;
        map.dimension = static_cast<uint16_t>( n );
        map.numLevels = 1;
        map.levels.emplace_back( n + 2 );
        map.vertices.emplace_back( n + 2 );
        H4Map::TileGrid & tiles = map.levels.front();
        // FUN_00585C80: the borders, by the map editor's calculator; its category rolls (the CRT's
        // rand()) come from the battle's seed here.
        uint32_t categorySeed = seed ^ 0x5DEECE6u;
        const auto categoryRandom = [&categorySeed]() {
            categorySeed = categorySeed * 0x343FD + 0x269EC3;
            return static_cast<int32_t>( ( categorySeed >> 16 ) & 0x7FFF );
        };
        for ( int32_t x = 0; x < n; ++x ) {
            for ( int32_t y = b.rows[static_cast<size_t>( x )].first; y < b.rows[static_cast<size_t>( x )].second; ++y ) {
                const TerrainTransitionBuilder::Cell own = b.cell( x, y );
                std::array<TerrainTransitionBuilder::Cell, 8> around;
                for ( size_t d = 0; d < 8; ++d )
                    around[d] = b.neighbour( x, y, d );
                H4Map::Tile & tile = tiles.at( x + 1, y + 1 );
                tile.exists = true;
                tile.terrainCode = static_cast<int16_t>( own.type | own.variant << 8 );
                tile.boundaries = TerrainTransitionBuilder::build( own, around, categoryRandom );
                ++field.cells[static_cast<size_t>( std::clamp( own.type, 0, 18 ) )];
            }
        }
        field.viewRaise = b.height( 0, b.vertexRows.front().first );
        // FUN_00585F40: the vertex light from the slopes along each row.
        for ( int32_t x = 0; x <= n; ++x ) {
            const auto [first, last] = b.vertexRows[static_cast<size_t>( x )];
            for ( int32_t y = first; y < last; ++y ) {
                const int32_t previous = y > first ? b.height( x, y - 1 ) : -1;
                const int32_t next = y + 1 < last ? b.height( x, y + 1 ) : -1;
                map.vertices.front().set( x, y, b.height( x, y ), TerrainRaster::vertexLight( previous, b.height( x, y ), next ) );
            }
        }
        // The patch layers (FUN_00795CA0, seeded with rand()), in 4x4 blocks as on the adventure map.
        std::vector<std::pair<int, int>> spans( static_cast<size_t>( ( n + 3 ) / 4 ), { n, 0 } );
        for ( int32_t x = 0; x < n; ++x )
            for ( int32_t y = b.rows[static_cast<size_t>( x )].first; y < b.rows[static_cast<size_t>( x )].second; ++y ) {
                auto & span = spans[static_cast<size_t>( x / 4 )];
                span.first = std::min( span.first, y / 4 );
                span.second = std::max( span.second, y / 4 + 1 );
            }
        for ( auto & span : spans )
            if ( span.second == 0 )
                span = { 0, 0 };
        field.patches.build( seed * 0x343FD + 0x269EC3, spans, 1 );
        return field;
    }

    TerrainRaster::Surface render( const Field & field )
    {
        TerrainRaster::Surface surface;
        surface.resize( fieldWidth, fieldHeight );
        // FUN_0074DC90: tile (x, y) has its top corner at ((y - x) * 64 + 1180) / 2, ((x - 51 + y) * 32 + 1024) / 2 -
        // the adventure map's transform with the field's size as its origin.
        TerrainRenderer::Camera camera;
        camera.originX = fieldWidth;
        camera.originY = fieldHeight;
        camera.viewTop = -field.viewRaise;
        TerrainRenderer::render( surface, field.map, field.patches, 0, camera );
        // K9: a ship battle's painted decks over the water, at their place on the 1180x1024 field (4-bit alpha as the game's blend).
        for ( const engine4heroes::Sprite & backdrop : field.backdrops ) {
            const uint32_t * pixels = backdrop.image();
            for ( int32_t y = 0; y < backdrop.height(); ++y ) {
                const int32_t sy = backdrop.y() + y;
                if ( sy < 0 || sy >= surface.height )
                    continue;
                for ( int32_t x = 0; x < backdrop.width(); ++x ) {
                    const int32_t sx = backdrop.x() + x;
                    const uint32_t pixel = pixels[static_cast<size_t>( y ) * backdrop.width() + x];
                    const uint32_t alpha = pixel >> 24;
                    if ( sx < 0 || sx >= surface.width || alpha == 0 )
                        continue;
                    uint16_t & target = surface.pixels[static_cast<size_t>( sy ) * surface.width + sx];
                    const uint16_t colour = TerrainRaster::toRgb565( static_cast<uint8_t>( pixel ), static_cast<uint8_t>( pixel >> 8 ), static_cast<uint8_t>( pixel >> 16 ) );
                    target = alpha >= 0xF0 ? colour : TerrainRaster::blendAlpha4( target, colour, alpha >> 4 );
                }
            }
        }
        return surface;
    }

    void downscale( const TerrainRaster::Surface & source, TerrainRaster::Surface & destination )
    {
        if ( source.width <= 0 || source.height <= 0 || destination.width <= 0 || destination.height <= 0 )
            return;
        // Both sizes in units of their greatest common divisor: a source pixel is `unitX` units wide
        // and a destination pixel `spanX`, and each destination pixel is the sum of the source pixels
        // weighted by how many units of it they cover, divided by its area (truncated, per channel,
        // on the 8-bit channels of the 16-bit colour).
        const int32_t gx = std::gcd( source.width, destination.width );
        const int32_t gy = std::gcd( source.height, destination.height );
        const int64_t unitX = destination.width / gx, spanX = source.width / gx;
        const int64_t unitY = destination.height / gy, spanY = source.height / gy;
        const int64_t area = spanX * spanY;

        // Per destination column, the source columns that reach it and with how many units.
        struct Share
        {
            int32_t source;
            int64_t units;
        };
        const auto shares = []( const int32_t sourceCount, const int32_t destinationCount, const int64_t unit, const int64_t span ) {
            std::vector<std::vector<Share>> result( static_cast<size_t>( destinationCount ) );
            for ( int32_t s = 0; s < sourceCount; ++s ) {
                const int64_t from = s * unit, to = from + unit;
                for ( int64_t d = from / span; d < destinationCount && d * span < to; ++d ) {
                    const int64_t overlap = std::min( to, ( d + 1 ) * span ) - std::max( from, d * span );
                    if ( overlap > 0 )
                        result[static_cast<size_t>( d )].push_back( { s, overlap } );
                }
            }
            return result;
        };
        const std::vector<std::vector<Share>> columns = shares( source.width, destination.width, unitX, spanX );
        const std::vector<std::vector<Share>> lines = shares( source.height, destination.height, unitY, spanY );

        for ( int32_t dy = 0; dy < destination.height; ++dy ) {
            for ( int32_t dx = 0; dx < destination.width; ++dx ) {
                int64_t red = 0, green = 0, blue = 0;
                for ( const Share & line : lines[static_cast<size_t>( dy )] ) {
                    const uint16_t * row = source.pixels.data() + static_cast<size_t>( line.source ) * source.width;
                    for ( const Share & column : columns[static_cast<size_t>( dx )] ) {
                        const uint16_t pixel = row[column.source];
                        const int64_t weight = line.units * column.units;
                        red += ( ( pixel >> 8 ) & 0xF8 ) * weight;
                        green += ( ( pixel >> 3 ) & 0xFC ) * weight;
                        blue += ( ( pixel << 3 ) & 0xF8 ) * weight;
                    }
                }
                destination.pixels[static_cast<size_t>( dy ) * destination.width + dx]
                    = static_cast<uint16_t>( ( ( red / area ) << 8 & 0xF800 ) | ( ( green / area ) << 3 & 0x07E0 ) | ( ( blue / area ) >> 3 ) );
            }
        }
    }
}
