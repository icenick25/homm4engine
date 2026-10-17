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

#include "combat_turns.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <string>

#include "adv_actor_model.h"
#include "adv_object_model.h"
#include "combat_effects.h"
#include "combat_melee.h"
#include "combat_siege.h"
#include "configuration.h"
#include "game_assets.h"
#include "terrain_transition_builder.h"

namespace
{
    constexpr uint32_t unreachable = std::numeric_limits<uint32_t>::max();

    // Cell indices of the combat grid, row by row.
    const std::vector<int32_t> & rowStarts()
    {
        static const std::vector<int32_t> starts = [] {
            std::vector<int32_t> result;
            int32_t total = 0;
            for ( const auto & [first, last] : CombatObstacles::gridRows() ) {
                result.push_back( total );
                total += last - first;
            }
            result.push_back( total );
            return result;
        }();
        return starts;
    }

    int32_t cellCount()
    {
        return rowStarts().back();
    }

    using CombatTurns::alive;
    using CombatTurns::turnKey;

    // FUN_005F6F70 / FUN_005ED400: a spent retaliation's mark is 3,000,000 below the key it was spent at until
    // the next round.
    constexpr int32_t retaliationRound = 3000000;

    // The 16-bit colour in TerrainRaster's RGB565.
    uint16_t rgb( const int32_t r, const int32_t g, const int32_t b )
    {
        return TerrainRaster::toRgb565( static_cast<uint8_t>( r ), static_cast<uint8_t>( g ), static_cast<uint8_t>( b ) );
    }

    // A point of the field in 1/16 cell on the 1180x1024 surface, raised by the ground.
    std::pair<int32_t, int32_t> screenPoint( const Battlefield::Field & field, const int32_t x16, const int32_t y16 )
    {
        return { y16 - x16 + Battlefield::fieldWidth / 2, ( x16 + y16 ) / 2 - ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2
                                                              - CombatObstacles::heightAt( field, x16, y16 ) + field.viewRaise };
    }

    // One cell's diamond, following the ground, blended with `colour` at `alpha` (0..15).
    void tintCell( TerrainRaster::Surface & surface, const Battlefield::Field & field, const int32_t row, const int32_t col, const uint16_t colour,
                   const int32_t alpha )
    {
        const std::array<std::pair<int32_t, int32_t>, 4> corners{ screenPoint( field, row * 16, col * 16 ), screenPoint( field, row * 16, col * 16 + 16 ),
                                                                  screenPoint( field, row * 16 + 16, col * 16 + 16 ), screenPoint( field, row * 16 + 16, col * 16 ) };
        int32_t top = surface.height, bottom = -1;
        for ( const auto & corner : corners ) {
            top = std::min( top, corner.second );
            bottom = std::max( bottom, corner.second );
        }
        top = std::max( top, 0 );
        bottom = std::min( bottom, surface.height - 1 );
        for ( int32_t y = top; y <= bottom; ++y ) {
            // The span the four edges give this row (pixel centres).
            double left = 1e9, right = -1e9;
            const double sample = y + 0.5;
            for ( size_t i = 0; i < 4; ++i ) {
                const auto & a = corners[i];
                const auto & b = corners[( i + 1 ) % 4];
                if ( ( sample < a.second && sample < b.second ) || ( sample >= a.second && sample >= b.second ) )
                    continue;
                const double x = a.first + ( sample - a.second ) * ( b.first - a.first ) / static_cast<double>( b.second - a.second );
                left = std::min( left, x );
                right = std::max( right, x );
            }
            if ( left > right )
                continue;
            const int32_t from = std::max( 0, static_cast<int32_t>( std::ceil( left - 0.5 ) ) );
            const int32_t to = std::min( surface.width - 1, static_cast<int32_t>( std::ceil( right - 0.5 ) ) - 1 );
            uint16_t * line = surface.pixels.data() + static_cast<size_t>( y ) * static_cast<size_t>( surface.width );
            for ( int32_t x = from; x <= to; ++x )
                line[x] = TerrainRaster::blendAlpha4( line[x], colour, static_cast<uint32_t>( alpha ) );
        }
    }

    // table.combat_grid_colors (FUN_005FEE40): per terrain family the alpha and the odd / even squares.
    struct GridColours
    {
        int32_t alpha{ 0 };
        std::array<bool, 2> clear{ true, true };
        std::array<uint16_t, 2> colour{};
    };

    const std::array<GridColours, 9> & gridColours()
    {
        static const std::array<GridColours, 9> table = [] {
            std::array<GridColours, 9> result{};
            const std::vector<uint8_t> data = Assets::getRawResource( "table.combat_grid_colors.h4d" );
            size_t at = 4;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int32_t value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            const uint32_t rows = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
            static constexpr std::array<const char *, 9> families{ "water", "grass", "rough", "swamp", "volcanic", "snow", "sand", "dirt", "subterranean" };
            for ( uint32_t r = 0; r < rows && at < data.size(); ++r ) {
                const int32_t count = u16();
                std::vector<std::string> cells;
                for ( int32_t c = 0; c < count; ++c ) {
                    const int32_t length = u16();
                    if ( at + static_cast<size_t>( length ) > data.size() )
                        return result;
                    std::string cell( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                    std::transform( cell.begin(), cell.end(), cell.begin(), []( const unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
                    cells.push_back( std::move( cell ) );
                    at += static_cast<size_t>( length );
                }
                if ( cells.size() < 10 )
                    continue;
                const auto found = std::find( families.begin(), families.end(), cells[0] );
                if ( found == families.end() )
                    continue;
                GridColours & entry = result[static_cast<size_t>( found - families.begin() )];
                entry.alpha = std::atoi( cells[1].c_str() );
                for ( size_t square = 0; square < 2; ++square ) {
                    const size_t base = 2 + square * 4;
                    entry.clear[square] = cells[base] == "yes";
                    entry.colour[square] = rgb( std::atoi( cells[base + 1].c_str() ), std::atoi( cells[base + 2].c_str() ), std::atoi( cells[base + 3].c_str() ) );
                }
            }
            return result;
        }();
        return table;
    }
}

namespace CombatTurns
{
    int32_t frameMs( const int32_t fps )
    {
        return std::max( 1, 100000 / ( std::max( fps, 1 ) * std::max( Configuration::instance().combatSpeedPercent(), 1 ) ) );
    }

    uint32_t scaled( const uint32_t ms )
    {
        return std::max<uint32_t>( 1, ms * 100 / static_cast<uint32_t>( std::max( Configuration::instance().combatSpeedPercent(), 1 ) ) );
    }

    bool flies( const CombatArmies::Figure & figure )
    {
        return !figure.hasEffect( CombatEffects::BIND_FLYER ) && ( figure.stack.flying || figure.hasEffect( 0x2E ) );
    }

    bool teleports( const CombatArmies::Figure & figure )
    {
        return CombatMelee::hasAbility( figure, "teleport" );
    }

    int32_t cellIndex( const int32_t row, const int32_t col )
    {
        if ( !CombatObstacles::insideGrid( row, col ) )
            return -1;
        return rowStarts()[static_cast<size_t>( row )] + col - CombatObstacles::gridRows()[static_cast<size_t>( row )].first;
    }

    int32_t nextFigure( const CombatArmies::Armies & armies, const int32_t lastSide )
    {
        int32_t best = -1;
        for ( size_t i = 0; i < armies.figures.size(); ++i ) {
            const CombatArmies::Figure & candidate = armies.figures[i];
            if ( !alive( candidate ) || candidate.acted )
                continue;
            if ( best < 0 ) {
                best = static_cast<int32_t>( i );
                continue;
            }
            const CombatArmies::Figure & current = armies.figures[static_cast<size_t>( best )];
            const int32_t a = turnKey( candidate ), b = turnKey( current );
            if ( a > b || ( a == b && candidate.side != current.side && candidate.side != lastSide ) )
                best = static_cast<int32_t>( i );
        }
        return best;
    }

    int32_t turnKey( const CombatArmies::Figure & figure )
    {
        int32_t key = CombatEffects::speed( figure ) + ( figure.froze ? 0 : 1000 ); // C10e: the speed the effects leave it
        if ( figure.moraleChecked ? figure.goodMorale : figure.moraleRoll < morale( figure ) )
            key += 1000;
        return figure.waited ? -key : key;
    }

    int32_t morale( const CombatArmies::Figure & figure )
    {
        if ( figure.froze )
            return -10;
        if ( figure.goodMorale )
            return 10;
        // C10e, FUN_005F0020: Sorrow -10 and Mirth 10 first; Morale +5 and Despair -10 add to the stack's own.
        bool fixed = false;
        const int32_t spells = CombatEffects::morale( figure, fixed );
        if ( fixed )
            return spells;
        if ( figure.stack.moraleImmune )
            return 0;
        return std::clamp( figure.stack.morale + spells, -10, 10 );
    }

    int32_t luck( const CombatArmies::Figure & figure )
    {
        // C10e, FUN_005EFF50: Fortune 10, Misfortune -10.
        bool fixed = false;
        const int32_t spells = CombatEffects::luck( figure, fixed );
        if ( fixed )
            return spells;
        return std::clamp( figure.stack.luck, -10, 10 );
    }

    int32_t checkMorale( CombatArmies::Figure & figure )
    {
        if ( figure.moraleChecked )
            return 0;
        figure.moraleChecked = true;
        const int32_t value = morale( figure );
        if ( 9 - figure.moraleRoll < -value ) {
            figure.froze = true;
            return 1;
        }
        if ( figure.moraleRoll < value ) {
            figure.goodMorale = true;
            return 2;
        }
        return 0;
    }

    bool alive( const CombatArmies::Figure & figure )
    {
        return figure.stack.count > 0;
    }

    void newRound( CombatArmies::Armies & armies, Battlefield::BattleRandom & random )
    {
        for ( CombatArmies::Figure & figure : armies.figures ) {
            figure.moraleRoll = random( 0, figure.id, 0x1C ) % 10;
            figure.moraleChecked = false;
            figure.froze = false;
            figure.goodMorale = false;
            figure.acted = false;
            figure.waited = false;
            figure.poisonedThisRound = false; // C10c: +0xB69
            figure.regenerated = false; // C10d: +0xA4D
            if ( figure.retaliated )
                figure.retaliationMark += retaliationRound;
        }
    }

    void activate( CombatArmies::Armies & armies, const size_t figure )
    {
        const int32_t key = turnKey( armies.figures[figure] );
        for ( CombatArmies::Figure & other : armies.figures )
            if ( other.retaliated && key <= other.retaliationMark )
                other.retaliated = false;
        // Its Defend ends as its turn begins (+0xA38 cleared, COMBAT.md 14c).
        armies.figures[figure].defending = false;
    }

    bool Reach::reachable( const int32_t row, const int32_t col ) const
    {
        const int32_t at = cellIndex( row, col );
        return at >= 0 && static_cast<size_t>( at ) < cost.size() && cost[static_cast<size_t>( at )] <= static_cast<uint32_t>( movement )
               && standable[static_cast<size_t>( at )];
    }

    std::vector<Cell> Reach::path( const int32_t row, const int32_t col ) const
    {
        return reachable( row, col ) ? pathLater( row, col ) : std::vector<Cell>{};
    }

    bool Reach::reachableLater( const int32_t row, const int32_t col ) const
    {
        const int32_t at = cellIndex( row, col );
        return at >= 0 && static_cast<size_t>( at ) < cost.size() && cost[static_cast<size_t>( at )] != unreachable && standable[static_cast<size_t>( at )];
    }

    int32_t Reach::turnsTo( const int32_t row, const int32_t col ) const
    {
        const std::vector<Cell> way = pathLater( row, col );
        if ( way.empty() )
            return -1;
        if ( way.size() == 1 )
            return 1;
        uint32_t base = 0;
        int32_t turns = 0;
        size_t reached = 0;
        do {
            ++turns;
            size_t farthest = reached;
            for ( size_t i = way.size(); i-- > reached + 1; ) {
                const size_t at = static_cast<size_t>( cellIndex( way[i].first, way[i].second ) );
                if ( cost[at] <= base + static_cast<uint32_t>( std::max( movement, 0 ) ) && standable[at] ) {
                    farthest = i;
                    break;
                }
            }
            if ( farthest == reached || farthest + 1 == way.size() )
                break;
            reached = farthest;
            base = cost[static_cast<size_t>( cellIndex( way[reached].first, way[reached].second ) )];
        } while ( turns < 4 );
        return turns;
    }

    std::vector<Cell> Reach::thisTurn( const int32_t row, const int32_t col ) const
    {
        std::vector<Cell> way = pathLater( row, col );
        while ( way.size() > 1 ) {
            const size_t at = static_cast<size_t>( cellIndex( way.back().first, way.back().second ) );
            if ( cost[at] <= static_cast<uint32_t>( std::max( movement, 0 ) ) && standable[at] )
                break;
            way.pop_back();
        }
        return way;
    }

    std::vector<Cell> Reach::pathLater( const int32_t row, const int32_t col ) const
    {
        std::vector<Cell> result;
        if ( !reachableLater( row, col ) )
            return result;
        const auto & rows = CombatObstacles::gridRows();
        int32_t at = cellIndex( row, col );
        while ( at >= 0 ) {
            int32_t r = 0;
            while ( rowStarts()[static_cast<size_t>( r ) + 1] <= at )
                ++r;
            result.emplace_back( r, at - rowStarts()[static_cast<size_t>( r )] + rows[static_cast<size_t>( r )].first );
            at = previous[static_cast<size_t>( at )];
        }
        std::reverse( result.begin(), result.end() );
        return result;
    }

    std::vector<bool> quicksandCells;

    void setQuicksand( const std::vector<bool> & cells )
    {
        quicksandCells = cells;
    }

    bool quicksandAt( const int32_t row, const int32_t col )
    {
        const int32_t at = cellIndex( row, col );
        return at >= 0 && static_cast<size_t>( at ) < quicksandCells.size() && quicksandCells[static_cast<size_t>( at )];
    }

    Reach search( const CombatArmies::Armies & armies, const size_t figureIndex, const std::vector<CombatObstacles::Obstacle> & obstacles )
    {
        Reach reach;
        reach.figure = static_cast<int32_t>( figureIndex );
        const CombatArmies::Figure & mover = armies.figures[figureIndex];
        reach.movement = CombatEffects::movement( mover ); // C10e
        const size_t count = static_cast<size_t>( cellCount() );
        reach.cost.assign( count, unreachable );
        reach.previous.assign( count, -1 );
        reach.standable.assign( count, false );

        // FUN_0060CC00: the cells taken - the blocked ones (9a), under blocking obstacles and under the other
        // living stacks.
        std::vector<bool> taken( count, false );
        const auto & rows = CombatObstacles::gridRows();
        for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
            for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c )
                taken[static_cast<size_t>( cellIndex( r, c ) )] = CombatObstacles::edgeCell( r, c );
        const auto takeFootprint = [&taken]( const int32_t row, const int32_t col, const int32_t size ) {
            const std::vector<uint8_t> mask = CombatObstacles::footprint( size );
            for ( int32_t i = 0; i < size; ++i )
                for ( int32_t j = 0; j < size; ++j )
                    if ( mask[static_cast<size_t>( i * size + j )] ) {
                        const int32_t at = cellIndex( row + i, col + j );
                        if ( at >= 0 )
                            taken[static_cast<size_t>( at )] = true;
                    }
        };
        // C16b (COMBAT.md 30h), FUN_0060CC00: the closed gate (type 34) stops only the attackers - a defender's walk opens it (a broken
        // gate blocks nobody: its art is not blocking). An open gate - held by a defender standing in it - lets everyone through.
        for ( const CombatObstacles::Obstacle & obstacle : obstacles )
            if ( obstacle.blocking && !obstacle.flat
                 && !( obstacle.type == 34 && ( armies.figures[figureIndex].side == 1 || !CombatSiege::gateClosed() ) ) )
                for ( const auto & [r, c] : CombatObstacles::cellsOf( obstacle ) )
                    taken[static_cast<size_t>( cellIndex( r, c ) )] = true;
        for ( size_t i = 0; i < armies.figures.size(); ++i )
            if ( i != figureIndex && alive( armies.figures[i] ) ) {
                // C16d, FUN_0060E4A0: a stack on a tower holds the whole tower.
                if ( armies.figures[i].raised ) {
                    const int32_t tower = CombatSiege::towerAt( armies.figures[i].row, armies.figures[i].col, armies.figures[i].size );
                    for ( const auto & [r, c] : CombatSiege::towerCells( tower ) )
                        if ( const int32_t at = cellIndex( r, c ); at >= 0 )
                            taken[static_cast<size_t>( at )] = true;
                }
                takeFootprint( armies.figures[i].row, armies.figures[i].col, armies.figures[i].size );
            }

        // C16d: the places where the mover would stand on an archer tower (FUN_0060E4A0's flag 0x20 for a free tower).
        std::vector<bool> onTower;
        for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
            for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c )
                if ( CombatSiege::towerAt( r, c, mover.size ) >= 0 ) {
                    if ( onTower.empty() )
                        onTower.assign( count, false );
                    onTower[static_cast<size_t>( cellIndex( r, c ) )] = true;
                }
        // Where the mover's disk fits.
        const std::vector<uint8_t> mask = CombatObstacles::footprint( mover.size );
        for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
            for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c ) {
                bool fits = true;
                for ( int32_t i = 0; i < mover.size && fits; ++i )
                    for ( int32_t j = 0; j < mover.size && fits; ++j )
                        if ( mask[static_cast<size_t>( i * mover.size + j )] ) {
                            const int32_t at = cellIndex( r + i, c + j );
                            fits = at >= 0 && !taken[static_cast<size_t>( at )];
                        }
                reach.standable[static_cast<size_t>( cellIndex( r, c ) )] = fits;
            }

        // FUN_0060D610: Dijkstra over the 8 directions, 100 a step, a corner step + half (c + c / 2); a walker only through places
        // it fits, a flier over anything (🟡 its own costs are not traced through). C10g: a teleporter (FUN_0060C700, +0x50) goes
        // over anything like a flier. Zones of control (FUN_00572370, not for a teleporter nor with ignore_zones_of_control): where
        // the mover's footprint lies over an enemy's - which only a flier crossing other stacks can do, and then only a flying
        // enemy counts (a walker: any) - every step that is not along the line between the two centres costs a quarter of the
        // mover's movement points more (before the corner's half).
        const bool crosses = flies( mover ) || teleports( mover );
        const bool zones = !teleports( mover ) && !CombatMelee::hasAbility( mover, "ignore_zones_of_control" );
        // FUN_0051EE00: the 45-degree sector (0..7) of a vector in rows / columns.
        const auto sector = []( const int32_t rows, const int32_t columns ) {
            const int32_t degrees = static_cast<int32_t>( std::atan2( static_cast<double>( columns ), static_cast<double>( -rows ) ) * 180.0 / 3.14159265358979 );
            return ( ( ( ( 360 - degrees ) % 360 ) * 2 + 45 ) / 90 ) & 7;
        };
        const auto zoneFlags = [&]( const int32_t r, const int32_t c ) {
            std::array<bool, 8> extra{};
            if ( !zones )
                return extra;
            bool any = false;
            for ( size_t i = 0; i < armies.figures.size(); ++i ) {
                const CombatArmies::Figure & other = armies.figures[i];
                if ( i == figureIndex || other.side == mover.side || !alive( other ) || ( flies( mover ) && !flies( other ) ) )
                    continue;
                const std::vector<uint8_t> otherMask = CombatObstacles::footprint( other.size );
                bool overlaps = false;
                for ( int32_t a = 0; a < mover.size && !overlaps; ++a )
                    for ( int32_t b = 0; b < mover.size && !overlaps; ++b ) {
                        if ( !mask[static_cast<size_t>( a * mover.size + b )] )
                            continue;
                        const int32_t i2 = r + a - other.row, j2 = c + b - other.col;
                        overlaps = i2 >= 0 && j2 >= 0 && i2 < other.size && j2 < other.size && otherMask[static_cast<size_t>( i2 * other.size + j2 )];
                    }
                if ( !overlaps )
                    continue;
                if ( !any ) {
                    extra.fill( true );
                    any = true;
                }
                const int32_t axis = sector( r * 16 + mover.size * 8 - ( other.row * 16 + other.size * 8 ), c * 16 + mover.size * 8 - ( other.col * 16 + other.size * 8 ) ) & 3;
                for ( size_t d = 0; d < 8; ++d )
                    if ( ( sector( TerrainTransitionBuilder::directions[d].first, TerrainTransitionBuilder::directions[d].second ) & 3 ) == axis )
                        extra[d] = false;
            }
            return extra;
        };
        const int32_t start = cellIndex( mover.row, mover.col );
        if ( start < 0 )
            return reach;
        using Entry = std::pair<uint32_t, int32_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        reach.cost[static_cast<size_t>( start )] = 0;
        queue.emplace( 0, start );
        std::vector<Cell> cells( count );
        for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
            for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c )
                cells[static_cast<size_t>( cellIndex( r, c ) )] = { r, c };
        while ( !queue.empty() ) {
            const auto [cost, at] = queue.top();
            queue.pop();
            if ( cost != reach.cost[static_cast<size_t>( at )] )
                continue;
            const auto [r, c] = cells[static_cast<size_t>( at )];
            const std::array<bool, 8> extra = zoneFlags( r, c );
            for ( size_t d = 0; d < 8; ++d ) {
                const int32_t next = cellIndex( r + TerrainTransitionBuilder::directions[d].first, c + TerrainTransitionBuilder::directions[d].second );
                if ( next < 0 || ( !crosses && !reach.standable[static_cast<size_t>( next )] ) )
                    continue;
                // C16d (COMBAT.md 30j), FUN_0060D610 with the tower flag 0x20: within a tower free; off it 400 when the move starts there,
                // else the whole movement (no way across a tower).
                uint32_t base = 100;
                if ( !onTower.empty() && onTower[static_cast<size_t>( at )] )
                    base = onTower[static_cast<size_t>( next )] ? 0 : cost == 0 ? 400 : static_cast<uint32_t>( std::max( reach.movement, 0 ) );
                uint32_t step = base + ( extra[d] ? static_cast<uint32_t>( std::max( reach.movement, 0 ) >> 2 ) : 0 );
                if ( ( d & 1 ) != 0 )
                    step += step >> 1;
                uint32_t total = cost + step;
                // S4e (COMBAT.md 28k): a walker whose footprint comes onto Quicksand there spends the rest of the turn's movement (its help: "a full
                // turn to move through"; 🟡 the original's own cost not traced).
                if ( !crosses && !quicksandCells.empty() && reach.movement > 0 ) {
                    bool sinks = false;
                    const auto [nr, nc] = cells[static_cast<size_t>( next )];
                    for ( int32_t i = 0; i < mover.size && !sinks; ++i )
                        for ( int32_t j = 0; j < mover.size && !sinks; ++j )
                            sinks = mask[static_cast<size_t>( i * mover.size + j )] && quicksandAt( nr + i, nc + j );
                    if ( sinks ) {
                        const uint32_t turn = static_cast<uint32_t>( reach.movement );
                        total = std::max( total, ( cost / turn + 1 ) * turn );
                    }
                }
                if ( total >= reach.cost[static_cast<size_t>( next )] ) // no movement limit: later turns too (FUN_005714A0)
                    continue;
                reach.cost[static_cast<size_t>( next )] = total;
                reach.previous[static_cast<size_t>( next )] = at;
                queue.emplace( total, next );
            }
        }
        return reach;
    }

    Cell pointAt( const Battlefield::Field & field, const int32_t fieldX, const int32_t fieldY )
    {
        // The inverse of the projection, a few times: first on the base height, then on the ground found there.
        int32_t z = field.viewRaise;
        Cell found{ -1, -1 };
        for ( int32_t pass = 0; pass < 3; ++pass ) {
            const int32_t sum = 2 * ( fieldY + ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2 + z - field.viewRaise );
            const int32_t difference = fieldX - Battlefield::fieldWidth / 2;
            const int32_t x16 = ( sum - difference ) / 2, y16 = ( sum + difference ) / 2;
            if ( x16 < 0 || y16 < 0 )
                return { -1, -1 };
            found = { x16, y16 };
            z = CombatObstacles::heightAt( field, x16, y16 );
        }
        return CombatObstacles::insideGrid( found.first / 16, found.second / 16 ) ? found : Cell{ -1, -1 };
    }

    Cell cellAt( const Battlefield::Field & field, const int32_t fieldX, const int32_t fieldY )
    {
        const Cell point = pointAt( field, fieldX, fieldY );
        return point.first < 0 ? point : Cell{ point.first / 16, point.second / 16 };
    }

    void drawShading( TerrainRaster::Surface & surface, const Battlefield::Field & field, const CombatArmies::Armies & armies, const Reach & reach )
    {
        if ( reach.figure < 0 )
            return;
        const CombatArmies::Figure & mover = armies.figures[static_cast<size_t>( reach.figure )];
        const std::vector<uint8_t> mask = CombatObstacles::footprint( mover.size );
        std::vector<bool> shaded( reach.cost.size(), false );
        const auto & rows = CombatObstacles::gridRows();
        for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
            for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c ) {
                const int32_t at = cellIndex( r, c );
                if ( !reach.reachable( r, c ) || reach.cost[static_cast<size_t>( at )] == 0 )
                    continue;
                for ( int32_t i = 0; i < mover.size; ++i )
                    for ( int32_t j = 0; j < mover.size; ++j ) {
                        const int32_t covered = mask[static_cast<size_t>( i * mover.size + j )] ? cellIndex( r + i, c + j ) : -1;
                        if ( covered >= 0 )
                            shaded[static_cast<size_t>( covered )] = true;
                    }
            }
        // 🟡 The overlay's alpha is not traced: half.
        const uint16_t colour = rgb( 50, 50, 200 );
        for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
            for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c )
                if ( shaded[static_cast<size_t>( cellIndex( r, c ) )] )
                    tintCell( surface, field, r, c, colour, 7 );
    }

    void drawGrid( TerrainRaster::Surface & surface, const Battlefield::Field & field, const int32_t family )
    {
        const GridColours & colours = gridColours()[static_cast<size_t>( std::clamp( family, 0, 8 ) )];
        const auto & rows = CombatObstacles::gridRows();
        for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
            for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c ) {
                const size_t square = static_cast<size_t>( ( r + c ) & 1 );
                if ( !colours.clear[square] && colours.alpha > 0 )
                    tintCell( surface, field, r, c, colours.colour[square], colours.alpha );
            }
    }

    Walk::Walk( const CombatArmies::Armies & armies, const size_t figure, std::vector<Cell> path, const uint32_t startMs )
        : _figure( static_cast<int32_t>( figure ) )
        , _path( std::move( path ) )
        , _start( startMs )
    {
        for ( size_t i = 1; i < _path.size(); ++i ) {
            const bool corner = _path[i].first != _path[i - 1].first && _path[i].second != _path[i - 1].second;
            _stepLength.push_back( corner ? 24 : 16 );
            _length += _stepLength.back();
        }
        // FUN_007DEC80: prewalk, n walk cycles, postwalk - each covering its distance from the creature's header.
        const CombatArmies::Figure & walker = armies.figures[figure];
        const AdvActor::Model * actor = AdvActor::combatModel( walker.stack.figure );
        const int32_t pre = actor != nullptr ? actor->prewalkDistance : 16;
        const int32_t cycle = actor != nullptr ? std::max( actor->walkDistance, 1 ) : 64;
        const int32_t post = actor != nullptr ? actor->postwalkDistance : 16;
        const auto phase = [&]( const char * action, const int32_t distance ) {
            const AdvActor::ActionGroup * group = actor != nullptr ? actor->group( action ) : nullptr;
            CombatArmies::Figure probe = walker;
            probe.action = action;
            const AdvObject::Model * model = group != nullptr ? CombatArmies::poseModel( probe ) : nullptr;
            if ( model == nullptr || model->frameCount() <= 0 )
                return;
            // FUN_007DE2A0 / FUN_007DEDD0: 100000 / (fps x the combat speed %) ms a frame.
            _phases.push_back( { action, model->frameCount(), frameMs( group->fps ), distance } );
        };
        // C10g, FUN_0087E0C0 / FUN_0087E2F0: a teleporter faces the destination (FUN_0051EE00), plays its prewalk (9) where it
        // stands, is put on the destination and plays its postwalk (8) there (🟡 the actions' sounds, FUN_005ED520).
        if ( teleports( walker ) && _path.size() >= 2 ) {
            _teleport = true;
            _path = { _path.front(), _path.back() };
            _facing = CombatMelee::facingOf( CombatMelee::angleOf( _path.back().first - _path.front().first, _path.back().second - _path.front().second ) );
            phase( "prewalk", 0 );
            phase( "postwalk", 0 );
            if ( _phases.empty() )
                _phases.push_back( { "wait", 1, static_cast<int32_t>( scaled( 300 ) ), 0 } ); // no art: a short pause, then it is there
            return;
        }
        phase( "prewalk", pre );
        const int32_t cycles = std::max( 0, ( cycle / 2 - post - pre + _length ) / cycle );
        for ( int32_t i = 0; i < cycles; ++i )
            phase( "walk", cycle );
        phase( "postwalk", post );
        if ( _phases.empty() )
            phase( "walk", _length );
        for ( const Phase & p : _phases )
            _animated += p.distance;
        if ( _phases.empty() || _path.size() < 2 )
            _figure = -1;
    }

    bool Walk::update( CombatArmies::Armies & armies, const uint32_t timeMs )
    {
        if ( _figure < 0 )
            return false;
        CombatArmies::Figure & walker = armies.figures[static_cast<size_t>( _figure )];
        // C16d: FUN_005F6C50 - a stack leaving a tower comes down as it starts; FUN_007DD8D0 -> FUN_005F6C00 raises it where it arrives.
        walker.raised = false;
        walker.raise = 0;
        int32_t elapsed = static_cast<int32_t>( timeMs - _start );
        int32_t covered = 0;
        const Phase * current = nullptr;
        int32_t frame = 0;
        for ( const Phase & p : _phases ) {
            const int32_t duration = p.frames * p.frameMs;
            if ( elapsed < duration ) {
                current = &p;
                frame = elapsed / p.frameMs;
                covered += p.distance * ( frame + 1 ) / p.frames;
                break;
            }
            elapsed -= duration;
            covered += p.distance;
        }
        if ( current == nullptr ) {
            // Arrived: on the last cell, waiting (13 base_frame / 14 wait), facing the way it came.
            walker.row = _path.back().first;
            walker.col = _path.back().second;
            walker.x16 = walker.y16 = -1;
            walker.action = "wait";
            walker.frame = -1;
            CombatSiege::settle( walker );
            _figure = -1;
            return false;
        }
        if ( _teleport ) {
            // The prewalk where it stands, every later phase on the destination.
            const Cell & at = current == &_phases.front() && _phases.size() > 1 ? _path.front() : _path.back();
            walker.row = at.first;
            walker.col = at.second;
            walker.x16 = walker.y16 = -1;
            walker.facing = _facing;
            walker.action = current->action;
            walker.frame = frame;
            return true;
        }
        // The path's distance in proportion to the animation's.
        const int32_t along = _animated > 0 ? std::min( _length, covered * _length / _animated ) : _length;
        int32_t step = 0, before = 0;
        while ( step + 1 < static_cast<int32_t>( _stepLength.size() ) && before + _stepLength[static_cast<size_t>( step )] <= along ) {
            before += _stepLength[static_cast<size_t>( step )];
            ++step;
        }
        const Cell & from = _path[static_cast<size_t>( step )];
        const Cell & to = _path[static_cast<size_t>( step ) + 1];
        const int32_t into = std::min( along - before, _stepLength[static_cast<size_t>( step )] );
        walker.x16 = from.first * 16 + ( to.first - from.first ) * 16 * into / _stepLength[static_cast<size_t>( step )];
        walker.y16 = from.second * 16 + ( to.second - from.second ) * 16 * into / _stepLength[static_cast<size_t>( step )];
        // The facing of the step (FUN_00564430): TerrainTransitionBuilder's directions are the facings' order.
        for ( size_t d = 0; d < 8; ++d )
            if ( TerrainTransitionBuilder::directions[d].first == to.first - from.first && TerrainTransitionBuilder::directions[d].second == to.second - from.second )
                walker.facing = static_cast<int32_t>( d );
        walker.action = current->action;
        walker.frame = frame;
        return true;
    }
}
