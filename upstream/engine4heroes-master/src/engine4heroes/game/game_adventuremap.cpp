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

#include "game_adventuremap.h"

#include "adv_actor_model.h"
#include "adv_object_model.h"
#include "audio.h"
#include "audio_manager.h"
#include "configuration.h"
#include "cursor.h"
#include "game_assets.h"
#include "game_mainmenu.h"
#include "game_mainmenu_ui.h"
#include "game_scrollmenu.h"
#include "game_spells.h"
#include "game_town.h"
#include "game_townscreen.h"
#include "h4c_map_data.h"
#include "h4d_file.h"
#include "image.h"
#include "localevent.h"
#include "logging.h"
#include "math_base.h"
#include "resource_id.h"
#include "save_manager.h"
#include "image_tool.h"
#include "screen.h"
#include "terrain_raster.h"
#include "object_renderer.h"
#include "terrain_renderer.h"
#include "serialize.h"
#include "terrain_assets.h"
#include "terrain_patches.h"
#include "ui_button.h"
#include "ui_text.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_timer.h>
#ifdef WITH_IMAGE
#include <SDL3_image/SDL_image.h>
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <memory>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <functional>
#include <fstream>
#include <limits>
#include <string>
#include <map>
#include <set>
#include <iomanip>
#include <iostream>
#include <ostream>
#include <optional>
#include <queue>
#include <random>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Seeded patch selection is generated once per map, including all levels.
namespace
{
    TerrainPatches::Grid terrainPatches;

    // Leaving the adventure map releases everything loaded for it: the actor, object, terrain and
    // road art caches and the patch grid. They are keyed by resource, not by map, so without this
    // every map played added its art for good. Declared first in showAdventureMap(), so it runs
    // after the map and every scene holding pointers into those caches is gone, on every way out
    // (exceptions included). Restarting keeps them - the same map needs the same art.
    struct MapResourceReleaser
    {
        MapResourceReleaser() = default;
        MapResourceReleaser( const MapResourceReleaser & ) = delete;
        MapResourceReleaser & operator=( const MapResourceReleaser & ) = delete;
        ~MapResourceReleaser()
        {
            AdvActor::clearCache();
            AdvObject::clearCache();
            TerrainAssets::clearCache();
            terrainPatches = TerrainPatches::Grid();
        }
    };

    // The adventure map's music follows the terrain under the selected hero (heroes4.exe
    // FUN_007A46A0): selecting the hero (FUN_004B5EB0) and every step it lands (FUN_004D7800)
    // ask for the track of its tile's terrain type (tile word & 0x1F). FUN_00884830 folds the
    // nineteen types onto the nine base terrains - water, grass, rough, swamp, volcanic, snow,
    // sand, dirt, subterranean (0-8, each its own track) - and FUN_007A4390 leaves a track that is
    // already playing alone, so walking across one terrain never restarts it. ADVENTURE_MAP.md 43x.
    int32_t terrainMusic( const int32_t terrainType )
    {
        // Types 9-18 (FUN_008840D0's table at 0x00ACF050): 9 -> water, 10 -> volcanic,
        // 11 -> snow, 12-14 -> grass, 15-16 -> volcanic, 17-18 -> grass.
        static constexpr std::array<int32_t, 19> base{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 4, 5, 1, 1, 1, 4, 4, 1, 1 };
        const int32_t type = terrainType >= 0 && terrainType < static_cast<int32_t>( base.size() ) ? base[static_cast<size_t>( terrainType )] : 1;
        return AudioId::TERRAIN_WATER + type;
    }

    void playTerrainMusic( const int32_t terrainType )
    {
        const int32_t track = terrainMusic( terrainType );
        static int32_t lastTrack = AudioId::NONE;
        if ( track != lastTrack )
            std::cout << "Terrain music: " << Assets::getAudioString( track ) << " (terrain type " << terrainType << ")" << std::endl;
        lastTrack = track;
        // A track left earlier resumes where it was (the original keeps its streams, FUN_007A4390).
        // Deliberately gentler than the original (user decision, 2026-09-25): a change of terrain
        // crossfades the two tracks over 15 seconds (12.5 until 2026-09-27) at an even loudness, instead of a hard cut. The
        // first track (a scenario starting) plays at the set volume straight away.
        constexpr int terrainMusicFadeInMs = 0;
        constexpr int terrainMusicCrossfadeMs = 15000;
        AudioManager::PlayMusicAsync( track, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE, terrainMusicFadeInMs, terrainMusicCrossfadeMs );
    }

    // Leaving the adventure map for the menus brings their music back: they do not restart it
    // themselves when the map returns to them.
    struct MenuMusicRestorer
    {
        MenuMusicRestorer() = default;
        MenuMusicRestorer( const MenuMusicRestorer & ) = delete;
        MenuMusicRestorer & operator=( const MenuMusicRestorer & ) = delete;
        ~MenuMusicRestorer()
        {
            AudioManager::setAmbientSounds( {} ); // the objects' ambient loops stay on the map
            AudioManager::PlayMusicAsync( AudioId::MAIN_MENU, Music::PlaybackMode::REWIND_AND_PLAY_INFINITE );
        }
    };

    // Diagnostic capture (Game::setAdventureCapture): corner to scroll into and where to save.
    std::string captureCorner;
    int32_t captureTicks = 0;
    std::string capturePath;
    constexpr int32_t tileWidth = 64;
    constexpr int32_t tileHeight = 32;
    constexpr int32_t tileHalfWidth = tileWidth / 2;
    constexpr int32_t tileHalfHeight = tileHeight / 2;

    void initializePatches( const H4Map::MapData & map )
    {
        // The original geometry is zero-based. The parser stores cells at row+1,col+1.
        std::vector<std::pair<int, int>> spans( ( map.dimension + 3 ) / 4, { map.dimension, 0 } );
        for ( const auto & cell : H4Map::diamondOrder( map.dimension ) ) {
            const int x = cell.first - 1, y = cell.second - 1;
            if ( x < 0 || y < 0 || x >= map.dimension ) continue;
            auto & span = spans[x / 4];
            span.first = std::min( span.first, y / 4 );
            span.second = std::max( span.second, y / 4 + 1 );
        }
        for ( auto & span : spans ) if ( span.second == 0 ) span = { 0, 0 };
        terrainPatches.build( map.mapSeed, spans, std::max( 1, static_cast<int>( map.numLevels ) ) );
    }

    // Whether a land army can stand on a tile's terrain - heroes4.exe FUN_00405350 (ADVENTURE_MAP.md
    // 43w). Every terrain type is land except water (0) and the water river (9); lava, the lava
    // and ice rivers and the magic terrains included. A water tile still counts as land when the
    // land transitions drawn over it cover enough of it: each land layer's transition entry
    // carries a corner code (four decimal digits 0..3, one per corner; FUN_008C4C50 packs them
    // two bits each, a digit 4 marks a special entry that is left out), the masks of all land
    // layers are OR-ed, and the result must be one of the game's walkable patterns
    // (0x0099762C..0x009976EC, FUN_008C4CA0). That is what lets armies walk along the shore.
    uint32_t cornerMask( const uint32_t code )
    {
        uint32_t mask = 0;
        uint32_t scale = 1;
        for ( int32_t i = 0; i < 4; ++i, scale *= 10 ) {
            const uint32_t digit = ( code / scale ) % 10;
            if ( digit == 4 )
                return 0x103 - static_cast<uint32_t>( i );
            mask = ( mask << 2 ) | digit;
        }
        return mask;
    }

    bool isLandTerrain( const H4Map::Tile & tile )
    {
        const auto isWater = []( const int32_t type ) { return type == 0 || type == 9; };
        if ( !isWater( tile.terrainCode & 0x1F ) )
            return true;
        static const std::array<bool, 0x104> walkable = []() {
            std::array<bool, 0x104> table{};
            constexpr std::array<uint32_t, 49> codes{ 201,  3333, 1233, 1010, 212,  103,  1203, 1030, 312,  121,  3123, 2020, 2101, 2121, 2021, 302,  2301,
                                                      3330, 1210, 3020, 1012, 3303, 1202, 1230, 2031, 1212, 3120, 3012, 3033, 102,  333,  3030, 3302, 2030,
                                                      202,  123,  301,  203,  2120, 101,  2331, 331,  303,  3010, 3312, 4,    40,   400,  4000 };
            for ( const uint32_t code : codes )
                table[cornerMask( code )] = true;
            return table;
        }();
        uint32_t covered = 0;
        for ( const H4Map::Boundary & layer : tile.boundaries ) {
            if ( isWater( layer.code & 0x1F ) )
                continue;
            const TerrainAssets::TransitionSet * set = TerrainAssets::transitionCategory( layer.variation );
            if ( set == nullptr || layer.direction >= set->entries.size() )
                continue;
            const uint32_t mask = cornerMask( set->entries[layer.direction].code );
            if ( mask < 0x100 )
                covered |= mask;
        }
        return walkable[covered];
    }

    struct TileCoord
    {
        int32_t row{};
        int32_t col{};
        // heroes4.exe's point has a fourth field, the plane: 0 the ground, 1 a bridge's deck
        // (ADVENTURE_MAP.md 57). Paths carry it per step; equality and hashing ignore it.
        uint8_t plane{ 0 };

        bool operator==( const TileCoord & other ) const
        {
            return row == other.row && col == other.col;
        }
    };

    // The tile counters heroes4.exe keeps for bridges (tile record of 0x44 bytes, filled by
    // FUN_004D6530 from each placed object; ADVENTURE_MAP.md 57), for one map level in TileGrid
    // coordinates (row = game x + 1, col = game y + 1). Edges are kept on the tile on their high
    // side: `edgeCol` is the edge between (row, col-1) and (row, col), `edgeRow` the one between
    // (row-1, col) and (row, col).
    struct BridgeTile
    {
        uint8_t groundBlocked{ 0 }; // +0x14: a bridge's blocked cell (only bridges are kept here)
        uint8_t deck{ 0 }; // +0x15: any bridge piece covers it - the deck plane exists
        uint8_t ramp{ 0 }; // +0x1C: a ramp covers it
        uint8_t rampEdgeCol{ 0 }; // +0x1D: a ramp's way on / off across the column edge
        uint8_t rampEdgeRow{ 0 }; // +0x1E: across the row edge
        std::array<uint8_t, 2> edgeCol{}; // +0x16 / +0x17: the column edge blocked, per plane
        std::array<uint8_t, 2> edgeRow{}; // +0x18 / +0x19: the row edge blocked, per plane
        int32_t deckHeight{ 0 }; // the deck's height at the tile's middle (its corners' mean), px
    };

    struct BridgeGrid
    {
        int32_t size{ 0 };
        std::vector<BridgeTile> tiles;

        bool empty() const
        {
            return tiles.empty();
        }
        const BridgeTile * at( const int32_t row, const int32_t col ) const
        {
            if ( tiles.empty() || row < 0 || col < 0 || row >= size || col >= size )
                return nullptr;
            return &tiles[static_cast<size_t>( row ) * static_cast<size_t>( size ) + static_cast<size_t>( col )];
        }
        BridgeTile * at( const int32_t row, const int32_t col )
        {
            return const_cast<BridgeTile *>( static_cast<const BridgeGrid *>( this )->at( row, col ) );
        }
    };

    // Per map level; filled by buildBridgeGrid when the adventure screen shows a level.
    std::vector<BridgeGrid> bridgeGrids;

    const BridgeTile * bridgeTile( const int32_t level, const int32_t row, const int32_t col )
    {
        if ( level < 0 || static_cast<size_t>( level ) >= bridgeGrids.size() )
            return nullptr;
        return bridgeGrids[static_cast<size_t>( level )].at( row, col );
    }

    struct TileCoordHash
    {
        size_t operator()( const TileCoord & c ) const
        {
            return ( static_cast<size_t>( static_cast<uint32_t>( c.row ) ) << 32 ) ^ static_cast<uint32_t>( c.col );
        }
    };

    // Whether the tile is open water to a ship (not land as FUN_00405350 counts it, not solid rock).
    bool seaWater( const H4Map::MapData & map, const int32_t level, const int32_t row, const int32_t col )
    {
        const H4Map::Tile & tile = map.levels[static_cast<size_t>( level )].at( row, col );
        return tile.exists && !H4Map::isStoneTile( tile ) && !isLandTerrain( tile );
    }

    // Where a town's shipyard launches a new ship (heroes4.exe FUN_0089D790, TOWN_SCREEN.md 8): the
    // first free sea tile of the 3-tile ring round the town's footprint, searched band by band - below
    // (corners included), right, left, then above - each row by row (FUN_004DE5E0 tests a tile: open
    // water with no army, ship or blocking object on it). 🟡 Which of the original's point fields is
    // the row is inferred, so the bands may be mirrored.
    std::optional<std::array<int32_t, 3>> townShipSpot( const H4Map::MapData & map, const H4Map::PlacedObject & town )
    {
        const int32_t level = town.level;
        if ( level < 0 || static_cast<size_t>( level ) >= map.levels.size() )
            return std::nullopt;
        const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( town.name ) );
        const int32_t h = model != nullptr ? model->footprintHeight : 1, w = model != nullptr ? model->footprintWidth : 1;
        const int32_t r0 = town.row + 1, c0 = town.col + 1;
        const auto taken = [&]( const int32_t r, const int32_t c ) {
            for ( const H4Map::Ship & ship : map.ships )
                if ( ship.level == level && ship.row == r && ship.col == c )
                    return true;
            for ( const H4Map::Hero & hero : map.heroes )
                if ( hero.level == level && hero.row == r && hero.col == c )
                    return true;
            for ( const H4Map::ArmyStack & army : map.armies )
                if ( army.level == level && army.row == r && army.col == c )
                    return true;
            for ( const H4Map::PlacedObject & object : map.objects ) {
                if ( object.level != level || object.majorType == "bridge" )
                    continue;
                const AdvObject::Model * other = AdvObject::model( AdvObject::resourceName( object.name ) );
                if ( other == nullptr )
                    continue;
                const int32_t dx = r - ( object.row + 1 ), dy = c - ( object.col + 1 );
                if ( dx >= 0 && dy >= 0 && dx < other->footprintHeight && dy < other->footprintWidth && other->blocksCell( dx, dy ) )
                    return true;
            }
            return false;
        };
        const auto free = [&]( const int32_t r, const int32_t c ) {
            return r >= 0 && c >= 0 && r < map.dimension && c < map.dimension && seaWater( map, level, r, c ) && !taken( r, c );
        };
        // { first row, end row, first column, end column } of each band.
        const std::array<std::array<int32_t, 4>, 4> bands{ { { r0 + h, r0 + h + 3, c0 - 3, c0 + w + 3 },
                                                              { r0 - 3, r0 + h, c0 + w, c0 + w + 3 },
                                                              { r0, r0 + h, c0 - 3, c0 },
                                                              { r0 - 3, r0, c0 - 3, c0 + w } } };
        for ( const auto & band : bands )
            for ( int32_t r = band[0]; r < band[1]; ++r )
                for ( int32_t c = band[2]; c < band[3]; ++c )
                    if ( free( r, c ) )
                        return std::array<int32_t, 3>{ r, c, level };
        return std::nullopt;
    }

    // Sea travel (ADVENTURE_MAP.md 58): set by the screen while the played army is on a ship. Its
    // path finder then walks water only (FUN_004FEA80's ship rule: a tile FUN_00405350 calls land is
    // shut, and a diagonal step needs both tiles beside it to be water) at 100 a step.
    bool seaMode = false;
    // The ships standing free on the shown level: a walking army may end its path on one - it
    // boards - but never goes through one. In heroes4.exe a ship is an army object like any other.
    std::unordered_set<TileCoord, TileCoordHash> boardableShips;

    // Whether a land army can stand on the tile on that plane (heroes4.exe FUN_004CBC10 with the
    // land rule of FUN_004FEA80): the ground needs land terrain and no blocking cell, a bridge's
    // deck only needs a bridge piece there (it is land whatever lies under it). Armies and heroes
    // (`occupied`) block both. In sea mode the ground needs water instead.
    bool isPassable( const H4Map::MapData & map, const int32_t level, const int32_t row, const int32_t col,
                      const std::unordered_set<TileCoord, TileCoordHash> & occupied, const uint8_t plane = 0 )
    {
        const auto & tile = map.levels[static_cast<size_t>( level )].at( row, col );
        const BridgeTile * bridge = bridgeTile( level, row, col );
        if ( seaMode ) {
            if ( plane != 0 || !tile.exists || H4Map::isStoneTile( tile ) || isLandTerrain( tile ) )
                return false;
            if ( bridge != nullptr && bridge->groundBlocked != 0 )
                return false;
            return occupied.find( TileCoord{ row, col } ) == occupied.end();
        }
        if ( plane == 0 && boardableShips.count( TileCoord{ row, col } ) != 0 )
            return true;
        if ( plane == 1 ) {
            if ( !tile.exists || bridge == nullptr || bridge->deck == 0 )
                return false;
        }
        else {
            if ( !tile.exists || H4Map::isStoneTile( tile ) || !isLandTerrain( tile ) )
                return false;
            if ( bridge != nullptr && bridge->groundBlocked != 0 )
                return false;
        }
        return occupied.find( TileCoord{ row, col } ) == occupied.end();
    }

    // Fills bridgeGrids[level] from the level's bridge pieces as heroes4.exe's FUN_004D6530 counts
    // them into its tiles (ADVENTURE_MAP.md 57): every cell of a bridge (majorType 10) gets a deck
    // (object vtable +0x3C), every cell of a ramp (minor 1) is a ramp (+0x44); a blocked cell blocks
    // the ground there and its four edges on the ground; each per-plane edge the model sets blocks
    // that edge on that plane (model flag 1 = ground = plane 0, flag 0 = deck = plane 1); and a
    // ramp's rim edges that the model leaves open on the ground are its ways on and off.
    void buildBridgeGrid( const H4Map::MapData & map, const int32_t level )
    {
        if ( level < 0 || static_cast<size_t>( level ) >= map.levels.size() )
            return;
        if ( bridgeGrids.size() < map.levels.size() )
            bridgeGrids.resize( map.levels.size() );
        BridgeGrid & grid = bridgeGrids[static_cast<size_t>( level )];
        grid = BridgeGrid{};
        const int32_t size = map.levels[static_cast<size_t>( level )].size();
        for ( const H4Map::PlacedObject & object : map.objects ) {
            if ( object.level != level || object.majorType != "bridge" )
                continue;
            const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
            if ( model == nullptr )
                continue;
            if ( grid.tiles.empty() ) {
                grid.size = size;
                grid.tiles.assign( static_cast<size_t>( size ) * static_cast<size_t>( size ), BridgeTile{} );
            }
            std::string minor = model->minorType;
            std::transform( minor.begin(), minor.end(), minor.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            const bool ramp = minor == "ramp";
            // The art stands at its anchor vertex's height; the deck heights are above that.
            const int32_t anchorHeight = static_cast<size_t>( level ) < map.vertices.size() ? map.vertices[static_cast<size_t>( level )].height( object.row, object.col ) : 0;
            const int32_t h = model->footprintHeight, w = model->footprintWidth;
            // Footprint cell (x, y) is TileGrid (row + 1 + x, col + 1 + y).
            const auto tile = [&]( const int32_t x, const int32_t y ) { return grid.at( object.row + 1 + x, object.col + 1 + y ); };
            for ( int32_t x = 0; x <= h; ++x )
                for ( int32_t y = 0; y <= w; ++y ) {
                    BridgeTile * t = tile( x, y );
                    if ( t == nullptr )
                        continue;
                    const bool inside = x < h && y < w;
                    if ( inside ) {
                        ++t->deck;
                        t->deckHeight = std::max( t->deckHeight, anchorHeight + ( model->cornerHeight( x, y ) + model->cornerHeight( x + 1, y ) + model->cornerHeight( x, y + 1 )
                                                                   + model->cornerHeight( x + 1, y + 1 ) )
                                                                     / 4 );
                        if ( ramp )
                            ++t->ramp;
                        if ( model->blocksCell( x, y ) ) {
                            ++t->groundBlocked;
                            ++t->edgeCol[0];
                            ++t->edgeRow[0];
                            if ( BridgeTile * right = tile( x, y + 1 ) )
                                ++right->edgeCol[0];
                            if ( BridgeTile * below = tile( x + 1, y ) )
                                ++below->edgeRow[0];
                        }
                    }
                    // The column edge between (x, y-1) and (x, y), for x inside the footprint.
                    if ( x < h ) {
                        for ( int32_t plane = 0; plane < 2; ++plane )
                            if ( model->planeEdge( true, x, y, plane == 0 ? 1 : 0 ) )
                                ++t->edgeCol[static_cast<size_t>( plane )];
                        if ( ramp && ( y == 0 || y == w ) && !model->planeEdge( true, x, y, 1 ) )
                            ++t->rampEdgeCol;
                    }
                    // The row edge between (x-1, y) and (x, y), for y inside the footprint.
                    if ( y < w ) {
                        for ( int32_t plane = 0; plane < 2; ++plane )
                            if ( model->planeEdge( false, x, y, plane == 0 ? 1 : 0 ) )
                                ++t->edgeRow[static_cast<size_t>( plane )];
                        if ( ramp && ( x == 0 || x == h ) && !model->planeEdge( false, x, y, 1 ) )
                            ++t->rampEdgeRow;
                    }
                }
        }
    }

    // The height a hero on a bridge's deck is drawn at: the deck's over the tile (the terrain height
    // plus the model's corner heights; -1 off the deck).
    int32_t bridgeDeckHeight( const int32_t level, const TileCoord & tile )
    {
        if ( tile.plane == 0 )
            return -1;
        const BridgeTile * bridge = bridgeTile( level, tile.row, tile.col );
        return bridge != nullptr ? bridge->deckHeight : -1;
    }

    // The plane an army standing on the tile is on: the deck when there is one and the ground there
    // is no place to stand (water, or a bridge's blocked cell). 🟡 The original keeps the plane in
    // the army's position; the engine only has row and column, so it works it out.
    // The tiles (level, row, col) where a hero stepped onto a bridge's deck and stands: over land a
    // deck tile has both planes, so where the walk ended decides.
    std::set<std::tuple<int32_t, int32_t, int32_t>> deckStands;

    uint8_t standingPlane( const H4Map::MapData & map, const int32_t level, const int32_t row, const int32_t col )
    {
        const BridgeTile * bridge = bridgeTile( level, row, col );
        if ( bridge == nullptr || bridge->deck == 0 )
            return 0;
        if ( deckStands.count( { level, row, col } ) != 0 )
            return 1;
        const H4Map::Tile & tile = map.levels[static_cast<size_t>( level )].at( row, col );
        return bridge->groundBlocked != 0 || !isLandTerrain( tile ) ? 1 : 0;
    }

    // FUN_004D7BD0: whether the step from `from` (with its plane) changes plane - onto a ramp from
    // the ground or off a ramp from the deck, across one of the ramp's way-on edges. A diagonal
    // does when either of its straight halves does, from either end.
    bool bridgeTransition( const H4Map::MapData & map, const int32_t level, const TileCoord & from, const int32_t dRow, const int32_t dCol )
    {
        const TileCoord to{ from.row + dRow, from.col + dCol, from.plane };
        if ( !map.levels[static_cast<size_t>( level )].at( to.row, to.col ).exists )
            return false;
        if ( dRow != 0 && dCol != 0 )
            return bridgeTransition( map, level, from, dRow, 0 ) || bridgeTransition( map, level, from, 0, dCol ) || bridgeTransition( map, level, to, -dRow, 0 )
                   || bridgeTransition( map, level, to, 0, -dCol );
        const BridgeTile * source = bridgeTile( level, from.row, from.col );
        const BridgeTile * target = bridgeTile( level, to.row, to.col );
        if ( from.plane == 1 && ( source == nullptr || source->ramp == 0 ) )
            return false;
        const bool targetRamp = target != nullptr && target->ramp != 0;
        if ( ( from.plane == 1 ) == targetRamp )
            return false;
        // The edge sits on the tile on its high side.
        const bool upward = dRow > 0 || dCol > 0;
        const BridgeTile * high = upward ? target : source;
        if ( high == nullptr )
            return false;
        return ( dCol != 0 ? high->rampEdgeCol : high->rampEdgeRow ) != 0;
    }

    // FUN_004D79D0: whether the edge crossed by the step is closed on the army's plane. A step that
    // changes plane is closed only when the other plane is missing at the target (no deck there,
    // or the ground blocked); a diagonal is closed when any of the four straight edges around its
    // corner is.
    bool bridgeEdgeBlocked( const H4Map::MapData & map, const int32_t level, const TileCoord & from, const int32_t dRow, const int32_t dCol )
    {
        const TileCoord to{ from.row + dRow, from.col + dCol, from.plane };
        if ( !map.levels[static_cast<size_t>( level )].at( to.row, to.col ).exists )
            return true;
        const bool diagonal = dRow != 0 && dCol != 0;
        if ( diagonal
             && ( bridgeEdgeBlocked( map, level, from, dRow, 0 ) || bridgeEdgeBlocked( map, level, from, 0, dCol ) || bridgeEdgeBlocked( map, level, to, -dRow, 0 )
                  || bridgeEdgeBlocked( map, level, to, 0, -dCol ) ) )
            return true;
        const BridgeTile * target = bridgeTile( level, to.row, to.col );
        if ( bridgeTransition( map, level, from, dRow, dCol ) ) {
            if ( from.plane == 0 )
                return target == nullptr || target->deck == 0;
            return target != nullptr && target->groundBlocked != 0;
        }
        if ( diagonal )
            return false;
        const bool upward = dRow > 0 || dCol > 0;
        const BridgeTile * high = upward ? target : bridgeTile( level, from.row, from.col );
        if ( high == nullptr )
            return false;
        return ( dCol != 0 ? high->edgeCol : high->edgeRow )[from.plane == 0 ? 0 : 1] != 0;
    }

    // Cheapest path over 8-directional adjacency (Dijkstra). Returns the path from (excluding) the
    // start tile to (including) the target tile, or an empty vector if unreachable.
    //
    // A plain BFS counted every step alike, so of the many equally short routes it returned
    // whichever its neighbour order met first - paths that jogged sideways for no reason
    // (ADVENTURE_MAP.md 43i). Now:
    // - a step that changes both row and col (N/E/S/W on screen) costs 150 against 100: heroes4.exe
    //   adds half the step's cost for its odd (diagonal) directions (FUN_004ff180, ADVENTURE_MAP.md
    //   43t). Its terrain and road costs are not applied yet.
    // - such a diagonal step may not cut the corner of an object-blocked tile: both tiles beside
    //   it must be free of blocking object cells (`objectBlocked`; armies do not count). In
    //   heroes4.exe every blocked cell blocks the four edges around it, and a diagonal needs all
    //   four edges around its corner open (FUN_004d6530, FUN_004d79d0; 43t). Without it paths
    //   zig-zagged through the gaps of tree bands.
    // - among equally cheap paths the one with the fewest changes of direction wins, which keeps
    //   runs straight. That needs the direction a tile was entered in as part of the search state.
    constexpr int64_t turnScale = 1024; // step costs dominate; one unit per turn only breaks ties

    // The movement points one step costs a land army (heroes4.exe's path finder FUN_004FF180,
    // ADVENTURE_MAP.md 43w / 49): the terrain of the tile it enters (FUN_00651260: 100, rough / lava /
    // cursed ground / scorched earth / field of glory 125, sand / water and ice rivers 150, snow 175,
    // swamp 200); on a road - both tiles have one - 75, or 100 for road type 2 (tile word bits 6-7 =
    // 0x80); then half as much again for a diagonal (screen N / E / S / W) step.
    // ❓ Not yet: creatures' own terrain costs (the army's is the max over its creatures',
    // FUN_0063FE30) and skills that lower them.
    // The terrains the played army's hero crosses at the plain cost for now: a pathfinder lodge's
    // effect (kinds 8-14 by terrain, the table at 0x00A64A80; hero vtable +0x48 FUN_00731B30 ->
    // FUN_006539A0 makes such a step cost 100). A bit per terrain type; set by the screen from
    // the played hero's HeroState::terrainEase (ADVENTURE_MAP.md 54).
    uint32_t easedTerrainMask = 0;

    int32_t stepCost( const H4Map::MapData & map, const int32_t level, const TileCoord & from, const TileCoord & to )
    {
        if ( seaMode ) // a ship: 100 a step whatever the water, half as much again for a diagonal (FUN_004FF180)
            return to.row != from.row && to.col != from.col ? 150 : 100;
        const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( level )];
        const H4Map::Tile & fromTile = grid.at( from.row, from.col );
        const H4Map::Tile & toTile = grid.at( to.row, to.col );
        int32_t cost = 100;
        const int32_t fromRoad = fromTile.roadCode & 3;
        const int32_t toRoad = toTile.roadCode & 3;
        if ( fromRoad != 0 && toRoad != 0 ) {
            cost = toRoad == 2 ? 100 : 75;
        }
        else {
            switch ( toTile.terrainCode & 0x1F ) {
            case 2: // rough
            case 4: // lava
            case 15: // cursed ground
            case 16: // scorched earth
            case 18: // field of glory
                cost = 125;
                break;
            case 6: // sand
            case 9: // water river
            case 11: // ice river
                cost = 150;
                break;
            case 5: // snow
                cost = 175;
                break;
            case 3: // swamp
                cost = 200;
                break;
            default:
                break;
            }
            if ( ( easedTerrainMask >> ( toTile.terrainCode & 0x1F ) & 1u ) != 0 )
                cost = std::min( cost, 100 );
        }
        if ( to.row != from.row && to.col != from.col )
            cost += cost / 2;
        return cost;
    }

    std::vector<TileCoord> findPath( const H4Map::MapData & map, const int32_t level, const TileCoord & start, const TileCoord & target,
                                      const std::unordered_set<TileCoord, TileCoordHash> & occupied,
                                      const std::unordered_set<TileCoord, TileCoordHash> & objectBlocked )
    {
        if ( start == target
             || ( !isPassable( map, level, target.row, target.col, occupied, 0 ) && !isPassable( map, level, target.row, target.col, occupied, 1 ) ) )
            return {};

        constexpr std::array<std::pair<int32_t, int32_t>, 8> directions{
            { { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, -1 }, { 0, 1 }, { 1, -1 }, { 1, 0 }, { 1, 1 } } };
        constexpr int32_t noDirection = 8; // the start state, entered from nowhere
        constexpr int32_t stateDirections = 9;
        // The state is (tile, plane, direction entered in): a bridge's deck and the water under it
        // are different places (ADVENTURE_MAP.md 57).
        const bool bridges = static_cast<size_t>( level ) < bridgeGrids.size() && !bridgeGrids[static_cast<size_t>( level )].empty();

        const int32_t size = map.levels[static_cast<size_t>( level )].size();
        const auto stateOf = [size]( const TileCoord & tile, const int32_t direction ) {
            return ( ( static_cast<size_t>( tile.row ) * static_cast<size_t>( size ) + static_cast<size_t>( tile.col ) ) * 2 + tile.plane ) * stateDirections
                   + static_cast<size_t>( direction );
        };
        const auto tileOf = [size]( const size_t state ) {
            const size_t cell = state / stateDirections;
            const size_t tileIndex = cell / 2;
            return TileCoord{ static_cast<int32_t>( tileIndex / static_cast<size_t>( size ) ), static_cast<int32_t>( tileIndex % static_cast<size_t>( size ) ),
                              static_cast<uint8_t>( cell % 2 ) };
        };
        const size_t stateCount = static_cast<size_t>( size ) * static_cast<size_t>( size ) * 2 * stateDirections;
        std::vector<int64_t> cost( stateCount, std::numeric_limits<int64_t>::max() );
        std::vector<size_t> cameFrom( stateCount, std::numeric_limits<size_t>::max() );

        using Item = std::pair<int64_t, size_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
        const size_t startState = stateOf( start, noDirection );
        cost[startState] = 0;
        open.emplace( 0, startState );

        size_t reached = std::numeric_limits<size_t>::max();
        while ( !open.empty() ) {
            const auto [currentCost, state] = open.top();
            open.pop();
            if ( currentCost != cost[state] )
                continue; // a stale entry, beaten since it was queued
            const int32_t direction = static_cast<int32_t>( state % stateDirections );
            const TileCoord current = tileOf( state );
            if ( current == target ) {
                reached = state;
                break;
            }
            // A ship in the way is boarded, not sailed or walked through.
            if ( !seaMode && current.plane == 0 && boardableShips.count( current ) != 0 )
                continue;
            for ( int32_t next = 0; next < 8; ++next ) {
                const auto [dRow, dCol] = directions[static_cast<size_t>( next )];
                TileCoord to{ current.row + dRow, current.col + dCol, current.plane };
                if ( to.row < 0 || to.col < 0 || to.row >= size || to.col >= size )
                    continue;
                // FUN_00497810: a ramp's edge moves the army to the other plane; then the edge must
                // be open on its plane and the target standable on the new one.
                if ( bridges ) {
                    if ( bridgeTransition( map, level, current, dRow, dCol ) )
                        to.plane = current.plane == 0 ? 1 : 0;
                    if ( bridgeEdgeBlocked( map, level, current, dRow, dCol ) )
                        continue;
                }
                if ( !isPassable( map, level, to.row, to.col, occupied, to.plane ) )
                    continue;
                const bool diagonal = dRow != 0 && dCol != 0;
                if ( diagonal && current.plane == 0 && to.plane == 0
                     && ( objectBlocked.count( TileCoord{ current.row + dRow, current.col } ) != 0
                          || objectBlocked.count( TileCoord{ current.row, current.col + dCol } ) != 0 ) )
                    continue;
                // A ship's diagonal step needs both tiles beside it to be water (FUN_004FEA80).
                if ( seaMode && diagonal && !( seaWater( map, level, current.row + dRow, current.col ) && seaWater( map, level, current.row, current.col + dCol ) ) )
                    continue;
                const int64_t step = stepCost( map, level, current, to );
                const int64_t turn = ( direction != noDirection && direction != next ) ? 1 : 0;
                const int64_t nextCost = currentCost + step * turnScale + turn;
                const size_t nextState = stateOf( to, next );
                if ( nextCost >= cost[nextState] )
                    continue;
                cost[nextState] = nextCost;
                cameFrom[nextState] = state;
                open.emplace( nextCost, nextState );
            }
        }

        if ( reached == std::numeric_limits<size_t>::max() )
            return {};

        std::vector<TileCoord> path;
        for ( size_t state = reached; state != startState; state = cameFrom[state] )
            path.push_back( tileOf( state ) );
        std::reverse( path.begin(), path.end() );
        return path;
    }

    // The cheapest cost from any of `starts` to every place of the level (index (row * size + col) * 2 +
    // plane; max when unreached): findPath's steps and costs in one flood, without its tie-break on turns
    // (which only orders equally cheap paths). For caravans, whose days need only the cost: one flood per
    // origin instead of one findPath per pair of entrances (each 60-900 ms on a large map, 2026-10-03).
    std::vector<int64_t> floodCosts( const H4Map::MapData & map, const int32_t level, const std::vector<TileCoord> & starts,
                                     const std::unordered_set<TileCoord, TileCoordHash> & objectBlocked )
    {
        constexpr std::array<std::pair<int32_t, int32_t>, 8> directions{
            { { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, -1 }, { 0, 1 }, { 1, -1 }, { 1, 0 }, { 1, 1 } } };
        const bool bridges = static_cast<size_t>( level ) < bridgeGrids.size() && !bridgeGrids[static_cast<size_t>( level )].empty();
        const int32_t size = map.levels[static_cast<size_t>( level )].size();
        const auto placeOf = [size]( const TileCoord & tile ) {
            return ( static_cast<size_t>( tile.row ) * static_cast<size_t>( size ) + static_cast<size_t>( tile.col ) ) * 2 + tile.plane;
        };
        std::vector<int64_t> cost( static_cast<size_t>( size ) * static_cast<size_t>( size ) * 2, std::numeric_limits<int64_t>::max() );
        using Item = std::pair<int64_t, size_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
        for ( const TileCoord & start : starts )
            if ( start.row >= 0 && start.col >= 0 && start.row < size && start.col < size && cost[placeOf( start )] != 0 ) {
                cost[placeOf( start )] = 0;
                open.emplace( 0, placeOf( start ) );
            }
        while ( !open.empty() ) {
            const auto [currentCost, place] = open.top();
            open.pop();
            if ( currentCost != cost[place] )
                continue;
            const TileCoord current{ static_cast<int32_t>( place / 2 / static_cast<size_t>( size ) ), static_cast<int32_t>( place / 2 % static_cast<size_t>( size ) ),
                                     static_cast<uint8_t>( place % 2 ) };
            if ( current.plane == 0 && boardableShips.count( current ) != 0 )
                continue;
            for ( const auto & [dRow, dCol] : directions ) {
                TileCoord to{ current.row + dRow, current.col + dCol, current.plane };
                if ( to.row < 0 || to.col < 0 || to.row >= size || to.col >= size )
                    continue;
                if ( bridges ) {
                    if ( bridgeTransition( map, level, current, dRow, dCol ) )
                        to.plane = current.plane == 0 ? 1 : 0;
                    if ( bridgeEdgeBlocked( map, level, current, dRow, dCol ) )
                        continue;
                }
                if ( !isPassable( map, level, to.row, to.col, objectBlocked, to.plane ) )
                    continue;
                if ( dRow != 0 && dCol != 0 && current.plane == 0 && to.plane == 0
                     && ( objectBlocked.count( TileCoord{ current.row + dRow, current.col } ) != 0
                          || objectBlocked.count( TileCoord{ current.row, current.col + dCol } ) != 0 ) )
                    continue;
                const int64_t nextCost = currentCost + stepCost( map, level, current, to );
                if ( nextCost >= cost[placeOf( to )] )
                    continue;
                cost[placeOf( to )] = nextCost;
                open.emplace( nextCost, placeOf( to ) );
            }
        }
        return cost;
    }

    // What findPath() would charge for walking `path` from `start`: its steps, then one unit per
    // change of direction. Picks the cheapest of several ways into an object, one per entrance.
    int64_t pathCost( const H4Map::MapData & map, const int32_t level, const TileCoord & start, const std::vector<TileCoord> & path )
    {
        int64_t cost = 0;
        TileCoord previous = start;
        int32_t lastDirection = -1;
        for ( const TileCoord & tile : path ) {
            const int32_t dRow = tile.row - previous.row;
            const int32_t dCol = tile.col - previous.col;
            cost += static_cast<int64_t>( stepCost( map, level, previous, tile ) ) * turnScale;
            const int32_t direction = ( dRow + 1 ) * 3 + ( dCol + 1 );
            if ( lastDirection >= 0 && direction != lastDirection )
                ++cost;
            lastDirection = direction;
            previous = tile;
        }
        return cost;
    }

    // The adventure screen's decorative frame: "layers.adventure.<width>.h4d" holds the border
    // bands and the side panel as separate images, each with its own screen position.
    //
    // The ornate bands are mostly TRANSPARENT: at 1024 their rectangles enclose 21,75 610x608 but
    // their opaque pixels leave 17,18 675x733 free. The original draws the map under them and the
    // art on top, which is why the frame has to be the opening (`viewport`) and the pieces have to
    // be blitted back over the map after every present. Using the piece rectangles instead left a
    // black band along the top, the right and the bottom of the window - what the user saw.
    //
    // `core` is the largest rectangle no piece rectangle touches at all: the map area proper,
    // used for the scroll band so that hovering the ornate band still scrolls the view.
    struct AdventureFrame
    {
        std::vector<engine4heroes::Sprite> pieces;
        engine4heroes::Rect viewport; // opening: where terrain and objects are drawn
        engine4heroes::Rect core; // inside the bands: everything outside it scrolls
        // The panel's hot areas, from the layout's black outline images (isRegionMarker): the
        // mini-map box, each resource counter, the hero and army slots, the buttons. Not drawn -
        // kept because they are exactly where the panel's contents belong.
        std::vector<engine4heroes::Rect> regions;
        // Where each material's amount is written (its "<material>_number" marker), in
        // H4Map::Material order; empty when the layout has none.
        std::array<engine4heroes::Rect, H4Map::MATERIAL_COUNT> materialValues{};
        // The End Turn button's and the date scroll's markers ("end_turn", "day_scroll"); empty when
        // the layout has none.
        engine4heroes::Rect endTurn{ 0, 0, 0, 0 };
        engine4heroes::Rect dayScroll{ 0, 0, 0, 0 };
        // The army list's column ("Hero_List"): heroes4.exe's t_army_list_window stacks its rings
        // down it. Empty when the layout has none.
        engine4heroes::Rect heroList{ 0, 0, 0, 0 };
        // Every layout layer by its lower-cased name, markers included: the army info area's
        // pieces (its icons are art hidden under the panel backdrop until an army is shown) and
        // the rectangles its texts go in.
        std::map<std::string, engine4heroes::Sprite> named;
    };
    std::vector<engine4heroes::Sprite> loadLayers( const std::string & resource, std::vector<std::string> * names = nullptr )
    {
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        if ( data.empty() )
            return {};
        return File::getImages( resource, data, names );
    }

    // `source` scaled by `scale` (< 1 shrinks), each output pixel the alpha-weighted average of the
    // source pixels it covers, so edges stay clean; its position (the layer offset) is scaled too.
    engine4heroes::Sprite scaledSprite( const engine4heroes::Sprite & source, const double scale )
    {
        if ( source.empty() || scale == 1.0 )
            return source;
        const int32_t w = std::max( 1, static_cast<int32_t>( std::lround( source.width() * scale ) ) );
        const int32_t h = std::max( 1, static_cast<int32_t>( std::lround( source.height() * scale ) ) );
        engine4heroes::Sprite out( w, h, static_cast<int32_t>( std::lround( source.x() * scale ) ), static_cast<int32_t>( std::lround( source.y() * scale ) ) );
        const uint32_t * in = source.image();
        for ( int32_t y = 0; y < h; ++y ) {
            const double y0 = y / scale, y1 = ( y + 1 ) / scale;
            for ( int32_t x = 0; x < w; ++x ) {
                const double x0 = x / scale, x1 = ( x + 1 ) / scale;
                double weight = 0, alpha = 0, r = 0, g = 0, b = 0;
                for ( int32_t sy = static_cast<int32_t>( y0 ); sy < std::min( source.height(), static_cast<int32_t>( std::ceil( y1 ) ) ); ++sy ) {
                    const double wy = std::min<double>( sy + 1, y1 ) - std::max<double>( sy, y0 );
                    for ( int32_t sx = static_cast<int32_t>( x0 ); sx < std::min( source.width(), static_cast<int32_t>( std::ceil( x1 ) ) ); ++sx ) {
                        const double cover = wy * ( std::min<double>( sx + 1, x1 ) - std::max<double>( sx, x0 ) );
                        if ( cover <= 0 )
                            continue;
                        const uint32_t pixel = in[static_cast<size_t>( sy ) * source.width() + sx];
                        const double a = ( pixel >> 24 ) * cover;
                        weight += cover;
                        alpha += a;
                        r += ( pixel & 0xFF ) * a;
                        g += ( ( pixel >> 8 ) & 0xFF ) * a;
                        b += ( ( pixel >> 16 ) & 0xFF ) * a;
                    }
                }
                uint32_t value = 0;
                if ( alpha > 0 && weight > 0 )
                    value = static_cast<uint32_t>( std::lround( r / alpha ) ) | ( static_cast<uint32_t>( std::lround( g / alpha ) ) << 8 )
                            | ( static_cast<uint32_t>( std::lround( b / alpha ) ) << 16 ) | ( static_cast<uint32_t>( std::lround( alpha / weight ) ) << 24 );
                out.image()[static_cast<size_t>( y ) * w + x] = value;
            }
        }
        return out;
    }

    // A creature shown standing on its alignment's ground, as heroes4.exe's creature model window
    // (FUN_00604D10 / FUN_00604F10, vtable 0x009828E0) does in the army screen's creature_box and
    // the split dialog's two boxes (UI.md "The creature preview in creature_box"):
    //   - the scale fits layers.control.creature_model's 280x280 "1_of_1" into the box, at most 1
    //     (FUN_006054D0);
    //   - behind it control.creature_model.<alignment>'s one image at that scale (FUN_00604000);
    //   - up to three figures, one in each "i_of_n" rect: n drops from 3 while the creature's walk
    //     bounds facing SW (base_frame / wait without one) are larger than "1_of_n" (FUN_006058F0);
    //   - each figure facing SW (4) runs FUN_006044A0's cycle: it starts on wait (action 14); at the
    //     end of a sequence anything but prewalk / walk / base_frame shows base_frame once; the
    //     action repeats while its counter lasts (wait ~2 s, walk ~6 s, others once, FUN_00604A20);
    //     then prewalk goes on to walk, walk to postwalk, and otherwise after wait the game's LCG
    //     picks one of block, cast_spell, fidget, flinch, melee, ranged, wait, or a walk (7-9 of
    //     10), and after anything else wait again. A missing action is wait. Frames last 1000/fps ms
    //     of the action picked.
    // Placement: each figure at its slot's centre, lowered by half its walk height (FUN_006058F0; UI.md
    // "The creature preview", Placement).
    class CreaturePreview
    {
    public:
        // Loads the creature for a box (screen coordinates). ready() tells whether it has art.
        void build( const int32_t creature, const engine4heroes::Rect & box )
        {
            *this = CreaturePreview{};
            _creature = creature;
            _box = box;
            _model = AdvActor::combatModel( AdvActor::creatureCombatResource( creature ) );
            std::vector<std::string> names;
            const std::vector<engine4heroes::Sprite> layout = loadLayers( "layers.control.creature_model.h4d", &names );
            const auto layoutRect = [&]( const std::string & wanted ) -> const engine4heroes::Sprite * {
                for ( size_t i = 0; i < layout.size() && i < names.size(); ++i ) {
                    std::string name = names[i];
                    std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    if ( name == wanted )
                        return &layout[i];
                }
                return nullptr;
            };
            const engine4heroes::Sprite * unit = layoutRect( "1_of_1" );
            if ( _model == nullptr || unit == nullptr || box.width <= 0 || box.height <= 0 )
                return;
            _scale = std::min( { 1.0, static_cast<double>( box.width ) / unit->width(), static_cast<double>( box.height ) / unit->height() } );

            // The body's bounds, relative to the origin, of the walk (else base_frame / wait) sequence.
            const AdvActor::Sequence * measured = sequenceOf( 10 );
            if ( measured == nullptr )
                measured = sequenceOf( 13 );
            if ( measured == nullptr )
                measured = sequenceOf( 14 );
            if ( measured == nullptr )
                return;
            int32_t left = std::numeric_limits<int32_t>::max(), top = left, right = std::numeric_limits<int32_t>::min(), bottom = right;
            for ( size_t i = 0; i < measured->frames.size(); ++i ) {
                if ( i < measured->names.size() && measured->names[i].rfind( "shadow", 0 ) == 0 )
                    continue;
                const engine4heroes::Sprite & image = measured->frames[i];
                left = std::min( left, image.x() + measured->offsetX );
                top = std::min( top, image.y() + measured->offsetY );
                right = std::max( right, image.x() + measured->offsetX + image.width() );
                bottom = std::max( bottom, image.y() + measured->offsetY + image.height() );
            }
            if ( left > right )
                return;
            int32_t count = 3;
            for ( ; count > 1; --count ) {
                const engine4heroes::Sprite * slot = layoutRect( "1_of_" + std::to_string( count ) );
                if ( slot != nullptr && right - left <= slot->width() && bottom - top <= slot->height() )
                    break;
            }
            // FUN_006058F0 places each figure at its slot's centre, lowered by half the measured
            // sequence's height and raised by size x 16 (scaled), and the sequence images hang from
            // that point by the file's offset (as adventure actors use it: image + offset; every
            // combat sequence has -361,-347). FUN_005D7870 also loads the sequences shifted by
            // size x 8; the two together are fitted as 48 px (size 2 for every creature) - matched to
            // heroes4.exe screenshots of bone dragons (1 figure) and sprites (3), 2026-10-01.
            // 🟡 `size` (model definition +0x18) is not read from the files yet; UI.md "Placement".
            constexpr double sizeLift = 48.0;
            const auto now = std::chrono::steady_clock::now();
            for ( int32_t i = 1; i <= count; ++i ) {
                const engine4heroes::Sprite * slot = layoutRect( std::to_string( i ) + "_of_" + std::to_string( count ) );
                if ( slot == nullptr )
                    continue;
                Figure figure;
                figure.origin = { box.x + static_cast<int32_t>( std::lround( ( slot->x() + slot->width() / 2.0 ) * _scale ) ),
                                  box.y + static_cast<int32_t>( std::lround( ( slot->y() + slot->height() / 2.0 + ( bottom - top ) / 2.0 - sizeLift ) * _scale ) ) };
                _figures.push_back( figure );
            }
            std::sort( _figures.begin(), _figures.end(), []( const Figure & a, const Figure & b ) { return a.origin.y < b.origin.y; } );
            for ( Figure & figure : _figures )
                setAction( figure, 14, now );
            _random = static_cast<uint32_t>( now.time_since_epoch().count() ) ^ static_cast<uint32_t>( creature * 2654435761u );

            static constexpr std::array<const char *, 6> alignmentNames{ "life", "order", "might", "nature", "chaos", "death" };
            const int32_t alignment = AdvActor::creatureAlignment( creature );
            if ( alignment >= 0 && alignment < static_cast<int32_t>( alignmentNames.size() ) ) {
                // Its one image: "background" in some files, "layer 1" in others.
                const std::vector<engine4heroes::Sprite> backdrop
                    = loadLayers( std::string( "layers.control.creature_model." ) + alignmentNames[static_cast<size_t>( alignment )] + ".h4d" );
                if ( !backdrop.empty() )
                    _backdrop = scaledSprite( backdrop.front(), _scale );
            }
            _ready = !_figures.empty() && frames( 14 ) != nullptr;
        }

        bool ready() const
        {
            return _ready;
        }

        int32_t creature() const
        {
            return _creature;
        }

        const engine4heroes::Rect & box() const
        {
            return _box;
        }

        // Moves every figure on to now. With `force`, or when a figure's picture changed, draws the
        // box into `target` and returns true.
        bool draw( engine4heroes::Image & target, const bool force )
        {
            if ( !_ready )
                return false;
            const auto now = std::chrono::steady_clock::now();
            bool changed = false;
            for ( Figure & figure : _figures ) {
                // At most a second's worth at once (the screen may have been away).
                for ( int32_t steps = 0; now >= figure.next && steps < 64; ++steps ) {
                    step( figure );
                    figure.next += std::chrono::milliseconds( figure.frameMs );
                    changed = true;
                }
                if ( now >= figure.next )
                    figure.next = now + std::chrono::milliseconds( figure.frameMs );
            }
            if ( !force && !changed )
                return false;
            const auto blitClipped = [&]( const engine4heroes::Sprite & image, const int32_t x, const int32_t y ) {
                const int32_t l = std::max( x, _box.x ), t = std::max( y, _box.y );
                const int32_t r = std::min( x + image.width(), _box.x + _box.width ), b = std::min( y + image.height(), _box.y + _box.height );
                if ( l < r && t < b )
                    engine4heroes::Blit( image, l - x, t - y, target, l, t, r - l, b - t );
            };
            if ( !_backdrop.empty() )
                blitClipped( _backdrop, _box.x, _box.y );
            for ( const Figure & figure : _figures ) {
                const ActionFrames * shown = frames( figure.action );
                if ( shown == nullptr || shown->frames.empty() )
                    continue;
                for ( const auto & [image, at] : shown->frames[static_cast<size_t>( figure.frame ) % shown->frames.size()] )
                    blitClipped( image, figure.origin.x + at.x, figure.origin.y + at.y );
            }
            return true;
        }

    private:
        struct ActionFrames
        {
            int32_t fps{ 10 };
            // Per frame, its images (shadows first), placed relative to the figure's origin.
            std::vector<std::vector<std::pair<engine4heroes::Sprite, engine4heroes::Point>>> frames;
        };
        struct Figure
        {
            engine4heroes::Point origin{ 0, 0 };
            int32_t action{ 14 }; // shown
            int32_t chosen{ 14 }; // picked (+0x1C): base_frame shows between its repeats
            int32_t frame{ 0 };
            int32_t counter{ 1 };
            int32_t frameMs{ 100 };
            std::chrono::steady_clock::time_point next;
        };

        // heroes4.exe's combat action ids (the table at 0x00A5E990) as the file names its groups.
        static const char * actionName( const int32_t action )
        {
            static constexpr std::array<const char *, 16> names{ "block",    "cast_spell", "die",    "fidget",   "flinch",     "melee",
                                                                 "melee_down", "melee_up", "postwalk", "prewalk", "walk",       "full_walk",
                                                                 "ranged",   "base_frame", "wait",   "wait_and_base" };
            return action >= 0 && action < static_cast<int32_t>( names.size() ) ? names[static_cast<size_t>( action )] : "";
        }

        const AdvActor::Sequence * sequenceOf( const int32_t action ) const
        {
            if ( _model == nullptr )
                return nullptr;
            const AdvActor::ActionGroup * group = _model->group( actionName( action ) );
            if ( group == nullptr || group->facings[AdvActor::SW].empty() )
                return nullptr;
            return AdvActor::sequence( group->facings[AdvActor::SW] );
        }

        // The action's frames facing SW, scaled; null when the creature has none (FUN_005D5750).
        const ActionFrames * frames( const int32_t action )
        {
            const auto found = _actions.find( action );
            if ( found != _actions.end() )
                return found->second.frames.empty() ? nullptr : &found->second;
            ActionFrames & built = _actions[action];
            const AdvActor::Sequence * sequence = sequenceOf( action );
            if ( sequence == nullptr )
                return nullptr;
            const AdvActor::ActionGroup * group = _model->group( actionName( action ) );
            built.fps = group != nullptr && group->fps > 0 ? group->fps : 10;
            // The play order is in the image names (heroes4.exe FUN_007492B0 / FUN_00748FC0, as
            // AdvObject::buildFrameTable reads them): "frame 1 7" / "shadow 1 7" is the image of
            // frames 1 AND 7, which is how a sequence plays back and forth (the orc's wait is
            // "frame 1 7", "frame 2 6", "frame 3 5", "frame 4": 1 2 3 4 3 2 1); base_shadow /
            // base_frame go under every frame.
            const auto startsWith = []( const std::string & text, const char * prefix ) {
                for ( size_t i = 0; prefix[i] != '\0'; ++i )
                    if ( i >= text.size() || std::tolower( static_cast<unsigned char>( text[i] ) ) != prefix[i] )
                        return false;
                return true;
            };
            std::vector<std::pair<engine4heroes::Sprite, engine4heroes::Point>> scaled;
            for ( const engine4heroes::Sprite & image : sequence->frames ) {
                engine4heroes::Sprite small = scaledSprite( image, _scale );
                const engine4heroes::Point at{ small.x() + static_cast<int32_t>( std::lround( sequence->offsetX * _scale ) ),
                                               small.y() + static_cast<int32_t>( std::lround( sequence->offsetY * _scale ) ) };
                scaled.push_back( { std::move( small ), at } );
            }
            std::vector<int32_t> frameImage, shadowImage;
            int32_t baseFrame = -1, baseShadow = -1;
            for ( size_t i = 0; i < sequence->frames.size(); ++i ) {
                const std::string name = i < sequence->names.size() ? sequence->names[i] : std::string();
                const bool frame = startsWith( name, "frame " ), shadow = startsWith( name, "shadow " );
                if ( !frame && !shadow ) {
                    if ( startsWith( name, "base_shadow" ) )
                        baseShadow = static_cast<int32_t>( i );
                    else if ( startsWith( name, "base_frame" ) )
                        baseFrame = static_cast<int32_t>( i );
                    continue;
                }
                std::istringstream numbers( name.substr( frame ? 6 : 7 ) );
                for ( int32_t number = 0; numbers >> number; ) {
                    if ( number <= 0 || number > 256 )
                        continue;
                    std::vector<int32_t> & slots = frame ? frameImage : shadowImage;
                    if ( static_cast<int32_t>( slots.size() ) < number )
                        slots.resize( static_cast<size_t>( number ), -1 );
                    slots[static_cast<size_t>( number - 1 )] = static_cast<int32_t>( i );
                }
            }
            const size_t count = std::max( frameImage.size(), shadowImage.size() );
            frameImage.resize( count, -1 );
            shadowImage.resize( count, -1 );
            if ( std::getenv( "H4_PREVIEW_MS" ) != nullptr ) { // the capture's diagnostic: the play order
                std::cout << "Creature preview: " << actionName( action ) << " plays images";
                for ( const int32_t index : frameImage )
                    std::cout << " " << index + 1;
                std::cout << std::endl;
            }
            for ( size_t n = 0; n < count; ++n ) {
                std::vector<std::pair<engine4heroes::Sprite, engine4heroes::Point>> images;
                for ( const int32_t index : { baseShadow, shadowImage[n], baseFrame, frameImage[n] } )
                    if ( index >= 0 )
                        images.push_back( scaled[static_cast<size_t>( index )] );
                built.frames.push_back( std::move( images ) );
            }
            // Unnamed art (none is known): each image one frame, in file order.
            if ( built.frames.empty() )
                for ( auto & image : scaled )
                    built.frames.push_back( { std::move( image ) } );
            return built.frames.empty() ? nullptr : &built;
        }

        // FUN_00604A20: pick an action (base_frame when the creature lacks it), its repeat count
        // and its frame time.
        void setAction( Figure & figure, const int32_t action, const std::chrono::steady_clock::time_point now )
        {
            figure.chosen = action;
            figure.action = frames( action ) != nullptr ? action : 13;
            figure.frame = 0;
            const ActionFrames * shown = frames( figure.action );
            const int32_t count = shown != nullptr ? std::max<int32_t>( 1, static_cast<int32_t>( shown->frames.size() ) ) : 1;
            const int32_t fps = shown != nullptr ? shown->fps : 10;
            if ( action == 10 )
                figure.counter = ( count - 1 + fps * 3 * 2 ) / count;
            else if ( action == 14 )
                figure.counter = ( count - 1 + fps * 2 ) / count;
            else
                figure.counter = 1;
            figure.frameMs = std::max( 1, 1000 / std::max( 1, fps ) );
            figure.next = now + std::chrono::milliseconds( figure.frameMs );
        }

        // FUN_006044A0: one frame on.
        void step( Figure & figure )
        {
            const ActionFrames * shown = frames( figure.action );
            const int32_t count = shown != nullptr ? static_cast<int32_t>( shown->frames.size() ) : 1;
            if ( figure.frame + 1 < count ) {
                ++figure.frame;
                return;
            }
            const int32_t current = figure.action;
            if ( current != 9 && current != 10 && current != 13 && frames( 13 ) != nullptr ) {
                figure.action = 13;
                figure.frame = 0;
                return;
            }
            if ( --figure.counter > 0 ) {
                if ( current == 13 && frames( figure.chosen ) != nullptr )
                    figure.action = figure.chosen;
                figure.frame = 0;
                return;
            }
            const auto now = figure.next;
            if ( current == 9 ) {
                setAction( figure, 10, now );
                return;
            }
            if ( current == 10 ) {
                setAction( figure, 8, now );
                return;
            }
            _random = _random * 0x343FDu + 0x269EC3u; // the game's LCG (DAT_00AC16F8)
            static constexpr std::array<int32_t, 10> picks{ 0, 1, 3, 4, 5, 12, 14, 9, 9, 9 };
            int32_t next = picks[( _random >> 16 & 0x7FFFu ) % 10];
            if ( figure.chosen != 14 )
                next = 14;
            if ( frames( next ) == nullptr )
                next = 14;
            setAction( figure, next, now );
        }

        int32_t _creature{ -1 };
        engine4heroes::Rect _box{ 0, 0, 0, 0 };
        const AdvActor::Model * _model{ nullptr };
        double _scale{ 1.0 };
        engine4heroes::Sprite _backdrop;
        std::map<int32_t, ActionFrames> _actions;
        std::vector<Figure> _figures;
        uint32_t _random{ 1 };
        bool _ready{ false };
    };

    // A vertical scrollbar at a marker box (the adventure panel's Army_Scrollbar / Town_Scrollbar),
    // from layers.control.vertical_scroll: Up_Released (39x50) at the top, Down_Released (39x56) at
    // the bottom, the 78 px Background repeated between them and the 21x27 Thumb (at x 8) along that
    // track, at `offset` of `maximum`. The 39 px art is centred on the box. The Pressed forms are
    // for a held arrow (`held`: -1 up, 1 down). 🟡 How the original stretches the track is not
    // traced.
    void drawVerticalScrollbar( engine4heroes::Image & target, const engine4heroes::Rect & box, const size_t offset, const size_t maximum,
                                const std::vector<engine4heroes::Sprite> & art, const std::vector<std::string> & names, const int32_t held = 0 )
    {
        const auto piece = [&]( const char * wanted ) -> const engine4heroes::Sprite * {
            for ( size_t i = 0; i < art.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == wanted )
                    return &art[i];
            }
            return nullptr;
        };
        const engine4heroes::Sprite * up = piece( held < 0 ? "up_pressed" : "up_released" );
        const engine4heroes::Sprite * down = piece( held > 0 ? "down_pressed" : "down_released" );
        const engine4heroes::Sprite * track = piece( "background" );
        const engine4heroes::Sprite * thumb = piece( "thumb" );
        if ( up == nullptr || down == nullptr || track == nullptr || thumb == nullptr || box.height <= up->height() + down->height() )
            return;
        const int32_t x = box.x + ( box.width - up->width() ) / 2;
        const int32_t trackTop = box.y + up->height();
        const int32_t trackBottom = box.y + box.height - down->height();
        for ( int32_t y = trackTop; y < trackBottom; y += track->height() )
            engine4heroes::Blit( *track, 0, 0, target, x, y, track->width(), std::min( track->height(), trackBottom - y ) );
        engine4heroes::Blit( *up, target, x, box.y );
        engine4heroes::Blit( *down, target, x, trackBottom );
        const int32_t travel = std::max( 0, trackBottom - trackTop - thumb->height() );
        const int32_t thumbY = trackTop + ( maximum > 0 ? static_cast<int32_t>( std::min( offset, maximum ) * static_cast<size_t>( travel ) / maximum ) : 0 );
        engine4heroes::Blit( *thumb, target, x + thumb->x(), thumbY );
    }

    // The split dialog's two boxes (Game::showSplitDialog's paintBox), each with its own figures.
    Game::CreatureBoxPainter creatureBoxPainter( const int32_t creature )
    {
        auto previews = std::make_shared<std::array<CreaturePreview, 2>>();
        return [previews, creature]( const int32_t box, const engine4heroes::Rect & area, const bool force ) {
            CreaturePreview & preview = ( *previews )[static_cast<size_t>( box & 1 )];
            const engine4heroes::Rect & built = preview.box();
            if ( preview.creature() != creature || built.x != area.x || built.y != area.y || built.width != area.width || built.height != area.height )
                preview.build( creature, area );
            return preview.draw( engine4heroes::Display::instance(), force );
        };
    }

    // The adventure panel's two scroll submenus share the original scroll art (game_scrollmenu).
    // Returns the selected row, or -1 when dismissed.
    int32_t showAdventureSubmenu( const bool optionsMenu, const std::function<void()> & updateBackground )
    {
        const std::vector<Game::ScrollMenuEntry> entries = optionsMenu
            ? std::vector<Game::ScrollMenuEntry>{ { "New Scenario", "", 110, 28 }, { "New Campaign", "", 140, 28 }, { "Load Game", "", 170, 28 },
                                                  { "Save Game", "", 200, 28 }, { "Restart Game", "", 230, 28 }, { "Game Settings", "", 260, 28 },
                                                  { "Main Menu", "", 290, 28 }, { "Quit", "", 320, 28 } }
            : std::vector<Game::ScrollMenuEntry>{ { "Scenario", "Information", 106, 44 }, { "Kingdom", "Overview", 154, 44 },
                                                  { "Quest Log", "", 204, 28 }, { "Marketplace", "", 235, 28 }, { "Thieves Guild", "", 266, 28 },
                                                  { "Trade", "", 297, 28 }, { "View World", "", 328, 28 }, { "View Puzzle", "", 359, 28 },
                                                  { "Dig for Treasure", "", 390, 28 }, { "View Caravans", "", 421, 28 }, { "Replay Turn", "", 452, 28 } };
        // Keep the scroll immediately to the left of the vertical toolbar at every supported
        // resolution (527 at 800 wide, 751 at 1024 and 1007 at 1280).
        const int32_t x = engine4heroes::Display::instance().width() - 273;
        return Game::showScrollMenu( entries, x, optionsMenu ? 18 : 34, optionsMenu ? 260 : 380, updateBackground );
    }

    void softenResourceTagEdge( engine4heroes::Sprite & tag )
    {
        const int32_t width = tag.width();
        const int32_t height = tag.height();
        const std::vector<uint32_t> original( tag.image(), tag.image() + static_cast<size_t>( width ) * height );
        constexpr std::array<int32_t, 3> weights{ 1, 2, 1 };
        for ( int32_t y = 0; y < height; ++y ) {
            for ( int32_t x = 0; x < width; ++x ) {
                bool nearEdge = false;
                uint32_t weightedAlpha = 0;
                uint32_t weightedRed = 0;
                uint32_t weightedGreen = 0;
                uint32_t weightedBlue = 0;
                for ( int32_t dy = -1; dy <= 1; ++dy ) {
                    for ( int32_t dx = -1; dx <= 1; ++dx ) {
                        const int32_t sampleX = x + dx;
                        const int32_t sampleY = y + dy;
                        if ( sampleX < 0 || sampleX >= width || sampleY < 0 || sampleY >= height ) {
                            nearEdge = true;
                            continue;
                        }
                        const uint32_t pixel = original[static_cast<size_t>( sampleY ) * width + sampleX];
                        const uint32_t alpha = pixel >> 24;
                        if ( alpha < 255 )
                            nearEdge = true;
                        const uint32_t contribution = alpha * weights[static_cast<size_t>( dy + 1 )] * weights[static_cast<size_t>( dx + 1 )];
                        weightedAlpha += contribution;
                        weightedRed += ( pixel & 0xFF ) * contribution;
                        weightedGreen += ( ( pixel >> 8 ) & 0xFF ) * contribution;
                        weightedBlue += ( ( pixel >> 16 ) & 0xFF ) * contribution;
                    }
                }
                if ( !nearEdge )
                    continue; // Keep the parchment texture and future number area sharp.
                const uint32_t alpha = ( weightedAlpha + 8 ) / 16;
                tag.image()[static_cast<size_t>( y ) * width + x]
                    = weightedAlpha == 0 ? 0
                                         : ( weightedRed / weightedAlpha ) | ( ( weightedGreen / weightedAlpha ) << 8 )
                                               | ( ( weightedBlue / weightedAlpha ) << 16 ) | ( alpha << 24 );
            }
        }
    }

    engine4heroes::Sprite loadCustomResourceTag( const char * fileName, const int32_t width, const int32_t height )
    {
#ifdef WITH_IMAGE
        // SDL3 owns the returned string; it must not be freed.
        const char * basePath = SDL_GetBasePath();
        if ( basePath == nullptr )
            return {};
        const std::string path = std::string( basePath ) + "assets/ui/" + fileName;

        SDL_Surface * loaded = IMG_Load( path.c_str() );
        if ( loaded == nullptr )
            return {};
        SDL_Surface * source = SDL_ConvertSurface( loaded, SDL_PIXELFORMAT_RGBA32 );
        SDL_DestroySurface( loaded );
        if ( source == nullptr )
            return {};

        int32_t left = source->w;
        int32_t top = source->h;
        int32_t right = -1;
        int32_t bottom = -1;
        if ( !SDL_LockSurface( source ) ) {
            SDL_DestroySurface( source );
            return {};
        }
        for ( int32_t y = 0; y < source->h; ++y ) {
            const auto * row = reinterpret_cast<const uint32_t *>( static_cast<const uint8_t *>( source->pixels ) + y * source->pitch );
            for ( int32_t x = 0; x < source->w; ++x ) {
                uint8_t red = 0;
                uint8_t green = 0;
                uint8_t blue = 0;
                uint8_t alpha = 0;
                SDL_GetRGBA( row[x], SDL_GetPixelFormatDetails( source->format ), nullptr, &red, &green, &blue, &alpha );
                if ( alpha < 16 )
                    continue;
                left = std::min( left, x );
                top = std::min( top, y );
                right = std::max( right, x );
                bottom = std::max( bottom, y );
            }
        }
        SDL_UnlockSurface( source );
        if ( right < left || bottom < top ) {
            SDL_DestroySurface( source );
            return {};
        }

        SDL_Surface * scaled = SDL_CreateSurface( width, height, SDL_PIXELFORMAT_RGBA32 );
        if ( scaled == nullptr ) {
            SDL_DestroySurface( source );
            return {};
        }
        SDL_SetSurfaceBlendMode( source, SDL_BLENDMODE_NONE );
        const SDL_Rect crop{ left, top, right - left + 1, bottom - top + 1 };
        const bool blitResult = SDL_BlitSurfaceScaled( source, &crop, scaled, nullptr, SDL_SCALEMODE_NEAREST );
        SDL_DestroySurface( source );
        if ( !blitResult || !SDL_LockSurface( scaled ) ) {
            SDL_DestroySurface( scaled );
            return {};
        }

        engine4heroes::Sprite tag( width, height );
        for ( int32_t y = 0; y < height; ++y ) {
            const auto * row = reinterpret_cast<const uint32_t *>( static_cast<const uint8_t *>( scaled->pixels ) + y * scaled->pitch );
            for ( int32_t x = 0; x < width; ++x ) {
                uint8_t red = 0;
                uint8_t green = 0;
                uint8_t blue = 0;
                uint8_t alpha = 0;
                SDL_GetRGBA( row[x], SDL_GetPixelFormatDetails( scaled->format ), nullptr, &red, &green, &blue, &alpha );
                // Image generation left a few nearly transparent red edge pixels.
                if ( red > 200 && green < 60 && blue < 60 )
                    alpha = 0;
                tag.image()[static_cast<size_t>( y ) * width + x]
                    = red | ( static_cast<uint32_t>( green ) << 8 ) | ( static_cast<uint32_t>( blue ) << 16 ) | ( static_cast<uint32_t>( alpha ) << 24 );
            }
        }
        SDL_UnlockSurface( scaled );
        SDL_DestroySurface( scaled );
        softenResourceTagEdge( tag );
        return tag;
#else
        (void)fileName;
        (void)width;
        (void)height;
        return {};
#endif
    }

    // Largest all-free rectangle of `covered` (row-major, width x height), by the standard
    // largest-rectangle-in-histogram sweep.
    engine4heroes::Rect largestFreeRect( const std::vector<uint8_t> & covered, const int32_t width, const int32_t height )
    {
        std::vector<int32_t> heights( static_cast<size_t>( width ) + 1, 0 );
        engine4heroes::Rect best{ 0, 0, 0, 0 };
        int64_t bestArea = 0;
        for ( int32_t y = 0; y < height; ++y ) {
            for ( int32_t x = 0; x < width; ++x )
                heights[static_cast<size_t>( x )] = covered[static_cast<size_t>( y ) * width + x] ? 0 : heights[static_cast<size_t>( x )] + 1;
            std::vector<int32_t> stack;
            for ( int32_t x = 0; x <= width; ++x ) {
                while ( !stack.empty() && heights[static_cast<size_t>( stack.back() )] >= heights[static_cast<size_t>( x )] ) {
                    const int32_t barHeight = heights[static_cast<size_t>( stack.back() )];
                    stack.pop_back();
                    const int32_t left = stack.empty() ? 0 : stack.back() + 1;
                    const int64_t area = static_cast<int64_t>( barHeight ) * ( x - left );
                    if ( area > bestArea ) {
                        bestArea = area;
                        best = { left, y - barHeight + 1, x - left, barHeight };
                    }
                }
                stack.push_back( x );
            }
        }
        return best;
    }

    // Half of the adventure layout's images are not art but REGION MARKERS: thin, entirely black
    // outlines of the panel's hot areas (the mini-map box, each resource counter, the hero and
    // army slots, the buttons). 33 of the 1280 layout's 62 images are like this - e.g. image 0 is
    // 232x132 with 363 opaque pixels, image 10 is 53x53 with 105, all of them pure black. The
    // original does not draw them; blitting them left black boxes and lines over the side panel
    // (user's screenshot, 2026-09-20). A piece counts as a marker when every opaque pixel of it
    // is black.
    bool isRegionMarker( const engine4heroes::Sprite & piece )
    {
        const uint32_t * pixels = piece.image();
        const size_t count = static_cast<size_t>( piece.width() ) * static_cast<size_t>( piece.height() );
        bool anyOpaque = false;
        for ( size_t i = 0; i < count; ++i ) {
            if ( ( pixels[i] >> 24 ) == 0 )
                continue;
            anyOpaque = true;
            if ( ( pixels[i] & 0xFFu ) >= 16 || ( ( pixels[i] >> 8 ) & 0xFFu ) >= 16 || ( ( pixels[i] >> 16 ) & 0xFFu ) >= 16 )
                return false;
        }
        return anyOpaque;
    }

    AdventureFrame loadAdventureFrame( const int32_t width, const int32_t height )
    {
        AdventureFrame frame;
        std::vector<engine4heroes::Sprite> resourceValueTags;
        std::vector<std::string> pieceNames;
        int32_t selectedLayoutWidth = 0;
        for ( const char * name : { "layers.adventure.1280.h4d", "layers.adventure.1024.h4d", "layers.adventure.0800.h4d" } ) {
            const int32_t layoutWidth = std::atoi( std::string( name ).substr( 17, 4 ).c_str() );
            if ( layoutWidth > width )
                continue;
            pieceNames.clear();
            frame.pieces = loadLayers( name, &pieceNames );
            if ( !frame.pieces.empty() ) {
                selectedLayoutWidth = layoutWidth;
                break;
            }
        }

        if ( selectedLayoutWidth == 800 && frame.pieces.size() > 39 ) {
            // Meet the map frame's transparent-aware opening (x=19..488)
            // without running under its opaque border. Keep the slots inside
            // the narrower visible core (x=21..480).
            constexpr int32_t capWidth = 8;
            constexpr int32_t tabLeft = 19;
            constexpr int32_t tabRight = 488;
            const int32_t tabWidth = tabRight - tabLeft;
            const int32_t tabTop = frame.pieces[25].y();
            engine4heroes::Sprite originalBar = std::move( frame.pieces[25] );
            engine4heroes::Sprite expandedBar( tabWidth, originalBar.height(), tabLeft, tabTop );
            for ( int32_t y = 0; y < expandedBar.height(); ++y ) {
                for ( int32_t x = 0; x < expandedBar.width(); ++x ) {
                    const int32_t sourceX = x < capWidth ? x
                                            : x >= tabWidth - capWidth
                                                ? originalBar.width() - ( tabWidth - x )
                                                : capWidth + ( x - capWidth ) * ( originalBar.width() - 2 * capWidth ) / ( tabWidth - 2 * capWidth );
                    expandedBar.image()[static_cast<size_t>( y ) * tabWidth + x]
                        = originalBar.image()[static_cast<size_t>( y ) * originalBar.width() + sourceX];
                }
            }
            frame.pieces[25] = std::move( expandedBar );
            frame.pieces[14].setPosition( tabLeft + tabWidth - frame.pieces[14].width(), tabTop );

            // Seven equally spaced resource slots: each icon is centred over its value
            // plate. The black 48x18 pieces are hit regions, not artwork, but keep them
            // aligned with the new positions for when resource counts are implemented.
            constexpr std::array<size_t, 7> iconIndices{ 20, 29, 4, 11, 23, 38, 13 };
            constexpr std::array<size_t, 7> valueRegions{ 21, 30, 5, 12, 24, 39, 15 };
            // Use our blank parchment plates for the values. Gold gets a little more room.
            // Keep the original town plates as a fallback if the custom files are absent.
            const engine4heroes::Sprite standardTag = loadCustomResourceTag( "resource-tag-standard-v3.png", 47, 15 );
            const engine4heroes::Sprite goldTag = loadCustomResourceTag( "resource-tag-gold-long-v3.png", 58, 15 );
            const std::vector<engine4heroes::Sprite> townLayers
                = standardTag.empty() || goldTag.empty() ? loadLayers( "layers.town.0800.h4d" ) : std::vector<engine4heroes::Sprite>{};
            constexpr std::array<int32_t, 7> townPlateX{ 289, 350, 408, 466, 525, 584, 645 };
            for ( size_t i = 0; i < iconIndices.size(); ++i ) {
                // Leave room for the wider gold plate before the right end cap.
                constexpr int32_t slotInset = 40;
                constexpr int32_t slotAreaLeft = 21;
                constexpr int32_t slotAreaWidth = 459;
                const int32_t centreX = slotAreaLeft + slotInset + static_cast<int32_t>( i ) * ( slotAreaWidth - 2 * slotInset ) / 6;
                engine4heroes::Sprite & icon = frame.pieces[iconIndices[i]];
                icon.setPosition( centreX - icon.width() / 2, tabTop + 38 - icon.height() );
                engine4heroes::Sprite & region = frame.pieces[valueRegions[i]];
                region.setPosition( centreX - region.width() / 2, tabTop + 37 );
                engine4heroes::Sprite tag = i == iconIndices.size() - 1 ? goldTag : standardTag;
                if ( tag.empty() && townLayers.size() > 1 ) {
                    tag = engine4heroes::Crop( townLayers[1], townPlateX[i], 174, 47, 15 );
                    if ( !tag.empty() ) {
                        // Only the four corner pixels are outside the original rounded plate.
                        uint32_t * pixels = tag.image();
                        pixels[0] = 0;
                        pixels[tag.width() - 1] = 0;
                        pixels[static_cast<size_t>( tag.height() - 1 ) * tag.width()] = 0;
                        pixels[static_cast<size_t>( tag.height() ) * tag.width() - 1] = 0;
                    }
                }
                if ( !tag.empty() ) {
                    tag.setPosition( centreX - tag.width() / 2, tabTop + 39 );
                    resourceValueTags.push_back( std::move( tag ) );
                }
            }
        }

        // The amount markers, found by name in every layout ("Gold_Number", "wood_number"...), after
        // the 800 layout above has moved them - before the pieces are reordered below.
        for ( size_t i = 0; i < frame.pieces.size() && i < pieceNames.size(); ++i ) {
            std::string lower = pieceNames[i];
            std::transform( lower.begin(), lower.end(), lower.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            constexpr std::array<const char *, H4Map::MATERIAL_COUNT> markerNames{ "gold_number", "wood_number", "ore_number", "crystal_number",
                                                                                  "sulfur_number", "mercury_number", "gems_number" };
            for ( size_t material = 0; material < markerNames.size(); ++material ) {
                if ( lower == markerNames[material] )
                    frame.materialValues[material] = { frame.pieces[i].x(), frame.pieces[i].y(), frame.pieces[i].width(), frame.pieces[i].height() };
            }
            if ( lower == "end_turn" )
                frame.endTurn = { frame.pieces[i].x(), frame.pieces[i].y(), frame.pieces[i].width(), frame.pieces[i].height() };
            if ( lower == "day_scroll" )
                frame.dayScroll = { frame.pieces[i].x(), frame.pieces[i].y(), frame.pieces[i].width(), frame.pieces[i].height() };
            if ( lower == "hero_list" )
                frame.heroList = { frame.pieces[i].x(), frame.pieces[i].y(), frame.pieces[i].width(), frame.pieces[i].height() };
            frame.named.emplace( lower, frame.pieces[i] );
        }

        // Only the five covered resource icons need to move in front of the panel backdrop.
        // The 800x600 menu icons are drawn separately below so their hover frames can change.
        size_t backdropIndex = 0;
        std::array<size_t, 5> coveredResourceIcons{};
        if ( selectedLayoutWidth == 1280 ) {
            backdropIndex = 48;
            coveredResourceIcons = { 18, 26, 28, 39, 45 };
        }
        else if ( selectedLayoutWidth == 1024 ) {
            backdropIndex = 27;
            coveredResourceIcons = { 4, 11, 13, 20, 24 };
        }
        else if ( selectedLayoutWidth == 800 ) {
            backdropIndex = 26;
            coveredResourceIcons = { 4, 11, 13, 20, 23 };
        }
        if ( selectedLayoutWidth != 0 && frame.pieces.size() > backdropIndex ) {
            std::vector<engine4heroes::Sprite> ordered;
            ordered.reserve( frame.pieces.size() + resourceValueTags.size() );
            for ( size_t i = 0; i < frame.pieces.size(); ++i ) {
                if ( std::find( coveredResourceIcons.begin(), coveredResourceIcons.end(), i ) != coveredResourceIcons.end() )
                    continue;
                ordered.push_back( std::move( frame.pieces[i] ) );
                if ( i == backdropIndex ) {
                    for ( engine4heroes::Sprite & tag : resourceValueTags )
                        ordered.push_back( std::move( tag ) );
                    for ( const size_t iconIndex : coveredResourceIcons ) {
                        if ( iconIndex < frame.pieces.size() )
                            ordered.push_back( std::move( frame.pieces[iconIndex] ) );
                    }
                }
            }
            frame.pieces = std::move( ordered );
        }
        // Split the region markers off: they are the panel's layout, not art, so they are kept as
        // rectangles and never drawn or measured.
        for ( const engine4heroes::Sprite & piece : frame.pieces ) {
            if ( isRegionMarker( piece ) )
                frame.regions.push_back( { piece.x(), piece.y(), piece.width(), piece.height() } );
        }
        frame.pieces.erase( std::remove_if( frame.pieces.begin(), frame.pieces.end(), isRegionMarker ), frame.pieces.end() );
        if ( frame.pieces.empty() ) {
            frame.viewport = { 0, 0, width, height };
            frame.core = frame.viewport;
            return frame;
        }

        // The opening: the bounding box of everything the art does not cover OPAQUELY. The map is
        // drawn there and the pieces are blitted back on top, so the ornate bands show the map
        // through their gaps exactly as the original does.
        std::vector<uint8_t> opaque( static_cast<size_t>( width ) * static_cast<size_t>( height ), 0 );
        // Coverage by whole piece rectangles: the largest rectangle they leave entirely alone is
        // the map area proper (`core`), used for the scroll band.
        std::vector<uint8_t> covered( static_cast<size_t>( width ) * static_cast<size_t>( height ), 0 );
        for ( const engine4heroes::Sprite & piece : frame.pieces ) {
            for ( int32_t y = std::max( piece.y(), 0 ); y < std::min( piece.y() + piece.height(), height ); ++y ) {
                const uint32_t * pixels = piece.image() + static_cast<size_t>( y - piece.y() ) * static_cast<size_t>( piece.width() );
                for ( int32_t x = std::max( piece.x(), 0 ); x < std::min( piece.x() + piece.width(), width ); ++x ) {
                    covered[static_cast<size_t>( y ) * width + x] = 1;
                    if ( ( pixels[x - piece.x()] >> 24 ) != 0 )
                        opaque[static_cast<size_t>( y ) * width + x] = 1;
                }
            }
        }
        int32_t left = width, top = height, right = 0, bottom = 0;
        for ( int32_t y = 0; y < height; ++y ) {
            for ( int32_t x = 0; x < width; ++x ) {
                if ( opaque[static_cast<size_t>( y ) * width + x] )
                    continue;
                left = std::min( left, x );
                right = std::max( right, x + 1 );
                top = std::min( top, y );
                bottom = std::max( bottom, y + 1 );
            }
        }
        frame.viewport = left < right && top < bottom ? engine4heroes::Rect{ left, top, right - left, bottom - top } : engine4heroes::Rect{ 0, 0, width, height };
        frame.core = largestFreeRect( covered, width, height );
        if ( selectedLayoutWidth == 800 ) {
            // The inset resource bar leaves a few transparent pixels beside its ends.
            // Those are frame decoration, not an extension of the map viewport.
            const int32_t coreBottom = frame.core.y + frame.core.height;
            frame.viewport.height = std::min( frame.viewport.height, coreBottom - frame.viewport.y );
        }
        return frame;
    }

    // The mini-map's terrain palette, read straight out of heroes4.exe (UI.md, "Mini-map"):
    // `FUN_0079EDD0` holds one BGR triple per terrain type - two for types 0-8, which have the two
    // variants `terrainCode` bit 8 selects - and `FUN_0079F4A0` converts them to the screen format.
    // Index = terrain type, exactly the engine's own 0..18 (TerrainAssets::terrainImageId).
    constexpr uint8_t minimapPalette[19][2][3] = {
        { { 83, 133, 183 }, { 65, 104, 143 } }, // 0  water
        { { 68, 96, 19 }, { 44, 103, 15 } }, // 1  grass (dry / green)
        { { 122, 121, 99 }, { 176, 175, 144 } }, // 2  rough
        { { 62, 65, 37 }, { 107, 112, 64 } }, // 3  swamp
        { { 131, 26, 13 }, { 53, 33, 47 } }, // 4  lava
        { { 233, 236, 245 }, { 190, 203, 241 } }, // 5  snow
        { { 222, 210, 145 }, { 252, 206, 96 } }, // 6  sand
        { { 112, 88, 64 }, { 88, 76, 48 } }, // 7  dirt
        { { 165, 156, 107 }, { 216, 209, 182 } }, // 8  subterranean
        { { 83, 133, 183 }, { 83, 133, 183 } }, // 9  river, water
        { { 223, 47, 0 }, { 223, 47, 0 } }, // 10 river, lava
        { { 190, 203, 241 }, { 190, 203, 241 } }, // 11 river, ice
        { { 105, 107, 121 }, { 105, 107, 121 } }, // 12 magic plains
        { { 186, 127, 211 }, { 186, 127, 211 } }, // 13 magic, life
        { { 104, 83, 211 }, { 104, 83, 211 } }, // 14 magic, order
        { { 31, 30, 45 }, { 31, 30, 45 } }, // 15 magic, death
        { { 155, 38, 38 }, { 155, 38, 38 } }, // 16 magic, chaos
        { { 62, 197, 80 }, { 62, 197, 80 } }, // 17 magic, nature
        { { 144, 64, 15 }, { 144, 64, 15 } }, // 18 field of glory
    };

    uint32_t minimapColour( const int16_t terrainCode )
    {
        const int32_t type = terrainCode & 0xFF;
        const int32_t variant = ( terrainCode >> 8 ) & 1;
        if ( type < 0 || type > 18 )
            return 0xFF000000u;
        const uint8_t * rgb = minimapPalette[type][variant];
        return 0xFF000000u | ( static_cast<uint32_t>( rgb[2] ) << 16 ) | ( static_cast<uint32_t>( rgb[1] ) << 8 ) | rgb[0];
    }

    // Roads are not shown on the original mini-map. User-selected colours for stone, dirt,
    // and cobblestone roads, in roadCode order.
    constexpr uint32_t minimapRoadPalette[4] = { 0, 0xFF645E5Eu, 0xFFAB9586u, 0xFF836C57u };


    // The mini-map's player colours (heroes4.exe `FUN_0079F710`, same B,G,R storage), in the
    // table's own order - which is the player id, 0-based: the three heroes of "A Land without a
    // King" are players 0, 1 and 2 and the original marks them red, blue and green. The last
    // entry is the neutral grey the game appends through `FUN_005C7700`.
    constexpr uint8_t minimapPlayerPalette[7][3] = {
        { 230, 60, 60 }, // 0 red
        { 22, 51, 224 }, // 1 blue
        { 20, 160, 20 }, // 2 green
        { 248, 157, 13 }, // 3 orange
        { 210, 70, 210 }, // 4 purple
        { 220, 220, 70 }, // 5 teal
        { 160, 160, 160 }, // 6 neutral / unowned
    };

    uint32_t minimapPlayerColour( const uint8_t player )
    {
        const uint8_t * rgb = minimapPlayerPalette[player < 6 ? player : 6];
        return 0xFF000000u | ( static_cast<uint32_t>( rgb[2] ) << 16 ) | ( static_cast<uint32_t>( rgb[1] ) << 8 ) | rgb[0];
    }

    // The map's own ornate border - the "painting frame" around the map itself, not around the
    // screen (UI.md, section 3 "Map border frame"). "layers.map_frame.h4d" holds five named
    // images, in this file order: bottom (200x50), corner (50x50), left (50x200), right (50x200),
    // top (200x50). heroes4.exe looks them up by name in FUN_0077B1B0 and draws them entirely
    // OUTSIDE the map rectangle: each band is 50 px thick and tiled with its own length, the
    // phase anchored on the rectangle's own corner, and the single corner image is blitted
    // unmirrored at each of the four outside corners.
    struct MapBorder
    {
        std::vector<engine4heroes::Sprite> images;

        bool valid() const
        {
            return images.size() == 5;
        }
        const engine4heroes::Sprite & bottom() const
        {
            return images[0];
        }
        const engine4heroes::Sprite & corner() const
        {
            return images[1];
        }
        const engine4heroes::Sprite & left() const
        {
            return images[2];
        }
        const engine4heroes::Sprite & right() const
        {
            return images[3];
        }
        const engine4heroes::Sprite & top() const
        {
            return images[4];
        }
    };

    MapBorder loadMapBorder()
    {
        MapBorder border;
        border.images = loadLayers( "layers.map_frame.h4d" );
        return border;
    }

    // Blits one 32-bit sprite into an RGB565 view surface at map-pixel (mapX, mapY), clipped to
    // `clip` (surface coordinates) and to the surface. Same alpha rules as engine4heroes::Blit.
    void blitToSurface( TerrainRaster::Surface & surface, const TerrainRenderer::Camera & view, const engine4heroes::Sprite & sprite, const int32_t mapX,
                        const int32_t mapY, const TerrainRaster::ClipRect & clip )
    {
        const int32_t originX = mapX + sprite.x() - view.viewLeft;
        const int32_t originY = mapY + sprite.y() - view.viewTop;
        const int32_t left = std::max( { originX, clip.left, 0 } );
        const int32_t top = std::max( { originY, clip.top, 0 } );
        const int32_t right = std::min( { originX + sprite.width(), clip.right, surface.width } );
        const int32_t bottom = std::min( { originY + sprite.height(), clip.bottom, surface.height } );
        const uint32_t * source = sprite.image();
        for ( int32_t y = top; y < bottom; ++y ) {
            const uint32_t * sourceRow = source + static_cast<size_t>( y - originY ) * static_cast<size_t>( sprite.width() );
            uint16_t * destinationRow = surface.pixels.data() + static_cast<size_t>( y ) * static_cast<size_t>( surface.width );
            for ( int32_t x = left; x < right; ++x ) {
                const uint32_t pixel = sourceRow[x - originX];
                const uint32_t alpha = pixel >> 24;
                if ( alpha == 0 )
                    continue;
                uint32_t red = pixel & 0xFF, green = ( pixel >> 8 ) & 0xFF, blue = ( pixel >> 16 ) & 0xFF;
                if ( alpha != 255 ) {
                    const uint32_t under = TerrainRaster::rgb565ToImagePixel( destinationRow[x] );
                    red = ( ( under & 0xFF ) * ( 255 - alpha ) + red * alpha ) / 255;
                    green = ( ( ( under >> 8 ) & 0xFF ) * ( 255 - alpha ) + green * alpha ) / 255;
                    blue = ( ( ( under >> 16 ) & 0xFF ) * ( 255 - alpha ) + blue * alpha ) / 255;
                }
                destinationRow[x] = TerrainRaster::toRgb565( static_cast<uint8_t>( red ), static_cast<uint8_t>( green ), static_cast<uint8_t>( blue ) );
            }
        }
    }

    // "layers.cursor.scroll.h4d" is 8 arrow images, each followed by a 1x1 image marking its
    // hotspot. Returns arrow + hotspot per direction, indexed by (dy + 1) * 3 + (dx + 1).
    struct ScrollCursors
    {
        std::array<const engine4heroes::Sprite *, 9> arrow{};
        std::array<engine4heroes::Point, 9> hotspot{};
        std::vector<engine4heroes::Sprite> images;

        bool valid() const
        {
            return !images.empty();
        }
    };

    ScrollCursors loadScrollCursors()
    {
        ScrollCursors cursors;
        cursors.images = loadLayers( "layers.cursor.scroll.h4d" );
        for ( size_t i = 0; i + 1 < cursors.images.size(); i += 2 ) {
            const engine4heroes::Sprite & arrow = cursors.images[i];
            const engine4heroes::Sprite & marker = cursors.images[i + 1];
            if ( arrow.empty() || marker.width() != 1 )
                continue;
            // The hotspot sits at the arrow's pointing end, so its offset from the arrow's centre
            // gives the direction.
            const int32_t dx = marker.x() - ( arrow.x() + arrow.width() / 2 );
            const int32_t dy = marker.y() - ( arrow.y() + arrow.height() / 2 );
            const int32_t stepX = std::abs( dx ) * 3 < arrow.width() ? 0 : ( dx > 0 ? 1 : -1 );
            const int32_t stepY = std::abs( dy ) * 3 < arrow.height() ? 0 : ( dy > 0 ? 1 : -1 );
            const size_t index = static_cast<size_t>( ( stepY + 1 ) * 3 + ( stepX + 1 ) );
            cursors.arrow[index] = &arrow;
            cursors.hotspot[index] = { marker.x(), marker.y() };
        }
        return cursors;
    }

    // The horse the pointer becomes over a tile the selected hero can walk to
    // ("layers.cursor.move.h4d", ADVENTURE_MAP.md 43h). Images 0..3 are the same horse with the
    // journey's length written beside it - no number, "2", "3", "4+" turns - and the last image is
    // a 1x1 pixel marking the hotspot.
    struct MoveCursor
    {
        std::vector<engine4heroes::Sprite> images;
        engine4heroes::Point hotspot{ 0, 0 };

        bool valid() const
        {
            return images.size() >= 2;
        }

        // The horse for a journey of that many turns, clamped to the "4+" image.
        const engine4heroes::Sprite * forTurns( const int32_t turns ) const
        {
            if ( !valid() )
                return nullptr;
            const size_t frames = images.size() - 1;
            return &images[static_cast<size_t>( std::clamp<int32_t>( turns - 1, 0, static_cast<int32_t>( frames ) - 1 ) )];
        }
    };

    // "layers.cursor.activate.h4d" - the rearing horse shown over an object the hero can visit - has
    // the same layout (turn counts, then the hotspot marker), so it loads the same way.
    MoveCursor loadMoveCursor( const char * resource = "layers.cursor.move.h4d" )
    {
        MoveCursor cursor;
        cursor.images = loadLayers( resource );
        if ( cursor.images.empty() )
            return cursor;
        const engine4heroes::Sprite & marker = cursor.images.back();
        cursor.hotspot = marker.width() == 1 ? engine4heroes::Point{ marker.x(), marker.y() } : engine4heroes::Point{ 0, 0 };
        return cursor;
    }

    uint32_t composeColor( const uint8_t r, const uint8_t g, const uint8_t b )
    {
        return 0xFF000000u | ( static_cast<uint32_t>( b ) << 16 ) | ( static_cast<uint32_t>( g ) << 8 ) | r;
    }

    // H4Player: 0=Red, 1=Blue, 2=Green, 3=Orange, 4=Purple, 5=Teal, 6=Neutral.
    uint32_t playerColor( const uint8_t player )
    {
        switch ( player ) {
        case 0:
            return composeColor( 220, 30, 30 ); // Red
        case 1:
            return composeColor( 30, 90, 220 ); // Blue
        case 2:
            return composeColor( 30, 160, 60 ); // Green
        case 3:
            return composeColor( 230, 140, 20 ); // Orange
        case 4:
            return composeColor( 150, 60, 200 ); // Purple
        case 5:
            return composeColor( 30, 160, 160 ); // Teal
        default:
            return composeColor( 150, 150, 150 ); // Neutral
        }
    }

    using Materials = std::array<int32_t, H4Map::MATERIAL_COUNT>;

    // What each player owns, by H4Player colour. Lives for one game (showAdventureMap), across the
    // level screens and the dialogs that rebuild them.
    struct Kingdom
    {
        std::array<Materials, 6> materials{};
        // Each player's gold below one piece, in 1/256ths (player +0xAC): the treasuries' interest
        // collects here until it makes whole gold (FUN_007E3E70).
        std::array<int32_t, 6> goldFraction{};
        // The keymaster tents' command words each player has (heroes4.exe FUN_007E10C0 / FUN_007E10A0
        // on the player): one bit per colour, keyColour order (ADVENTURE_MAP.md 53).
        std::array<uint8_t, 6> keys{};
        // Which tunnel leads to which (pairTunnels), worked out on the first visit of one.
        std::optional<std::map<size_t, size_t>> tunnels;
        // The towers, huts and oracles each player has seen (map.objects indices; heroes4.exe keeps a
        // bit or byte per team / player on the object).
        std::array<std::set<size_t>, 6> lookouts;
        // Days since the scenario began: 0 is Month 1, Week 1, Day 1 (the day scroll,
        // heroes4.exe FUN_00658A10). End Turn moves it on.
        int32_t day{ 0 };
        // What the setup screen chose, for the Scenario Information window: the player difficulty
        // (game +0x64C, 0 easy .. 4 impossible) and each colour's team (player +0x2B8; -1 for a colour
        // not in the game, one team per colour without a setup).
        int32_t playerDifficulty{ 1 };
        std::array<int32_t, 6> teamOfColor{ -1, -1, -1, -1, -1, -1 };
        // The played hero of each colour (the engine plays one hero per player): what the map's
        // objects have given it, in heroes4.exe's t_hero fields (ADVENTURE_MAP.md 45).
        struct HeroState
        {
            int32_t experience{ 0 }; // +0x630
            int32_t damage{ 0 }; // +0x18: Training Grounds +3, Ruby of Offense +6
            int32_t defense{ 0 }; // +0x20: Arena +3, Sapphire of Defense +6
            int32_t speed{ 0 }; // +0x28: Mercenary Camp +1, Emerald of Speed +2
            int32_t spellPoints{ 0 }; // +0x2C, the maximum: Opal of Magic +6
            // The hero's army: seven slots (t_creature_array), the hero in one of them. Filled from
            // the map's army record the first time the adventure screen opens (ArmyStack::slots /
            // heroSlot), then rearranged by dragging in the army strip.
            struct ArmySlot
            {
                bool hero{ false };
                int32_t creature{ -1 };
                int32_t count{ 0 };
                // A hero's slot: which hero (map.heroes index). An army can carry several; the one
                // whose state holds the slots leads it on the map, the others ride along off the
                // map (level -1, as in a garrison). -1 on a hero slot means the army's own hero.
                int32_t heroIndex{ -1 };
                // Luck and morale gained from map objects "until the next battle" (heroes4.exe
                // t_creature_stack +0x54: 20-byte records of kind, amount and the object's type key,
                // FUN_006518F0; the kind's running total at +0x10 + kind * 4). One record per object
                // type (FUN_00652200): a second Faerie Ring gives nothing (ADVENTURE_MAP.md 52).
                struct BattleBonus
                {
                    int32_t kind{}; // 0 luck, 1 morale
                    int32_t amount{};
                    std::string source; // the object's type: "faerie_ring", "fountain.fountain_of_youth", "temple.life"
                };
                std::vector<BattleBonus> bonuses;
                // A creature stack's pack (t_creature_stack's backpack): artifacts it bought in a
                // town's equipment shop. It carries them but cannot use them.
                std::vector<std::string> artifacts;
                bool empty() const
                {
                    return !hero && count <= 0;
                }
                int32_t bonusTotal( const int32_t kind ) const
                {
                    int32_t total = 0;
                    for ( const BattleBonus & bonus : bonuses )
                        if ( bonus.kind == kind )
                            total += bonus.amount;
                    return total;
                }
                bool hasBonusFrom( const std::string & source ) const
                {
                    return std::any_of( bonuses.begin(), bonuses.end(), [&source]( const BattleBonus & bonus ) { return bonus.source == source; } );
                }
            };
            std::array<ArmySlot, 7> army{};
            bool armyFilled{ false };
            // The army screen's choices: the combat formation (0 loose, 1 tight, 2 square) and
            // whether potions sort to the bottom of the backpack. ❓ Not yet: combat uses neither.
            int32_t formation{ 0 };
            bool sortPotions{ false };
            int32_t dreamTeacherVisits{ 0 }; // +0x7A0: the next Dream Teacher gives (visits + 1) x 500
            // The courses taken at a university (map.objects index, skill): "already taken a course
            // in %skill_name here" (heroes4.exe keeps it per hero).
            std::set<std::pair<size_t, int32_t>> studied;
            // The spells the hero knows (t_hero +0x780, a bit per spell id; vtable +0xFC learns one).
            std::set<int32_t> spells;
            // What the hero carries, as "artifacts.<kind>.<Name>" names, in the order it got them.
            // ❓ Not yet: equipping them into slots and their effects.
            std::vector<std::string> artifacts;
            // The objects this hero has used, where each hero may use one only once (their
            // map.objects index): heroes4.exe's per-hero visited set, FUN_0072C480 / FUN_0072C4E0.
            std::set<size_t> visited;
            bool started{ false }; // set from the map's hero once (its level and bonuses)
            // Movement points left today. Every land army gets 1500 a day: a hero's
            // FUN_00731A60 = 1500 x (the table at 0x0098912C for its movement skill level: 100 without
            // it, 125 / 150 / 200 / 250 / 300) + its artifacts' percentage, and each creature's
            // FUN_00651170 = 1500 on land; the army goes as far as its slowest member
            // (ADVENTURE_MAP.md 49). ❓ Not yet: the skill and artifact bonuses, boats.
            int32_t movement{ 1500 };
            // Current spell points (t_hero +0x798); -1 until first needed, which fills them to the
            // maximum. The day's mana-source share already taken, in percent of the maximum (+0x7E8,
            // zeroed each day by the hero's new day, ADVENTURE_MAP.md 52).
            int32_t spellPointsLeft{ -1 };
            int32_t manaRestoredPercent{ 0 };
            // Fountain effects until the next battle (spell effect ids given through hero vtable
            // +0xE4: 0x99 Fountain of Strength, 0x92 Spring of Speed, 0x39 Fountain of Vigor).
            std::set<int32_t> fountainEffects;
            // Movement boosters' timed effects (effect kind 5, FUN_00651E90: amount, the object type,
            // days left): each raises the day's movement while it lasts.
            struct TimedBonus
            {
                int32_t amount{};
                int32_t days{};
                std::string source;
            };
            std::vector<TimedBonus> movementBonuses;
            // Pathfinder lodges: terrain type -> days left of crossing it at the plain cost.
            // Adventure spells cast on the army for the rest of the day (the spell effect ids given through
            // vtable +0xE4 for 1 day, FUN_00508DC0 / FUN_00506190; the new day ends them): 0x6C Pathfinding,
            // 0x84 Endurance.
            std::set<int32_t> dayEffects;
            std::map<int32_t, int32_t> terrainEase;
            uint32_t terrainEaseMask() const
            {
                if ( dayEffects.count( 0x6C ) != 0 )
                    return ~0u; // Pathfinding: no terrain costs more than a plain
                uint32_t mask = 0;
                for ( const auto & [terrain, days] : terrainEase )
                    if ( days > 0 )
                        mask |= 1u << terrain;
                return mask;
            }
            // Aboard a ship (ADVENTURE_MAP.md 58): the ship's alignment 0-5 (its art is
            // adv_actor.ships.<faction>), -1 ashore. `movement` is always the pool of where the hero
            // is; `restMovement` keeps the other one's left today (-1: not started, a whole day's).
            // The path finder keeps both, and a new day refills both (FUN_004FF180's two daily
            // amounts).
            int32_t ship{ -1 };
            int32_t restMovement{ -1 };
            // The player owns a lighthouse: 1000 more a day at sea (FUN_00642740, the owner's
            // lighthouse count above 0).
            bool lighthouse{ false };
            bool aboard() const
            {
                return ship >= 0;
            }
            // The daily movement at sea: 1500 x Seamanship's table at 0x0098912C (100 without the
            // skill; 125 / 150 / 200 / 250 / 300 from Basic to Grandmaster - the help texts' +25% to
            // +200%), + 1000 with a lighthouse. ❓ Not yet: the artifacts' percentage.
            int32_t dailySea() const
            {
                static constexpr std::array<int32_t, 5> percent{ 125, 150, 200, 250, 300 };
                const int32_t mastery = skillMastery( 16 ); // seamanship
                const int32_t table = mastery >= 0 && mastery < 5 ? percent[static_cast<size_t>( mastery )] : 100;
                return 1500 * table / 100 + ( lighthouse ? 1000 : 0 );
            }
            int32_t dailyLand() const
            {
                int32_t total = 1500;
                for ( const TimedBonus & bonus : movementBonuses )
                    total += bonus.amount;
                return total;
            }
            // The day's movement where the hero is now.
            int32_t dailyMovement() const
            {
                return aboard() ? dailySea() : dailyLand();
            }
            // Embarking or landing: the pools trade places.
            void swapMovementPools( const bool toShip )
            {
                const int32_t other = restMovement >= 0 ? restMovement : ( toShip ? dailySea() : dailyLand() );
                restMovement = movement;
                movement = other;
            }
            // The hero's skills as (skill id, mastery 0-4), filled from startingSkills when the hero
            // starts and changed by what teaches it (skillsSet: filled).
            std::vector<std::pair<int32_t, int32_t>> skills;
            bool skillsSet{ false };
            int32_t skillMastery( const int32_t skill ) const
            {
                for ( const auto & [id, mastery] : skills )
                    if ( id == skill )
                        return mastery;
                return -1;
            }
            // FUN_00729FF0: 10 + (5 m + 5) x 2 for each of the five spell point skills (the ids at
            // 0x00989000) + the hero's bonus (+0x2C). ❓ Not yet: artifacts.
            int32_t maxSpellPoints() const
            {
                int32_t total = 10 + spellPoints;
                for ( const auto & [skill, mastery] : skills )
                    if ( skill == 21 || skill == 24 || skill == 27 || skill == 30 || skill == 33 )
                        total += ( mastery * 5 + 5 ) * 2;
                return total;
            }
            int32_t currentSpellPoints() const
            {
                return spellPointsLeft < 0 ? maxSpellPoints() : spellPointsLeft;
            }
            // The hero's new day below the maximum: + 2 + (2 m + 2) per spell point skill, capped.
            void regainSpellPoints()
            {
                const int32_t maximum = maxSpellPoints();
                if ( spellPointsLeft < 0 || spellPointsLeft >= maximum )
                    return;
                int32_t gained = 2;
                for ( const auto & [skill, mastery] : skills )
                    if ( skill == 21 || skill == 24 || skill == 27 || skill == 30 || skill == 33 )
                        gained += mastery * 2 + 2;
                spellPointsLeft = std::min( maximum, spellPointsLeft + gained );
            }
        };
        std::array<HeroState, 6> heroes{};
        // The hero the screen plays: its map.heroes index. heroes[its player] holds its state;
        // every other hero's waits in `parked` (by map.heroes index) until it is selected in the
        // army list (showAdventureMap swaps them).
        size_t activeHero{ 0 };
        std::vector<HeroState> parked;
        // Set by the army list when another of the player's heroes is picked (the screen returns
        // -7 and showAdventureMap makes it the active one).
        std::optional<size_t> requestedHero;
        // An army without a hero can be played too: then `activeArmy` names it (a map.armies index)
        // and heroes[its player] holds its state; a heroless army not played waits in
        // `parkedArmies`. `requestedArmy` is the army list's pick of one (-7, as requestedHero).
        std::optional<size_t> activeArmy;
        std::map<size_t, HeroState> parkedArmies;
        std::optional<size_t> requestedArmy;
        // Caravans on their way (heroes4.exe t_caravan; TOWN_SCREEN.md 9, TOWN_UI_PLAN.md B10): creatures
        // bought at one of the player's adventure-map dwellings (`origin`, a map.objects index) going to a
        // town with a caravan (`town`, a map.objects index), `daysLeft` days from it. Deliberate
        // difference (user decision, 2026-10-03): dwellings are the only origins. ❓ Not saved yet (the
        // save files hold only the seed and the hero's place).
        struct Caravan
        {
            uint8_t player{};
            size_t origin{};
            size_t town{};
            int32_t creature{ -1 };
            int32_t count{ 0 };
            int32_t daysLeft{ 1 };
            // Arrived but found no room (the garrison full, no army to join at the gate, the gate
            // taken): waiting outside the town; it joins as soon as there is room (each new day), or is
            // redirected (user decision, 2026-10-03: no Manage Arrivals).
            bool camped{ false };
            // The whole journey's days (for a redirect: the days already travelled are totalDays - daysLeft).
            int32_t totalDays{ 1 };
        };
        std::vector<Caravan> caravans;
        // A town picked in a town screen's town list while the screen had to be rebuilt (its
        // map.objects index): the rebuilt screen opens it.
        std::optional<size_t> reopenTown;
        // The army list's scroll position, kept while the screen is rebuilt for another army so the
        // rings do not shift under the pointer.
        size_t armyListOffset{ 0 };
        // The screen, entered for a newly picked hero on the level already shown, glides the view
        // from where it was to that hero.
        bool glideToHero{ false };
        // Nothing of the player's is left on the map to play (every army went into a town's
        // garrison, as heroes4.exe allows): the screen runs without a played army - nothing to walk,
        // no army panel - for `idlePlayer`, standing in at heroRow/heroCol, until an army is picked
        // in the list or leaves a town (-7). activeHero then names nobody.
        bool noArmy{ false };
        uint8_t idlePlayer{ 0 };
    };

    // The starting materials, heroes4.exe 0x0098E9E8: `FUN_007E1030(computer, difficulty)` copies
    // record computer * 5 + difficulty into the player's materials (+0xC8). Gold, wood, ore, crystal,
    // sulfur, mercury, gems; difficulty 0 easy .. 4 impossible. A human gets less as the game gets
    // harder and a computer more ("computer players start with nothing" on easy, strings.text).
    constexpr std::array<std::array<Materials, 5>, 2> startingMaterials{ {
        { { { 20000, 20, 20, 10, 10, 10, 10 },
            { 15000, 15, 15, 7, 7, 7, 7 },
            { 10000, 10, 10, 5, 5, 5, 5 },
            { 5000, 10, 10, 5, 5, 5, 5 },
            { 0, 10, 10, 5, 5, 5, 5 } } }, // human
        { { { 0, 10, 10, 5, 5, 5, 5 },
            { 5000, 10, 10, 5, 5, 5, 5 },
            { 10000, 10, 10, 5, 5, 5, 5 },
            { 15000, 15, 15, 7, 7, 7, 7 },
            { 20000, 20, 20, 10, 10, 10, 10 } } }, // computer
    } };

    // One text of the game's "table.adventure object.h4d" (text.h4r): the row naming that object type,
    // minor type (empty to match any) and keyword - e.g. "campfire" / "" / "Initial". Layout as table.heroes.h4d: u32 rows, per row u16
    // cells, each a u16-length string; columns Major Type, Minor Type, Subtype, Keyword, Text. Empty
    // when there is no such row.
    // A creature's name from table.creatures.h4d (its Name or Plural Name column), found by the
    // keyword the engine files it under; the keyword itself when the table has no row.
    std::string creatureName( const int32_t creatureId, const bool plural )
    {
        static const std::map<std::string, std::pair<std::string, std::string>> names = []() {
            std::map<std::string, std::pair<std::string, std::string>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.creatures.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t count = stream.getLE32();
            for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                // Keyword, Name, Name with article, Plural Name, ...
                if ( cells.size() >= 4 && !cells[0].empty() ) {
                    std::string key = cells[0];
                    std::transform( key.begin(), key.end(), key.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    result[key] = { cells[1], cells[3] };
                }
            }
            return result;
        }();
        std::string keyword = AdvActor::creatureKeyword( creatureId );
        std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        const auto found = names.find( keyword );
        if ( found == names.end() )
            return keyword;
        return plural ? found->second.second : found->second.first;
    }

    // A creature's whole row of table.creatures.h4d, by the keyword the engine files it under; null
    // when the table has none. Columns: Keyword, Name, Name with article, Plural Name, Plural with
    // article, Level, Alignment, Hit Points, (Dmg) Low, High, Attack, Defense, Move, Speed, Shots,
    // Spell Points, Spell Power, Weekly Growth, (Cost) Gold .. Gems, Experience, Short Help Text,
    // Long Help Text.
    const std::vector<std::string> * creatureRow( const int32_t creatureId )
    {
        static const std::map<std::string, std::vector<std::string>> rows = []() {
            std::map<std::string, std::vector<std::string>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.creatures.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t count = stream.getLE32();
            for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                if ( row >= 2 && cells.size() >= 26 && !cells[0].empty() ) {
                    std::string key = cells[0];
                    std::transform( key.begin(), key.end(), key.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    result[key] = std::move( cells );
                }
            }
            return result;
        }();
        std::string keyword = AdvActor::creatureKeyword( creatureId );
        std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        const auto found = rows.find( keyword );
        return found == rows.end() ? nullptr : &found->second;
    }

    // heroes4.exe's 36 skills by id (the (id, keyword) pairs at 0x00994500; SKILLS.md 7): the nine
    // primary skills 0-8, then three secondary skills per primary, in primary order. The keyword
    // names the skill's rows in table.skills.h4d ("<keyword>_<mastery>") and, case-insensitively,
    // its icon layer. Note "toughness" is the primary Combat skill and "combat" is Melee.
    constexpr std::array<const char *, 36> skillKeywords{ "tactics",     "toughness",   "scouting",   "nobility",    "life",        "order",
                                                          "death",       "chaos",       "nature",     "offense",     "defense",     "leadership",
                                                          "combat",      "archery",     "resistance", "pathfinding", "seamanship",  "stealth",
                                                          "estates",     "mining",      "diplomacy",  "healing",     "spirit",      "resurrection",
                                                          "enchantment", "mind",        "charm",      "black",       "demonology",  "necromancy",
                                                          "conjuration", "pyromancy",   "sorcery",    "herbalism",   "meditation",  "summoning" };
    // The masteries 0-4 (0x00994620).
    constexpr std::array<const char *, 5> masteryKeywords{ "basic", "advanced", "expert", "master", "grandmaster" };
    // A skill's primary skill (FUN_00853B60).
    int32_t primarySkillOf( const int32_t skill )
    {
        return skill < 9 ? skill : ( skill - 9 ) / 3;
    }

    // What a skill at a mastery needs first (heroes4.exe FUN_008559F0 builds the table on first use,
    // FUN_008533E0(A, B, table): A at mastery m needs B at table[m], -1 nothing; SKILLS.md 7e):
    // - a Tactics / Combat / Scouting / Nobility secondary needs its primary at {B, B, A, A, E}
    //   (0x00994648; B basic, A advanced, E expert, M master, G grandmaster);
    // - Tactics needs Offense and Defense, and Nobility needs Estates and Mining, at {-, -, B, A, E};
    //   Scouting needs Pathfinding at {-, -, B, A, M}; Stealth needs Scouting at its own mastery;
    // - a magic primary needs its first secondary at {-, B, A, E, G} (0x00994670) and its second at
    //   {-, -, B, E, G} (0x00994684); the first secondary needs the primary at {B, A, E, M, M}
    //   (0x00994698), the second at {A, E, E, M, M} (0x009946AC), the third at {B, B, A, A, E}.
    std::vector<std::pair<int32_t, int32_t>> skillRequirements( const int32_t skill, const int32_t mastery )
    {
        std::vector<std::pair<int32_t, int32_t>> needs;
        if ( mastery < 0 || mastery > 4 )
            return needs;
        const auto need = [&]( const int32_t other, const std::array<int32_t, 5> & table ) {
            if ( table[static_cast<size_t>( mastery )] >= 0 )
                needs.emplace_back( other, table[static_cast<size_t>( mastery )] );
        };
        static constexpr std::array<int32_t, 5> secondaryOfMight{ 0, 0, 1, 1, 2 };
        static constexpr std::array<int32_t, 5> primaryOfMight{ -1, -1, 0, 1, 2 };
        if ( skill < 9 ) {
            if ( skill == 0 ) {
                need( 9, primaryOfMight );
                need( 10, primaryOfMight );
            }
            else if ( skill == 2 ) {
                need( 15, { -1, -1, 0, 1, 3 } );
            }
            else if ( skill == 3 ) {
                need( 18, primaryOfMight );
                need( 19, primaryOfMight );
            }
            else if ( skill >= 4 ) {
                need( 9 + 3 * skill, { -1, 0, 1, 2, 4 } );
                need( 10 + 3 * skill, { -1, -1, 0, 2, 4 } );
            }
            return needs;
        }
        const int32_t primary = ( skill - 9 ) / 3;
        const int32_t index = ( skill - 9 ) % 3;
        if ( primary < 4 ) {
            need( primary, secondaryOfMight );
            if ( skill == 17 )
                need( 2, { 0, 1, 2, 3, 4 } );
        }
        else if ( index == 0 )
            need( primary, { 0, 1, 2, 3, 3 } );
        else if ( index == 1 )
            need( primary, { 1, 2, 2, 3, 3 } );
        else
            need( primary, secondaryOfMight );
        return needs;
    }

    int32_t masteryOf( const std::vector<std::pair<int32_t, int32_t>> & skills, const int32_t skill )
    {
        for ( const auto & [id, mastery] : skills )
            if ( id == skill )
                return mastery;
        return -1;
    }

    // How many primary skill trees a hero has; FUN_00730A30 refuses a skill of a new tree past five
    // ("a full range of interests").
    int32_t primaryCount( const std::vector<std::pair<int32_t, int32_t>> & skills )
    {
        int32_t count = 0;
        for ( int32_t primary = 0; primary < 9; ++primary )
            if ( masteryOf( skills, primary ) >= 0 )
                ++count;
        return count;
    }

    // Whether a hero can take `skill` to `mastery` now (FUN_0072A730 and FUN_00730A30's checks).
    bool canLearnSkill( const std::vector<std::pair<int32_t, int32_t>> & skills, const int32_t skill, const int32_t mastery )
    {
        if ( skill < 0 || skill >= 36 || mastery < 0 || mastery > 4 || masteryOf( skills, skill ) >= mastery )
            return false;
        if ( masteryOf( skills, primarySkillOf( skill ) ) < 0 && primaryCount( skills ) >= 5 )
            return false;
        for ( const auto & [other, needed] : skillRequirements( skill, mastery ) )
            if ( masteryOf( skills, other ) < needed )
                return false;
        return true;
    }

    void setSkillMastery( std::vector<std::pair<int32_t, int32_t>> & skills, const int32_t skill, const int32_t mastery )
    {
        for ( auto & [id, level] : skills )
            if ( id == skill ) {
                level = mastery;
                return;
            }
        skills.emplace_back( skill, mastery );
    }

    // A skill's name at a mastery, from table.skills.h4d ("healing_advanced" -> "Advanced Healing").
    std::string skillDisplayName( const int32_t skill, const int32_t mastery );

    // The skill's icon at a mastery (layers.icons.skills.<tree>.<size>: the skill's picture and, past
    // Basic, the Advanced / Expert / Master / Grandmaster mark over it), as the army panel draws it.
    engine4heroes::Sprite skillIconSprite( const int32_t skill, const int32_t mastery, const int32_t size )
    {
        static constexpr std::array<const char *, 9> trees{ "tactics", "combat", "scouting", "nobility", "life", "order", "death", "chaos", "nature" };
        static std::map<std::string, std::pair<std::vector<std::string>, std::vector<engine4heroes::Sprite>>> cache;
        if ( skill < 0 || skill >= 36 )
            return {};
        const std::string resource = std::string( "layers.icons.skills." ) + trees[static_cast<size_t>( primarySkillOf( skill ) )] + "." + std::to_string( size ) + ".h4d";
        auto found = cache.find( resource );
        if ( found == cache.end() ) {
            std::pair<std::vector<std::string>, std::vector<engine4heroes::Sprite>> loaded;
            loaded.second = loadLayers( resource, &loaded.first );
            found = cache.emplace( resource, std::move( loaded ) ).first;
        }
        const auto & [names, images] = found->second;
        const auto lower = []( std::string text ) {
            std::string out;
            for ( const unsigned char c : text )
                if ( std::isalnum( c ) )
                    out += static_cast<char>( std::tolower( c ) );
            return out;
        };
        // By keyword, else by the table's name without its mastery word ("Basic Melee" -> "Melee").
        std::string byName = skillDisplayName( skill, 0 );
        if ( const size_t space = byName.find( ' ' ); space != std::string::npos )
            byName = byName.substr( space + 1 );
        const engine4heroes::Sprite * base = nullptr;
        const engine4heroes::Sprite * mark = nullptr;
        static constexpr std::array<const char *, 5> marks{ "", "advanced", "expert", "master", "grandmaster" };
        for ( size_t i = 0; i < names.size() && i < images.size(); ++i ) {
            const std::string name = lower( names[i] );
            if ( base == nullptr && ( name == lower( skillKeywords[static_cast<size_t>( skill )] ) || name == lower( byName ) ) )
                base = &images[i];
            if ( mastery > 0 && mastery <= 4 && name == marks[static_cast<size_t>( mastery )] )
                mark = &images[i];
        }
        if ( base == nullptr )
            return {};
        engine4heroes::Image canvas( size, size );
        canvas.reset();
        engine4heroes::Blit( *base, canvas, base->x(), base->y() );
        if ( mark != nullptr )
            engine4heroes::Blit( *mark, canvas, mark->x(), mark->y() );
        return engine4heroes::Sprite( canvas );
    }

    // The skills a hero starts with (SKILLS.md 7): the map's custom skills when the editor set
    // them (one byte per skill id: 255 none, 0-4 Basic-Grandmaster), otherwise its class's own at
    // Basic - the list after the alignment in the class record (0x00989440, 32 bytes a class: id,
    // keyword, alignment, skills ending in -1). 🟡 That the class list is what a new hero starts
    // with is inferred from its content (Barbarian: Combat, Melee, Magic Resistance), not traced
    // into hero creation. ❓ Not yet: the skills a hero above level 1 has gained.
    std::vector<std::pair<int32_t, int32_t>> startingSkills( const H4Map::Hero & hero )
    {
        std::vector<std::pair<int32_t, int32_t>> skills;
        if ( !hero.customSkills.empty() ) {
            for ( size_t skill = 0; skill < hero.customSkills.size() && skill < skillKeywords.size(); ++skill )
                if ( hero.customSkills[skill] <= 4 )
                    skills.emplace_back( static_cast<int32_t>( skill ), hero.customSkills[skill] );
            return skills;
        }
        // Knight, Priest, Lord, Mage, Death Knight, Necromancer, Thief, Sorcerer, Archer, Druid, Barbarian.
        static const std::array<std::vector<int32_t>, 11> classSkills{ { { 0, 10 }, { 4, 21 }, { 3, 18 }, { 5, 24 }, { 0, 9 }, { 6, 27 }, { 2, 17 }, { 7, 30 }, { 1, 13 }, { 8, 33 }, { 1, 12, 14 } } };
        if ( hero.mainClass < classSkills.size() )
            for ( const int32_t skill : classSkills[hero.mainClass] )
                skills.emplace_back( skill, 0 );
        return skills;
    }

    // The hero's skills in the order the army info panel shows them (FUN_0064D7E0): each primary
    // skill's tree weighs the sum of (mastery + 1) over the hero's skills in it; heavier trees come
    // first, a tie goes to the lower primary id, and within a tree the lower skill id (the primary)
    // leads. The panel has room for the first eight.
    std::vector<std::pair<int32_t, int32_t>> panelSkillOrder( std::vector<std::pair<int32_t, int32_t>> skills )
    {
        std::array<int32_t, 9> weight{};
        for ( const auto & [skill, mastery] : skills )
            weight[static_cast<size_t>( primarySkillOf( skill ) )] += mastery + 1;
        std::stable_sort( skills.begin(), skills.end(), [&weight]( const auto & a, const auto & b ) {
            const int32_t treeA = primarySkillOf( a.first ), treeB = primarySkillOf( b.first );
            if ( treeA == treeB )
                return a.first < b.first;
            if ( weight[static_cast<size_t>( treeA )] != weight[static_cast<size_t>( treeB )] )
                return weight[static_cast<size_t>( treeA )] > weight[static_cast<size_t>( treeB )];
            return treeA < treeB;
        } );
        if ( skills.size() > 8 )
            skills.resize( 8 );
        return skills;
    }

    // A creature type's abilities, in the order the original keeps them (creature record +0xC0).
    // heroes4.exe hard-codes them: the static initializer FUN_00654820 builds one list per creature
    // (FUN_00654F30 / 655000 / 6551D0 / 6553B0 take one to four abilities), and FUN_00655F90
    // copies each into its record. The names are the ability keywords of the (id, keyword) pairs at
    // 0x00A63C80 - the rows of table.creature_abilities.h4d and the icon layers of
    // layers.icons.skills.creature.<size>.h4d (SKILLS.md 7). Creatures missing here have none.
    const std::vector<const char *> & creatureAbilities( const int32_t creatureId )
    {
        static const std::map<int32_t, std::vector<const char *>> abilities{
            { 0, { "flying", "elemental", "insubstantial" } }, // air elemental
            { 1, { "flying", "resurrection" } }, // archangel
            { 2, { "ranged", "mechanical", "long_range", "siege_machine" } }, // ballista
            { 3, { "stealth" } }, // bandit
            { 4, { "strength" } }, // behemoth
            { 5, { "ranged", "flying", "random_curse" } }, // beholder
            { 6, { "flying", "magic_immunity", "breath_attack" } }, // black dragon
            { 7, { "flying", "undead", "skeletal", "panic" } }, // bone dragon
            { 8, { "ranged", "normal_melee", "short_range" } }, // centaur
            { 9, { "no_retaliation", "3_headed_attack" } }, // cerberus
            { 10, { "first_strike", "charging" } }, // champion
            { 11, { "ranged", "long_range" } }, // crossbowman
            { 12, { "strikes_twice", "death_protection" } }, // crusader
            { 13, { "ranged", "area_effect" } }, // cyclops
            { 14, { "ranged", "poison" } }, // venom spawn
            { 15, { "teleport", "summons_demons", "life_protection" } }, // archdevil
            { 16, { "first_strike", "first_strike_immunity", "mechanical" } }, // dragon golem
            { 17, { "magic_resistance" } }, // dwarf
            { 18, { "elemental", "magic_resistance" } }, // earth elemental
            { 19, { "flying", "fire_shield", "fire_attack", "fire_resistance" } }, // efreet
            { 20, { "ranged", "shoots_twice", "ranged_first_strike" } }, // elf
            { 21, { "flying", "spellcaster", "magic_mirror" } }, // faerie dragon
            { 22, { "ranged", "elemental", "fire_attack", "fire_resistance" } }, // fire elemental
            { 23, { "flying", "elemental", "stone_skin" } }, // gargoyle
            { 24, { "flying", "spellcaster" } }, // genie
            { 25, { "flying", "undead", "aging", "insubstantial" } }, // ghost
            { 26, { "strikes_twice", "berserk" } }, // berserker
            { 27, { "mechanical", "magic_resistance" } }, // gold golem
            { 28, { "flying", "unlimited_retaliation" } }, // griffin
            { 29, { "ranged", "giantslayer" } }, // halfling
            { 30, { "flying", "no_retaliation", "strike_and_return" } }, // harpy
            { 31, { "no_retaliation", "hydra_strike" } }, // hydra
            { 32, { "freeze", "cold_attack", "cold_resistance" } }, // ice demon
            { 33, { "flying", "mana_leech" } }, // imp
            { 34, { "fortune" } }, // leprechaun
            { 35, { "spellcaster" } }, // mage
            { 36, { "flying", "first_strike", "binding" } }, // mantis
            { 37, { "ranged", "normal_melee", "unlimited_shots", "stone_gaze" } }, // medusa
            { 38, { "hypnotize" } }, // mermaid
            { 39, { "block" } }, // minotaur
            { 40, { "ranged", "death_protection" } }, // monk
            { 41, { "undead", "curse" } }, // mummy
            { 42, { "no_retaliation" } }, // naga
            { 43, { "terror" } }, // nightmare
            { 44, { "first_strike" } }, // nomad
            { 45, { "bloodlust" } }, // ogre mage
            { 46, { "ranged", "normal_melee", "short_range" } }, // orc
            { 47, { "taxpayer" } }, // peasant
            { 48, { "flying", "rebirth", "breath_attack", "fire_resistance" } }, // phoenix
            { 49, { "long_weapon", "first_strike_immunity" } }, // pikeman
            { 50, { "sea_bonus" } }, // pirate
            { 51, { "mirth" } }, // satyr
            { 52, { "devouring" } }, // sea monster
            { 53, { "undead", "skeletal" } }, // skeleton
            { 54, { "stunning" } }, // squire
            { 55, { "flying", "no_retaliation" } }, // sprite
            { 56, { "flying", "lightning" } }, // thunderbird
            { 57, { "ranged", "normal_melee", "chaos_protection" } }, // titan
            { 58, { "blind" } }, // troglodyte
            { 59, { "regeneration" } }, // troll
            { 60, { "blinding" } }, // unicorn
            { 61, { "undead", "flying", "no_retaliation", "vampire" } }, // vampire
            { 62, { "elemental", "spellcaster", "cold_resistance", "cold_attack" } }, // water elemental
            { 63, { "first_strike" } }, // white tiger
            { 64, { "strikes_twice" } }, // wolf
            { 65, { "undead", "toughness" } }, // zombie
            { 66, { "ranged", "weakness" } }, // waspwort
            { 67, { "magic_resistance", "stone_skin", "first_strike_immunity" } }, // goblin knight
            { 68, { "teleport", "spellcaster", "magic_mirror" } }, // evil sorceress
            { 69, { "ranged", "shoots_twice", "area_effect", "normal_melee" } }, // gargantuan
            { 70, { "charging", "undead", "terror", "regeneration" } }, // dark champion
            { 71, { "ranged", "mechanical", "no_ranged_penalties", "large_area_effect" } }, // catapult
            { 72, { "magic_immunity", "berserk" } }, // frenzied gnasher
            { 73, { "arc_breath_attack", "magic_resistance" } }, // mega dragon
        };
        static const std::vector<const char *> none;
        const auto found = abilities.find( creatureId );
        return found == abilities.end() ? none : found->second;
    }

    // An interface element's help texts, from table.interface.h4d (text.h4r): columns Window, Item,
    // Balloon Text, Right Click Text. heroes4.exe's windows keep them at t_window +0x44 (the balloon,
    // vtable +0x10 reads it) and +0x80 (right click, vtable +0x50 shows it); FUN_0074BE10 fills both
    // from the table's row for the item. "shared" rows serve every window (UI.md 5, "Help texts").
    std::pair<std::string, std::string> interfaceHelp( const std::string & window, const std::string & item )
    {
        static const std::map<std::pair<std::string, std::string>, std::pair<std::string, std::string>> rows = []() {
            std::map<std::pair<std::string, std::string>, std::pair<std::string, std::string>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.interface.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t count = stream.getLE32();
            for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                // The first row of a (window, item) pair wins (the table repeats a few).
                if ( cells.size() >= 4 && !cells[0].empty() && !cells[1].empty() )
                    result.emplace( std::make_pair( cells[0], cells[1] ), std::make_pair( cells[2], cells[3] ) );
            }
            return result;
        }();
        const auto found = rows.find( { window, item } );
        return found == rows.end() ? std::pair<std::string, std::string>{} : found->second;
    }

    // Replaces each "%<name>" in `text` by its value (the original's FUN_0074FF80 does this for its
    // strings: "%distance Movement").
    std::string fillText( std::string text, const std::vector<std::pair<std::string, std::string>> & values )
    {
        for ( const auto & [name, value] : values ) {
            const std::string key = "%" + name;
            for ( size_t at = text.find( key ); at != std::string::npos; at = text.find( key, at + value.size() ) )
                text.replace( at, key.size(), value );
        }
        return text;
    }

    // A text table's rows by their lower-cased first cell (layout as table.creatures.h4d); each row
    // is its cells after the keyword. For table.skills.h4d ("<skill>_<mastery>": Name, Help Text)
    // and table.creature_abilities.h4d ("<ability>": Name, Help Text).
    const std::map<std::string, std::vector<std::string>> & keywordTable( const std::string & resource )
    {
        static std::map<std::string, std::map<std::string, std::vector<std::string>>> tables;
        const auto cached = tables.find( resource );
        if ( cached != tables.end() )
            return cached->second;
        std::map<std::string, std::vector<std::string>> & result = tables[resource];
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        if ( data.size() < 4 )
            return result;
        ROStreamBuf stream( data );
        const uint32_t count = stream.getLE32();
        for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
            const uint16_t cellCount = stream.getLE16();
            std::vector<std::string> cells;
            for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                const uint16_t length = stream.getLE16();
                cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
            }
            if ( cells.size() >= 2 && !cells[0].empty() ) {
                std::string key = cells[0];
                std::transform( key.begin(), key.end(), key.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                result[key] = std::vector<std::string>( cells.begin() + 1, cells.end() );
            }
        }
        return result;
    }

    std::string skillDisplayName( const int32_t skill, const int32_t mastery )
    {
        if ( skill < 0 || skill >= 36 )
            return {};
        const auto & table = keywordTable( "table.skills.h4d" );
        const auto row = table.find( std::string( skillKeywords[static_cast<size_t>( skill )] ) + "_" + masteryKeywords[static_cast<size_t>( std::clamp( mastery, 0, 4 ) )] );
        return row != table.end() && !row->second.empty() ? row->second[0] : std::string( skillKeywords[static_cast<size_t>( skill )] );
    }

    int32_t alignmentOfName( std::string name );

    // A spell's level, school and the rest of its table row (game_spells).
    using SpellInfo = Game::Spells::Info;
    const SpellInfo & spellInfo( const int32_t spell )
    {
        return Game::Spells::info( spell );
    }

    // Names joined the way the original's lists read: "A", "A and B", "A, B and C".
    std::string joinList( const std::vector<std::string> & items )
    {
        std::string text;
        for ( size_t i = 0; i < items.size(); ++i ) {
            text += items[i];
            if ( i + 2 < items.size() )
                text += ", ";
            else if ( i + 1 < items.size() )
                text += " and ";
        }
        return text;
    }

    // table.heroes.h4d (text.h4r): keyword -> Name and Biography, and the keywords of every allowed
    // hero by "<class>/<sex>", in table order.
    struct HeroTable
    {
        std::map<std::string, std::string> names;
        std::map<std::string, std::string> biographies;
        std::map<std::string, std::vector<std::string>> byClass;
    };
    const HeroTable & heroTable()
    {
        static const HeroTable table = []() {
            HeroTable result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.heroes.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t count = stream.getLE32();
            for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                // Keyword, Name, Sex, Class, Biography, Allowed By Default, ...
                if ( cells.size() >= 2 && !cells[0].empty() ) {
                    std::string key = cells[0];
                    std::transform( key.begin(), key.end(), key.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    result.names[key] = cells[1];
                    if ( cells.size() >= 5 )
                        result.biographies[key] = cells[4];
                    if ( cells.size() >= 6 && cells[5] == "X" && !cells[1].empty() ) {
                        std::string group = cells[3] + "/" + cells[2];
                        std::transform( group.begin(), group.end(), group.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                        result.byClass[group].push_back( key );
                    }
                }
            }
            return result;
        }();
        return table;
    }

    // The table keyword of the hero a placed hero is: its portrait's, or for a random hero (no
    // portrait) one of its class's and sex's heroes, by the game seed. Lower case; empty if none.
    // 🟡 The original's choice of a random hero's identity is not traced.
    std::string heroKeyword( const H4Map::Hero & hero, const uint32_t gameSeed )
    {
        // Settled at game start (resolveHeroKeywords): the pick below hashes the hero's tile, so
        // it would change as the hero moves.
        if ( !hero.keyword.empty() )
            return hero.keyword;
        const HeroTable & table = heroTable();
        std::string keyword = AdvActor::portraitKeyword( hero.portrait );
        std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        const auto found = table.names.find( keyword );
        if ( found != table.names.end() && !found->second.empty() )
            return keyword;
        static constexpr std::array<const char *, 11> classNames{ "knight", "priest", "lord", "mage", "death_knight", "necromancer",
                                                                  "thief", "sorcerer", "archer", "druid", "barbarian" };
        if ( hero.mainClass < classNames.size() ) {
            const auto group = table.byClass.find( std::string( classNames[hero.mainClass] ) + ( hero.gender == 1 ? "/male" : "/female" ) );
            if ( group != table.byClass.end() && !group->second.empty() )
                return group->second[( gameSeed ^ ( static_cast<uint32_t>( hero.row ) * 7919u + static_cast<uint32_t>( hero.col ) ) ) % group->second.size()];
        }
        return {};
    }

    // Settles who every placed hero is, once at game start (H4Map::Hero::keyword). A hero with a
    // portrait of its own is that hero. A random hero takes heroKeyword's pick from its start tile,
    // or when another hero already is that one, the next of its class and sex nobody is, so two
    // heroes never share a face and a name (as long as the group has enough heroes).
    // 🟡 The original's choice of a random hero's identity is not traced.
    void resolveHeroKeywords( H4Map::MapData & map )
    {
        const HeroTable & table = heroTable();
        std::unordered_set<std::string> taken;
        std::vector<size_t> random;
        for ( size_t i = 0; i < map.heroes.size(); ++i ) {
            H4Map::Hero & hero = map.heroes[i];
            hero.keyword.clear();
            std::string own = AdvActor::portraitKeyword( hero.portrait );
            std::transform( own.begin(), own.end(), own.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            const auto found = table.names.find( own );
            if ( found != table.names.end() && !found->second.empty() ) {
                hero.keyword = own;
                taken.insert( own );
            }
            else
                random.push_back( i );
        }
        static constexpr std::array<const char *, 11> classNames{ "knight", "priest", "lord", "mage", "death_knight", "necromancer",
                                                                  "thief", "sorcerer", "archer", "druid", "barbarian" };
        for ( const size_t i : random ) {
            H4Map::Hero & hero = map.heroes[i];
            const std::string pick = heroKeyword( hero, map.gameSeed );
            hero.keyword = pick;
            if ( pick.empty() || hero.mainClass >= classNames.size() )
                continue;
            const auto group = table.byClass.find( std::string( classNames[hero.mainClass] ) + ( hero.gender == 1 ? "/male" : "/female" ) );
            if ( taken.count( pick ) != 0 && group != table.byClass.end() ) {
                const std::vector<std::string> & keys = group->second;
                const size_t start = static_cast<size_t>( std::find( keys.begin(), keys.end(), pick ) - keys.begin() );
                for ( size_t step = 1; step < keys.size(); ++step ) {
                    const std::string & next = keys[( start + step ) % keys.size()];
                    if ( taken.count( next ) == 0 ) {
                        hero.keyword = next;
                        break;
                    }
                }
            }
            taken.insert( hero.keyword );
        }
    }

    // A hero's name for the texts: the map's own, else the Name column of table.heroes.h4d for the
    // hero it is (heroKeyword - the table is keyed by the same keywords as the portraits). 🟡 That
    // the original names an unnamed placed hero after its portrait is assumed.
    std::string heroDisplayName( const H4Map::Hero & hero, const uint32_t gameSeed )
    {
        if ( !hero.name.empty() )
            return hero.name;
        const auto found = heroTable().names.find( heroKeyword( hero, gameSeed ) );
        return found != heroTable().names.end() && !found->second.empty() ? found->second : "Your hero";
    }

    // A hero's 52 px portrait: the layer named after its keyword in one of the per-alignment files
    // "layers.portraits.<alignment>.52.h4d" (the size heroes4.exe's army list asks for,
    // FUN_00541830 -> vtable +0x48 with 0x34). Empty if no file has it.
    // `size` is 52 or 82 (layers.portraits.<alignment>.<size>.h4d).
    engine4heroes::Sprite heroPortrait52( const std::string & keyword, const int32_t size = 52 )
    {
        for ( const char * alignment : { "life", "order", "death", "chaos", "nature", "might" } ) {
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> images = loadLayers( std::string( "layers.portraits." ) + alignment + "." + std::to_string( size ) + ".h4d", &names );
            for ( size_t i = 0; i < images.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == keyword )
                    return std::move( images[i] );
            }
        }
        return {};
    }

    // The eleven base classes (0 Knight .. 10 Barbarian): table keys, strings.text names ("knight")
    // and their alignments' "<alignment>.town" names (0 life, 1 order, 2 death, 3 chaos, 4 nature,
    // 5 might; the class record's alignment, SKILLS.md 7c).
    constexpr std::array<const char *, 11> baseClassKeys{ "knight", "priest", "lord", "mage", "death_knight", "necromancer",
                                                          "thief", "sorcerer", "archer", "druid", "barbarian" };
    constexpr std::array<const char *, 11> baseClassNames{ "Knight", "Priest", "Lord", "Mage", "Death Knight", "Necromancer",
                                                           "Thief", "Sorcerer", "Archer", "Druid", "Barbarian" };
    constexpr std::array<const char *, 6> alignmentNames{ "Life", "Order", "Death", "Chaos", "Nature", "Might" };

    // What a tavern offers (ADVENTURE_MAP.md 56c). The price per class is heroes4.exe FUN_007373E0:
    // `alignment` -1 (the map's taverns) 2000 for every class; a Might town 1500 for the Barbarian,
    // 2500 for the other might classes and none of the magic ones; any other town by FUN_0051ECF0's
    // relation of the two alignments - the same 1500, a neighbour on the wheel 2000, anything else
    // (Might included) none. The heroes are the roster's allowed ones of each class and sex
    // (FUN_006681E0); 🟡 "least used first" is approximated by leaving out the heroes on the map
    // (all of them when that leaves none).
    std::array<Game::HireHeroClass, 11> hireHeroClasses( const int32_t alignment, const std::vector<H4Map::Hero> & heroesInPlay, const uint32_t gameSeed )
    {
        const auto relation = [alignment]( const int32_t other ) {
            if ( alignment == other )
                return 0;
            if ( alignment == 5 || other == 5 )
                return 2;
            const int32_t step = ( ( alignment - other ) + 5 ) % 5;
            return step == 1 || step == 4 ? 1 : 3;
        };
        std::unordered_set<std::string> inPlay;
        for ( const H4Map::Hero & hero : heroesInPlay )
            inPlay.insert( heroKeyword( hero, gameSeed ) );
        std::array<Game::HireHeroClass, 11> classes;
        for ( size_t i = 0; i < classes.size(); ++i ) {
            Game::HireHeroClass & offer = classes[i];
            const int32_t classAlignment = i < 10 ? static_cast<int32_t>( i / 2 ) : 5;
            offer.magic = i < 10 && i % 2 == 1;
            if ( alignment == -1 )
                offer.price = 2000;
            else if ( alignment == 5 )
                offer.price = i == 10 ? 1500 : offer.magic ? 0 : 2500;
            else
                offer.price = relation( classAlignment ) == 0 ? 1500 : relation( classAlignment ) == 1 ? 2000 : 0;
            offer.classLine = std::string( baseClassNames[i] ) + "  " + alignmentNames[static_cast<size_t>( classAlignment )];
            for ( const uint8_t gender : { uint8_t{ 0 }, uint8_t{ 1 } } ) {
                const auto group = heroTable().byClass.find( std::string( baseClassKeys[i] ) + ( gender == 1 ? "/male" : "/female" ) );
                if ( group == heroTable().byClass.end() )
                    continue;
                for ( const std::string & keyword : group->second )
                    if ( inPlay.count( keyword ) == 0 )
                        offer.heroes[gender].push_back( keyword );
                if ( offer.heroes[gender].empty() )
                    offer.heroes[gender] = group->second;
            }
            H4Map::Hero sample;
            sample.mainClass = static_cast<uint8_t>( i );
            for ( const auto & [skill, mastery] : startingSkills( sample ) )
                offer.skills.push_back( skillIconSprite( skill, mastery, 52 ) );
        }
        return classes;
    }

    // showHireHeroDialog over `classes`, with portraits (cached per dialog) and table.heroes texts.
    Game::HireHeroChoice runHireHeroDialog( const std::string & title, const std::array<Game::HireHeroClass, 11> & classes, const int32_t gold, uint32_t & lcg )
    {
        std::map<std::pair<std::string, int32_t>, engine4heroes::Sprite> portraits;
        const auto portrait = [&portraits]( const std::string & keyword, const int32_t size ) -> const engine4heroes::Sprite * {
            auto found = portraits.find( { keyword, size } );
            if ( found == portraits.end() )
                found = portraits.emplace( std::make_pair( keyword, size ), heroPortrait52( keyword, size ) ).first;
            return &found->second;
        };
        const auto textOf = []( const std::map<std::string, std::string> & column, const std::string & keyword ) {
            const auto found = column.find( keyword );
            return found != column.end() ? found->second : std::string();
        };
        return Game::showHireHeroDialog(
            title, classes, gold, lcg, portrait, [&textOf]( const std::string & keyword ) { return textOf( heroTable().names, keyword ); },
            [&textOf]( const std::string & keyword ) { return textOf( heroTable().biographies, keyword ); } );
    }

    // The experience a hero needs for `level` (heroes4.exe FUN_0072B4E0, ADVENTURE_MAP.md 45): 0 for
    // level 1, 1000, 2000, then each step is the previous one less trunc(step x -0.012) hundreds
    // (the double at 0x00989428) - 3200, 4600, 6200, 8100, 10300 ... Levels above 70 count as 70.
    int32_t experienceForLevel( int32_t level )
    {
        static const std::vector<int64_t> table = []() {
            std::vector<int64_t> result{ 0, 1000, 2000 };
            while ( result.size() < 70 ) {
                const int64_t step = result.back() - result[result.size() - 2];
                result.push_back( result.back() - static_cast<int64_t>( static_cast<double>( step ) * -0.012 ) * 100 );
            }
            return result;
        }();
        if ( level < 2 )
            return 0;
        level = std::min( level, 70 );
        return static_cast<int32_t>( std::min<int64_t>( table[static_cast<size_t>( level - 1 )], std::numeric_limits<int32_t>::max() ) );
    }

    int32_t levelOfExperience( const int32_t experience )
    {
        int32_t level = 1;
        while ( level < 70 && experience >= experienceForLevel( level + 1 ) )
            ++level;
        return level;
    }

    std::string adventureObjectText( const std::string & majorType, const std::string & minorType, const std::string & keyword )
    {
        const auto lower = []( std::string text ) {
            std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            while ( !text.empty() && text.back() == ' ' )
                text.pop_back();
            return text;
        };
        static const std::vector<std::vector<std::string>> rows = []() {
            std::vector<std::vector<std::string>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.adventure object.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t count = stream.getLE32();
            for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                result.push_back( std::move( cells ) );
            }
            return result;
        }();
        const std::string wantedType = lower( majorType );
        const std::string wantedMinor = lower( minorType );
        const std::string wantedKeyword = lower( keyword );
        for ( const std::vector<std::string> & cells : rows ) {
            if ( cells.size() < 5 || lower( cells[0] ) != wantedType || lower( cells[3] ) != wantedKeyword
                 || ( !wantedMinor.empty() && lower( cells[1] ) != wantedMinor ) )
                continue;
            std::string text = cells[4];
            while ( !text.empty() && text.back() == ' ' )
                text.pop_back();
            return text;
        }
        return {};
    }

    // The text the original's FUN_00875CD0 finds for an object: the row of that major and minor type,
    // else the major type's row with no minor type ("no_heroes" shared by every mana source).
    std::string objectTextFor( const std::string & majorType, const std::string & minorType, const std::string & keyword )
    {
        if ( !minorType.empty() ) {
            const std::string own = adventureObjectText( majorType, minorType, keyword );
            if ( !own.empty() )
                return own;
        }
        static const std::vector<std::vector<std::string>> rows = []() {
            std::vector<std::vector<std::string>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.adventure object.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t count = stream.getLE32();
            for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                result.push_back( std::move( cells ) );
            }
            return result;
        }();
        const auto lower = []( std::string text ) {
            std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            while ( !text.empty() && text.back() == ' ' )
                text.pop_back();
            return text;
        };
        for ( const std::vector<std::string> & cells : rows ) {
            if ( cells.size() < 5 || lower( cells[0] ) != lower( majorType ) || !cells[1].empty() || lower( cells[3] ) != lower( keyword ) )
                continue;
            std::string text = cells[4];
            while ( !text.empty() && text.back() == ' ' )
                text.pop_back();
            return text;
        }
        return {};
    }

    // The colour of a keymaster tent, border gate or border guard from its model name
    // ("Keymasters.Red", "Bordergate.b Gate Blue R", "Bordergate.evil.purple", "b Guard Teal Water"):
    // 0 red, 1 blue, 2 green, 3 orange (the table's "yellow"), 4 purple, 5 teal; -1 for none.
    int32_t keyColour( std::string name )
    {
        std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        static constexpr std::array<std::pair<const char *, int32_t>, 7> colours{
            { { "red", 0 }, { "blue", 1 }, { "green", 2 }, { "orange", 3 }, { "yellow", 3 }, { "purple", 4 }, { "teal", 5 } } };
        const size_t dot = name.find( '.' );
        const std::string model = dot == std::string::npos ? name : name.substr( dot + 1 );
        for ( const auto & [word, colour] : colours )
            if ( model.find( word ) != std::string::npos )
                return colour;
        return -1;
    }

    // A key colour's minor type in table.adventure object ("keymaster_tent / yellow / name" is the
    // Orange Keymaster Tent).
    const char * keyColourMinor( const int32_t colour )
    {
        static constexpr std::array<const char *, 6> minors{ "red", "blue", "green", "yellow", "purple", "teal" };
        return colour >= 0 && colour < 6 ? minors[static_cast<size_t>( colour )] : "";
    }

    // The tunnel (subterranean gate) each tunnel leads to (heroes4.exe FUN_0046EBE0, run when a game
    // starts): every pair of a surface tunnel and an underground one is listed with its squared
    // distance dx^2 + dy^2 (FUN_0046EE80), the list sorted by it (FUN_0046F800), and the pairs taken
    // closest first while both ends are free. By map.objects index; a tunnel left over leads nowhere.
    // 🟡 Pairs at the same distance keep the list order (the original's sort is not stable).
    std::map<size_t, size_t> pairTunnels( const H4Map::MapData & map )
    {
        std::vector<size_t> upper, lower;
        for ( size_t i = 0; i < map.objects.size(); ++i ) {
            const H4Map::PlacedObject & object = map.objects[i];
            if ( object.majorType != "subterranean_gate" )
                continue;
            if ( object.level == 0 )
                upper.push_back( i );
            else if ( object.level == 1 )
                lower.push_back( i );
        }
        struct Pair
        {
            int64_t distance;
            size_t a, b;
        };
        std::vector<Pair> pairs;
        for ( const size_t a : upper )
            for ( const size_t b : lower ) {
                const int64_t dRow = map.objects[a].row - map.objects[b].row, dCol = map.objects[a].col - map.objects[b].col;
                pairs.push_back( { dRow * dRow + dCol * dCol, a, b } );
            }
        std::stable_sort( pairs.begin(), pairs.end(), []( const Pair & x, const Pair & y ) { return x.distance < y.distance; } );
        std::map<size_t, size_t> partner;
        for ( const Pair & pair : pairs ) {
            if ( partner.count( pair.a ) != 0 || partner.count( pair.b ) != 0 )
                continue;
            partner[pair.a] = pair.b;
            partner[pair.b] = pair.a;
        }
        return partner;
    }

    // Alignments as heroes4.exe numbers them: 0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might.
    int32_t alignmentOfName( std::string name )
    {
        std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        static constexpr std::array<const char *, 6> names{ "life", "order", "death", "chaos", "nature", "might" };
        for ( size_t i = 0; i < names.size(); ++i )
            if ( name == names[i] )
                return static_cast<int32_t>( i );
        return -1;
    }

    // FUN_0051ECF0: 0 the same alignment, 1 its neighbours on the life-order-death-chaos-nature
    // wheel, 2 when either is might, 3 across the wheel.
    int32_t alignmentRelation( const int32_t a, const int32_t b )
    {
        if ( a == b )
            return 0;
        if ( a == 5 || b == 5 )
            return 2;
        const int32_t step = ( ( a - b ) + 5 ) % 5;
        return step == 1 || step == 4 ? 1 : 3;
    }

    // "15,000": the panel groups thousands like the original.
    std::string formatMaterial( const int32_t amount )
    {
        std::string digits = std::to_string( std::abs( amount ) );
        for ( int32_t i = static_cast<int32_t>( digits.size() ) - 3; i > 0; i -= 3 )
            digits.insert( static_cast<size_t>( i ), "," );
        return amount < 0 ? "-" + digits : digits;
    }
}

namespace Game
{
    std::string interfaceRightClickText( const std::string & window, const std::string & item )
    {
        return interfaceHelp( window, item ).second;
    }

    void dumpTerrainPatchesForTesting( const std::filesystem::path & h4cPath, std::ostream & out )
    {
        const auto map = H4Map::parseFullMap( h4cPath );
        initializePatches( map );
        out << map.mapSeed << ' ' << static_cast<int>( map.numLevels ) << ' ' << terrainPatches.blocks().size() << '\n';
        for ( const auto & b : terrainPatches.blocks() ) {
            out << b.x << ' ' << b.y << ' ' << b.level << ' ';
            for ( int t = 0; t < 19; ++t ) for ( int v = 0; v < ( t < 9 ? 2 : 1 ); ++v ) out << b.picks[t][v] << ' ';
            for ( const auto road : b.roads ) out << road << ' ';
            out << b.offset << ' ' << b.offset << ' ';
            for ( const auto & layers : b.layers ) {
                out << layers.size() << ' ';
                for ( const int i : layers ) out << terrainPatches.blocks()[i].x << ' ' << terrainPatches.blocks()[i].y << ' ';
            }
            out << '\n';
        }
    }

    // One day passes (End Turn): heroes4.exe's daily ticks for the resource objects, ADVENTURE_MAP.md
    // 44 - a mine pays its owner its production (FUN_0079C7A0, the table at 0x0098CBB8); a windmill's
    // or weekly generator's counter runs down and, at 0, an owned one pays its stock, rolls the next
    // and waits 7 days again (FUN_004787F0 / FUN_008CCBE0). Every player's kingdom is paid, not only
    // the one being played.
    // Towns pay their gold and grow their creatures (Game::Town::newDay, TOWN_SCREEN.md 4e).
    // ❓ Not yet: the new week's and month's messages.
    constexpr int32_t dailyLandMovement = 1500;

    // A Sanctuary's army comes out onto the tile it went in from (ADVENTURE_MAP.md 56d): a hero with
    // its army record (hidden as a garrison's, hideHero), or an army without one. The object is
    // nobody's again (vtable +0xB4 with -1). False, and it stays in, when the tile is taken.
    // `played`: the played army's tile, which its map record may not show yet.
    bool leaveSanctuary( H4Map::MapData & map, H4Map::PlacedObject & object, const std::optional<std::array<int32_t, 3>> & played = std::nullopt )
    {
        if ( !object.sheltering() )
            return false;
        const int32_t row = object.shelterRow, col = object.shelterCol, level = object.shelterLevel;
        const auto here = [&]( const int32_t r, const int32_t c, const int32_t l ) { return r == row && c == col && l == level; };
        if ( played && here( ( *played )[0], ( *played )[1], ( *played )[2] ) )
            return false;
        for ( const H4Map::Hero & hero : map.heroes )
            if ( here( hero.row, hero.col, hero.level ) )
                return false;
        for ( const H4Map::ArmyStack & stack : map.armies )
            if ( here( stack.row, stack.col, stack.level ) && ( stack.hasHero || !stack.creatures.empty() ) )
                return false;
        for ( const H4Map::Ship & ship : map.ships )
            if ( here( ship.row, ship.col, ship.level ) )
                return false;
        if ( object.shelterHero >= 0 && static_cast<size_t>( object.shelterHero ) < map.heroes.size() ) {
            H4Map::Hero & hero = map.heroes[static_cast<size_t>( object.shelterHero )];
            for ( H4Map::ArmyStack & stack : map.armies )
                if ( stack.hasHero && stack.level == hero.level && stack.row == hero.row && stack.col == hero.col ) {
                    stack.row = row;
                    stack.col = col;
                    stack.level = level;
                    break;
                }
            hero.row = row;
            hero.col = col;
            hero.level = level;
        }
        else if ( object.shelterArmy >= 0 && static_cast<size_t>( object.shelterArmy ) < map.armies.size() ) {
            H4Map::ArmyStack & stack = map.armies[static_cast<size_t>( object.shelterArmy )];
            stack.row = row;
            stack.col = col;
            stack.level = level;
        }
        object.shelterHero = -1;
        object.shelterArmy = -1;
        object.owner = 6;
        return true;
    }

    engine4heroes::Image expandSurface( const TerrainRaster::Surface & surface );

    // A mine's production a day by material (the table at 0x0098CBB8, FUN_0079C6E0).
    constexpr std::array<int32_t, H4Map::MATERIAL_COUNT> mineProduction{ 1000, 2, 2, 1, 1, 1, 1 };

    // A kingdom's income a day (FUN_007E10F0, the Kingdom Overview's "/day" figures): its mines' production
    // and its towns' gold (FUN_0089A2B0). 🟡 Not here: what its armies' and garrisons' members produce
    // (vtable +0x60 - estates, artifacts), which the engine does not pay yet either.
    std::array<int32_t, H4Map::MATERIAL_COUNT> dailyIncome( const H4Map::MapData & map, const size_t player )
    {
        std::array<int32_t, H4Map::MATERIAL_COUNT> income{};
        for ( const H4Map::PlacedObject & object : map.objects ) {
            if ( object.level < 0 || object.owner != player )
                continue;
            if ( object.townReady )
                income[H4Map::MATERIAL_GOLD] += Game::Town::goldIncome( object );
            else if ( object.majorType == "mine" ) {
                const H4Map::MaterialSite site = H4Map::mineSite( object.name );
                if ( site.material >= 0 )
                    income[static_cast<size_t>( site.material )] += mineProduction[static_cast<size_t>( site.material )];
            }
        }
        return income;
    }

    // Returns true when an army left a Sanctuary (the screen has to show it again).
    bool startNewDay( H4Map::MapData & map, Kingdom & kingdom, const std::optional<std::array<int32_t, 3>> & played = std::nullopt )
    {
        bool evicted = false;
        ++kingdom.day;
        // Each army's day (ADVENTURE_MAP.md 52): the movement boosters' timed effects count down
        // (FUN_00651E90's day counts) and the day's movement includes those still running; a hero's
        // new day (the function around 0x0072DAC2) zeroes the day's mana-source share (+0x7E8) and,
        // below the maximum, regains 2 + (2 m + 2) for each spell point skill at mastery m (the ids
        // at 0x00989000) + its artifacts' bonus (FUN_00725AD0, not in yet), up to the maximum.
        // A player owning a lighthouse gives its ships 1000 more movement a day (FUN_00642740).
        const auto ownsLighthouse = [&map]( const size_t player ) {
            return std::any_of( map.objects.begin(), map.objects.end(),
                                [player]( const H4Map::PlacedObject & object ) { return object.level >= 0 && object.majorType == "lighthouse" && object.owner == player; } );
        };
        const auto newDay = [&ownsLighthouse]( Kingdom::HeroState & state, const size_t player ) {
            for ( auto bonus = state.movementBonuses.begin(); bonus != state.movementBonuses.end(); )
                bonus = --bonus->days <= 0 ? state.movementBonuses.erase( bonus ) : bonus + 1;
            for ( auto ease = state.terrainEase.begin(); ease != state.terrainEase.end(); )
                ease = --ease->second <= 0 ? state.terrainEase.erase( ease ) : std::next( ease );
            state.lighthouse = ownsLighthouse( player );
            state.movement = state.dailyMovement();
            state.restMovement = -1; // the other pool starts the day full
            state.dayEffects.clear();
            state.manaRestoredPercent = 0;
            state.regainSpellPoints();
        };
        for ( size_t player = 0; player < kingdom.heroes.size(); ++player )
            newDay( kingdom.heroes[player], player );
        for ( size_t index = 0; index < kingdom.parked.size(); ++index )
            newDay( kingdom.parked[index], index < map.heroes.size() ? map.heroes[index].player : 6 );
        for ( auto & [index, army] : kingdom.parkedArmies )
            newDay( army, index < map.armies.size() ? map.armies[index].player : 6 );
        // Caravans on the road come a day closer; the screen settles those that have arrived (daysLeft 0)
        // once the day has begun (settleCaravans: it needs the towns' gates).
        for ( Kingdom::Caravan & caravan : kingdom.caravans )
            if ( !caravan.camped && caravan.daysLeft > 0 )
                --caravan.daysLeft;
        // Owned map dwellings add to their creature's weekly growth in the owner's towns (engine addition).
        Game::Town::refreshExternalDwellingGrowth( map );
        for ( H4Map::PlacedObject & object : map.objects ) {
            if ( object.level < 0 )
                continue;
            const bool owned = object.owner < kingdom.materials.size();
            if ( object.majorType == "sanctuary" || object.majorType == "port" ) {
                // FUN_0080B7C0 (ADVENTURE_MAP.md 56d): an occupied one whose owner has not paid for
                // today charges 200 gold, or evicts the army when the owner has less (vtable +0xBC:
                // FUN_0080B630, the Sea Sanctuary's FUN_0080CEA0 puts it back on its ship); then
                // every player's "paid" byte is cleared. ❓ Not here: it also resets the sheltered
                // heroes' +0x1FB (health) - the engine keeps no hero health.
                if ( object.sheltering() && owned && ( object.sanctuaryPaid & ( 1u << object.owner ) ) == 0 ) {
                    int32_t & gold = kingdom.materials[object.owner][H4Map::MATERIAL_GOLD];
                    if ( gold >= 200 )
                        gold -= 200;
                    else if ( leaveSanctuary( map, object, played ) ) {
                        std::cout << "Evicted from the " << object.majorType << " at " << object.row + 1 << "," << object.col + 1 << ": less than 200 gold" << std::endl;
                        evicted = true;
                    }
                }
                object.sanctuaryPaid = 0;
                continue;
            }
            if ( object.townReady ) {
                Game::Town::newDay( object, owned ? &kingdom.materials[object.owner] : nullptr, kingdom.day % 7 == 0,
                                    owned ? &kingdom.goldFraction[object.owner] : nullptr );
                continue;
            }
            if ( object.majorType == "creature_dwelling" ) {
                // Weekly, on day 1 (user decision, 2026-10-02: all creature generation is weekly).
                if ( owned && kingdom.day % 7 == 0 )
                    Game::Town::dwellingNewDay( object );
                continue;
            }
            if ( object.majorType == "mine" ) {
                const H4Map::MaterialSite site = H4Map::mineSite( object.name );
                if ( owned && site.material >= 0 )
                    kingdom.materials[object.owner][static_cast<size_t>( site.material )] += mineProduction[static_cast<size_t>( site.material )];
                continue;
            }
            if ( object.majorType == "tavern" ) {
                // FUN_00470DF0: a tavern a hero was hired from restocks once its counter is past 6;
                // otherwise the counter goes on, hired or not.
                if ( object.tavernHired && object.tavernDays > 6 ) {
                    object.tavernHired = false;
                    object.tavernDays = 0;
                }
                else
                    ++object.tavernDays;
                continue;
            }
            if ( object.majorType == "mana_recharger" ) {
                // A Mana Vortex's days until it can be used again (FUN_00446690).
                if ( object.stockDays > 0 )
                    --object.stockDays;
                continue;
            }
            if ( object.majorType != "windmill" && object.majorType != "weekly_material_generator" )
                continue;
            if ( object.stockDays > 0 )
                --object.stockDays;
            if ( object.stockDays != 0 || !owned )
                continue;
            if ( object.material >= 0 )
                kingdom.materials[object.owner][static_cast<size_t>( object.material )] += object.materialAmount;
            uint32_t seed = map.gameSeed ^ ( static_cast<uint32_t>( kingdom.day ) * 0x9E3779B9u ) ^ ( static_cast<uint32_t>( object.row ) * 7919u + static_cast<uint32_t>( object.col ) * 23u );
            seed ^= seed >> 16;
            seed *= 0x7FEB352Du;
            seed ^= seed >> 15;
            seed *= 0x846CA68Bu;
            seed ^= seed >> 16;
            H4Map::rollWeeklyStock( object, seed );
            object.stockDays = 7;
        }
        return evicted;
    }

    int32_t showAdventureMapLevel( H4Map::MapData & map, Kingdom & kingdom, const std::filesystem::path & h4cPath, const int32_t viewLevel, int32_t & heroRow,
                                   int32_t & heroCol, int32_t & heroFacing, std::optional<engine4heroes::Point> & savedViewCenter )
    {
        if ( map.heroes.empty() )
            return -1; // Nothing to show or move in this slice without a hero.

        // The screen plays one hero at a time: kingdom.activeHero, at first the first in the list.
        // showAdventureMap() puts the human players' heroes (from the setup screen) first; a map
        // opened directly plays the first placed hero, whoever owns it. The player's other heroes
        // are in the army list, and picking one makes it the played one (ownHeroes).
        if ( kingdom.activeHero >= map.heroes.size() )
            kingdom.activeHero = 0;
        // An army without a hero (kingdom.activeArmy) is played through a stand-in hero record at
        // its tile: its tile, level and owner are all the screen needs of it; what depends on a
        // real hero (the actor, the portrait, the hero slot, hero-only objects) checks playingArmy.
        const bool playingArmy = kingdom.activeArmy.has_value() && *kingdom.activeArmy < map.armies.size();
        if ( !playingArmy )
            kingdom.activeArmy.reset();
        // An army without a hero's map record, from its slots: what draws it, leads it and lists it.
        const auto syncArmyRecord = []( H4Map::ArmyStack & stack, const std::array<Kingdom::HeroState::ArmySlot, 7> & slots ) {
            stack.creatures.clear();
            stack.slots.clear();
            for ( size_t i = 0; i < slots.size(); ++i ) {
                if ( slots[i].empty() || slots[i].hero )
                    continue;
                stack.creatures.emplace_back( static_cast<uint16_t>( slots[i].creature ), static_cast<uint16_t>( slots[i].count ) );
                stack.slots.push_back( static_cast<uint8_t>( i ) );
            }
        };
        // The slots of an army without a hero change in its state (the panel's drags, battles,
        // recruits, ...): its record follows them here, so the list and the map show its leader as
        // it is now. The played one's state is kingdom.heroes[its player], the others' parked.
        {
            const auto follow = [&]( const size_t index, const Kingdom::HeroState & state ) {
                // (An emptied record is an army that left the map - all gone into a garrison, dismissed:
                // its last state must not bring it back.)
                if ( index >= map.armies.size() || map.armies[index].hasHero || map.armies[index].creatures.empty() || !state.armyFilled
                     || std::all_of( state.army.begin(), state.army.end(), []( const Kingdom::HeroState::ArmySlot & slot ) { return slot.empty() || slot.hero; } ) )
                    return;
                syncArmyRecord( map.armies[index], state.army );
            };
            for ( const auto & [index, state] : kingdom.parkedArmies )
                follow( index, state );
            if ( playingArmy && map.armies[*kingdom.activeArmy].player < kingdom.heroes.size() )
                follow( *kingdom.activeArmy, kingdom.heroes[map.armies[*kingdom.activeArmy].player] );
        }
        H4Map::Hero armyStandIn;
        // The army's leader (heroes4.exe FUN_0063FF00, SKILLS.md 6i) leads it: its actor and
        // portrait - the same one it is drawn as while parked.
        int32_t armyLeader = -1;
        if ( playingArmy ) {
            const H4Map::ArmyStack & stack = map.armies[*kingdom.activeArmy];
            armyStandIn.row = stack.row;
            armyStandIn.col = stack.col;
            armyStandIn.level = stack.level;
            armyStandIn.player = stack.player;
            armyStandIn.mainClass = 255;
            armyLeader = AdvActor::leaderCreature( stack.creatures, stack.slots );
        }
        // No army played (Kingdom::noArmy): the stand-in only gives the screen a player and a
        // place, and `idle` keeps it off the map - it is not drawn, walks nowhere and has no army.
        const bool idle = kingdom.noArmy;
        if ( idle ) {
            armyStandIn.row = heroRow;
            armyStandIn.col = heroCol;
            armyStandIn.level = viewLevel;
            armyStandIn.player = kingdom.idlePlayer;
            armyStandIn.mainClass = 255;
        }
        // A hero is played (not an army without one, and not nothing).
        const bool heroPlayed = !playingArmy && !idle;
        const H4Map::Hero & startingHero = heroPlayed ? map.heroes[kingdom.activeHero] : armyStandIn;
        const int32_t heroLevel = startingHero.level;
        const uint8_t heroPlayer = startingHero.player;
        // The player's heroes, in map order: the army list's rings.
        std::vector<size_t> ownHeroes;
        // (A hero in a town's garrison is off the map, level -1, and not in the list. One sheltering
        // in a Sanctuary is off the map too, but stays in the list: picking it asks whether it
        // leaves, ADVENTURE_MAP.md 56d.)
        // The Sanctuary each sheltered hero / army is in (map.objects indices).
        std::unordered_map<size_t, size_t> sanctuaryOfHero, sanctuaryOfArmy;
        for ( size_t i = 0; i < map.objects.size(); ++i ) {
            if ( map.objects[i].shelterHero >= 0 )
                sanctuaryOfHero[static_cast<size_t>( map.objects[i].shelterHero )] = i;
            if ( map.objects[i].shelterArmy >= 0 )
                sanctuaryOfArmy[static_cast<size_t>( map.objects[i].shelterArmy )] = i;
        }
        for ( size_t i = 0; i < map.heroes.size(); ++i )
            if ( map.heroes[i].player == heroPlayer && ( map.heroes[i].level >= 0 || sanctuaryOfHero.count( i ) != 0 ) )
                ownHeroes.push_back( i );
        // ... and its armies without a hero (map.armies indices), after the heroes in the list.
        std::vector<size_t> ownArmies;
        if ( kingdom.parked.size() < map.heroes.size() )
            kingdom.parked.resize( map.heroes.size() );
        // The music of the hero's terrain: the game starts with the hero selected, and this screen is
        // re-entered after a level change or the settings dialog (the same track just goes on).
        const auto heroTerrainType = [&map, heroLevel, &heroRow, &heroCol]() {
            return heroLevel >= 0 && heroLevel < static_cast<int32_t>( map.levels.size() )
                       ? map.levels[static_cast<size_t>( heroLevel )].at( heroRow, heroCol ).terrainCode & 0x1F
                       : 1;
        };
        playTerrainMusic( heroTerrainType() );

        // Ambient sounds of the objects around the hero (heroes4.exe FUN_005039F0, ADVENTURE_MAP.md
        // 43y): after the hero is selected and after every step, every object with a cell in the
        // square from 6 tiles before to 5 after the hero on both axes starts its own loop - its
        // sound is "sound.adv_object.<major>[.<minor>[.<sub>]]" - and each loop plays at
        // -100 dB * d^2 / 144 (d = tiles from the hero to the object's anchor) until d^2 passes 144 or
        // the hero changes level (FUN_005038C0; a gain of 10^(-5 d^2 / 144)).
        // Engine limit: SDL_Mixer has 32 channels, so at most the 24 loudest loops play at once.
        std::vector<std::string> objectAmbient( map.objects.size() ); // its sound resource, or empty
        std::vector<bool> objectAmbientKnown( map.objects.size(), false );
        std::unordered_set<size_t> ambientActive; // indices into map.objects
        const auto ambientOf = [&]( const size_t index ) -> const std::string & {
            if ( !objectAmbientKnown[index] ) {
                objectAmbientKnown[index] = true;
                static const std::unordered_set<std::string> available = []() {
                    const std::vector<std::string> names = Assets::listResources( "sound.adv_object." );
                    return std::unordered_set<std::string>( names.begin(), names.end() );
                }();
                if ( const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( map.objects[index].name ) ) ) {
                    std::string name = "sound.adv_object." + model->majorType;
                    if ( !model->minorType.empty() ) {
                        name += "." + model->minorType;
                        if ( !model->subType.empty() )
                            name += "." + model->subType;
                    }
                    name += ".h4d";
                    std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    if ( available.count( name ) != 0 )
                        objectAmbient[index] = name;
                }
            }
            return objectAmbient[index];
        };
        const auto updateAmbientSounds = [&]() {
            // Start the loops of the objects that came into the square.
            for ( size_t index = 0; index < map.objects.size(); ++index ) {
                const H4Map::PlacedObject & object = map.objects[index];
                if ( object.level != heroLevel || ambientActive.count( index ) != 0 || ambientOf( index ).empty() )
                    continue;
                const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
                const int32_t rows = model != nullptr ? model->footprintHeight : 1;
                const int32_t cols = model != nullptr ? model->footprintWidth : 1;
                // The footprint's cells run from the anchor (TileGrid: +1) down and right.
                const int32_t top = object.row + 1, left = object.col + 1;
                if ( top + rows - 1 >= heroRow - 6 && top <= heroRow + 5 && left + cols - 1 >= heroCol - 6 && left <= heroCol + 5 ) {
                    ambientActive.insert( index );
                    std::cout << "Ambient sound starts: " << objectAmbient[index] << " (" << object.name << " at " << top << "," << left << ")" << std::endl;
                }
            }
            // Set every loop's volume; drop those too far away, on another level, or gone.
            std::vector<AudioManager::AmbientSound> sounds;
            for ( auto iter = ambientActive.begin(); iter != ambientActive.end(); ) {
                const H4Map::PlacedObject & object = map.objects[*iter];
                const int32_t dRow = object.row + 1 - heroRow, dCol = object.col + 1 - heroCol;
                const int32_t d2 = dRow * dRow + dCol * dCol;
                if ( object.level != heroLevel || d2 > 144 ) {
                    std::cout << "Ambient sound stops: " << objectAmbient[*iter] << " (" << object.name << ")" << std::endl;
                    iter = ambientActive.erase( iter );
                    continue;
                }
                sounds.push_back( { static_cast<uint64_t>( *iter ), objectAmbient[*iter], std::pow( 10.0, -5.0 * d2 / 144.0 ) } );
                ++iter;
            }
            constexpr size_t maximumAmbientLoops = 24;
            if ( sounds.size() > maximumAmbientLoops ) {
                std::partial_sort( sounds.begin(), sounds.begin() + maximumAmbientLoops, sounds.end(),
                                   []( const AudioManager::AmbientSound & a, const AudioManager::AmbientSound & b ) { return a.gain > b.gain; } );
                sounds.resize( maximumAmbientLoops );
            }
            AudioManager::setAmbientSounds( sounds );
        };
        updateAmbientSounds();

        // What stops movement (ADVENTURE_MAP.md 43j): every hero and army stack's tile, and each
        // placed object's BLOCKED footprint cells from its passability bitmap - so a mountain
        // blocks all its solid cells, not just its anchor, while flowers, most shrubs, stumps and
        // the like block nothing. An object whose model is missing falls back to its anchor.
        std::unordered_set<TileCoord, TileCoordHash> occupied;
        // The object cells alone, without the armies: what stops a diagonal step cutting a corner.
        std::unordered_set<TileCoord, TileCoordHash> objectBlocked;
        for ( const H4Map::Hero & hero : map.heroes ) {
            if ( hero.level == viewLevel )
                occupied.insert( TileCoord{ hero.row, hero.col } );
        }
        for ( const H4Map::ArmyStack & army : map.armies ) {
            if ( army.level == viewLevel )
                occupied.insert( TileCoord{ army.row, army.col } );
        }
        // A border gate is no obstacle to a player with its keymaster's command words (heroes4.exe
        // t_adv_border_gate, vtable +0x18 FUN_004393C0; ADVENTURE_MAP.md 53).
        const auto gateOpen = [&]( const H4Map::PlacedObject & object ) {
            if ( object.majorType != "border_gate" || heroPlayer >= kingdom.keys.size() )
                return false;
            const int32_t colour = keyColour( object.name );
            return colour >= 0 && ( kingdom.keys[heroPlayer] >> colour & 1 ) != 0;
        };
        // Bridges keep their blocking in the bridge grid: a blocked bridge cell is closed on the
        // ground only, its deck is walked on (ADVENTURE_MAP.md 57).
        buildBridgeGrid( map, viewLevel );
        for ( const H4Map::PlacedObject & object : map.objects ) {
            if ( object.level != viewLevel || gateOpen( object ) || object.majorType == "bridge" )
                continue;
            // Objects are zero-based game coordinates; `occupied` is TileGrid (+1).
            const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
            if ( model == nullptr ) {
                occupied.insert( TileCoord{ object.row + 1, object.col + 1 } );
                objectBlocked.insert( TileCoord{ object.row + 1, object.col + 1 } );
                continue;
            }
            for ( int32_t dx = 0; dx < model->footprintHeight; ++dx )
                for ( int32_t dy = 0; dy < model->footprintWidth; ++dy )
                    if ( model->blocksCell( dx, dy ) ) {
                        occupied.insert( TileCoord{ object.row + 1 + dx, object.col + 1 + dy } );
                        objectBlocked.insert( TileCoord{ object.row + 1 + dx, object.col + 1 + dy } );
                    }
        }
        // Heroes and creatures are placed objects too (the hero's army, the random-monster
        // placeholders), but heroes4.exe keeps them out of the blocked-cell count (43n), so they
        // never stop a diagonal.
        for ( const H4Map::Hero & hero : map.heroes )
            objectBlocked.erase( TileCoord{ hero.row, hero.col } );
        for ( const H4Map::ArmyStack & army : map.armies )
            objectBlocked.erase( TileCoord{ army.row, army.col } );

        // The level's objects a hero can visit, and their entrances (ADVENTURE_MAP.md 43v): every
        // object with entrance edges that blocks at least one cell - towns, mines, dwellings,
        // chests, piles, artifacts. It is entered by a straight step across one of its entrance
        // edges; pointing at any of its blocked cells shows the activate cursor and sends the hero
        // to the nearest entrance. `visitableAt` maps those cells (TileGrid) to the object. Only a
        // town does something yet (its screen opens); at the rest the hero just stops in front.
        struct Town
        {
            std::string faction; // "life", "order", ... as the town screen spells them
            std::string terrain; // the town backdrop's terrain name
            std::string name; // the town's own name from the map (may be empty)
            std::string tier; // village, fort, citadel or castle
            uint8_t owner{ 6 };
            int32_t row{};
            int32_t col{};
            size_t object{}; // index into map.objects: the town's buildings and creatures
        };
        struct Visitable
        {
            std::vector<std::pair<TileCoord, TileCoord>> gates; // (outside tile, object cell) per entrance edge
            int32_t town{ -1 }; // index into `towns`, -1 for any other object
            size_t object{}; // index into map.objects
            std::vector<TileCoord> cells; // its blocked cells (TileGrid)
        };
        std::vector<Town> towns;
        std::vector<Visitable> visitables;
        std::unordered_map<TileCoord, size_t, TileCoordHash> visitableAt;
        {
            static const std::array<std::pair<const char *, const char *>, 6> factionOf{
                { { "haven", "life" }, { "academy", "order" }, { "stronghold", "might" }, { "preserve", "nature" }, { "asylum", "chaos" }, { "necropolis", "death" } } };
            std::unordered_set<TileCoord, TileCoordHash> armyTiles;
            for ( const H4Map::ArmyStack & army : map.armies )
                armyTiles.insert( TileCoord{ army.row, army.col } );
            for ( size_t objectIndex = 0; objectIndex < map.objects.size(); ++objectIndex ) {
                const H4Map::PlacedObject & object = map.objects[objectIndex];
                if ( object.level != viewLevel  || gateOpen( object ) )
                    continue;
                const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
                if ( model == nullptr )
                    continue;
                // Armies (and the random-monster placeholders that became them) are fought, not
                // visited - that is the attack cursor's business.
                if ( armyTiles.count( TileCoord{ object.row + 1, object.col + 1 } ) != 0 )
                    continue;
                Visitable visitable;
                visitable.object = objectIndex;
                for ( const AdvObject::Model::Entrance & e : model->entrances() )
                    visitable.gates.push_back( { TileCoord{ object.row + 1 + e.outsideDx, object.col + 1 + e.outsideDy },
                                                 TileCoord{ object.row + 1 + e.insideDx, object.col + 1 + e.insideDy } } );
                std::vector<TileCoord> cells;
                for ( int32_t dx = 0; dx < model->footprintHeight; ++dx )
                    for ( int32_t dy = 0; dy < model->footprintWidth; ++dy )
                        if ( model->blocksCell( dx, dy ) )
                            cells.push_back( TileCoord{ object.row + 1 + dx, object.col + 1 + dy } );
                // An object that blocks nothing (event triggers, markers) is walked onto, not visited.
                if ( visitable.gates.empty() || cells.empty() )
                    continue;
                if ( model->majorType == "town" ) {
                    std::string name = object.name;
                    std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    Town town;
                    town.name = object.townName;
                    for ( const auto & [key, faction] : factionOf )
                        if ( name.find( key ) != std::string::npos )
                            town.faction = faction;
                    // Outposts and unresolved random towns have no town screen.
                    if ( !town.faction.empty() ) {
                        const TileCoord gate = visitable.gates.front().second;
                        const int32_t type = map.levels[static_cast<size_t>( viewLevel )].at( gate.row, gate.col ).terrainCode & 0x1F;
                        town.terrain = Game::townBackdropTerrain( type ); // the backdrop for the terrain under the gate
                        town.owner = object.owner;
                        town.object = objectIndex;
                        town.row = object.row + 1;
                        town.col = object.col + 1;
                        const size_t tierStart = name.rfind( '.' );
                        town.tier = tierStart == std::string::npos ? "castle" : name.substr( tierStart + 1 );
                        // Mirrored models carry a suffix ("castle.Preserve.Fort R"): the tier is the first word.
                        town.tier = town.tier.substr( 0, town.tier.find( ' ' ) );
                        visitable.town = static_cast<int32_t>( towns.size() );
                        towns.push_back( std::move( town ) );
                    }
                }
                for ( const TileCoord & cell : cells )
                    visitableAt[cell] = visitables.size();
                visitable.cells = cells;
                visitables.push_back( std::move( visitable ) );
            }
        }
        // The hero's own army is a placed object on its START tile, so that tile is in `occupied`
        // too - but the hero may have walked away since (this function is re-entered after the
        // settings dialog or a level change), so free the start tile, not wherever it stands now.
        // Once it has moved, its current tile is taken, as finishStep() leaves it.
        if ( viewLevel == heroLevel && !idle ) {
            occupied.erase( TileCoord{ startingHero.row, startingHero.col } );
            if ( heroRow != startingHero.row || heroCol != startingHero.col )
                occupied.insert( TileCoord{ heroRow, heroCol } );
        }

        auto & display = engine4heroes::Display::instance();

        // The decorative frame: `viewport` is the opening the map is drawn into, `core` the map
        // area the art does not reach (used for the scroll band).
        const AdventureFrame adventureFrame = loadAdventureFrame( display.width(), display.height() );
        const engine4heroes::Rect viewport = adventureFrame.viewport;
        const engine4heroes::Rect core = adventureFrame.core;
        const ScrollCursors scrollCursors = loadScrollCursors();
        const MoveCursor moveCursor = loadMoveCursor();
        const MoveCursor activateCursor = loadMoveCursor( "layers.cursor.activate.h4d" );
        // Two hands passing a stack (cursor.exchange in heroes4.exe), over another of the player's
        // armies; the same layout as the horses.
        const MoveCursor exchangeCursor = loadMoveCursor( "layers.cursor.exchange.h4d" );
        const MoveCursor boatMoveCursor = loadMoveCursor( "layers.cursor.boat_move.h4d" );
        const MoveCursor boatActivateCursor = loadMoveCursor( "layers.cursor.boat_activate.h4d" );
        const MoveCursor anchorCursor = loadMoveCursor( "layers.cursor.anchor.h4d" );
        struct MenuButtonArt {
            engine4heroes::Sprite normal;
            engine4heroes::Sprite glow;
            engine4heroes::Sprite pressed;
            engine4heroes::Rect hit;
            bool disabled;
        };
        std::vector<MenuButtonArt> menuButtons;
        engine4heroes::Rect menuStrip{ 0, 0, 0, 0 };
        struct MenuButtonSpec {
            const char * resource;
            int32_t originX;
            int32_t originY;
            engine4heroes::Rect hit;
            bool requiresUnderground;
        };
        std::vector<MenuButtonSpec> specs;
        if ( display.width() == 800 && display.height() == 600 ) {
            menuStrip = { 736, 18, 52, 160 };
            specs = {
                { "layers.button.system_menu.h4d", 740, 21, { 739, 20, 44, 38 }, false },
                { "layers.button.game_menu.h4d", 742, 59, { 739, 58, 44, 43 }, false },
                { viewLevel == 0 ? "layers.button.underground.h4d" : "layers.button.surface.h4d", 739, 100, { 739, 101, 43, 35 }, true },
                { "layers.button.spell.h4d", 737, 133, { 738, 136, 46, 42 }, false },
            };
        }
        else if ( display.width() == 1024 && display.height() == 768 ) {
            menuStrip = { 956, 23, 52, 315 };
            specs = {
                { "layers.button.system_menu.h4d", 960, 27, { 959, 26, 44, 45 }, false },
                { "layers.button.game_menu.h4d", 964, 72, { 963, 71, 43, 44 }, false },
                { viewLevel == 0 ? "layers.button.underground.h4d" : "layers.button.surface.h4d", 962, 117, { 962, 118, 43, 36 }, true },
                { "layers.button.spell.h4d", 959, 153, { 960, 156, 45, 42 }, false },
                { "layers.button.move_army.h4d", 962, 192, { 962, 195, 40, 40 }, false },
                { "layers.button.marketplace.h4d", 963, 234, { 963, 236, 42, 40 }, false },
                { "layers.button.overview.h4d", 961, 279, { 963, 282, 39, 38 }, false },
            };
        }
        else if ( display.width() == 1280 && display.height() == 1024 ) {
            menuStrip = { 1213, 24, 52, 320 };
            specs = {
                { "layers.button.system_menu.h4d", 1217, 28, { 1216, 27, 44, 45 }, false },
                { "layers.button.game_menu.h4d", 1221, 71, { 1220, 70, 43, 44 }, false },
                { viewLevel == 0 ? "layers.button.underground.h4d" : "layers.button.surface.h4d", 1218, 120, { 1218, 121, 43, 36 }, true },
                { "layers.button.spell.h4d", 1215, 154, { 1216, 157, 45, 42 }, false },
                { "layers.button.move_army.h4d", 1218, 198, { 1218, 201, 40, 39 }, false },
                { "layers.button.marketplace.h4d", 1221, 242, { 1221, 244, 41, 43 }, false },
                { "layers.button.overview.h4d", 1216, 286, { 1218, 289, 39, 38 }, false },
            };
        }
        for ( const MenuButtonSpec & spec : specs ) {
            std::vector<engine4heroes::Sprite> states = loadLayers( spec.resource );
            if ( states.size() < 4 )
                continue;
            // The archive stores disabled, hover, pressed, enabled in that order.
            const bool disabled = spec.requiresUnderground && map.numLevels < 2;
            const size_t restingState = disabled ? 0 : 3;
            states[restingState].setPosition( spec.originX + states[restingState].x(), spec.originY + states[restingState].y() );
            states[1].setPosition( spec.originX + states[1].x(), spec.originY + states[1].y() );
            states[2].setPosition( spec.originX + states[2].x(), spec.originY + states[2].y() );
            menuButtons.push_back( { std::move( states[restingState] ), std::move( states[1] ), std::move( states[2] ), spec.hit, disabled } );
        }
        // The playing kingdom's materials, written on the panel's value plates (the layout's
        // "<material>_number" markers). `present` also shows them on screen, for a change after the
        // frame has been drawn.
        const auto drawMaterials = [&]( const bool present ) {
            const Materials & owned = kingdom.materials[heroPlayer < kingdom.materials.size() ? heroPlayer : 0];
            for ( size_t material = 0; material < owned.size(); ++material ) {
                const engine4heroes::Rect & area = adventureFrame.materialValues[material];
                if ( area.width <= 0 || area.height <= 0 )
                    continue;
                // The plate art under the old number first.
                for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                    const int32_t left = std::max( piece.x(), area.x );
                    const int32_t top = std::max( piece.y(), area.y );
                    const int32_t right = std::min( piece.x() + piece.width(), area.x + area.width );
                    const int32_t bottom = std::min( piece.y() + piece.height(), area.y + area.height );
                    if ( left < right && top < bottom )
                        engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
                }
                const engine4heroes::Text text{ formatMaterial( owned[material] ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                text.draw( area.x, area.y + ( area.height - text.height() ) / 2 - 1, area.width, display ); // 2 px higher than centred+1: it sat low (user, 2026-09-25)
                if ( present )
                    display.render( area );
            }
        };
        // The day scroll (heroes4.exe t_day_scroll_window, FUN_00658D80 on the scroll window
        // FUN_0083A320; UI.md "The day scroll"). Art: layers.adventure.day_scroll.h4d, placed at the
        // layout's "day_scroll" marker - Background (193x48), the separate Right roll (17x48 at
        // 183,0), and the markers "left" (20x10 at 1,0: the rolled-up width is its right edge, 21)
        // and "text" (163x28 at 19,9). The background shows through a clip whose width is the
        // scroll's; the Right roll rides on its edge, and the text is clipped with it.
        // The text is strings.text "date.adventure_frame", "Day %day of Week %week" over "Month
        // %month": day = d % 7 + 1, week = d / 7 % 4 + 1, month = d / 28 + 1 (FUN_00658A10).
        // 🟡 The font is the engine's own.
        struct DayScrollArt
        {
            engine4heroes::Sprite background;
            engine4heroes::Sprite right;
            int32_t rolledWidth{ 21 };
            engine4heroes::Rect text{ 19, 9, 163, 28 };
        };
        const DayScrollArt dayScrollArt = []() {
            DayScrollArt art;
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> images = loadLayers( "layers.adventure.day_scroll.h4d", &names );
            for ( size_t i = 0; i < images.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == "background" )
                    art.background = images[i];
                else if ( name == "right" )
                    art.right = images[i];
                else if ( name == "left" )
                    art.rolledWidth = images[i].x() + images[i].width();
                else if ( name == "text" )
                    art.text = { images[i].x(), images[i].y(), images[i].width(), images[i].height() };
            }
            return art;
        }();
        // The scroll's open width, and the day it shows (it keeps the old date until it has rolled up).
        int32_t dayScrollWidth = dayScrollArt.background.width();
        int32_t dayScrollShownDay = kingdom.day;
        const auto drawDate = [&]( const bool present ) {
            const engine4heroes::Rect & marker = adventureFrame.dayScroll;
            if ( marker.width <= 0 || marker.height <= 0 )
                return;
            const int32_t x = marker.x, y = marker.y;
            const bool haveArt = dayScrollArt.background.width() > 0;
            const engine4heroes::Rect area = haveArt ? engine4heroes::Rect{ x, y, std::max( dayScrollArt.background.width(), dayScrollArt.right.x() + dayScrollArt.right.width() ),
                                                                            dayScrollArt.background.height() }
                                                     : marker;
            for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                const int32_t left = std::max( piece.x(), area.x );
                const int32_t top = std::max( piece.y(), area.y );
                const int32_t right = std::min( piece.x() + piece.width(), area.x + area.width );
                const int32_t bottom = std::min( piece.y() + piece.height(), area.y + area.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
            }
            const int32_t width = haveArt ? std::clamp( dayScrollWidth, 0, dayScrollArt.background.width() ) : marker.width;
            engine4heroes::Rect textBox{ marker.x, marker.y, marker.width, marker.height };
            if ( haveArt ) {
                engine4heroes::Blit( dayScrollArt.background, 0, 0, display, x + dayScrollArt.background.x(), y + dayScrollArt.background.y(), width,
                                     dayScrollArt.background.height() );
                textBox = { x + dayScrollArt.text.x, y + dayScrollArt.text.y, dayScrollArt.text.width, dayScrollArt.text.height };
            }
            const int32_t day = dayScrollShownDay;
            const std::array<std::string, 2> lines{ "Day " + std::to_string( day % 7 + 1 ) + " of Week " + std::to_string( day / 7 % 4 + 1 ),
                                                    "Month " + std::to_string( day / 28 + 1 ) };
            const engine4heroes::FontType font{ engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY };
            int32_t lineHeight = 0;
            for ( const std::string & line : lines )
                lineHeight = std::max( lineHeight, engine4heroes::Text{ line, font }.height() );
            const int32_t top = textBox.y + ( textBox.height - lineHeight * 2 ) / 2 - 2; // 2 px up: it sat low (user, 2026-09-25)
            // Only what the open part of the scroll shows.
            const engine4heroes::Rect clip{ x, y, haveArt ? width : marker.width, area.height };
            for ( size_t i = 0; i < lines.size(); ++i ) {
                const engine4heroes::Text text{ lines[i], font };
                text.drawInRoi( textBox.x + ( textBox.width - text.width() ) / 2, top + static_cast<int32_t>( i ) * lineHeight, display, clip );
            }
            if ( haveArt && dayScrollArt.right.width() > 0 )
                engine4heroes::Blit( dayScrollArt.right, display, x + dayScrollArt.right.x() + width - dayScrollArt.background.width(), y + dayScrollArt.right.y() );
            if ( present )
                display.render( area );
        };
        // The new-day roll (FUN_0083A870, one step per tick of the window's timer): state 1 narrows
        // the scroll 20 px a step down to the rolled-up width; there the day scroll's handler
        // (FUN_00658F50) puts the new date in and sets state 2, which widens it 20 px a step back to
        // full and stops. 🟡 The step period: the timer is made with 0x42 (FUN_00748B00(1, 0x42)),
        // read as 66 ms.
        constexpr int32_t dayScrollStepMs = 66;
        int32_t dayScrollState = 0;
        auto dayScrollNextStep = std::chrono::steady_clock::now();
        const auto startDayScrollRoll = [&]() {
            if ( dayScrollArt.background.width() == 0 ) {
                dayScrollShownDay = kingdom.day;
                drawDate( true );
                return;
            }
            dayScrollState = 1;
            dayScrollNextStep = std::chrono::steady_clock::now();
        };
        // One step of the roll when it is due; true while it is still going.
        const auto stepDayScroll = [&]() {
            if ( dayScrollState == 0 )
                return false;
            const auto now = std::chrono::steady_clock::now();
            bool changed = false;
            while ( dayScrollState != 0 && now >= dayScrollNextStep ) {
                dayScrollNextStep += std::chrono::milliseconds( dayScrollStepMs );
                changed = true;
                if ( dayScrollState == 1 ) {
                    dayScrollWidth -= 20;
                    if ( dayScrollWidth <= dayScrollArt.rolledWidth ) {
                        dayScrollWidth = dayScrollArt.rolledWidth;
                        dayScrollShownDay = kingdom.day;
                        dayScrollState = 2;
                    }
                }
                else {
                    dayScrollWidth += 20;
                    if ( dayScrollWidth >= dayScrollArt.background.width() ) {
                        dayScrollWidth = dayScrollArt.background.width();
                        dayScrollState = 0;
                    }
                }
            }
            if ( changed )
                drawDate( true );
            return dayScrollState != 0;
        };
        // The End Turn button ("end_turn" marker). layers.button.end_turn has three layers, named
        // Disabled, Highlighted and Released (the hourglass grey, glowing, gold): Released at rest,
        // Highlighted under the pointer and while pressed.
        MenuButtonArt endTurnButton{};
        bool endTurnButtonLoaded = false;
        if ( adventureFrame.endTurn.width > 0 ) {
            std::vector<engine4heroes::Sprite> states = loadLayers( "layers.button.end_turn.h4d" );
            if ( states.size() >= 3 ) {
                for ( engine4heroes::Sprite & state : states )
                    state.setPosition( adventureFrame.endTurn.x + state.x(), adventureFrame.endTurn.y + state.y() );
                endTurnButton = { states[2], states[1], states[1], adventureFrame.endTurn, false };
                endTurnButtonLoaded = true;
            }
        }
        int endTurnButtonState = 0; // 0 resting, 1 hover, 2 pressed
        // The hourglass (heroes4.exe: the adventure window keeps "animation.hourglass.flip" at
        // +0x178 and an animation window over the End Turn button at +0x180, 100 ms a frame -
        // FUN_004AA200). End Turn (FUN_004B2930) hides the button, shows that window and plays it
        // from frame 0: the hourglass tips over into its box. When it is done FUN_004B41B0 hides it
        // and shows the button again. Its 14 frames sit at the button's marker by their own
        // offsets. (animation.hourglass.run, 18 frames of a running hourglass, is not referenced
        // by heroes4.exe.)
        const std::vector<engine4heroes::Sprite> hourglassFlip = loadLayers( "animation.hourglass.flip.h4d" );
        constexpr int32_t hourglassFrameMs = 100;
        int32_t hourglassFrame = -1; // -1: the button is shown
        auto hourglassStart = std::chrono::steady_clock::now();
        const auto drawEndTurnButton = [&]( const bool present ) {
            if ( !endTurnButtonLoaded )
                return;
            const engine4heroes::Sprite & image = endTurnButtonState == 2 ? endTurnButton.pressed : endTurnButtonState == 1 ? endTurnButton.glow : endTurnButton.normal;
            engine4heroes::Rect area{ std::min( image.x(), endTurnButton.hit.x ), std::min( image.y(), endTurnButton.hit.y ),
                                      std::max( image.x() + image.width(), endTurnButton.hit.x + endTurnButton.hit.width ) - std::min( image.x(), endTurnButton.hit.x ),
                                      std::max( image.y() + image.height(), endTurnButton.hit.y + endTurnButton.hit.height ) - std::min( image.y(), endTurnButton.hit.y ) };
            // The flip's frames reach a little past the button's own art.
            for ( const engine4heroes::Sprite & frame : hourglassFlip ) {
                const int32_t fx = adventureFrame.endTurn.x + frame.x(), fy = adventureFrame.endTurn.y + frame.y();
                const int32_t right = std::max( area.x + area.width, fx + frame.width() ), bottom = std::max( area.y + area.height, fy + frame.height() );
                area.x = std::min( area.x, fx );
                area.y = std::min( area.y, fy );
                area.width = right - area.x;
                area.height = bottom - area.y;
            }
            if ( hourglassFrame >= 0 && hourglassFrame < static_cast<int32_t>( hourglassFlip.size() ) ) {
                for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                    const int32_t left = std::max( piece.x(), area.x );
                    const int32_t top = std::max( piece.y(), area.y );
                    const int32_t right = std::min( piece.x() + piece.width(), area.x + area.width );
                    const int32_t bottom = std::min( piece.y() + piece.height(), area.y + area.height );
                    if ( left < right && top < bottom )
                        engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
                }
                const engine4heroes::Sprite & frame = hourglassFlip[static_cast<size_t>( hourglassFrame )];
                engine4heroes::Blit( frame, display, adventureFrame.endTurn.x + frame.x(), adventureFrame.endTurn.y + frame.y() );
                if ( present )
                    display.render( area );
                return;
            }
            for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                const int32_t left = std::max( piece.x(), area.x );
                const int32_t top = std::max( piece.y(), area.y );
                const int32_t right = std::min( piece.x() + piece.width(), area.x + area.width );
                const int32_t bottom = std::min( piece.y() + piece.height(), area.y + area.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
            }
            engine4heroes::Blit( image, display, image.x(), image.y() );
            if ( present )
                display.render( area );
        };
        // Filled when the town-list resources and mini-map are ready below.
        std::function<void( bool )> drawTownSelections;
        const auto drawFrame = [&]() {
            // The frame art has transparent gaps, so clear first - otherwise whatever the previous
            // screen (the main menu) left behind shows through them.
            display.fill( 0xFF000000u );
            for ( const engine4heroes::Sprite & piece : adventureFrame.pieces )
                engine4heroes::Blit( piece, display, piece.x(), piece.y() );
            drawMaterials( false );
            drawDate( false );
            drawEndTurnButton( false );
            if ( drawTownSelections )
                drawTownSelections( false );
        };
        // What the panel draws over its own pieces (the date scroll, the End Turn hourglass, the army
        // list and info): drawFramePieces puts these back where it has covered them. Set once they
        // are defined.
        std::function<void( const engine4heroes::Rect & )> redrawPanelOverlays;
        // The map is drawn UNDER the ornate bands, so after presenting any part of it the pieces
        // that touch that part are blitted back on top. `area` is in display coordinates. The
        // opening's bounding box reaches into the panel (its bottom right corner), so this used
        // to paint the panel backdrop over the date scroll and the hourglass on every full
        // redraw - while the hero walked, for instance.
        const auto drawFramePieces = [&]( const engine4heroes::Rect & area ) {
            for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                const int32_t left = std::max( piece.x(), area.x );
                const int32_t top = std::max( piece.y(), area.y );
                const int32_t right = std::min( piece.x() + piece.width(), area.x + area.width );
                const int32_t bottom = std::min( piece.y() + piece.height(), area.y + area.height );
                if ( left >= right || top >= bottom )
                    continue;
                engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
            }
            if ( redrawPanelOverlays )
                redrawPanelOverlays( area );
        };
        const auto drawMenuButtons = [&]( const int hovered, const int pressed ) {
            if ( menuButtons.empty() )
                return;
            drawFramePieces( menuStrip );
            for ( size_t i = 0; i < menuButtons.size(); ++i ) {
                const engine4heroes::Sprite & image = static_cast<int>( i ) == pressed ? menuButtons[i].pressed
                                                      : static_cast<int>( i ) == hovered ? menuButtons[i].glow
                                                                                         : menuButtons[i].normal;
                engine4heroes::Blit( image, display, image.x(), image.y() );
            }
        };
        auto & events = LocalEvent::Get();

        std::deque<TileCoord> pendingPath;
        // The town the hero is on its way into: set when a path ends with the step through a
        // gate (that step is not walked - the hero stops in front of the gate and the town opens).
        int32_t townToOpen = -1;
        // The player's other armies on this level, by tile: a hero (map.heroes index) or an army
        // without one (map.armies index). A path may end on one: the played army stops next to it,
        // facing it, and the two meet (armyToMeet) - both armies in the army screen's two rows.
        struct FriendArmy
        {
            std::optional<size_t> hero;
            std::optional<size_t> army;
            // An empty ship met from a ship (neither of the two above): its tile.
            std::optional<TileCoord> ship;
        };
        std::unordered_map<TileCoord, FriendArmy, TileCoordHash> friendAt;
        std::optional<FriendArmy> armyToMeet;
        if ( viewLevel == heroLevel && !idle ) {
            for ( size_t i = 0; i < map.heroes.size(); ++i ) {
                const H4Map::Hero & hero = map.heroes[i];
                if ( hero.player == heroPlayer && hero.level == heroLevel && ( !heroPlayed || i != kingdom.activeHero ) )
                    friendAt[TileCoord{ hero.row, hero.col }] = { i, std::nullopt };
            }
            for ( size_t i = 0; i < map.armies.size(); ++i ) {
                const H4Map::ArmyStack & stack = map.armies[i];
                if ( !stack.hasHero && stack.player == heroPlayer && stack.level == heroLevel && !stack.creatures.empty()
                     && !( playingArmy && i == *kingdom.activeArmy ) )
                    friendAt[TileCoord{ stack.row, stack.col }] = { std::nullopt, i };
            }
        }

        // Heroes in town garrisons (TOWN_SCREEN.md 4h). A garrisoned hero is off the map: it and
        // its army record get level -1 and a position of their own (row -1000 - its index), so the
        // record is found again when the hero comes out, even with several heroes hidden.
        const auto hideHero = [&]( const size_t index ) {
            H4Map::Hero & hero = map.heroes[index];
            if ( hero.level < 0 )
                return;
            const int32_t hiddenRow = -1000 - static_cast<int32_t>( index );
            for ( H4Map::ArmyStack & stack : map.armies )
                if ( stack.hasHero && stack.level == hero.level && stack.row == hero.row && stack.col == hero.col ) {
                    stack.row = hiddenRow;
                    stack.col = 0;
                    stack.level = -1;
                    break;
                }
            hero.row = hiddenRow;
            hero.col = 0;
            hero.level = -1;
        };
        const auto placeHero = [&]( const size_t index, const int32_t row, const int32_t col, const int32_t level ) {
            H4Map::Hero & hero = map.heroes[index];
            for ( H4Map::ArmyStack & stack : map.armies )
                if ( stack.hasHero && stack.level == hero.level && stack.row == hero.row && stack.col == hero.col ) {
                    stack.row = row;
                    stack.col = col;
                    stack.level = level;
                    break;
                }
            hero.row = row;
            hero.col = col;
            hero.level = level;
        };
        // The town screen's army at the gate as a hero's army slots, and back. A hero's slot keeps
        // which hero it is (its own heroIndex, else the army's hero `heroIndex`).
        const auto toTownArmy = []( const Kingdom::HeroState & state, const int32_t heroIndex ) {
            Game::TownArmy army{};
            for ( size_t i = 0; i < army.size(); ++i )
                army[i] = { state.army[i].hero, state.army[i].creature, state.army[i].count,
                            state.army[i].hero ? ( state.army[i].heroIndex >= 0 ? state.army[i].heroIndex : heroIndex ) : -1,
                            state.army[i].hero ? std::vector<std::string>{} : state.army[i].artifacts };
            return army;
        };
        const auto fromTownArmy = []( const Game::TownArmy & army, Kingdom::HeroState & state ) {
            for ( size_t i = 0; i < army.size(); ++i ) {
                // A slot now holding something else loses the bonuses of what was there.
                const bool same = state.army[i].hero == army[i].hero && ( army[i].hero ? state.army[i].heroIndex == army[i].heroIndex : state.army[i].creature == army[i].creature );
                if ( !same || army[i].empty() )
                    state.army[i].bonuses.clear();
                state.army[i].hero = army[i].hero;
                state.army[i].creature = army[i].empty() || army[i].hero ? -1 : army[i].creature;
                state.army[i].count = army[i].empty() || army[i].hero ? 0 : army[i].count;
                state.army[i].heroIndex = army[i].hero ? army[i].heroIndex : -1;
                state.army[i].artifacts = army[i].empty() || army[i].hero ? std::vector<std::string>{} : army[i].artifacts;
            }
            state.armyFilled = true;
        };
        // The hero leading an army: `preferred` when it is in it, else the first hero.
        const auto anyStack = []( const Game::TownArmy & army ) {
            return std::any_of( army.begin(), army.end(), []( const Game::TownArmySlot & slot ) { return !slot.empty(); } );
        };
        // A new army of the player's without a hero, made of the creatures of `army` (a hero's slot
        // left out), standing at (row, col); its state is parked. Returns its map.armies index.
        const auto addHeroless = [&]( const Game::TownArmy & army, const int32_t row, const int32_t col, const int32_t level, const int32_t movement ) {
            H4Map::ArmyStack stack;
            stack.row = row;
            stack.col = col;
            stack.level = level;
            stack.player = heroPlayer;
            Kingdom::HeroState state;
            for ( size_t i = 0; i < army.size(); ++i ) {
                if ( army[i].empty() || army[i].hero )
                    continue;
                stack.creatures.emplace_back( static_cast<uint16_t>( army[i].creature ), static_cast<uint16_t>( army[i].count ) );
                stack.slots.push_back( static_cast<uint8_t>( i ) );
            }
            fromTownArmy( army, state );
            for ( Kingdom::HeroState::ArmySlot & slot : state.army )
                slot.hero = false;
            state.movement = movement;
            state.started = true;
            map.armies.push_back( std::move( stack ) );
            kingdom.parkedArmies[map.armies.size() - 1] = state;
            return map.armies.size() - 1;
        };
        // The player's other army to play when the one at the gate is gone: its first hero on the
        // map, else its next army without a hero.
        const auto requestAnotherArmy = [&]( const std::optional<size_t> skipHero, const std::optional<size_t> skipArmy ) {
            for ( size_t i = 0; i < map.heroes.size(); ++i )
                if ( map.heroes[i].player == heroPlayer && map.heroes[i].level >= 0 && i != skipHero.value_or( map.heroes.size() ) ) {
                    kingdom.requestedHero = i;
                    return true;
                }
            for ( size_t i = 0; i < map.armies.size(); ++i ) {
                const H4Map::ArmyStack & stack = map.armies[i];
                if ( !stack.hasHero && stack.player == heroPlayer && stack.level >= 0 && !stack.creatures.empty() && i != skipArmy.value_or( map.armies.size() ) ) {
                    kingdom.requestedArmy = i;
                    return true;
                }
            }
            return false;
        };
        // How many armies the player has on the map (heroes, and armies without one).
        const auto armiesOnMap = [&]() {
            int32_t count = 0;
            for ( const H4Map::Hero & hero : map.heroes )
                count += hero.player == heroPlayer && hero.level >= 0 ? 1 : 0;
            for ( const H4Map::ArmyStack & stack : map.armies )
                count += !stack.hasHero && stack.player == heroPlayer && stack.level >= 0 && !stack.creatures.empty() ? 1 : 0;
            return count;
        };
        // Nothing of the player's is left on the map to play (Kingdom::noArmy): the played hero's
        // state is parked, and the screen goes on without a played army from the next entry. The
        // caller returns -7 with nothing requested, which just enters the screen again.
        const auto goIdle = [&]() {
            if ( heroPlayed && heroPlayer < kingdom.heroes.size() ) {
                if ( kingdom.parked.size() < map.heroes.size() )
                    kingdom.parked.resize( map.heroes.size() );
                kingdom.parked[kingdom.activeHero] = kingdom.heroes[heroPlayer];
            }
            kingdom.noArmy = true;
            kingdom.idlePlayer = heroPlayer;
            kingdom.activeArmy.reset();
            if ( heroPlayer < kingdom.heroes.size() ) {
                Kingdom::HeroState nothing;
                nothing.armyFilled = true;
                nothing.started = true;
                nothing.movement = 0;
                kingdom.heroes[heroPlayer] = nothing;
            }
        };

        // The path from the hero to `target`. A visitable object's cell as the target means "go
        // and visit it": the shortest way to any of its entrances, plus the step through the
        // entrance as the last tile (walked no further: the arrows stop in front of the object).
        const auto planPath = [&]( const TileCoord & target ) {
            if ( idle )
                return std::vector<TileCoord>{}; // no army to walk
            // One of the player's own towns is walked into through its gate cells only (the horse
            // shows there); the rest of it is clicked to select or open the town, so no path
            // leads onto it (user decision, 2026-09-26).
            if ( const auto visited = visitableAt.find( target ); visited != visitableAt.end() ) {
                const Visitable & visitable = visitables[visited->second];
                const bool gateCell = std::any_of( visitable.gates.begin(), visitable.gates.end(), [&target]( const auto & gate ) { return gate.second == target; } );
                if ( visitable.town >= 0 && towns[static_cast<size_t>( visitable.town )].owner == heroPlayer && !gateCell )
                    return std::vector<TileCoord>{};
            }
            occupied.erase( TileCoord{ heroRow, heroCol } ); // the hero's own tile must not block the way out
            // Another of the player's armies: the path ends with the step onto it (not walked).
            const bool toFriend = friendAt.count( target ) != 0;
            if ( toFriend )
                occupied.erase( target );
            const TileCoord heroTile{ heroRow, heroCol, standingPlane( map, heroLevel, heroRow, heroCol ) };
            // From a ship, a free land tile is reached by sailing to a water tile beside it (the cheapest
            // way there) and landing in one step from that tile; the diagonal may not cut the corner of a
            // blocked tile (ADVENTURE_MAP.md 58d). A path over land, or to water, is the plain search.
            // The same holds the other way for meeting one of the player's armies on a ship from land
            // (ADVENTURE_MAP.md 58f): walk to a land tile beside the ship, then the step onto it (not
            // walked - the two armies meet across the shore).
            const auto routeTo = [&]( const TileCoord & goal ) -> std::vector<TileCoord> {
                if ( !seaMode && toFriend && goal == target && seaWater( map, heroLevel, goal.row, goal.col ) ) {
                    const int32_t size = map.levels[static_cast<size_t>( heroLevel )].size();
                    std::vector<TileCoord> best;
                    int64_t bestCost = std::numeric_limits<int64_t>::max();
                    for ( int32_t dRow = -1; dRow <= 1; ++dRow )
                        for ( int32_t dCol = -1; dCol <= 1; ++dCol ) {
                            const TileCoord from{ goal.row + dRow, goal.col + dCol };
                            if ( ( dRow == 0 && dCol == 0 ) || from.row < 0 || from.col < 0 || from.row >= size || from.col >= size
                                 || seaWater( map, heroLevel, from.row, from.col ) || boardableShips.count( from ) != 0 )
                                continue;
                            if ( dRow != 0 && dCol != 0 && ( objectBlocked.count( TileCoord{ from.row, goal.col } ) != 0 || objectBlocked.count( TileCoord{ goal.row, from.col } ) != 0 ) )
                                continue;
                            std::vector<TileCoord> way;
                            if ( !( from == TileCoord{ heroRow, heroCol } ) ) {
                                way = findPath( map, heroLevel, heroTile, from, occupied, objectBlocked );
                                if ( way.empty() )
                                    continue;
                            }
                            way.push_back( goal );
                            const int64_t cost = pathCost( map, heroLevel, TileCoord{ heroRow, heroCol }, way );
                            if ( cost < bestCost ) {
                                bestCost = cost;
                                best = std::move( way );
                            }
                        }
                    return best;
                }
                if ( !seaMode || seaWater( map, heroLevel, goal.row, goal.col ) )
                    return findPath( map, heroLevel, heroTile, goal, occupied, objectBlocked );
                seaMode = false;
                const bool free = isPassable( map, heroLevel, goal.row, goal.col, occupied, 0 ) && boardableShips.count( goal ) == 0;
                seaMode = true;
                if ( !free )
                    return {};
                std::vector<TileCoord> best;
                int64_t bestCost = std::numeric_limits<int64_t>::max();
                for ( int32_t dRow = -1; dRow <= 1; ++dRow )
                    for ( int32_t dCol = -1; dCol <= 1; ++dCol ) {
                        const TileCoord from{ goal.row + dRow, goal.col + dCol };
                        if ( ( dRow == 0 && dCol == 0 ) || from.row < 0 || from.col < 0 || from.row >= map.levels[static_cast<size_t>( heroLevel )].size() || from.col >= map.levels[static_cast<size_t>( heroLevel )].size()
                             || !seaWater( map, heroLevel, from.row, from.col ) )
                            continue;
                        if ( dRow != 0 && dCol != 0 && ( objectBlocked.count( TileCoord{ from.row, goal.col } ) != 0 || objectBlocked.count( TileCoord{ goal.row, from.col } ) != 0 ) )
                            continue;
                        std::vector<TileCoord> way;
                        if ( !( from == TileCoord{ heroRow, heroCol } ) ) {
                            way = findPath( map, heroLevel, heroTile, from, occupied, objectBlocked );
                            if ( way.empty() )
                                continue;
                        }
                        way.push_back( goal );
                        const int64_t cost = pathCost( map, heroLevel, TileCoord{ heroRow, heroCol }, way );
                        if ( cost < bestCost ) {
                            bestCost = cost;
                            best = std::move( way );
                        }
                    }
                return best;
            };
            std::vector<TileCoord> path;
            const auto visitable = visitableAt.find( target );
            if ( visitable == visitableAt.end() ) {
                path = routeTo( target );
            }
            else {
                // Pointing at one of the object's gate cells (a town has two side by side) picks that
                // gate; anywhere else on the object takes the cheapest one.
                const auto & gates = visitables[visitable->second].gates;
                const bool onGate = std::any_of( gates.begin(), gates.end(), [&target]( const auto & gate ) { return gate.second == target; } );
                for ( const auto & [outside, inside] : gates ) {
                    if ( onGate && !( inside == target ) )
                        continue;
                    // A ship steps onto land only where the object's class accepts it: t_adv_ferry, whirlpool,
                    // shipwreck survivor, ocean bottle, lighthouse, the luck and morale objects and the sea
                    // sanctuary answer non-zero at vtable +0x34 (FUN_004FEA80's ship rule, ADVENTURE_MAP.md 58c);
                    // any other object is visited from the water where it stands, or from the shore after
                    // landing beside it (its entrance then faces land).
                    if ( seaMode && seaWater( map, heroLevel, outside.row, outside.col ) && !seaWater( map, heroLevel, inside.row, inside.col ) ) {
                        static const std::unordered_set<std::string> fromBoat{ "lighthouse", "ocean_bottle", "ferry", "whirlpool", "shipwreck_survivor", "port", "buoy",
                                                                             "clover_field", "dolphin_school", "faerie_ring", "oyster", "rainbow", "fountain" };
                        if ( fromBoat.count( map.objects[visitables[visitable->second].object].majorType ) == 0 )
                            continue;
                    }
                    std::vector<TileCoord> way;
                    if ( !( outside == TileCoord{ heroRow, heroCol } ) ) {
                        way = routeTo( outside );
                        if ( way.empty() )
                            continue;
                    }
                    way.push_back( inside );
                    // By cost, not tile count: a mirrored town's two gates can both be two tiles away,
                    // one straight on and one with a diagonal - the first found used to win, and the
                    // hero zig-zagged to the other gate (A Tale of Two Enemies, red's start).
                    const TileCoord from{ heroRow, heroCol };
                    if ( path.empty() || pathCost( map, heroLevel, from, way ) < pathCost( map, heroLevel, from, path ) )
                        path = std::move( way );
                }
            }
            if ( toFriend )
                occupied.insert( target );
            occupied.insert( TileCoord{ heroRow, heroCol } );
            return path;
        };
        // The tile the cursor is over and the path the hero would walk to it: not drawn, but it
        // turns the pointer into the horse and is what a click picks up.
        TileCoord hoverTile{ -1, -1 };
        std::deque<TileCoord> hoverPath;
        // The destination a click has chosen, with the arrows on screen, waiting for the second
        // click that commits to it.
        TileCoord shownDestination{ -1, -1 };
        std::deque<TileCoord> shownPath;

        // The army list (heroes4.exe t_army_list_window: FUN_005400D0 builds it, FUN_00540540 one
        // ring, FUN_00541830 fills them - UI.md "The army list"). Rings go down the layout's
        // "Hero_List" column one ring height less 4 apart (77 px), as many as fit (3). The art is
        // layers.adventure.army_rings.h4d, placed by its layers' own offsets inside a ring:
        //   portrait (marker, 52x52 at 19,11) - the army leader's 52 px portrait;
        //   move_bar - the green arc on the left, filled from the bottom by movement left;
        //   mana_bar - the purple arc on the right, which shows the army's STRENGTH (its help text
        //     is "army_ring_strength"), not mana;
        //   army_frame, or army_frame_highlight for the selected army, over them;
        //   empty_background (with army_frame) on a ring with no army.
        // The engine plays one hero, so the first ring is its army and the others are empty.
        // ❓ Not yet: the scrollbar ("Army_Scrollbar"), the town list. Help: panelHelpAt.
        struct ArmyRingArt
        {
            engine4heroes::Sprite frame;
            engine4heroes::Sprite highlight;
            engine4heroes::Sprite empty;
            engine4heroes::Sprite moveBar;
            engine4heroes::Sprite strengthBar;
            engine4heroes::Rect portrait{ 19, 11, 52, 52 };
        };
        ArmyRingArt ringArt = []() {
            ArmyRingArt art;
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> images = loadLayers( "layers.adventure.army_rings.h4d", &names );
            for ( size_t i = 0; i < images.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == "army_frame" )
                    art.frame = images[i];
                else if ( name == "army_frame_highlight" )
                    art.highlight = images[i];
                else if ( name == "empty_background" )
                    art.empty = images[i];
                else if ( name == "move_bar" )
                    art.moveBar = images[i];
                else if ( name == "mana_bar" )
                    art.strengthBar = images[i];
                else if ( name == "portrait" )
                    art.portrait = { images[i].x(), images[i].y(), images[i].width(), images[i].height() };
            }
            return art;
        }();
        // DELIBERATE DIFFERENCE (user decisions, 2026-09-25 and 2026-10-03): at 800x600 the rings are
        // drawn at 92%, each centred on the slot the panel backdrop ("Right") paints for it. Full size
        // (89x81) they are wider than the 84 px "Hero_List" column (538,183) and reach the town list at
        // 623. The backdrop's three slots (measured: centres 580,224 / 580,298 / 580,376, about 72x70
        // with their soft edges) are what the original assets fit: at 92% (82x75) a ring covers its slot
        // and ends at 621. With them the army strip keeps its layout place at 800x600 (no lift): the
        // third slot reaches 412, the strip's marker is at 414.
        const double ringScale = display.width() == 800 ? 0.92 : 1.0;
        // At 800x600 the army strip starts at its layout place (the "army" marker, 414), inside the army
        // list's and the town list's regions (to 424 / 428): their redraws stop above it, or putting the
        // panel back under them cuts the top of the strip's rings.
        const int32_t listsBottom = [&]() {
            const auto army = adventureFrame.named.find( "army" );
            return display.width() == 800 && army != adventureFrame.named.end() ? army->second.y() : std::numeric_limits<int32_t>::max();
        }();
        // The slot centres the 800x600 rings are centred on (empty: stacked from the column's top).
        const std::vector<engine4heroes::Point> ringSlotCentres
            = display.width() == 800 ? std::vector<engine4heroes::Point>{ { 580, 224 }, { 580, 298 }, { 580, 376 } } : std::vector<engine4heroes::Point>{};
        const int32_t fullRingWidth = ringArt.frame.width(), fullRingHeight = ringArt.frame.height();
        if ( ringScale != 1.0 ) {
            for ( engine4heroes::Sprite * piece : { &ringArt.frame, &ringArt.highlight, &ringArt.empty, &ringArt.moveBar, &ringArt.strengthBar } )
                *piece = scaledSprite( *piece, ringScale );
            ringArt.portrait = { static_cast<int32_t>( std::lround( ringArt.portrait.x * ringScale ) ), static_cast<int32_t>( std::lround( ringArt.portrait.y * ringScale ) ),
                                 static_cast<int32_t>( std::lround( ringArt.portrait.width * ringScale ) ),
                                 static_cast<int32_t>( std::lround( ringArt.portrait.height * ringScale ) ) };
        }
        // A played heroless army shows its leading creature's 52 px icon instead.
        const engine4heroes::Sprite heroPortrait52Art = [&]() {
            if ( !playingArmy )
                return heroPortrait52( heroKeyword( startingHero, map.gameSeed ) );
            std::string keyword = AdvActor::creatureKeyword( armyLeader );
            std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> icons = loadLayers( "layers.icons.creatures.52.h4d", &names );
            for ( size_t i = 0; i < icons.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == keyword )
                    return std::move( icons[i] );
            }
            return engine4heroes::Sprite{};
        }();
        const engine4heroes::Sprite heroPortrait = scaledSprite( heroPortrait52Art, ringScale );
        // The hero's army: its seven slots, first filled from the map's army record (the escort
        // keeps its slots, the hero is in its own). Without a record the hero is alone in slot 0.
        using ArmySlotInfo = Kingdom::HeroState::ArmySlot;
        static std::array<ArmySlotInfo, 7> noArmy{};
        std::array<ArmySlotInfo, 7> & army = heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].army : noArmy;
        // Fills an army's slots from its map record once: a hero's army (the hero at
        // `hero`, its record the one with a hero on its tile) or an army without a hero (`record`).
        const auto fillArmy = [&]( Kingdom::HeroState & state, const H4Map::Hero * hero, const H4Map::ArmyStack * record ) {
            if ( state.armyFilled )
                return;
            state.armyFilled = true;
            state.army = {};
            if ( hero != nullptr )
                for ( const H4Map::ArmyStack & stack : map.armies )
                    if ( stack.hasHero && stack.level == hero->level && stack.row == hero->row && stack.col == hero->col )
                        record = &stack;
            // An army without a hero has no hero slot.
            if ( hero != nullptr ) {
                const int32_t heroSlot = record != nullptr && record->heroSlot >= 0 && record->heroSlot < 7 ? record->heroSlot : 0;
                state.army[static_cast<size_t>( heroSlot )].hero = true;
                state.army[static_cast<size_t>( heroSlot )].heroIndex = static_cast<int32_t>( hero - map.heroes.data() );
            }
            if ( record != nullptr ) {
                for ( size_t i = 0; i < record->creatures.size(); ++i ) {
                    size_t slot = i < record->slots.size() ? record->slots[i] : 7;
                    if ( slot >= 7 || !state.army[slot].empty() ) // no place of its own: the first free one
                        for ( slot = 0; slot < 7 && !state.army[slot].empty(); ++slot ) {
                        }
                    if ( slot < 7 && record->creatures[i].second > 0 )
                        state.army[slot] = { false, record->creatures[i].first, record->creatures[i].second };
                }
            }
        };
        if ( heroPlayer < kingdom.heroes.size() )
            fillArmy( kingdom.heroes[heroPlayer], heroPlayed ? &startingHero : nullptr, playingArmy ? &map.armies[*kingdom.activeArmy] : nullptr );
        // Hero slots from before heroes had an index of their own are the played hero's.
        if ( heroPlayed )
            for ( ArmySlotInfo & slot : army )
                if ( slot.hero && slot.heroIndex < 0 )
                    slot.heroIndex = static_cast<int32_t>( kingdom.activeHero );
        // A hero slot's hero (map.heroes index), its state (the played hero's is in
        // kingdom.heroes, every other one's in `parked`) and its 52 px portrait.
        const auto slotHero = [&]( const ArmySlotInfo & slot ) -> int32_t {
            return !slot.hero ? -1 : slot.heroIndex >= 0 ? slot.heroIndex : heroPlayed ? static_cast<int32_t>( kingdom.activeHero ) : -1;
        };
        const auto heroStateOf = [&]( const int32_t index ) -> Kingdom::HeroState * {
            if ( index < 0 || static_cast<size_t>( index ) >= map.heroes.size() )
                return nullptr;
            if ( heroPlayed && static_cast<size_t>( index ) == kingdom.activeHero )
                return heroPlayer < kingdom.heroes.size() ? &kingdom.heroes[heroPlayer] : nullptr;
            if ( kingdom.parked.size() < map.heroes.size() )
                kingdom.parked.resize( map.heroes.size() );
            return &kingdom.parked[static_cast<size_t>( index )];
        };
        // The days a caravan takes from map.objects[from] (a dwelling, or a town it waits at) to the town
        // map.objects[to] (TOWN_UI_PLAN.md B10; heroes4.exe FUN_0068DEE0): the cheapest path between their
        // entrances at a land army's costs - no ship, no hero's terrain ease, armies do not block it - then
        // (cost + 2999) / 3000, at least 1. Deliberate difference (user decision, 2026-10-03): never blocked -
        // without a path (another level, cut off, or a level not shown, whose gates are not known) the
        // straight distance counts.
        std::map<size_t, std::vector<int64_t>> caravanFloods;
        // Create Caravan's place pictures (a terrain and object render each), by object and owner: the list is
        // built again after each purchase, and drawing them all each time was a visible pause (2026-10-03).
        std::map<std::pair<size_t, uint8_t>, engine4heroes::Sprite> caravanPictures;
        const auto caravanRouteDays = [&]( const size_t from, const size_t to ) {
            const H4Map::PlacedObject & origin = map.objects[from];
            const H4Map::PlacedObject & destination = map.objects[to];
            const auto entrances = [&]( const size_t objectIndex ) {
                std::vector<TileCoord> tiles;
                for ( const Visitable & visitable : visitables )
                    if ( visitable.object == objectIndex )
                        for ( const auto & [outside, cell] : visitable.gates )
                            tiles.push_back( outside );
                return tiles;
            };
            int64_t best = -1;
            if ( origin.level == destination.level ) {
                // One flood per origin, kept while this screen lasts (the objects that block do not move;
                // armies never count for caravans).
                auto flood = caravanFloods.find( from );
                if ( flood == caravanFloods.end() ) {
                    const bool wasSea = seaMode;
                    const uint32_t wasEased = easedTerrainMask;
                    seaMode = false;
                    easedTerrainMask = 0;
                    flood = caravanFloods.emplace( from, floodCosts( map, origin.level, entrances( from ), objectBlocked ) ).first;
                    seaMode = wasSea;
                    easedTerrainMask = wasEased;
                }
                const int32_t size = map.levels[static_cast<size_t>( origin.level )].size();
                for ( const TileCoord & goal : entrances( to ) )
                    for ( const size_t plane : { size_t{ 0 }, size_t{ 1 } } ) {
                        const size_t place = ( static_cast<size_t>( goal.row ) * static_cast<size_t>( size ) + static_cast<size_t>( goal.col ) ) * 2 + plane;
                        if ( place < flood->second.size() && flood->second[place] != std::numeric_limits<int64_t>::max() && ( best < 0 || flood->second[place] < best ) )
                            best = flood->second[place];
                    }
            }
            if ( best < 0 )
                best = static_cast<int64_t>( std::max( std::abs( origin.row - destination.row ), std::abs( origin.col - destination.col ) ) ) * 100;
            return std::max<int32_t>( 1, static_cast<int32_t>( ( best + 2999 ) / 3000 ) );
        };
        // The player's towns a caravan can go to: theirs, on the map, with a caravan building.
        const auto caravanTowns = [&]( const uint8_t player ) {
            std::vector<size_t> found;
            for ( size_t i = 0; i < map.objects.size(); ++i ) {
                const H4Map::PlacedObject & object = map.objects[i];
                if ( object.level >= 0 && object.townReady && object.owner == player && ( object.townBuilt & Game::Town::bit( Game::Town::CARAVAN ) ) != 0 )
                    found.push_back( i );
            }
            return found;
        };
        // Sends a caravan to another town: on the road it keeps the days it has travelled (the new route's
        // days less those, at least 1); waiting outside a town it sets off from there.
        const auto redirectCaravan = [&]( Kingdom::Caravan & caravan, const size_t town ) {
            int32_t left = 1;
            if ( caravan.camped ) {
                left = caravanRouteDays( caravan.town, town );
                caravan.totalDays = left;
                caravan.camped = false;
            }
            else {
                const int32_t travelled = std::max( 0, caravan.totalDays - caravan.daysLeft );
                const int32_t total = caravanRouteDays( caravan.origin, town );
                left = std::max( 1, total - travelled );
                caravan.totalDays = travelled + left;
            }
            caravan.town = town;
            caravan.daysLeft = left;
            return left;
        };
        // Caravans that have arrived (daysLeft 0; TOWN_UI_PLAN.md B10c, TOWN_SCREEN.md 9). heroes4.exe
        // (FUN_004B1010 -> FUN_004AF740): the troops go into the garrison when it has room; else they join
        // the owner's army at the town's gate when it has room (caravan.arrived_occupied_*), or form a new
        // army on a free gate tile (caravan.arrived_full_dropped_*); else they camp outside the town until
        // Manage Arrivals (caravan.arrived_full_*). The day's arrivals of each kind make one text - %Count
        // caravans, %town_list - and the texts are shown together. A caravan whose town is no longer its
        // owner's waits (❓ the enemy cases come with B10f). Returns true when an army on the map changed.
        const auto settleCaravans = [&]() -> bool {
            using ArmySlots = std::array<Kingdom::HeroState::ArmySlot, 7>;
            // Into a row of slots: onto a stack of the same creature, else into an empty slot.
            const auto joinSlots = []( ArmySlots & slots, const int32_t creature, const int32_t count ) {
                for ( Kingdom::HeroState::ArmySlot & slot : slots )
                    if ( !slot.hero && !slot.empty() && slot.creature == creature ) {
                        slot.count += count;
                        return true;
                    }
                for ( Kingdom::HeroState::ArmySlot & slot : slots )
                    if ( slot.empty() ) {
                        slot = {};
                        slot.creature = creature;
                        slot.count = count;
                        return true;
                    }
                return false;
            };
            const auto townNameOf = [&]( const size_t object ) {
                for ( const Town & listed : towns )
                    if ( listed.object == object && !listed.name.empty() )
                        return listed.name;
                return std::string( "the town" );
            };
            struct Kind
            {
                int32_t count{ 0 };
                std::vector<std::string> towns;
            };
            Kind joined, dropped, camped;
            const auto note = [&]( Kind & kind, const Kingdom::Caravan & caravan ) {
                if ( caravan.player != heroPlayer )
                    return;
                ++kind.count;
                const std::string name = townNameOf( caravan.town );
                if ( std::find( kind.towns.begin(), kind.towns.end(), name ) == kind.towns.end() )
                    kind.towns.push_back( name );
            };
            bool mapChanged = false;
            // A caravan whose town is no longer its owner's goes to the owner's town with a caravan it reaches
            // soonest; with none, its creatures are lost once its arrival day comes (user decision, 2026-10-03).
            std::string notices;
            // The day's lost caravans make one text (user wording, 2026-10-03), the same creature counted once.
            std::vector<std::pair<int32_t, int32_t>> lostTroops;
            int32_t lostCaravans = 0;
            for ( Kingdom::Caravan & caravan : kingdom.caravans ) {
                if ( caravan.count <= 0 || caravan.town >= map.objects.size() )
                    continue;
                const H4Map::PlacedObject & town = map.objects[caravan.town];
                if ( town.level >= 0 && town.owner == caravan.player )
                    continue;
                const std::string lost = townNameOf( caravan.town );
                std::optional<size_t> best;
                int32_t bestDays = 0;
                for ( const size_t other : caravanTowns( caravan.player ) ) {
                    if ( other == caravan.town )
                        continue;
                    Kingdom::Caravan trial = caravan;
                    const int32_t days = redirectCaravan( trial, other );
                    if ( !best || days < bestDays ) {
                        best = other;
                        bestDays = days;
                    }
                }
                if ( best ) {
                    redirectCaravan( caravan, *best );
                    if ( caravan.player == heroPlayer )
                        notices += ( notices.empty() ? "" : "\n\n" ) + std::string( "The caravan bound for " ) + lost + " has been redirected to " + townNameOf( *best ) + ". It will arrive in "
                                   + std::to_string( bestDays ) + ( bestDays == 1 ? " day." : " days." );
                }
                else if ( caravan.camped || caravan.daysLeft <= 0 ) {
                    if ( caravan.player == heroPlayer ) {
                        ++lostCaravans;
                        const auto same = std::find_if( lostTroops.begin(), lostTroops.end(), [&caravan]( const auto & troop ) { return troop.first == caravan.creature; } );
                        if ( same != lostTroops.end() )
                            same->second += caravan.count;
                        else
                            lostTroops.emplace_back( caravan.creature, caravan.count );
                    }
                    caravan.count = 0;
                }
            }
            if ( lostCaravans > 0 ) {
                std::string troops;
                for ( size_t i = 0; i < lostTroops.size(); ++i )
                    troops += ( i == 0 ? "" : i + 1 == lostTroops.size() ? " and " : ", " ) + std::to_string( lostTroops[i].second ) + " "
                              + creatureName( lostTroops[i].first, lostTroops[i].second != 1 );
                const bool many = lostCaravans > 1;
                const bool plural = lostTroops.size() > 1 || lostTroops.front().second != 1;
                notices += ( notices.empty() ? "" : "\n\n" ) + std::string( "With no town left to shelter " ) + ( many ? "them" : "it" ) + ", your caravan"
                           + ( many ? "s" : "" ) + " broke apart on the road. The " + troops + ( plural ? " have" : " has" ) + " scattered into the wilds and will not return.";
            }
            // Under H4_TEST_LOST_CARAVANS the box is drawn over the map and saved (materials-dialog-preview.png).
            if ( !notices.empty() )
                Game::showInformationMessage( notices, std::getenv( "H4_TEST_LOST_CARAVANS" ) != nullptr );
            for ( Kingdom::Caravan & caravan : kingdom.caravans ) {
                if ( caravan.count <= 0 || caravan.daysLeft > 0 || caravan.town >= map.objects.size() )
                    continue;
                // A caravan already waiting tries again each day, without a new message.
                const bool waiting = caravan.camped;
                H4Map::PlacedObject & town = map.objects[caravan.town];
                const std::string where = townNameOf( caravan.town );
                if ( town.level < 0 || town.owner != caravan.player )
                    continue;
                // The garrison.
                bool settled = false;
                for ( auto & slot : town.townGarrison )
                    if ( slot.first == caravan.creature ) {
                        slot.second += caravan.count;
                        settled = true;
                        break;
                    }
                for ( auto & slot : town.townGarrison )
                    if ( !settled && slot.first == -1 ) {
                        slot = { caravan.creature, caravan.count };
                        settled = true;
                    }
                if ( settled ) {
                    std::cout << "Caravan: " << caravan.count << " " << creatureName( caravan.creature, caravan.count != 1 ) << " joined the garrison of " << where << std::endl;
                    caravan.count = 0;
                    continue;
                }
                // The gate: the owner's army there, or a free gate tile (only for a town on the level shown,
                // where the gates are known).
                std::vector<TileCoord> gates;
                for ( const Visitable & visitable : visitables )
                    if ( visitable.object == caravan.town )
                        for ( const auto & [outside, cell] : visitable.gates )
                            gates.push_back( outside );
                bool joinedArmy = false;
                bool anyFree = false;
                TileCoord freeGate{};
                for ( const TileCoord & gate : gates ) {
                    bool taken = false;
                    // The played army.
                    if ( !idle && heroLevel == town.level && heroRow == gate.row && heroCol == gate.col ) {
                        taken = true;
                        if ( heroPlayer == caravan.player && joinSlots( army, caravan.creature, caravan.count ) )
                            joinedArmy = true;
                    }
                    // A parked hero's army.
                    for ( size_t i = 0; i < map.heroes.size() && !taken; ++i ) {
                        const H4Map::Hero & hero = map.heroes[i];
                        if ( hero.level != town.level || hero.row != gate.row || hero.col != gate.col || ( heroPlayed && i == kingdom.activeHero ) )
                            continue;
                        taken = true;
                        if ( hero.player == caravan.player && i < kingdom.parked.size() && kingdom.parked[i].armyFilled
                             && joinSlots( kingdom.parked[i].army, caravan.creature, caravan.count ) )
                            joinedArmy = true;
                    }
                    // An army without a hero.
                    for ( size_t i = 0; i < map.armies.size() && !taken; ++i ) {
                        H4Map::ArmyStack & stack = map.armies[i];
                        if ( stack.hasHero || stack.creatures.empty() || stack.level != town.level || stack.row != gate.row || stack.col != gate.col
                             || ( playingArmy && i == *kingdom.activeArmy ) )
                            continue;
                        taken = true;
                        if ( stack.player != caravan.player )
                            continue;
                        Kingdom::HeroState & state = kingdom.parkedArmies[i];
                        if ( !state.armyFilled ) {
                            state.army = {};
                            for ( size_t s = 0; s < stack.creatures.size(); ++s ) {
                                const size_t at = s < stack.slots.size() ? stack.slots[s] : s;
                                if ( at < state.army.size() ) {
                                    state.army[at].creature = stack.creatures[s].first;
                                    state.army[at].count = stack.creatures[s].second;
                                }
                            }
                            state.armyFilled = true;
                        }
                        if ( joinSlots( state.army, caravan.creature, caravan.count ) ) {
                            joinedArmy = true;
                            syncArmyRecord( stack, state.army );
                        }
                    }
                    if ( joinedArmy )
                        break;
                    if ( !taken && !anyFree && !occupied.count( gate ) ) {
                        anyFree = true;
                        freeGate = gate;
                    }
                }
                if ( joinedArmy ) {
                    std::cout << "Caravan: " << caravan.count << " " << creatureName( caravan.creature, caravan.count != 1 ) << " joined the army at the gate of " << where << std::endl;
                    if ( !waiting )
                        note( joined, caravan );
                    caravan.count = 0;
                    mapChanged = true;
                    continue;
                }
                if ( anyFree && caravan.player == heroPlayer ) {
                    Game::TownArmy troops{};
                    troops[0] = { false, caravan.creature, caravan.count, -1 };
                    addHeroless( troops, freeGate.row, freeGate.col, town.level, dailyLandMovement );
                    occupied.insert( freeGate );
                    std::cout << "Caravan: " << caravan.count << " " << creatureName( caravan.creature, caravan.count != 1 ) << " formed an army at the gate of " << where << std::endl;
                    if ( !waiting )
                        note( dropped, caravan );
                    caravan.count = 0;
                    mapChanged = true;
                    continue;
                }
                caravan.camped = true;
                std::cout << "Caravan: " << caravan.count << " " << creatureName( caravan.creature, caravan.count != 1 ) << " camped outside " << where << std::endl;
                if ( !waiting )
                    note( camped, caravan );
            }
            kingdom.caravans.erase( std::remove_if( kingdom.caravans.begin(), kingdom.caravans.end(), []( const Kingdom::Caravan & caravan ) { return caravan.count <= 0; } ),
                                    kingdom.caravans.end() );
            // The day's message: one text per kind, singular / one town / several towns.
            const auto townList = []( const std::vector<std::string> & names ) {
                std::string list;
                for ( size_t i = 0; i < names.size(); ++i )
                    list += ( i == 0 ? "" : i + 1 == names.size() ? " and " : ", " ) + names[i];
                return list;
            };
            std::string message;
            for ( const auto & [kind, key] : { std::pair<const Kind *, const char *>{ &joined, "caravan.arrived_occupied" },
                                               { &dropped, "caravan.arrived_full_dropped" },
                                               { &camped, "caravan.arrived_full" } } ) {
                if ( kind->count == 0 )
                    continue;
                const std::string suffix = kind->count == 1 ? "_singular" : kind->towns.size() == 1 ? "_plural_1_town" : "_plural_multiple_towns";
                std::string text = Game::Town::stringsText( std::string( key ) + suffix );
                for ( const auto & [token, value] : { std::pair<const char *, std::string>{ "%town_list", townList( kind->towns ) }, { "%Count", std::to_string( kind->count ) } } )
                    for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                        text.replace( at, std::string( token ).size(), value );
                message += ( message.empty() ? "" : "\n\n" ) + text;
            }
            if ( !message.empty() )
                Game::showInformationMessage( message );
            return mapChanged;
        };
        // View Caravans' list (TOWN_UI_PLAN.md B10d): the caravans heading for map.objects[*town] (any owner),
        // or with no town every caravan of the player's. Origins are dwellings, named as their visit does.
        const auto caravanEntries = [&]( const std::optional<size_t> town ) {
            std::vector<Game::CaravanEntry> entries;
            for ( const Kingdom::Caravan & caravan : kingdom.caravans ) {
                if ( caravan.count <= 0 || ( town ? caravan.town != *town : caravan.player != heroPlayer ) )
                    continue;
                Game::CaravanEntry entry;
                if ( caravan.origin < map.objects.size() ) {
                    const H4Map::PlacedObject & origin = map.objects[caravan.origin];
                    entry.origin = adventureObjectText( "creature_dwelling", origin.minorType, "name" );
                    if ( entry.origin.empty() || origin.minorType.empty() ) {
                        entry.origin = origin.name.substr( origin.name.find( '.' ) + 1 );
                        for ( size_t i = 0; i < entry.origin.size(); ++i )
                            if ( i == 0 || entry.origin[i - 1] == ' ' )
                                entry.origin[i] = static_cast<char>( std::toupper( static_cast<unsigned char>( entry.origin[i] ) ) );
                    }
                }
                if ( caravan.town < map.objects.size() )
                    entry.destination = map.objects[caravan.town].townName;
                entry.creature = caravan.creature;
                entry.count = caravan.count;
                entry.daysLeft = caravan.daysLeft;
                entry.camped = caravan.camped;
                entry.player = caravan.player;
                entry.own = caravan.player == heroPlayer;
                entries.push_back( std::move( entry ) );
            }
            return entries;
        };
        std::map<int32_t, engine4heroes::Sprite> slotHeroPortraits;
        const auto slotHeroPortrait = [&]( const ArmySlotInfo & slot ) -> const engine4heroes::Sprite * {
            const int32_t index = slotHero( slot );
            if ( index < 0 || static_cast<size_t>( index ) >= map.heroes.size() || ( heroPlayed && static_cast<size_t>( index ) == kingdom.activeHero ) )
                return &heroPortrait52Art;
            auto found = slotHeroPortraits.find( index );
            if ( found == slotHeroPortraits.end() )
                found = slotHeroPortraits.emplace( index, heroPortrait52( heroKeyword( map.heroes[static_cast<size_t>( index )], map.gameSeed ) ) ).first;
            return &found->second;
        };
        // The ring's movement: what is left today, but 0 when the next step of the army's path costs
        // more than that (FUN_00541830 against FUN_00523220) - the army cannot go on today.
        const auto ringMovement = [&]() {
            const int32_t left = heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].movement : 0;
            const std::deque<TileCoord> & path = !pendingPath.empty() ? pendingPath : shownPath;
            if ( !path.empty() && stepCost( map, heroLevel, TileCoord{ heroRow, heroCol }, path.front() ) > left )
                return 0;
            return left;
        };
        // The army's strength (FUN_006411D0): the sum over its seven slots of each one's value - a
        // creature stack's is count x the creature table's Experience column (FUN_0063D920, record
        // +0x74), a hero's is (level + 1) x 100 (FUN_00730890, t_hero +0x6A0).
        const auto armyStrength = [&]() {
            int64_t strength = 0;
            if ( playingArmy && heroPlayer < kingdom.heroes.size() )
                strength += static_cast<int64_t>( levelOfExperience( kingdom.heroes[heroPlayer].experience ) + 1 ) * 100;
            for ( const ArmySlotInfo & slot : army ) {
                if ( slot.hero ) {
                    const Kingdom::HeroState * state = heroStateOf( slotHero( slot ) );
                    strength += static_cast<int64_t>( levelOfExperience( state != nullptr ? state->experience : 0 ) + 1 ) * 100;
                }
                else if ( slot.count > 0 )
                    strength += static_cast<int64_t>( slot.count ) * AdvActor::creatureStrength( slot.creature );
            }
            return static_cast<int32_t>( std::min<int64_t>( strength, std::numeric_limits<int32_t>::max() ) );
        };
        // How many pixels of each bar show, from the bottom. Movement: height x left / 1500, at most
        // the height. Strength, on a log scale from 100 (empty) to 18000 (full): height x
        // trunc((ln s - ln 100) x 1000) / trunc((ln 18000 - ln 100) x 1000) - the doubles at
        // 0x0097B318 / 0x0097B308 / 0x0097B310.
        const auto moveFill = [&ringArt]( const int32_t movement, const int32_t barHeight = -1 ) {
            const int32_t height = barHeight >= 0 ? barHeight : ringArt.moveBar.height();
            return std::clamp( height * movement / 1500, 0, height );
        };
        const auto strengthFill = [&ringArt]( const int32_t strength, const int32_t barHeight = -1 ) {
            const int32_t height = barHeight >= 0 ? barHeight : ringArt.strengthBar.height();
            if ( strength <= 0 )
                return 0;
            const int32_t value = static_cast<int32_t>( ( std::log( static_cast<double>( strength ) ) - std::log( 100.0 ) ) * 1000.0 );
            const int32_t full = static_cast<int32_t>( ( std::log( 18000.0 ) - std::log( 100.0 ) ) * 1000.0 );
            return std::clamp( height * value / full, 0, height );
        };
        // The rings' screen rectangles, top to bottom.
        const auto ringRects = [&]() {
            std::vector<engine4heroes::Rect> rects;
            const engine4heroes::Rect & column = adventureFrame.heroList;
            // As many as fit at full size (3); the smaller 800x600 rings (ringScale) are stacked from
            // the column's top at their own spacing, centred across it like the full-size ones.
            const int32_t fullStep = fullRingHeight - 4;
            const int32_t step = ringArt.frame.height() - static_cast<int32_t>( std::lround( 4 * ringScale ) );
            if ( column.width <= 0 || fullStep <= 0 || step <= 0 )
                return rects;
            if ( !ringSlotCentres.empty() ) {
                for ( const engine4heroes::Point & centre : ringSlotCentres )
                    rects.push_back( { centre.x - ringArt.frame.width() / 2, centre.y - ringArt.frame.height() / 2, ringArt.frame.width(), ringArt.frame.height() } );
                return rects;
            }
            for ( int32_t offset = 0, slot = 0; offset + fullStep <= column.height; offset += fullStep, ++slot )
                rects.push_back( { column.x + ( fullRingWidth - ringArt.frame.width() ) / 2, column.y + slot * step, ringArt.frame.width(), ringArt.frame.height() } );
            return rects;
        };
        std::pair<int32_t, int32_t> shownRingFill{ -1, -1 };
        // The army list's rings, one per hero in ownHeroes (up to as many rings as there are).
        // The played hero's ring uses the live state; another's its parked state: its movement,
        // and its army's strength from its seven slots, or from the map's army record until it
        // has been played (as the played hero's army is first filled, above).
        const auto activeRing = [&]() -> int {
            if ( idle )
                return -1;
            if ( playingArmy ) {
                for ( size_t i = 0; i < ownArmies.size(); ++i )
                    if ( ownArmies[i] == *kingdom.activeArmy )
                        return static_cast<int>( ownHeroes.size() + i );
                return -1;
            }
            for ( size_t i = 0; i < ownHeroes.size(); ++i )
                if ( ownHeroes[i] == kingdom.activeHero )
                    return static_cast<int>( i );
            return -1;
        };
        const auto parkedStrength = [&]( const size_t heroIndex ) {
            const H4Map::Hero & hero = map.heroes[heroIndex];
            const Kingdom::HeroState & state = kingdom.parked[heroIndex];
            int64_t strength = static_cast<int64_t>( levelOfExperience( std::max( state.experience, experienceForLevel( hero.startLevel ) ) ) + 1 ) * 100;
            if ( state.armyFilled ) {
                for ( const ArmySlotInfo & slot : state.army )
                    if ( !slot.hero && slot.count > 0 )
                        strength += static_cast<int64_t>( slot.count ) * AdvActor::creatureStrength( slot.creature );
            }
            else {
                for ( const H4Map::ArmyStack & stack : map.armies )
                    if ( stack.hasHero && stack.level == hero.level && stack.row == hero.row && stack.col == hero.col ) {
                        for ( const auto & [creature, count] : stack.creatures )
                            strength += static_cast<int64_t>( count ) * AdvActor::creatureStrength( creature );
                        break;
                    }
            }
            return static_cast<int32_t>( std::min<int64_t>( strength, std::numeric_limits<int32_t>::max() ) );
        };
        std::vector<engine4heroes::Sprite> ringPortraits;
        for ( const size_t index : ownHeroes )
            ringPortraits.push_back( heroPlayed && index == kingdom.activeHero ? heroPortrait : scaledSprite( heroPortrait52( heroKeyword( map.heroes[index], map.gameSeed ) ), ringScale ) );
        // An army without a hero is shown by its leader (heroes4.exe FUN_0063FF00, SKILLS.md 6i; the
        // ring's FUN_00541830 asks it too), at the ring's portrait place as a hero's 52 px portrait.
        std::map<int32_t, engine4heroes::Sprite> armyRingIcons;
        const auto armyRingIcon = [&armyRingIcons, ringScale]( const int32_t creature ) -> const engine4heroes::Sprite & {
            auto found = armyRingIcons.find( creature );
            if ( found != armyRingIcons.end() )
                return found->second;
            std::string keyword = AdvActor::creatureKeyword( creature );
            std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            static std::vector<std::string> iconNames;
            static const std::vector<engine4heroes::Sprite> icons = loadLayers( "layers.icons.creatures.52.h4d", &iconNames );
            engine4heroes::Sprite portrait;
            for ( size_t j = 0; j < icons.size() && j < iconNames.size(); ++j ) {
                std::string name = iconNames[j];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == keyword ) {
                    portrait = engine4heroes::Sprite( icons[j] );
                    portrait.setPosition( 0, 0 );
                    portrait = scaledSprite( portrait, ringScale );
                    break;
                }
            }
            return armyRingIcons.emplace( creature, std::move( portrait ) ).first->second;
        };
        // The player's armies without a hero (map.armies indices) follow the heroes in the list.
        std::vector<int32_t> ownArmyStrength;
        for ( size_t i = 0; i < map.armies.size(); ++i ) {
            const H4Map::ArmyStack & stack = map.armies[i];
            if ( stack.hasHero || stack.player != heroPlayer || stack.creatures.empty() )
                continue;
            int64_t strength = 0;
            for ( const auto & [creature, count] : stack.creatures )
                strength += static_cast<int64_t>( count ) * AdvActor::creatureStrength( creature );
            ownArmies.push_back( i );
            ownArmyStrength.push_back( static_cast<int32_t>( std::min<int64_t>( strength, std::numeric_limits<int32_t>::max() ) ) );
            ringPortraits.push_back( armyRingIcon( AdvActor::leaderCreature( stack.creatures, stack.slots ) ) );
        }
        // Everything in the list: ownHeroes, then ownArmies.
        const size_t listCount = ownHeroes.size() + ownArmies.size();
        // More heroes than rings: the list scrolls - the wheel over it, or the arrows of the
        // scrollbar at the "army_scrollbar" marker (the town list's control). Ring i shows
        // ownHeroes[armyListOffset + i]; the screen opens with the played hero in view.
        size_t armyListOffset = kingdom.armyListOffset;
        int32_t armyScrollHeld = 0; // the arrow held down: -1 up, 1 down (drawVerticalScrollbar)
        bool armyThumbDragged = false; // the thumb is being dragged (scrollTrack)
        const auto armyListMaximumOffset = [&]() {
            const size_t rings = ringRects().size();
            return listCount > rings ? listCount - rings : 0;
        };
        // Where the list was, moved only as far as needed to show the played army.
        {
            armyListOffset = std::min( armyListOffset, armyListMaximumOffset() );
            const int active = activeRing();
            const size_t rings = ringRects().size();
            if ( active >= 0 && rings > 0 ) {
                if ( static_cast<size_t>( active ) < armyListOffset )
                    armyListOffset = static_cast<size_t>( active );
                else if ( static_cast<size_t>( active ) >= armyListOffset + rings )
                    armyListOffset = std::min( static_cast<size_t>( active ) - rings + 1, armyListMaximumOffset() );
            }
            kingdom.armyListOffset = armyListOffset;
        }
        const auto armyScrollMarker = adventureFrame.named.find( "army_scrollbar" );
        const engine4heroes::Rect armyScrollBox = armyScrollMarker == adventureFrame.named.end()
                                                      ? engine4heroes::Rect{ 0, 0, 0, 0 }
                                                      : engine4heroes::Rect{ armyScrollMarker->second.x(), armyScrollMarker->second.y(), armyScrollMarker->second.width(),
                                                                             armyScrollMarker->second.height() };
        std::vector<std::string> armyScrollNames;
        const std::vector<engine4heroes::Sprite> armyScrollArt
            = armyListMaximumOffset() > 0 ? loadLayers( "layers.control.vertical_scroll.h4d", &armyScrollNames ) : std::vector<engine4heroes::Sprite>{};
        // What the panel has selected: a town (its index in townSelectionChoices) or, at -1, the
        // hero's army. One selection for both lists, as in the original: selecting either one
        // takes the highlight off the other.
        int selectedTown = -1;
        const auto drawArmyList = [&]( const bool present ) {
            const std::vector<engine4heroes::Rect> rings = ringRects();
            if ( rings.empty() || ringArt.frame.width() == 0 )
                return;
            engine4heroes::Rect area = rings.front();
            area.height = rings.back().y + rings.back().height - area.y;
            // With a scrollbar, its column too.
            if ( !armyScrollArt.empty() && armyScrollBox.width > 0 ) {
                // The 39 px art overhangs the 31 px marker.
                const int32_t left = std::min( area.x, armyScrollBox.x - 8 ), top = std::min( area.y, armyScrollBox.y );
                const int32_t right = std::max( area.x + area.width, armyScrollBox.x + armyScrollBox.width + 8 );
                const int32_t bottom = std::max( area.y + area.height, armyScrollBox.y + armyScrollBox.height );
                area = { left, top, right - left, bottom - top };
            }
            area.height = std::min( area.height, listsBottom - area.y );
            // The panel art under the rings first.
            for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                const int32_t left = std::max( piece.x(), area.x );
                const int32_t top = std::max( piece.y(), area.y );
                const int32_t right = std::min( piece.x() + piece.width(), area.x + area.width );
                const int32_t bottom = std::min( piece.y() + piece.height(), area.y + area.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
            }
            const auto blitAt = [&display]( const engine4heroes::Sprite & image, const engine4heroes::Rect & ring ) {
                if ( !image.empty() )
                    engine4heroes::Blit( image, display, ring.x + image.x(), ring.y + image.y() );
            };
            // A bar shows its bottom `fill` rows.
            const auto blitBar = [&display]( const engine4heroes::Sprite & bar, const engine4heroes::Rect & ring, const int32_t fill ) {
                if ( bar.empty() || fill <= 0 )
                    return;
                const int32_t skip = bar.height() - fill;
                engine4heroes::Blit( bar, 0, skip, display, ring.x + bar.x(), ring.y + bar.y() + skip, bar.width(), fill );
            };
            shownRingFill = { moveFill( ringMovement() ), strengthFill( armyStrength() ) };
            const int active = activeRing();
            for ( size_t i = 0; i < rings.size(); ++i ) {
                const engine4heroes::Rect & ring = rings[i];
                const size_t k = armyListOffset + i;
                if ( k < ownHeroes.size() ) {
                    // A hero's army. The played one is highlighted unless a town is selected.
                    const bool played = static_cast<int>( k ) == active;
                    if ( !ringPortraits[k].empty() )
                        engine4heroes::Blit( ringPortraits[k], display, ring.x + ringArt.portrait.x, ring.y + ringArt.portrait.y );
                    blitBar( ringArt.moveBar, ring, played ? shownRingFill.first : moveFill( kingdom.parked[ownHeroes[k]].movement ) );
                    blitBar( ringArt.strengthBar, ring, played ? shownRingFill.second : strengthFill( parkedStrength( ownHeroes[k] ) ) );
                    blitAt( !played || selectedTown >= 0 || ringArt.highlight.empty() ? ringArt.frame : ringArt.highlight, ring );
                }
                else if ( k < listCount ) {
                    // An army without a hero: its leading creature, its movement (live when it is
                    // the played one, else as it was parked) and its strength.
                    const size_t a = k - ownHeroes.size();
                    const bool played = static_cast<int>( k ) == active;
                    // The played one's leader follows its slots as they change on this screen.
                    if ( played ) {
                        std::vector<std::pair<uint16_t, uint16_t>> live;
                        for ( const ArmySlotInfo & slot : army )
                            if ( !slot.empty() && !slot.hero )
                                live.emplace_back( static_cast<uint16_t>( slot.creature ), static_cast<uint16_t>( slot.count ) );
                        if ( !live.empty() )
                            ringPortraits[k] = armyRingIcon( AdvActor::leaderCreature( live ) ); // live is in slot order
                    }
                    if ( !ringPortraits[k].empty() )
                        engine4heroes::Blit( ringPortraits[k], display, ring.x + ringArt.portrait.x, ring.y + ringArt.portrait.y );
                    const auto parkedArmy = kingdom.parkedArmies.find( ownArmies[a] );
                    const int32_t movement = parkedArmy != kingdom.parkedArmies.end() ? parkedArmy->second.movement : dailyLandMovement;
                    blitBar( ringArt.moveBar, ring, played ? shownRingFill.first : moveFill( movement ) );
                    blitBar( ringArt.strengthBar, ring, played ? shownRingFill.second : strengthFill( ownArmyStrength[a] ) );
                    blitAt( !played || selectedTown >= 0 || ringArt.highlight.empty() ? ringArt.frame : ringArt.highlight, ring );
                }
                else {
                    blitAt( ringArt.empty, ring );
                    blitAt( ringArt.frame, ring );
                }
            }
            // The scrollbar, its thumb at the list's place (as the town list's).
            const size_t maximumOffset = armyListMaximumOffset();
            if ( maximumOffset > 0 && armyScrollBox.width > 0 )
                drawVerticalScrollbar( display, armyScrollBox, armyListOffset, maximumOffset, armyScrollArt, armyScrollNames, armyScrollHeld );
            if ( present )
                display.render( area );
        };

        // The army info area under the list (UI.md "The army info area"). heroes4.exe's adventure
        // frame FUN_004ACBB0 builds it from the layout's own layers:
        //   - a creature info window (FUN_0064C470) that FUN_0064CC00 fills for one army slot: the
        //     name ("Creature_Name"), the class line ("hero_class"), the Health / Damage / Move /
        //     Mana icons (art hidden under the panel backdrop until an army is shown) with their
        //     values in "Creature_Health" / "_Damage" / "_Move" / "_Mana", morale and luck, and
        //     the eight skill holders ("Creature Icon Holders", "creature_skill_1".."8");
        //   - a creature array window (FUN_006439C0, style 3) in the "army" region: the army's
        //     seven slots as creature rings, two staggered rows.
        // The army is the hero's seven slots (`army`, from the map record). Help texts: panelHelpAt.
        // Dragging stacks: the strip's handling in the event loop and dropArmyStack.
        // The seven slots, empty ones included (ArmySlotInfo::empty).
        const auto armySlots = [&]() { return std::vector<ArmySlotInfo>( army.begin(), army.end() ); };
        // The slot the info area shows: the hero's to begin with.
        int32_t selectedArmySlot = 0;
        for ( size_t i = 0; i < army.size(); ++i )
            if ( army[i].hero )
                selectedArmySlot = static_cast<int32_t>( i );
        // Without a hero, its first stack.
        if ( playingArmy )
            for ( size_t i = army.size(); i-- > 0; )
                if ( !army[i].empty() )
                    selectedArmySlot = static_cast<int32_t>( i );
        // The creature rings (layers.icons.creature_rings.h4d): each slot is one of nine ring
        // pieces - top_left, top, top_right, left, middle, right, bottom_left, bottom,
        // bottom_right, with _Highlight (selected) and _Disabled forms - whose art starts at the
        // slot's point; the portrait (52x52 marker at 15,15) and the count's inset follow the
        // piece's own origin. Style 3 (the table at 0x00984B50 + 3 x 0x38, as (row, column)
        // pairs): top_left, bottom_left, top, bottom, top, bottom_right, right. A top piece moves
        // the next point down by its height; a bottom or middle one moves it back up and right by
        // the previous piece's width. 🟡 That the adventure panel reads layers.icons.creature_rings
        // rather than the identical layers.creature_rings is not traced.
        struct CreatureRingArt
        {
            std::map<std::string, engine4heroes::Sprite> pieces; // lower-cased names
            engine4heroes::Rect portrait{ 15, 15, 52, 52 };
        };
        const CreatureRingArt creatureRingArt = []() {
            CreatureRingArt art;
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> images = loadLayers( "layers.icons.creature_rings.h4d", &names );
            for ( size_t i = 0; i < images.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == "portrait" )
                    art.portrait = { images[i].x(), images[i].y(), images[i].width(), images[i].height() };
                art.pieces[name] = std::move( images[i] );
            }
            return art;
        }();
        // A hero's ring has no count: its inset carries the red health bar and the blue mana bar,
        // each in its border (health_bar / mana_bar and their _border pieces), as in heroes4.exe.
        // Both are full - the engine has no wounded heroes and never spends mana. 🟡 How they
        // shorten is not traced.
        const auto drawHeroInset = [&creatureRingArt]( engine4heroes::Image & target, const int32_t originX, const int32_t originY ) {
            for ( const char * name : { "inset", "health_bar_border", "health_bar", "mana_bar_border", "mana_bar" } ) {
                const auto piece = creatureRingArt.pieces.find( name );
                if ( piece != creatureRingArt.pieces.end() )
                    engine4heroes::Blit( piece->second, target, originX + piece->second.x(), originY + piece->second.y() );
            }
        };
        const auto layerByName = []( const std::string & resource ) {
            std::map<std::string, engine4heroes::Sprite> result;
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> images = loadLayers( resource, &names );
            for ( size_t i = 0; i < images.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                result[name] = std::move( images[i] );
            }
            return result;
        };
        // "<n> Morale" / "<n> Luck", n = -10..10 (FUN_007A30A0 / FUN_0075D4F0 clamp and name them).
        const std::map<std::string, engine4heroes::Sprite> moraleIcons = layerByName( "layers.icons.morale.34.h4d" );
        const std::map<std::string, engine4heroes::Sprite> creatureIcons = layerByName( "layers.icons.creatures.52.h4d" );
        // The split dialog's boxes show the 82 px portrait.
        const std::map<std::string, engine4heroes::Sprite> creatureIcons82 = layerByName( "layers.icons.creatures.82.h4d" );
        // The skill holders' art (FUN_00851F20 / FUN_00851C90; the holders are 53 px, so the 52 px
        // sets): layers.icons.skills.<primary>.52.h4d holds a primary skill's tree - one icon per
        // skill, named by its keyword - and the mastery marks "Advanced" (top right quarter),
        // "Expert" (right half), "Master" and "Grandmaster" (whole) that go over the icon; Basic
        // has none. layers.icons.skills.creature.52.h4d has one icon per creature ability.
        const std::array<std::map<std::string, engine4heroes::Sprite>, 9> skillIcons = [&layerByName]() {
            static constexpr std::array<const char *, 9> trees{ "tactics", "combat", "scouting", "nobility", "life", "order", "death", "chaos", "nature" };
            std::array<std::map<std::string, engine4heroes::Sprite>, 9> icons;
            for ( size_t i = 0; i < trees.size(); ++i )
                icons[i] = layerByName( std::string( "layers.icons.skills." ) + trees[i] + ".52.h4d" );
            return icons;
        }();
        const std::map<std::string, engine4heroes::Sprite> abilityIcons = layerByName( "layers.icons.skills.creature.52.h4d" );
        const auto creatureIcon = [&]( const int32_t creature ) -> const engine4heroes::Sprite * {
            std::string keyword = AdvActor::creatureKeyword( creature );
            std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            auto found = creatureIcons.find( keyword );
            if ( found == creatureIcons.end() ) {
                std::string name = creatureName( creature, false );
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                found = creatureIcons.find( name );
            }
            return found == creatureIcons.end() ? nullptr : &found->second;
        };
        // Each slot's piece and point, relative to the "army" region.
        struct CreatureRingPlace
        {
            const engine4heroes::Sprite * piece{ nullptr };
            const engine4heroes::Sprite * highlight{ nullptr };
            int32_t x{ 0 };
            int32_t y{ 0 };
        };
        const std::vector<CreatureRingPlace> creatureRingPlaces = [&creatureRingArt]() {
            std::vector<CreatureRingPlace> places;
            static constexpr std::array<std::pair<int32_t, int32_t>, 7> style3{ { { 0, 0 }, { 2, 0 }, { 0, 1 }, { 2, 1 }, { 0, 1 }, { 2, 2 }, { 1, 2 } } };
            static constexpr std::array<const char *, 9> names{ "top_left", "top", "top_right", "left", "middle", "right", "bottom_left", "bottom", "bottom_right" };
            const auto find = [&creatureRingArt]( const std::string & name ) -> const engine4heroes::Sprite * {
                const auto found = creatureRingArt.pieces.find( name );
                return found == creatureRingArt.pieces.end() ? nullptr : &found->second;
            };
            const engine4heroes::Sprite * topLeft = find( "top_left" );
            int32_t x = 0, y = 0;
            const engine4heroes::Sprite * previous = nullptr;
            for ( const auto & [row, column] : style3 ) {
                const std::string name = names[static_cast<size_t>( row * 3 + column )];
                const engine4heroes::Sprite * piece = find( name );
                if ( piece == nullptr || topLeft == nullptr )
                    return std::vector<CreatureRingPlace>{};
                places.push_back( { piece, find( name + "_highlight" ), x, y } );
                if ( row == 0 ) {
                    y += piece->height();
                }
                else {
                    // FUN_006439C0: x += the previous slot's width, y -= top_left's height.
                    x += previous != nullptr ? previous->width() : 0;
                    y -= topLeft->height();
                }
                previous = piece;
            }
            return places;
        }();
        // The info area's layers, DELIBERATELY moved up 4 px from the layout (user decision,
        // 2026-09-25) so the army strip's bottom counts clear the date scroll. The parchment scroll
        // behind the name and stats is the panel backdrop's own art and stays where it is.
        // At 800x600 none (user decision, 2026-10-03): the backdrop's third army-ring and town slots reach 412,
        // drawn for the strip at its layout place (414); the strip still ends at 540, above the date scroll (553).
        const int32_t armyInfoLift = display.width() == 800 ? 0 : 4;
        const std::map<std::string, engine4heroes::Sprite> infoPieces = [&]() {
            std::map<std::string, engine4heroes::Sprite> pieces;
            for ( const char * name : { "creature_name", "hero_class", "health_icon", "damage_icon", "move_icon", "mana_icon", "creature_health", "creature_damage",
                                        "creature_move", "creature_mana", "luck", "morale", "creature icon holders", "army", "creature_skill_1", "creature_skill_2",
                                        "creature_skill_3", "creature_skill_4", "creature_skill_5", "creature_skill_6", "creature_skill_7", "creature_skill_8" } ) {
                const auto found = adventureFrame.named.find( name );
                if ( found == adventureFrame.named.end() )
                    continue;
                engine4heroes::Sprite piece = found->second;
                piece.setPosition( piece.x(), piece.y() - armyInfoLift );
                pieces.emplace( name, std::move( piece ) );
            }
            return pieces;
        }();
        const auto namedPiece = [&]( const char * name ) -> const engine4heroes::Sprite * {
            const auto found = infoPieces.find( name );
            return found == infoPieces.end() ? nullptr : &found->second;
        };
        const auto pieceRect = []( const engine4heroes::Sprite & piece ) { return engine4heroes::Rect{ piece.x(), piece.y(), piece.width(), piece.height() }; };
        // Where the army strip's rings start. heroes4.exe puts them at the "army" marker's corner;
        // DELIBERATE DIFFERENCE (user's choice, 2026-09-25): the engine centres the rings under
        // the skill holders ("Creature Icon Holders") and lifts them a little, away from the date
        // scroll - at the marker's corner they sat right of centre and their bottom row ran into
        // the scroll.
        const int32_t armyStripLift = display.width() == 800 ? 0 : 4; // 10 was "way too up" (user, 2026-09-25); none at 800x600 (see armyInfoLift)
        const std::pair<int32_t, int32_t> armyStripOrigin = [&]() -> std::pair<int32_t, int32_t> {
            const engine4heroes::Sprite * army = namedPiece( "army" );
            if ( army == nullptr )
                return { 0, 0 };
            int32_t left = std::numeric_limits<int32_t>::max(), right = std::numeric_limits<int32_t>::min();
            for ( const CreatureRingPlace & place : creatureRingPlaces ) {
                left = std::min( left, place.x );
                right = std::max( right, place.x + place.piece->width() );
            }
            const engine4heroes::Sprite * holders = namedPiece( "creature icon holders" );
            if ( holders == nullptr || left > right )
                return { army->x(), army->y() - armyStripLift };
            return { holders->x() + ( holders->width() - ( right - left ) ) / 2 - left, army->y() - armyStripLift };
        }();
        // The screen area the info covers: its layers and the rings (which reach past "army").
        const engine4heroes::Rect armyInfoArea = [&]() {
            int32_t left = std::numeric_limits<int32_t>::max(), top = left, right = std::numeric_limits<int32_t>::min(), bottom = right;
            const auto add = [&]( const engine4heroes::Rect & r ) {
                left = std::min( left, r.x );
                top = std::min( top, r.y );
                right = std::max( right, r.x + r.width );
                bottom = std::max( bottom, r.y + r.height );
            };
            for ( const char * name : { "creature_name", "hero_class", "health_icon", "damage_icon", "move_icon", "mana_icon", "creature_health", "creature_damage",
                                        "creature_move", "creature_mana", "luck", "morale", "creature icon holders", "army", "creature_skill_1", "creature_skill_2",
                                        "creature_skill_3", "creature_skill_4", "creature_skill_5", "creature_skill_6", "creature_skill_7", "creature_skill_8" } )
                if ( const engine4heroes::Sprite * piece = namedPiece( name ) )
                    add( pieceRect( *piece ) );
            if ( const engine4heroes::Sprite * army = namedPiece( "army" ) )
                for ( const CreatureRingPlace & place : creatureRingPlaces )
                    add( { armyStripOrigin.first + place.x, armyStripOrigin.second + place.y, place.piece->width(), place.piece->height() } );
            return left <= right ? engine4heroes::Rect{ left, top, right - left, bottom - top } : engine4heroes::Rect{ 0, 0, 0, 0 };
        }();
        // The screen rectangles of the seven army slots' portraits, for clicks.
        const auto armySlotRects = [&]() {
            std::vector<engine4heroes::Rect> rects;
            const engine4heroes::Sprite * army = namedPiece( "army" );
            if ( army == nullptr )
                return rects;
            for ( const CreatureRingPlace & place : creatureRingPlaces )
                rects.push_back( { armyStripOrigin.first + place.x - place.piece->x() + creatureRingArt.portrait.x, armyStripOrigin.second + place.y - place.piece->y() + creatureRingArt.portrait.y,
                                   creatureRingArt.portrait.width, creatureRingArt.portrait.height } );
            return rects;
        };
        // What the eight holders of the army info show for a slot (FUN_0064CC00): (skill id x 5 +
        // mastery, skill keyword) for a hero's skills in panel order, or (-1, ability keyword) for a
        // creature's abilities.
        const auto armyHolderIcons = [&]( const ArmySlotInfo & slot ) {
            std::vector<std::pair<int32_t, std::string>> icons;
            if ( slot.hero ) {
                const Kingdom::HeroState * slotState = heroStateOf( slotHero( slot ) >= 0 ? slotHero( slot ) : static_cast<int32_t>( kingdom.activeHero ) );
                const std::vector<std::pair<int32_t, int32_t>> slotSkills = slotState != nullptr && slotState->skillsSet
                                                                                ? slotState->skills
                                                                                : startingSkills( slotHero( slot ) >= 0 ? map.heroes[static_cast<size_t>( slotHero( slot ) )] : startingHero );
                for ( const auto & [skill, mastery] : panelSkillOrder( slotSkills ) )
                    icons.emplace_back( skill * 5 + mastery, skillKeywords[static_cast<size_t>( skill )] );
            }
            else {
                for ( const char * ability : creatureAbilities( slot.creature ) )
                    if ( icons.size() < 8 )
                        icons.emplace_back( -1, ability );
            }
            return icons;
        };
        // The hero's class name: strings.text row "<class keyword>" (FUN_0072B460 -> FUN_00737750).
        static constexpr std::array<const char *, 11> heroClassNames{ "Knight", "Priest", "Lord", "Mage", "Death Knight", "Necromancer",
                                                                      "Thief", "Sorcerer", "Archer", "Druid", "Barbarian" };
        // The slot whose stack is being dragged away whole: drawn empty meanwhile.
        int32_t liftedArmySlot = -1;
        std::tuple<int32_t, int32_t, int32_t> shownArmyInfo{ -1, -1, -1 };
        const auto drawArmyInfo = [&]( const bool present ) {
            const engine4heroes::Rect & area = armyInfoArea;
            if ( area.width <= 0 )
                return;
            for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                const int32_t left = std::max( piece.x(), area.x );
                const int32_t top = std::max( piece.y(), area.y );
                const int32_t right = std::min( piece.x() + piece.width(), area.x + area.width );
                const int32_t bottom = std::min( piece.y() + piece.height(), area.y + area.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
            }
            const std::vector<ArmySlotInfo> slots = armySlots();
            // No army played (the screen runs without one, Kingdom::noArmy): the frame as heroes4.exe
            // shows it then - the four stat icons without values, the empty holders and the seven
            // empty rings, none of them selected - and no name, stats, morale or luck.
            const bool emptyArmy = std::all_of( slots.begin(), slots.end(), []( const ArmySlotInfo & s ) { return s.empty(); } );
            // An empty slot shows nothing: fall back to the hero's, or the first stack.
            if ( selectedArmySlot < 0 || selectedArmySlot >= static_cast<int32_t>( slots.size() ) || slots[static_cast<size_t>( selectedArmySlot )].empty() ) {
                const auto hero = std::find_if( slots.begin(), slots.end(), []( const ArmySlotInfo & s ) { return s.hero; } );
                const auto stack = std::find_if( slots.begin(), slots.end(), []( const ArmySlotInfo & s ) { return !s.empty(); } );
                selectedArmySlot = static_cast<int32_t>( hero != slots.end() ? hero - slots.begin() : stack != slots.end() ? stack - slots.begin() : 0 );
            }
            const ArmySlotInfo & slot = slots[static_cast<size_t>( selectedArmySlot )];
            const Kingdom::HeroState * hero = heroPlayer < kingdom.heroes.size() ? &kingdom.heroes[heroPlayer] : nullptr;
            const int32_t movement = hero != nullptr ? hero->movement : 0;
            shownArmyInfo = { selectedArmySlot, movement, hero != nullptr ? hero->experience : 0 };
            // A hero slot shows that hero: the played one, or one riding along in the army.
            const int32_t shownIndex = slotHero( slot );
            const H4Map::Hero & shownHero = shownIndex >= 0 ? map.heroes[static_cast<size_t>( shownIndex )] : startingHero;
            const Kingdom::HeroState * heroShown = slot.hero ? heroStateOf( shownIndex ) : hero;

            // The hidden art, shown now there is an army.
            for ( const char * name : { "creature icon holders", "health_icon", "damage_icon", "move_icon", "mana_icon" } )
                if ( const engine4heroes::Sprite * piece = namedPiece( name ) )
                    engine4heroes::Blit( *piece, display, piece->x(), piece->y() );

            // `raise` lifts the line within its box (the stat values sat low in theirs - user, 2026-09-25).
            const auto write = [&]( const char * marker, const std::string & text, const engine4heroes::FontSize size, const int32_t raise = 0 ) {
                const engine4heroes::Sprite * piece = namedPiece( marker );
                if ( piece == nullptr || text.empty() )
                    return;
                // One line, centred; a name too long for the normal font drops to the small one.
                engine4heroes::Text line{ text, { size, engine4heroes::FontColor::GRAY } };
                if ( line.width() > piece->width() && size != engine4heroes::FontSize::SMALL )
                    line = engine4heroes::Text{ text, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                line.draw( piece->x() + ( piece->width() - line.width() ) / 2, piece->y() + ( piece->height() - line.height() ) / 2 + 1 - raise, display );
            };
            // FUN_0064CC00. A hero: its name, "Level %level %class_name" (strings.text
            // hero_level.dialog), and its stats from its level L (t_hero +0x6A0):
            //   hit points  (100 + artifact %) x ((100 L - 100) / 10 + 100) / 100  (FUN_0072A1F0);
            //   damage      16 + (16 L - 16) / 10  to  24 + (24 L - 24) / 10  (FUN_0072A090 / FUN_0072A130);
            //   mana        "%i / %i": current (+0x798) of 10 + (5 m + 5) x 2 for each of the five
            //               spell point skills it has at mastery m (the ids at 0x00989000:
            //               Healing, Enchantment, Occultism, Conjuration, Herbalism) + artifacts +
            //               the hero's spell point bonus (+0x2C) (FUN_00729FF0).
            //   skills      in the eight holders, in FUN_0064D7E0's order (panelSkillOrder).
            // A creature: "<count> <name>", its table.creatures row, and its abilities in the
            // holders (record +0xC0). It has no class line: FUN_0064CC00 hides that window unless
            // the slot is a hero, and gives it the record's +0xA4 text - the Long Help Text
            // (FUN_006555C0 keeps column 26, Short Help, at +0x94 and column 27 at +0xA4) - as help.
            // Move is "%i / %i", the army's movement left and its day's movement, in hundreds.
            // The Damage box adds FUN_00725860 to both ends: for a hero, its artifacts' damage
            // bonus (a t_artifact visitor over the equipped slots); a creature gets 0. ❓ Not yet:
            // artifacts are carried but not equipped, so it is 0 here too.
            std::string name, classLine, health, damage, mana;
            const std::vector<std::pair<int32_t, std::string>> holderIcons = emptyArmy ? std::vector<std::pair<int32_t, std::string>>{} : armyHolderIcons( slot );
            if ( emptyArmy ) {
                // Nothing to name or count.
            }
            else if ( slot.hero ) {
                const int32_t level = heroShown != nullptr ? levelOfExperience( heroShown->experience ) : 1;
                name = heroDisplayName( shownHero, map.gameSeed );
                classLine = "Level " + std::to_string( level )
                            + ( shownHero.mainClass < heroClassNames.size() ? std::string( " " ) + heroClassNames[shownHero.mainClass] : std::string() );
                health = std::to_string( ( 100 * ( ( 100 * level - 100 ) / 10 + 100 ) ) / 100 );
                damage = std::to_string( 16 + ( 16 * level - 16 ) / 10 ) + "-" + std::to_string( 24 + ( 24 * level - 24 ) / 10 );
                Kingdom::HeroState shownState = heroShown != nullptr ? *heroShown : Kingdom::HeroState{};
                if ( !shownState.skillsSet )
                    shownState.skills = startingSkills( shownHero );
                mana = std::to_string( shownState.currentSpellPoints() ) + " / " + std::to_string( shownState.maxSpellPoints() );
            }
            else {
                name = std::to_string( slot.count ) + " " + creatureName( slot.creature, slot.count != 1 );
                if ( const std::vector<std::string> * row = creatureRow( slot.creature ) ) {
                    health = ( *row )[7];
                    damage = ( *row )[8] + "-" + ( *row )[9];
                    mana = ( *row )[15] + " / " + ( *row )[15];
                }
            }
            // The holders: the icon, then a skill's mastery mark over it.
            for ( size_t i = 0; i < holderIcons.size(); ++i ) {
                const std::string marker = "creature_skill_" + std::to_string( i + 1 );
                const engine4heroes::Sprite * holder = namedPiece( marker.c_str() );
                if ( holder == nullptr )
                    continue;
                const auto & [id, keyword] = holderIcons[i];
                const std::map<std::string, engine4heroes::Sprite> & icons = id < 0 ? abilityIcons : skillIcons[static_cast<size_t>( primarySkillOf( id / 5 ) )];
                const auto icon = icons.find( keyword );
                if ( icon == icons.end() )
                    continue;
                // The 52 px art in the 53 px holder, at its corner.
                engine4heroes::Blit( icon->second, display, holder->x() + icon->second.x(), holder->y() + icon->second.y() );
                if ( id >= 0 && id % 5 > 0 ) {
                    const auto mark = icons.find( masteryKeywords[static_cast<size_t>( id % 5 )] );
                    if ( mark != icons.end() )
                        engine4heroes::Blit( mark->second, display, holder->x() + mark->second.x(), holder->y() + mark->second.y() );
                }
            }
            write( "creature_name", name, engine4heroes::FontSize::NORMAL );
            write( "hero_class", classLine, engine4heroes::FontSize::SMALL );
            write( "creature_health", health, engine4heroes::FontSize::SMALL, 2 );
            write( "creature_damage", damage, engine4heroes::FontSize::SMALL, 2 );
            if ( !emptyArmy )
                write( "creature_move", std::to_string( movement / 100 ) + " / " + std::to_string( dailyLandMovement / 100 ), engine4heroes::FontSize::SMALL, 2 );
            write( "creature_mana", mana, engine4heroes::FontSize::SMALL, 2 );
            // Morale and luck: the slot's bonuses from map objects (ArmySlot::bonuses). ❓ Not yet:
            // the rest of what sets them (the army's alignments, skills, artifacts).
            const auto moraleIcon = []( const int32_t value, const char * kind ) { return std::to_string( std::clamp( value, -10, 10 ) ) + kind; };
            for ( const auto & [marker, icon] : { std::pair<const char *, std::string>{ "morale", moraleIcon( emptyArmy ? 0 : slot.bonusTotal( 1 ), " morale" ) },
                                                  { "luck", moraleIcon( emptyArmy ? 0 : slot.bonusTotal( 0 ), " luck" ) } } ) {
                const engine4heroes::Sprite * piece = namedPiece( marker );
                const auto found = moraleIcons.find( icon );
                if ( !emptyArmy && piece != nullptr && found != moraleIcons.end() )
                    engine4heroes::Blit( found->second, display, piece->x() + ( piece->width() - found->second.width() ) / 2,
                                         piece->y() + ( piece->height() - found->second.height() ) / 2 );
            }

            // The army's slots.
            if ( const engine4heroes::Sprite * army = namedPiece( "army" ) ) {
                for ( size_t i = 0; i < creatureRingPlaces.size(); ++i ) {
                    const CreatureRingPlace & place = creatureRingPlaces[i];
                    const int32_t x = armyStripOrigin.first + place.x, y = armyStripOrigin.second + place.y;
                    // The piece's origin: its own point less its offset in the layer.
                    const int32_t originX = x - place.piece->x(), originY = y - place.piece->y();
                    if ( i < slots.size() && !slots[i].empty() && static_cast<int32_t>( i ) != liftedArmySlot ) {
                        const engine4heroes::Sprite * portrait = slots[i].hero ? slotHeroPortrait( slots[i] ) : creatureIcon( slots[i].creature );
                        if ( portrait != nullptr && !portrait->empty() )
                            engine4heroes::Blit( *portrait, display, originX + creatureRingArt.portrait.x, originY + creatureRingArt.portrait.y );
                    }
                    const engine4heroes::Sprite & ring
                        = !emptyArmy && static_cast<int32_t>( i ) == selectedArmySlot && place.highlight != nullptr ? *place.highlight : *place.piece;
                    engine4heroes::Blit( ring, display, originX + ring.x(), originY + ring.y() );
                }
            }
            // The rings reach under the End Turn hourglass and the date scroll, and the backdrop put
            // back above covered them: draw them again on top.
            const auto overlaps = [&area]( const engine4heroes::Rect & r ) {
                return r.width > 0 && r.x < area.x + area.width && area.x < r.x + r.width && r.y < area.y + area.height && area.y < r.y + r.height;
            };
            if ( overlaps( { adventureFrame.dayScroll.x, adventureFrame.dayScroll.y, 200, 48 } ) )
                drawDate( false );
            if ( overlaps( { adventureFrame.endTurn.x - 8, adventureFrame.endTurn.y - 8, adventureFrame.endTurn.width + 16, adventureFrame.endTurn.height + 16 } ) )
                drawEndTurnButton( false );
            // The counts last, on top of everything: a top-row count's banner hangs over the ring
            // below it, which is drawn after it, and the bottom row's reach the date scroll - both
            // hid the numbers (user report, 2026-09-25).
            if ( namedPiece( "army" ) != nullptr ) {
                const auto inset = creatureRingArt.pieces.find( "inset" );
                const auto insetText = creatureRingArt.pieces.find( "inset_text" );
                for ( size_t i = 0; i < creatureRingPlaces.size() && i < slots.size(); ++i ) {
                    if ( slots[i].empty() || static_cast<int32_t>( i ) == liftedArmySlot || inset == creatureRingArt.pieces.end() || insetText == creatureRingArt.pieces.end() )
                        continue;
                    const CreatureRingPlace & place = creatureRingPlaces[i];
                    const int32_t originX = armyStripOrigin.first + place.x - place.piece->x(), originY = armyStripOrigin.second + place.y - place.piece->y();
                    if ( slots[i].hero ) {
                        drawHeroInset( display, originX, originY );
                        continue;
                    }
                    engine4heroes::Blit( inset->second, display, originX + inset->second.x(), originY + inset->second.y() );
                    // 🟡 The original's text colour is not traced ((200,200,200) is its second colour).
                    const engine4heroes::Text count{ std::to_string( slots[i].count ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                    count.draw( originX + insetText->second.x() + ( insetText->second.width() - count.width() ) / 2,
                                originY + insetText->second.y() + ( insetText->second.height() - count.height() ) / 2 - 1, display ); // 2 px up: it sat low (user)
                }
            }
            if ( present )
                display.render( area );
        };
        // A click while the hero is walking: it stops at the end of the step it is on, and the
        // rest of the path stays on screen as the shown path, so clicking its destination again
        // carries on (as the original does).
        bool stopRequested = false;

        // Camera: the map-pixel position at the centre of the view, independent of the hero. Map
        // pixel space is TerrainRenderer's (tile top vertex at tileTopX/Y of the zero-based tile).
        const TerrainRenderer::Camera origin = TerrainRenderer::defaultCamera( map.dimension );
        const int32_t n = map.dimension;
        const auto tileTopPixel = [&]( const int32_t row, const int32_t col ) {
            return engine4heroes::Point{ TerrainRenderer::tileTopX( origin, n, row - 1, col - 1 ), TerrainRenderer::tileTopY( origin, n, row - 1, col - 1 ) };
        };
        // The map's outline on screen is a rectangle whose edges are the zig-zag of the outermost
        // diamonds. Cutting those diamonds in half (through the notches between their points) gives
        // straight edges: half a tile in from the outermost tips - 32 px on the sides, 16 px at the
        // top and bottom. Everything outside is drawn black, and the view centre stays inside.
        //
        // The top and bottom cuts are NOT flat: the cut line runs through the boundary tiles' left
        // and right corner vertices, and elevation raises those vertices, so the line follows the
        // terrain (as the original game's map edge does). Both are precomputed per map-x column by
        // interpolating between the two corner heights of each boundary tile.
        int32_t tipLeft = std::numeric_limits<int32_t>::max(), tipRight = std::numeric_limits<int32_t>::min();
        int32_t tipTop = std::numeric_limits<int32_t>::max(), tipBottom = std::numeric_limits<int32_t>::min();
        {
            const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( viewLevel )];
            for ( int32_t row = 0; row < grid.size(); ++row ) {
                for ( int32_t col = 0; col < grid.size(); ++col ) {
                    if ( !grid.at( row, col ).exists )
                        continue;
                    const engine4heroes::Point top = tileTopPixel( row, col );
                    tipLeft = std::min( tipLeft, top.x - tileHalfWidth );
                    tipRight = std::max( tipRight, top.x + tileHalfWidth );
                    tipTop = std::min( tipTop, top.y );
                    tipBottom = std::max( tipBottom, top.y + tileHeight );
                }
            }
        }
        const int32_t mapLeft = tipLeft + tileHalfWidth;
        const int32_t mapRight = tipRight - tileHalfWidth;
        const int32_t mapTop = tipTop + tileHalfHeight;
        const int32_t mapBottom = tipBottom - tileHalfHeight;

        // Per map-x cut lines, filled from the boundary tiles of the top and bottom rows.
        std::vector<int32_t> topCut( static_cast<size_t>( std::max( 0, tipRight - tipLeft ) ), mapTop );
        std::vector<int32_t> bottomCut( topCut.size(), mapBottom );
        {
            const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( viewLevel )];
            const H4Map::VertexGrid * vertices = viewLevel < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( viewLevel )] : nullptr;
            for ( int32_t row = 0; row < grid.size(); ++row ) {
                for ( int32_t col = 0; col < grid.size(); ++col ) {
                    if ( !grid.at( row, col ).exists )
                        continue;
                    const engine4heroes::Point top = tileTopPixel( row, col );
                    const bool isTopRow = top.y == tipTop;
                    const bool isBottomRow = top.y + tileHeight == tipBottom;
                    if ( !isTopRow && !isBottomRow )
                        continue;
                    // Zero-based tile (x, y): left corner vertex (x+1, y), right corner (x, y+1).
                    const int32_t x = row - 1, y = col - 1;
                    const int32_t heightLeft = vertices != nullptr ? vertices->height( x + 1, y ) : 0;
                    const int32_t heightRight = vertices != nullptr ? vertices->height( x, y + 1 ) : 0;
                    for ( int32_t px = 0; px < tileWidth; ++px ) {
                        const int32_t index = top.x - tileHalfWidth + px - tipLeft;
                        if ( index < 0 || index >= static_cast<int32_t>( topCut.size() ) )
                            continue;
                        const int32_t height = heightLeft + ( heightRight - heightLeft ) * px / tileWidth;
                        if ( isTopRow )
                            topCut[static_cast<size_t>( index )] = mapTop - height;
                        if ( isBottomRow )
                            bottomCut[static_cast<size_t>( index )] = mapBottom - height;
                    }
                }
            }
        }

        // Blacks out, within `clip` of a view surface, everything outside the map edges. Terrain is
        // cut on all four edges; objects only on the left, right and bottom ones, so whatever stands
        // on the top row (walls, trees, buildings) still rises above the top edge.
        const auto cutMapEdges = [&]( TerrainRaster::Surface & surface, const TerrainRenderer::Camera & view, const TerrainRaster::ClipRect & clip ) {
            const int32_t left = mapLeft - view.viewLeft;
            const int32_t right = mapRight - view.viewLeft;
            for ( int32_t x = clip.left; x < clip.right; ++x ) {
                if ( x < left || x >= right ) {
                    for ( int32_t y = clip.top; y < clip.bottom; ++y )
                        surface.pixels[static_cast<size_t>( y ) * static_cast<size_t>( surface.width ) + static_cast<size_t>( x )] = 0;
                    continue;
                }
                const size_t column = static_cast<size_t>( x + view.viewLeft - tipLeft );
                const int32_t top = column < topCut.size() ? topCut[column] - view.viewTop : std::numeric_limits<int32_t>::min();
                const int32_t bottom = column < bottomCut.size() ? bottomCut[column] - view.viewTop : std::numeric_limits<int32_t>::max();
                for ( int32_t y = clip.top; y < std::min( top, clip.bottom ); ++y )
                    surface.pixels[static_cast<size_t>( y ) * static_cast<size_t>( surface.width ) + static_cast<size_t>( x )] = 0;
                for ( int32_t y = std::max( bottom, clip.top ); y < clip.bottom; ++y )
                    surface.pixels[static_cast<size_t>( y ) * static_cast<size_t>( surface.width ) + static_cast<size_t>( x )] = 0;
            }
        };
        // The ornate map border and the camera limits that go with it (UI.md, section 3
        // "Map border frame"). The border wraps the map rectangle - the straight-cut map edge - and
        // its OUTER edge is the camera limit: the view rectangle stays inside the map rectangle
        // grown by the band thickness, so panning stops with the frame flush against the edge of
        // the map view and no black shows on any side. An axis smaller than the viewport is
        // centred.
        // The bottom uses the lowest point of the height-following bottom edge, so no black strip
        // shows below it, and the left and right bands sit on the cut edge.
        // At the TOP the original leaves a gap: heroes4.exe puts the map rectangle's top 255 px of
        // sky ABOVE the terrain (FUN_0077F900: top = -255 - viewY; FUN_0077D840 starts the view
        // exactly there), so the frame is that far above the map's top edge. The user asked for
        // that gap at the top and for no black on the other three sides.
        constexpr int32_t skyAboveMap = 255; // heroes4.exe, FUN_0077F900
        int32_t bottomLimit = mapBottom;
        for ( const int32_t cut : bottomCut )
            bottomLimit = std::max( bottomLimit, cut );
        const MapBorder mapBorder = loadMapBorder();
        const int32_t borderThickness = mapBorder.valid() ? mapBorder.top().height() : 0;

        // The level's objects, resolved once (independent of the camera).
        // `baseScene` never changes; `objectScene` is what gets drawn - the base plus the current
        // path arrows, merged into its painter's order (see buildArrowScene).
        ObjectRenderer::Scene baseScene = ObjectRenderer::prepare( map, viewLevel );
        // Skip the hero's own army record, which is on its START tile: the hero is drawn separately
        // wherever it has walked to. Skipping its current tile instead left the start-tile army
        // drawn as a second, frozen hero after re-entering this screen (settings dialog, level
        // change) - and, had it walked onto another army, would have hidden that one.
        ObjectRenderer::addArmies( baseScene, map, viewLevel, viewLevel == heroLevel && !idle ? startingHero.row : -1, viewLevel == heroLevel && !idle ? startingHero.col : -1 );
        ObjectRenderer::Scene objectScene = baseScene;

        // The map rectangle: the straight-cut map edge on three sides, 255 px of sky above the
        // terrain at the top (heroes4.exe, FUN_0077F900). The frame sits just outside it and is
        // the camera limit: the view rectangle stays inside the rectangle grown by the band
        // thickness, so panning stops with the frame flush against the edge of the map view.
        const int32_t borderTop = mapTop - skyAboveMap;

        const int32_t viewHalfWidth = viewport.width / 2;
        const int32_t viewHalfHeight = viewport.height / 2;
        const int32_t cameraLeft = mapLeft - borderThickness;
        const int32_t cameraRight = mapRight + borderThickness;
        const int32_t cameraTop = borderTop - borderThickness;
        const int32_t cameraBottom = bottomLimit + borderThickness;
        const int32_t cameraMinX = cameraLeft + viewHalfWidth;
        const int32_t cameraMaxX = cameraRight - viewHalfWidth;
        const int32_t cameraMinY = cameraTop + viewHalfHeight;
        const int32_t cameraMaxY = cameraBottom - viewHalfHeight;

        engine4heroes::Point viewCenter = savedViewCenter.value_or( tileTopPixel( heroRow, heroCol ) );
        // A camera glide (glideCamera): the view eases from where it was to a target over
        // cameraGlideSeconds - used when a town is picked from the town list. Taking the camera
        // (pan, drag, mini-map) or a walking hero's follow camera ends it.
        struct CameraGlide
        {
            bool active{ false };
            double fromX{ 0 }, fromY{ 0 };
            engine4heroes::Point to{ 0, 0 };
            std::chrono::steady_clock::time_point start;
        };
        CameraGlide cameraGlide;
        constexpr double cameraGlideSeconds = 0.4;
        const auto clampView = [&]() {
            viewCenter.x = cameraMinX <= cameraMaxX ? std::clamp( viewCenter.x, cameraMinX, cameraMaxX ) : ( cameraLeft + cameraRight ) / 2;
            viewCenter.y = cameraMinY <= cameraMaxY ? std::clamp( viewCenter.y, cameraMinY, cameraMaxY ) : ( cameraTop + cameraBottom ) / 2;
        };
        // A hero just picked in the army list: from the view as it was to the hero.
        if ( std::exchange( kingdom.glideToHero, false ) ) {
            clampView();
            const engine4heroes::Point before = viewCenter;
            viewCenter = tileTopPixel( heroRow, heroCol );
            clampView();
            if ( viewCenter != before )
                cameraGlide = { true, static_cast<double>( before.x ), static_cast<double>( before.y ), viewCenter, std::chrono::steady_clock::now() };
            viewCenter = before;
        }

        // Draws the border over the composed view, topmost - after the terrain and the objects, so
        // nothing on the map can paint over it. `clip` is in surface coordinates, so a partial
        // redraw can repaint just its own rectangle of the border. The bands sit OUTSIDE the map
        // rectangle, tiled and phase-anchored on its corners, with the corner image in each outside
        // corner, exactly as heroes4.exe places them (UI.md, "Map border frame").
        const auto drawMapBorder = [&]( TerrainRaster::Surface & surface, const TerrainRenderer::Camera & view, const TerrainRaster::ClipRect & clip ) {
            if ( !mapBorder.valid() )
                return;
            const int32_t thickness = borderThickness;

            // One band: `sprite` tiled over the map-pixel rectangle, clipped to it and to `clip`.
            const auto band = [&]( const engine4heroes::Sprite & sprite, const int32_t bandLeft, const int32_t bandTop, const int32_t bandRight,
                                   const int32_t bandBottom ) {
                const TerrainRaster::ClipRect bandClip{ std::max( bandLeft - view.viewLeft, clip.left ), std::max( bandTop - view.viewTop, clip.top ),
                                                        std::min( bandRight - view.viewLeft, clip.right ), std::min( bandBottom - view.viewTop, clip.bottom ) };
                if ( bandClip.left >= bandClip.right || bandClip.top >= bandClip.bottom )
                    return;
                // Only the tiles overlapping the clip, phase kept on the band's own corner.
                const int32_t stepX = sprite.width(), stepY = sprite.height();
                const int32_t fromX = bandLeft + ( bandClip.left + view.viewLeft - bandLeft ) / stepX * stepX;
                const int32_t fromY = bandTop + ( bandClip.top + view.viewTop - bandTop ) / stepY * stepY;
                for ( int32_t y = fromY; y < bandBottom && y - view.viewTop < bandClip.bottom; y += stepY )
                    for ( int32_t x = fromX; x < bandRight && x - view.viewLeft < bandClip.right; x += stepX )
                        blitToSurface( surface, view, sprite, x, y, bandClip );
            };
            band( mapBorder.top(), mapLeft, borderTop - thickness, mapRight, borderTop );
            band( mapBorder.bottom(), mapLeft, bottomLimit, mapRight, bottomLimit + thickness );
            band( mapBorder.left(), mapLeft - thickness, borderTop, mapLeft, bottomLimit );
            band( mapBorder.right(), mapRight, borderTop, mapRight + thickness, bottomLimit );

            const engine4heroes::Sprite & corner = mapBorder.corner();
            for ( const int32_t x : { mapLeft - thickness, mapRight } )
                for ( const int32_t y : { borderTop - thickness, bottomLimit } )
                    blitToSurface( surface, view, corner, x, y, clip );
        };

        // ---- The mini-map -------------------------------------------------------------------
        // The whole level, scaled into the panel's mini-map box. The map's outline on screen is a
        // rectangle (screen x is (col - row), screen y is (row + col), and both span the same
        // range), which is why the original's mini-map is a filled square and not a diamond: it is
        // simply the map's screen layout shrunk. So every mini-map pixel maps back through the
        // ordinary tile transform, and the view rectangle is the camera's own rectangle scaled the
        // same way. The box is one of the layout's region markers - always 148x147, at 552,25 in
        // the 800 layout and 1014,25 in the 1280 one.
        // The extent the mini-map covers. It is the map's STRAIGHT-CUT rectangle, not the raw
        // extent of the diamond tips: sampling out to the tips walks off the map in the notches
        // between them and leaves a black sawtooth all round the box (user's report, 2026-09-20).
        const int32_t miniLeft = mapLeft;
        const int32_t miniRight = mapRight;
        const int32_t miniTop = mapTop;
        const int32_t miniBottom = bottomLimit;
        engine4heroes::Rect minimapBox{ 0, 0, 0, 0 };
        for ( const engine4heroes::Rect & r : adventureFrame.regions ) {
            if ( r.width == 148 && r.height == 147 )
                minimapBox = r;
        }
        // Project a tile's centre into the same rectangle used by the terrain sampling below.
        const auto tileOnMinimap = [&]( const int32_t row, const int32_t col ) {
            const engine4heroes::Point top = tileTopPixel( row, col );
            const int32_t px = std::clamp( ( top.x - miniLeft ) * minimapBox.width / std::max( 1, miniRight - miniLeft ), 0, minimapBox.width - 1 );
            const int32_t py = std::clamp( ( top.y + tileHalfHeight - miniTop ) * minimapBox.height / std::max( 1, miniBottom - miniTop ), 0,
                                           minimapBox.height - 1 );
            return engine4heroes::Point{ minimapBox.x + px, minimapBox.y + py };
        };
        // A level's mini-map picture: the panel's for the level on screen, View World's for either. The
        // other level shares this one's extent (both have the map's size).
        const auto buildMinimapTerrain = [&]( const int32_t level ) {
            engine4heroes::Image minimapTerrain;
            if ( minimapBox.width <= 0 )
                return minimapTerrain;
            minimapTerrain = engine4heroes::Image( minimapBox.width, minimapBox.height );
            minimapTerrain.fill( 0xFF000000u );
            const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( level )];
            uint32_t * out = minimapTerrain.image();
            std::vector<uint8_t> voidPixels( static_cast<size_t>( minimapBox.width ) * minimapBox.height, 0 );
            for ( int32_t py = 0; py < minimapBox.height; ++py ) {
                // Centre of this mini-map pixel in map-pixel space, over the map's whole extent.
                const int32_t mapY = miniTop + ( 2 * py + 1 ) * ( miniBottom - miniTop ) / ( 2 * minimapBox.height );
                for ( int32_t px = 0; px < minimapBox.width; ++px ) {
                    const int32_t mapX = miniLeft + ( 2 * px + 1 ) * ( miniRight - miniLeft ) / ( 2 * minimapBox.width );
                    // Inverse of the tile transform, as screenToTile does it.
                    const double u = ( 2.0 * mapX - origin.originX ) / tileWidth;
                    const double v = ( 2.0 * mapY - origin.originY ) / tileHeight + n;
                    const int32_t x = static_cast<int32_t>( std::floor( ( v - u ) / 2 ) ) + 1;
                    const int32_t y = static_cast<int32_t>( std::floor( ( v + u ) / 2 ) ) + 1;
                    if ( x < 0 || y < 0 || x >= grid.size() || y >= grid.size() )
                        continue;
                    const H4Map::Tile & tile = grid.at( x, y );
                    if ( !tile.exists )
                        continue;
                    // heroes4.exe's tile colour, FUN_0079FCA0: any rock flavour (tile-word bits
                    // 8-9, the file's `stoneCode & 3`) is black, and a tile that carries something
                    // is drawn at 11/16 brightness - which is what gives the original's mini-map
                    // its speckle. (Its other shade, 5/16, is the fogged state, which needs a
                    // shroud the engine does not have.)
                    const bool isVoid = ( tile.stoneCode & 3 ) != 0;
                    uint32_t colour = isVoid ? 0xFF000000u : minimapColour( tile.terrainCode );
                    const uint8_t roadType = tile.roadCode & 3;
                    if ( roadType != 0 && !isVoid )
                        colour = minimapRoadPalette[roadType];
                    if ( level == viewLevel && occupied.count( TileCoord{ x, y } ) != 0 ) { // only the level on screen knows what stands where
                        const uint32_t r = ( ( colour & 0xFFu ) * 11 ) >> 4;
                        const uint32_t g = ( ( ( colour >> 8 ) & 0xFFu ) * 11 ) >> 4;
                        const uint32_t b = ( ( ( colour >> 16 ) & 0xFFu ) * 11 ) >> 4;
                        colour = 0xFF000000u | ( b << 16 ) | ( g << 8 ) | r;
                    }
                    const size_t pixelIndex = static_cast<size_t>( py ) * minimapBox.width + px;
                    out[pixelIndex] = colour;
                    voidPixels[pixelIndex] = isVoid;
                }
            }

            // At this scale some one-tile-wide stretches fall between sampled pixels. Join
            // adjacent road-tile centres so the route reads as a continuous line.
            const auto roadPixel = [&]( const int32_t x, const int32_t y, const uint32_t colour ) {
                if ( x >= 0 && x < minimapBox.width && y >= 0 && y < minimapBox.height ) {
                    const size_t pixelIndex = static_cast<size_t>( y ) * minimapBox.width + x;
                    if ( !voidPixels[pixelIndex] )
                        out[pixelIndex] = colour;
                }
            };
            const auto roadLine = [&]( engine4heroes::Point a, const engine4heroes::Point b, const uint32_t colour ) {
                a.x -= minimapBox.x;
                a.y -= minimapBox.y;
                const int32_t endX = b.x - minimapBox.x, endY = b.y - minimapBox.y;
                const int32_t dx = std::abs( endX - a.x ), dy = std::abs( endY - a.y );
                const int32_t stepX = a.x < endX ? 1 : -1, stepY = a.y < endY ? 1 : -1;
                int32_t error = dx - dy;
                while ( true ) {
                    roadPixel( a.x, a.y, colour );
                    if ( a.x == endX && a.y == endY )
                        break;
                    const int32_t twiceError = 2 * error;
                    if ( twiceError > -dy ) {
                        error -= dy;
                        a.x += stepX;
                    }
                    if ( twiceError < dx ) {
                        error += dx;
                        a.y += stepY;
                    }
                }
            };
            for ( int32_t row = 0; row < grid.size(); ++row ) {
                for ( int32_t col = 0; col < grid.size(); ++col ) {
                    const H4Map::Tile & tile = grid.at( row, col );
                    const uint8_t roadType = tile.roadCode & 3;
                    if ( !tile.exists || ( tile.stoneCode & 3 ) != 0 || roadType == 0 )
                        continue;
                    const engine4heroes::Point at = tileOnMinimap( row, col );
                    roadPixel( at.x - minimapBox.x, at.y - minimapBox.y, minimapRoadPalette[roadType] );
                    for ( const auto & [dRow, dCol] : { std::pair{ 0, 1 }, std::pair{ 1, -1 }, std::pair{ 1, 0 }, std::pair{ 1, 1 } } ) {
                        const int32_t neighbourRow = row + dRow, neighbourCol = col + dCol;
                        if ( neighbourRow >= grid.size() || neighbourCol < 0 || neighbourCol >= grid.size() )
                            continue;
                        const H4Map::Tile & neighbour = grid.at( neighbourRow, neighbourCol );
                        if ( neighbour.exists && ( neighbour.stoneCode & 3 ) == 0 && ( neighbour.roadCode & 3 ) != 0 )
                            roadLine( at, tileOnMinimap( neighbourRow, neighbourCol ), minimapRoadPalette[roadType] );
                    }
                }
            }
            return minimapTerrain;
        };
        const engine4heroes::Image minimapTerrain = buildMinimapTerrain( viewLevel );

        clampView(); // the starting view obeys the same limits

        TerrainRenderer::Camera camera = origin;
        const auto updateCamera = [&]() {
            camera.viewLeft = viewCenter.x - viewport.width / 2;
            camera.viewTop = viewCenter.y - viewport.height / 2;
        };
        updateCamera();

        // Centres the view within the full range the camera can travel. Mapping the mini-map only
        // to the terrain extent made its topmost position stop short of the real camera limit,
        // because that limit also includes the 255 px sky gap and the ornate top frame.
        const auto centreOnMinimap = [&]( const engine4heroes::Point & at ) {
            if ( minimapBox.width <= 0 )
                return;
            cameraGlide.active = false;
            const int32_t px = std::clamp( at.x - minimapBox.x, 0, minimapBox.width - 1 );
            const int32_t py = std::clamp( at.y - minimapBox.y, 0, minimapBox.height - 1 );
            viewCenter.x = cameraMinX <= cameraMaxX
                               ? cameraMinX + px * ( cameraMaxX - cameraMinX ) / std::max( 1, minimapBox.width - 1 )
                               : ( cameraLeft + cameraRight ) / 2;
            viewCenter.y = cameraMinY <= cameraMaxY
                               ? cameraMinY + py * ( cameraMaxY - cameraMinY ) / std::max( 1, minimapBox.height - 1 )
                               : ( cameraTop + cameraBottom ) / 2;
            clampView();
        };

        // The towns and heroes of this level, in their owner's colour, as the original marks them.
        struct MinimapMarker
        {
            engine4heroes::Point at;
            uint32_t colour;
            int32_t radius;
        };
        std::vector<MinimapMarker> minimapMarkers;
        if ( minimapBox.width > 0 ) {
            for ( const H4Map::PlacedObject & object : map.objects ) {
                if ( object.level != viewLevel || ( object.majorType != "town" && object.majorType != "outpost" && object.majorType.rfind( "random_town", 0 ) != 0 ) )
                    continue;
                minimapMarkers.push_back( { tileOnMinimap( object.row, object.col ), minimapPlayerColour( object.owner ), 3 } );
            }
            for ( const H4Map::Hero & hero : map.heroes ) {
                if ( hero.level == viewLevel )
                    minimapMarkers.push_back( { tileOnMinimap( hero.row, hero.col ), minimapPlayerColour( hero.player ), 2 } );
            }
        }
        // A filled diamond, the shape the original uses for both.
        const auto drawMarker = [&]( const MinimapMarker & marker ) {
            uint32_t * pixels = display.image();
            const int32_t stride = display.width();
            for ( int32_t dy = -marker.radius; dy <= marker.radius; ++dy ) {
                const int32_t span = marker.radius - std::abs( dy );
                const int32_t y = marker.at.y + dy;
                if ( y < minimapBox.y || y >= minimapBox.y + minimapBox.height )
                    continue;
                for ( int32_t dx = -span; dx <= span; ++dx ) {
                    const int32_t x = marker.at.x + dx;
                    if ( x >= minimapBox.x && x < minimapBox.x + minimapBox.width )
                        pixels[static_cast<size_t>( y ) * stride + x] = marker.colour;
                }
            }
        };

        // Blits the mini-map and outlines the visible part of the map on it, as the original does.
        const auto drawMinimap = [&]() {
            if ( minimapBox.width <= 0 )
                return;
            engine4heroes::Blit( minimapTerrain, display, minimapBox.x, minimapBox.y );
            for ( const MinimapMarker & marker : minimapMarkers )
                drawMarker( marker );
            const auto toBoxX = [&]( const int32_t mapX ) {
                return minimapBox.x + std::clamp( ( mapX - miniLeft ) * minimapBox.width / std::max( 1, miniRight - miniLeft ), 0, minimapBox.width - 1 );
            };
            const auto toBoxY = [&]( const int32_t mapY ) {
                return minimapBox.y + std::clamp( ( mapY - miniTop ) * minimapBox.height / std::max( 1, miniBottom - miniTop ), 0, minimapBox.height - 1 );
            };
            const int32_t left = toBoxX( camera.viewLeft ), right = toBoxX( camera.viewLeft + viewport.width - 1 );
            const int32_t top = toBoxY( camera.viewTop ), bottom = toBoxY( camera.viewTop + viewport.height - 1 );
            uint32_t * pixels = display.image();
            const int32_t stride = display.width();
            for ( int32_t x = left; x <= right; ++x ) {
                pixels[static_cast<size_t>( top ) * stride + x] = 0xFFFFFFFFu;
                pixels[static_cast<size_t>( bottom ) * stride + x] = 0xFFFFFFFFu;
            }
            for ( int32_t y = top; y <= bottom; ++y ) {
                pixels[static_cast<size_t>( y ) * stride + left] = 0xFFFFFFFFu;
                pixels[static_cast<size_t>( y ) * stride + right] = 0xFFFFFFFFu;
            }
        };

        // The town list (t_town_list, heroes4.exe FUN_008A3970, built by the adventure frame
        // FUN_004ACBB0 in its "town_list" region). Its art is always "town.small_list" (the static
        // at 0x00AD01E8 names it, FUN_008A3380) - "town.list" is the town screen's. Layers, placed
        // by their own offsets in a row: Frame 136x70 at 2,1, Highlighted 138x71 at 0,0, town 68x48
        // at 10,12 (the town's picture), map 46x48 at 81,12 (the whole map, FUN_0044BAE0), marker
        // 5x5, Built 35x23. Rows start at the region's corner, one frame height + 2 apart, as many
        // as fit in it (three in all three layouts). UI.md "The town list".
        struct TownSelectionArt
        {
            engine4heroes::Sprite frame;
            engine4heroes::Sprite highlighted;
            engine4heroes::Sprite townViewport;
            engine4heroes::Sprite mapViewport;
            engine4heroes::Sprite marker;
            int32_t rowHeight{};
            int32_t rowWidth{};
        };
        TownSelectionArt townSelectionArt;
        std::vector<std::string> townArtNames;
        const std::vector<engine4heroes::Sprite> townArt = loadLayers( "layers.town.small_list.h4d", &townArtNames );
        const auto townArtNamed = [&]( const char * wanted ) -> const engine4heroes::Sprite * {
            for ( size_t i = 0; i < townArt.size() && i < townArtNames.size(); ++i ) {
                std::string name = townArtNames[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( name == wanted )
                    return &townArt[i];
            }
            return nullptr;
        };
        if ( const auto * piece = townArtNamed( "frame" ) )
            townSelectionArt.frame = *piece;
        if ( const auto * piece = townArtNamed( "highlighted" ) )
            townSelectionArt.highlighted = *piece;
        if ( const auto * piece = townArtNamed( "town" ) )
            townSelectionArt.townViewport = *piece;
        if ( const auto * piece = townArtNamed( "map" ) )
            townSelectionArt.mapViewport = *piece;
        if ( const auto * piece = townArtNamed( "marker" ) )
            townSelectionArt.marker = *piece;
        // DELIBERATE DIFFERENCE (user decision, 2026-10-03): at 800x600 the rows are drawn at 93%, each
        // centred on the slot the panel backdrop ("Right") paints for it (measured: centres 691,232 /
        // 691,302 / 691,372, each 127x55). Full size (138x71, from 623,197, 72 apart) they reach 761, into
        // the town scrollbar at 756, and the third ends at 412; at 93% (128x66) a row covers its slot. The
        // rows sit 4 px left of the slots (centre x 687, user request): the scrollbar's 39 px art overhangs its
        // marker by 4 (from 752) and cut their right frame; they span 623..751, past the rings (621). The town
        // pictures are scaled with them (townLandscapes).
        const double townRowScale = display.width() == 800 ? 0.93 : 1.0;
        // The town slots' shadow left showing between the rows (to 751) and the scrollbar (752): x 751..755
        // of the screen, y 200..406, painted over with the plain parchment 10 px to its right on the same
        // rows of "Right" (under the scrollbar). DELIBERATE (user request, 2026-10-03).
        const engine4heroes::Sprite townSlotShadowCover = [&]() {
            engine4heroes::Sprite cover;
            const auto right = adventureFrame.named.find( "right" );
            if ( townRowScale == 1.0 || right == adventureFrame.named.end() )
                return cover;
            const engine4heroes::Sprite & backdrop = right->second;
            constexpr int32_t left = 751, top = 200, width = 5, height = 207, shift = 10;
            const int32_t localX = left - backdrop.x(), localY = top - backdrop.y();
            if ( localX < 0 || localY < 0 || localX + width + shift > backdrop.width() || localY + height > backdrop.height() )
                return cover;
            cover = engine4heroes::Sprite( width, height, left, top );
            for ( int32_t y = 0; y < height; ++y )
                for ( int32_t x = 0; x < width; ++x )
                    cover.image()[static_cast<size_t>( y ) * width + x] = backdrop.image()[static_cast<size_t>( localY + y ) * backdrop.width() + localX + x + shift];
            return cover;
        }();
        const std::vector<engine4heroes::Point> townSlotCentres
            = display.width() == 800 ? std::vector<engine4heroes::Point>{ { 687, 232 }, { 687, 302 }, { 687, 372 } } : std::vector<engine4heroes::Point>{};
        if ( townRowScale != 1.0 )
            for ( engine4heroes::Sprite * piece : { &townSelectionArt.frame, &townSelectionArt.highlighted, &townSelectionArt.townViewport, &townSelectionArt.mapViewport,
                                                    &townSelectionArt.marker } )
                *piece = scaledSprite( *piece, townRowScale );
        // A row's area is the highlight's (it covers the frame).
        townSelectionArt.rowHeight = std::max( townSelectionArt.frame.y() + townSelectionArt.frame.height(), townSelectionArt.highlighted.y() + townSelectionArt.highlighted.height() );
        townSelectionArt.rowWidth = std::max( townSelectionArt.frame.x() + townSelectionArt.frame.width(), townSelectionArt.highlighted.x() + townSelectionArt.highlighted.width() );

        struct TownLandscape
        {
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> pieces;
        };
        std::map<std::string, TownLandscape> townLandscapes;
        // The player's towns, in map order. Rebuilt when one changes hands (enterTown).
        std::vector<size_t> townSelectionChoices;
        const auto collectTownChoices = [&]() {
            townSelectionChoices.clear();
            for ( size_t i = 0; i < towns.size(); ++i ) {
                if ( towns[i].owner != heroPlayer )
                    continue;
                townSelectionChoices.push_back( i );
                if ( townLandscapes.count( towns[i].faction ) == 0 ) {
                    TownLandscape landscape;
                    landscape.pieces = loadLayers( std::string( "layers.town." ) + towns[i].faction + ".adventure.h4d", &landscape.names );
                    if ( townRowScale != 1.0 )
                        for ( engine4heroes::Sprite & piece : landscape.pieces )
                            piece = scaledSprite( piece, townRowScale );
                    townLandscapes.emplace( towns[i].faction, std::move( landscape ) );
                }
            }
        };
        collectTownChoices();
        const auto townListMarker = adventureFrame.named.find( "town_list" );
        const auto townScrollMarker = adventureFrame.named.find( "town_scrollbar" );
        const engine4heroes::Rect townListBox = townListMarker == adventureFrame.named.end()
                                                    ? engine4heroes::Rect{ 0, 0, 0, 0 }
                                                    : engine4heroes::Rect{ townListMarker->second.x(), townListMarker->second.y(), townListMarker->second.width(), townListMarker->second.height() };
        const engine4heroes::Rect townScrollBox = townScrollMarker == adventureFrame.named.end()
                                                      ? engine4heroes::Rect{ 0, 0, 0, 0 }
                                                      : engine4heroes::Rect{ townScrollMarker->second.x(), townScrollMarker->second.y(), townScrollMarker->second.width(), townScrollMarker->second.height() };
        const int32_t townListStep = townSelectionArt.frame.height() + 2;
        size_t townListVisible = 0;
        while ( townListVisible < 3 && static_cast<int32_t>( townListVisible ) * townListStep + townSelectionArt.frame.height() <= townListBox.height )
            ++townListVisible;
        size_t townListMaximumOffset = townSelectionChoices.size() > townListVisible ? townSelectionChoices.size() - townListVisible : 0;
        size_t townListOffset = 0;
        int32_t townScrollHeld = 0; // the arrow held down: -1 up, 1 down (drawVerticalScrollbar)
        bool townThumbDragged = false;
        std::array<engine4heroes::Rect, 3> townSelectionHitRects{};
        std::vector<std::string> scrollNames;
        std::vector<engine4heroes::Sprite> townScrollArt;
        const auto updateTownScroll = [&]() {
            townListMaximumOffset = townSelectionChoices.size() > townListVisible ? townSelectionChoices.size() - townListVisible : 0;
            townListOffset = std::min( townListOffset, townListMaximumOffset );
            if ( townListMaximumOffset > 0 && townScrollArt.empty() )
                townScrollArt = loadLayers( "layers.control.vertical_scroll.h4d", &scrollNames );
        };
        updateTownScroll();
        const auto townSelectionScroll = [&]( const int32_t amount ) {
            const int64_t next = std::clamp<int64_t>( static_cast<int64_t>( townListOffset ) + amount, 0, static_cast<int64_t>( townListMaximumOffset ) );
            if ( static_cast<size_t>( next ) == townListOffset )
                return false;
            townListOffset = static_cast<size_t>( next );
            return true;
        };
        drawTownSelections = [&]( const bool present ) {
            if ( townListBox.width <= 0 || townSelectionArt.frame.empty() )
                return;
            const int32_t rowX = townSlotCentres.empty() ? townListBox.x : townSlotCentres.front().x - townSelectionArt.rowWidth / 2;
            const engine4heroes::Rect dirtyArea{ rowX, townListBox.y, townSelectionArt.rowWidth, std::min( townListBox.height, listsBottom - townListBox.y ) };
            // Restore the panel under the entries before repainting them (also used for map-dirty
            // updates when the visible map touches the far right edge of the frame).
            for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                const int32_t left = std::max( piece.x(), dirtyArea.x );
                const int32_t top = std::max( piece.y(), dirtyArea.y );
                const int32_t right = std::min( piece.x() + piece.width(), dirtyArea.x + dirtyArea.width );
                const int32_t bottom = std::min( piece.y() + piece.height(), dirtyArea.y + dirtyArea.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
            }
            if ( !townSlotShadowCover.empty() )
                engine4heroes::Blit( townSlotShadowCover, display, townSlotShadowCover.x(), townSlotShadowCover.y() );
            engine4heroes::Sprite smallMap;
            if ( !minimapTerrain.empty() && townSelectionArt.mapViewport.width() > 0 ) {
                const double mapScale = std::min( static_cast<double>( townSelectionArt.mapViewport.width() ) / minimapTerrain.width(),
                                                   static_cast<double>( townSelectionArt.mapViewport.height() ) / minimapTerrain.height() );
                smallMap = scaledSprite( engine4heroes::Sprite( minimapTerrain ), mapScale );
            }
            const auto blitClipped = [&]( const engine4heroes::Sprite & image, const int32_t x, const int32_t y, const engine4heroes::Rect & clip ) {
                const int32_t left = std::max( x, clip.x ), top = std::max( y, clip.y );
                const int32_t right = std::min( x + image.width(), clip.x + clip.width ), bottom = std::min( y + image.height(), clip.y + clip.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( image, left - x, top - y, display, left, top, right - left, bottom - top );
            };
            for ( size_t slot = 0; slot < townListVisible; ++slot ) {
                const size_t choice = townListOffset + slot;
                const int32_t rowY = slot < townSlotCentres.size() ? townSlotCentres[slot].y - townSelectionArt.rowHeight / 2 : townListBox.y + static_cast<int32_t>( slot ) * townListStep;
                townSelectionHitRects[slot] = { rowX, rowY, townSelectionArt.rowWidth, townSelectionArt.rowHeight };
                // A slot without a town still has its frame (the original's rows are always built).
                if ( choice >= townSelectionChoices.size() ) {
                    const engine4heroes::Rect & row = townSelectionHitRects[slot];
                    engine4heroes::Blit( townSelectionArt.frame, display, row.x + townSelectionArt.frame.x(), row.y + townSelectionArt.frame.y() );
                    continue;
                }
                const Town & town = towns[townSelectionChoices[choice]];
                const engine4heroes::Rect row = townSelectionHitRects[slot];
                const engine4heroes::Rect townBox{ row.x + townSelectionArt.townViewport.x(), row.y + townSelectionArt.townViewport.y(),
                                                    townSelectionArt.townViewport.width(), townSelectionArt.townViewport.height() };
                const engine4heroes::Rect mapBox{ row.x + townSelectionArt.mapViewport.x(), row.y + townSelectionArt.mapViewport.y(),
                                                   townSelectionArt.mapViewport.width(), townSelectionArt.mapViewport.height() };
                const auto landscape = townLandscapes.find( town.faction );
                if ( landscape != townLandscapes.end() ) {
                    const engine4heroes::Sprite * terrain = nullptr;
                    const engine4heroes::Sprite * building = nullptr;
                    for ( size_t i = 0; i < landscape->second.pieces.size() && i < landscape->second.names.size(); ++i ) {
                        std::string name = landscape->second.names[i];
                        std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                        if ( name == town.terrain )
                            terrain = &landscape->second.pieces[i];
                        if ( name == town.tier || ( town.tier == "village" && name == "villagehall" ) )
                            building = &landscape->second.pieces[i];
                    }
                    // The picture sits at the window's corner; the window cuts off what is wider.
                    if ( terrain != nullptr ) {
                        blitClipped( *terrain, townBox.x + terrain->x(), townBox.y + terrain->y(), townBox );
                        if ( building != nullptr )
                            blitClipped( *building, townBox.x + building->x(), townBox.y + building->y(), townBox );
                    }
                }
                if ( !smallMap.empty() ) {
                    const int32_t mapX = mapBox.x + ( mapBox.width - smallMap.width() ) / 2;
                    const int32_t mapY = mapBox.y + ( mapBox.height - smallMap.height() ) / 2;
                    blitClipped( smallMap, mapX, mapY, mapBox );
                    // The town's place on it: the list's own "marker" art.
                    if ( minimapBox.width > 0 && !townSelectionArt.marker.empty() ) {
                        const engine4heroes::Point at = tileOnMinimap( town.row, town.col );
                        const int32_t dotX = mapX + ( at.x - minimapBox.x ) * smallMap.width() / minimapBox.width;
                        const int32_t dotY = mapY + ( at.y - minimapBox.y ) * smallMap.height() / minimapBox.height;
                        const engine4heroes::Sprite & marker = townSelectionArt.marker;
                        blitClipped( marker, dotX - marker.width() / 2, dotY - marker.height() / 2, mapBox );
                    }
                }
                // The glow marks the selected town only, never the one under the pointer.
                const bool highlighted = static_cast<int>( choice ) == selectedTown && !townSelectionArt.highlighted.empty();
                const engine4heroes::Sprite & frame = highlighted ? townSelectionArt.highlighted : townSelectionArt.frame;
                engine4heroes::Blit( frame, display, row.x + frame.x(), row.y + frame.y() );
            }
            if ( townListMaximumOffset > 0 && !townScrollArt.empty() && townScrollBox.width > 0 ) {
                // The panel under the bar first: the thumb moves.
                const engine4heroes::Rect under{ townScrollBox.x - 8, townScrollBox.y, townScrollBox.width + 16, std::min( townScrollBox.height, listsBottom - townScrollBox.y ) };
                for ( const engine4heroes::Sprite & piece : adventureFrame.pieces ) {
                    const int32_t left = std::max( piece.x(), under.x );
                    const int32_t top = std::max( piece.y(), under.y );
                    const int32_t right = std::min( piece.x() + piece.width(), under.x + under.width );
                    const int32_t bottom = std::min( piece.y() + piece.height(), under.y + under.height );
                    if ( left < right && top < bottom )
                        engine4heroes::Blit( piece, left - piece.x(), top - piece.y(), display, left, top, right - left, bottom - top );
                }
                if ( !townSlotShadowCover.empty() )
                    engine4heroes::Blit( townSlotShadowCover, display, townSlotShadowCover.x(), townSlotShadowCover.y() );
                drawVerticalScrollbar( display, townScrollBox, townListOffset, townListMaximumOffset, townScrollArt, scrollNames, townScrollHeld );
                if ( present )
                    display.render( under );
            }
            if ( present )
                display.render( dirtyArea );
        };

        // A tile's TOP vertex on screen.
        const auto tileScreenPos = [&]( const int32_t row, const int32_t col ) {
            const engine4heroes::Point p = tileTopPixel( row, col );
            return engine4heroes::Point{ p.x - camera.viewLeft, p.y - camera.viewTop };
        };

        // The view level's highest vertex bounds how far below the cursor a raised tile can lie.
        const H4Map::VertexGrid * viewVertices = viewLevel < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( viewLevel )] : nullptr;
        int32_t maxVertexHeight = 0;
        if ( viewVertices != nullptr ) {
            for ( int32_t x = 0; x <= n; ++x )
                for ( int32_t y = 0; y <= n; ++y )
                    maxVertexHeight = std::max( maxVertexHeight, viewVertices->height( x, y ) );
        }

        // Screen point -> tile, as drawn (UI.md "Tile picking"). The flat inverse of the tile
        // transform - u = y - x across and v = x + y down, in half-tile units - only gives where
        // the point would be on sea-level ground. Elevation lifts every corner by its height, so
        // the tile actually under the cursor sits further down the grid: each of its candidates
        // (up to maxVertexHeight / 16 diagonals below the flat guess) is raised to its real
        // diamond, and the front-most one containing the point wins, front-to-back as the
        // painter draws them. A point on no raised diamond (a cliff face, the black beyond the
        // edge) falls back to the flat answer.
        const auto screenToTile = [&]( const engine4heroes::Point & screen ) {
            const double mapX = screen.x - viewport.x + camera.viewLeft;
            const double mapY = screen.y - viewport.y + camera.viewTop;
            const double u = ( 2.0 * mapX - origin.originX ) / tileWidth;
            const double v = ( 2.0 * mapY - origin.originY ) / tileHeight + n;
            const int32_t flatX = static_cast<int32_t>( std::floor( ( v - u ) / 2 ) );
            const int32_t flatY = static_cast<int32_t>( std::floor( ( v + u ) / 2 ) );
            if ( viewVertices == nullptr || maxVertexHeight <= 0 )
                return TileCoord{ flatX + 1, flatY + 1 }; // back to one-based TileGrid

            struct Corner
            {
                double x;
                double y;
            };
            const auto corner = [&]( const int32_t x, const int32_t y ) {
                return Corner{ static_cast<double>( TerrainRenderer::tileTopX( origin, n, x, y ) ),
                               static_cast<double>( TerrainRenderer::tileTopY( origin, n, x, y ) - viewVertices->height( x, y ) ) };
            };
            const auto side = []( const Corner & a, const Corner & b, const double px, const double py ) {
                return ( b.x - a.x ) * ( py - a.y ) - ( b.y - a.y ) * ( px - a.x );
            };
            const auto inTriangle = [&]( const Corner & a, const Corner & b, const Corner & c ) {
                const double d1 = side( a, b, mapX, mapY ), d2 = side( b, c, mapX, mapY ), d3 = side( c, a, mapX, mapY );
                const bool negative = d1 < 0 || d2 < 0 || d3 < 0;
                const bool positive = d1 > 0 || d2 > 0 || d3 > 0;
                return !( negative && positive );
            };

            const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( viewLevel )];
            const int32_t flatSum = flatX + flatY;
            const int32_t flatDiff = flatY - flatX;
            const int32_t reach = maxVertexHeight * 2 / tileHeight + 2;
            for ( int32_t sum = flatSum + reach; sum >= flatSum - 1; --sum ) {
                for ( int32_t diff = flatDiff - 2; diff <= flatDiff + 2; ++diff ) {
                    if ( ( ( sum + diff ) & 1 ) != 0 )
                        continue;
                    const int32_t x = ( sum - diff ) / 2, y = ( sum + diff ) / 2;
                    if ( x < 0 || y < 0 || x + 1 >= grid.size() || y + 1 >= grid.size() || !grid.at( x + 1, y + 1 ).exists )
                        continue;
                    // Corners v0 left, v1 top, v2 right, v3 bottom; split along the v0-v2 diagonal.
                    const Corner v0 = corner( x + 1, y ), v1 = corner( x, y ), v2 = corner( x, y + 1 ), v3 = corner( x + 1, y + 1 );
                    if ( inTriangle( v0, v1, v2 ) || inTriangle( v0, v2, v3 ) )
                        return TileCoord{ x + 1, y + 1 };
                }
            }
            return TileCoord{ flatX + 1, flatY + 1 };
        };

        // Terrain comes from cached pieces (TerrainRenderer::ChunkCache): moving the camera only
        // copies pixels. Objects are composed over a copy whenever the view or a frame changes.
        TerrainRenderer::ChunkCache terrainCache( map, terrainPatches, viewLevel, origin );
        TerrainRaster::Surface terrainSurface;
        TerrainRaster::Surface frameSurface;

        // The animation clock (the game's timeGetTime()) and the level's objects, resolved once.
        const auto clockStart = std::chrono::steady_clock::now();
        const auto animationClock = [&clockStart]() {
            return static_cast<uint32_t>( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - clockStart ).count() );
        };
        uint32_t lastAnimationTime = animationClock();
        const auto & configuration = Configuration::instance();
        const bool showAnimations = configuration.isShowAnimationsEnabled();
        // High FPS presents at the refresh rate of the monitor the window is on (120 when SDL cannot
        // tell), so a 144/240/360 Hz screen gets a new frame on every refresh. It is looked up
        // again every second, in case the window is dragged to another monitor.
        const auto wantedFrameInterval = [&display, &configuration]() {
            double fps = 60.0;
            if ( configuration.isHighFpsEnabled() ) {
                const int32_t hz = display.getRefreshRate();
                fps = hz >= 60 ? static_cast<double>( hz ) : 120.0;
            }
            return std::chrono::duration<double>{ 1.0 / fps };
        };
        std::chrono::duration<double> frameInterval = wantedFrameInterval();
        // A disabled animation setting freezes ambient objects and the standing hero on their
        // first frame. Explicit movement frames still advance so gameplay never becomes stuck.
        const auto sceneTime = [showAnimations]( const uint32_t timeMs ) { return showAnimations ? timeMs : 0U; };

        // Panning: arrow keys, or the mouse over the decorative border. Speed is ours, not yet
        // taken from heroes4.exe (UI.md, section 3).
        constexpr int32_t panSpeed = 800; // pixels per second, independent of the frame cap
        // The camera eases towards the wanted pan velocity instead of jumping to it, and coasts to
        // a stop after the key or the mouse is released (ours, not heroes4.exe's). Time constants
        // in seconds: about 95% of full speed after three of them.
        constexpr double panAccelerateTime = 0.06;
        constexpr double panDecelerateTime = 0.08;
        constexpr double panRestSpeed = 20.0; // below this many pixels per second, coasting ends
        double panVelocityX = 0.0;
        double panVelocityY = 0.0;
        double panTimeDebt = 0.0; // wall-clock seconds not yet spent on panning
        double panFractionX = 0.0;
        double panFractionY = 0.0;
        // Left-button drag state: where the last camera move was measured from, whether the
        // drag started on the mini-map, and whether it has moved the view at all (a drag that did
        // swallows the click that ends it).
        bool dragging = false;
        bool dragOnMinimap = false;
        bool dragMoved = false;
        engine4heroes::Point dragFrom{ 0, 0 };

        const auto renderTerrain = [&]() {
            updateCamera();
            if ( terrainSurface.width != viewport.width || terrainSurface.height != viewport.height )
                terrainSurface.resize( viewport.width, viewport.height );
            terrainCache.compose( terrainSurface, camera );
            cutMapEdges( terrainSurface, camera, { 0, 0, terrainSurface.width, terrainSurface.height } );
        };

        // The hero the player moves. It is kept out of the object scene (addArmies skips its start
        // tile) because it walks, and is drawn as its own one-entry scene at wherever it has got
        // to. The actor comes from the portrait's custom model (the expansion heroes, ADVENTURE_MAP.md
        // 43s) or else the hero's class and gender; a map that leaves the hero random
        // - most of them do, the game rolls it at start - falls back to the coloured marker.
        // A played heroless army walks as its leading creature (the adventure map's own creature
        // actor, as ObjectRenderer::addArmies draws a stack without a hero).
        const std::string landActor = idle ? std::string() : playingArmy ? AdvActor::creatureResource( armyLeader )
                                                  : AdvActor::heroResource( startingHero.mainClass, startingHero.gender, startingHero.portrait );
        // On a ship (ADVENTURE_MAP.md 58) the army is drawn as the ship, in its faction's art. A hero
        // the map saves aboard (a ship at its start tile with the hero on board) starts that way: the
        // ship becomes the hero's, and is no longer a separate object on the map.
        bool startedAboard = false;
        if ( !idle && heroPlayer < kingdom.heroes.size() ) {
            Kingdom::HeroState & state = kingdom.heroes[heroPlayer];
            if ( !state.started && !state.aboard() && !playingArmy ) {
                const auto boat = std::find_if( map.ships.begin(), map.ships.end(), [&startingHero]( const H4Map::Ship & ship ) {
                    return ship.heroOnBoard && ship.level == startingHero.level && ship.row == startingHero.row && ship.col == startingHero.col;
                } );
                if ( boat != map.ships.end() ) {
                    state.ship = boat->alignment < 0 ? 6 : boat->alignment; // never "not aboard"
                    map.ships.erase( boat );
                    state.lighthouse = std::any_of( map.objects.begin(), map.objects.end(), [heroPlayer]( const H4Map::PlacedObject & object ) {
                        return object.level >= 0 && object.majorType == "lighthouse" && object.owner == heroPlayer;
                    } );
                    startedAboard = true; // its sea movement is worked out once the skills are known
                }
            }
        }
        // H4_TEST_ABOARD=<row>,<col>: for tests only - the played hero starts aboard a generic ship on that tile.
        if ( const char * spec = std::getenv( "H4_TEST_ABOARD" ); spec != nullptr && !idle && heroPlayer < kingdom.heroes.size() && !kingdom.heroes[heroPlayer].started
             && !kingdom.heroes[heroPlayer].aboard() ) {
            if ( const char * comma = std::strchr( spec, ',' ) ) {
                occupied.erase( TileCoord{ heroRow, heroCol } );
                heroRow = std::atoi( spec );
                heroCol = std::atoi( comma + 1 );
                occupied.insert( TileCoord{ heroRow, heroCol } );
                kingdom.heroes[heroPlayer].ship = 6;
                startedAboard = true;
            }
        }
        // H4_TEST_FRIEND=<row>,<col>[,ship]: for tests only - another army of the player's (5 of
        // creature 0, no hero) stands on that tile, aboard a generic ship with ",ship".
        if ( const char * spec = std::getenv( "H4_TEST_FRIEND" ); spec != nullptr && !idle && heroPlayer < kingdom.heroes.size() && !kingdom.heroes[heroPlayer].started ) {
            if ( const char * comma = std::strchr( spec, ',' ) ) {
                const TileCoord tile{ std::atoi( spec ), std::atoi( comma + 1 ) };
                Game::TownArmy troops{};
                troops[0] = { false, 0, 5, -1 };
                const size_t index = addHeroless( troops, tile.row, tile.col, heroLevel, dailyLandMovement );
                if ( std::strstr( spec, "ship" ) != nullptr ) {
                    map.ships.push_back( { tile.row, tile.col, heroLevel, heroPlayer, 6, true } );
                    kingdom.parkedArmies[index].ship = 6;
                    kingdom.parkedArmies[index].swapMovementPools( true );
                }
                friendAt[tile] = { std::nullopt, index };
                occupied.insert( tile );
                std::cout << "test army " << index << " at " << tile.row << "," << tile.col << ( seaWater( map, heroLevel, tile.row, tile.col ) ? " (water)" : " (land)" ) << std::endl;
            }
        }
        std::string heroActor = landActor;
        if ( !idle && heroPlayer < kingdom.heroes.size() && kingdom.heroes[heroPlayer].aboard() )
            heroActor = AdvActor::shipResource( kingdom.heroes[heroPlayer].ship );
        // The path finder's sea rules follow the played army; the ships free to board are the level's
        // empty ones. A ship with an army on board is that army (heroes4.exe has no ship object of its
        // own): it blocks like any army, and the player's own is met, not boarded (ADVENTURE_MAP.md 58f).
        seaMode = !idle && heroPlayer < kingdom.heroes.size() && kingdom.heroes[heroPlayer].aboard();
        boardableShips.clear();
        for ( const H4Map::Ship & ship : map.ships )
            if ( ship.level == heroLevel && !ship.heroOnBoard )
                boardableShips.insert( TileCoord{ ship.row, ship.col } );
        // From a ship an empty one is met, not boarded (heroes4.exe FUN_00522560: an empty ship met
        // by an army that is a ship too goes to the visitor's owner, FUN_00524610, and the meeting
        // goes on as with any army of one's own - the army screen, the empty ship the lower row).
        if ( seaMode && viewLevel == heroLevel )
            for ( const TileCoord & tile : boardableShips )
                friendAt[tile] = { std::nullopt, std::nullopt, tile };
        // Every ship stands in the way of another at sea (a land army boards an empty one instead:
        // isPassable lets it onto a boardable ship before it asks `occupied`).
        for ( const H4Map::Ship & ship : map.ships )
            if ( ship.level == viewLevel )
                occupied.insert( TileCoord{ ship.row, ship.col } );

        // How the hero is animated (ADVENTURE_MAP.md 43f). A hero actor has six action groups -
        // wait, fidget, prewalk, walk, postwalk, attack - each with its own art per facing, all at
        // 10 fps. A move plays prewalk once, then walk while it travels, then postwalk once, and
        // returns to wait while standing. Frame counts are half the images in each sequence, the
        // other half being the shadows: walk has 6 frames, prewalk and postwalk 2, wait 1.
        constexpr int32_t heroFps = 10;
        // The Army Speed option scales every frame of a moving army, walk and prewalk/postwalk
        // alike: heroes4.exe FUN_00544720 times a frame as `frame ms * 100 / speed`, speed being the
        // option's percentage for the player's own armies (the Enemy Speed one for the rest). So at
        // the default 150% a 100 ms frame lasts 66 ms. Read on every entry to this screen, so a
        // change in the settings dialog applies as soon as it closes (UI.md, army speed).
        // Ours, not the original's: only the travel time follows the option. The animation itself
        // always plays at 1.25x the original 10 fps (80 ms a frame), because scaling it with the
        // option made fast armies flail. The walk cycle therefore runs on the clock rather than on
        // the distance covered, and the feet no longer keep exact step with the ground.
        const int32_t heroFrameMs = std::max( 1, ( 1000 / heroFps ) * 100 / 125 );
        // 🟡 One tile takes the time of one full walk cycle at the option's speed: 6 frames of
        // `100 ms * 100 / speed`, 600 ms per tile at 100%. How long the original spends per tile is
        // not measured.
        constexpr int32_t walkFramesPerTile = 6;
        const int32_t tileWalkMs = std::max( 1, walkFramesPerTile * ( 1000 / heroFps ) * 100 / std::max( 1, Configuration::instance().armySpeedPercent() ) );

        enum class HeroPhase
        {
            Stand,
            PreWalk,
            Walk,
            PostWalk
        };
        HeroPhase heroPhase = HeroPhase::Stand;
        // The hero is placed like any army (heroes4.exe FUN_005243A0): SE or SW from the placement
        // roll of its own army record (ADVENTURE_MAP.md 43q), not a fixed S. That record is on its
        // start tile. `heroFacing` lives in the caller, like its tile, so re-entering this screen
        // (settings dialog, level change) keeps the way it last walked; -1 = not placed yet.
        if ( heroFacing < 0 ) {
            heroFacing = AdvActor::S;
            const std::vector<int32_t> facings = ObjectRenderer::placementFacings( map );
            for ( size_t i = 0; i < map.armies.size(); ++i ) {
                const H4Map::ArmyStack & stack = map.armies[i];
                if ( playingArmy ? i == *kingdom.activeArmy : ( stack.hasHero && stack.level == heroLevel && stack.row == startingHero.row && stack.col == startingHero.col ) ) {
                    heroFacing = facings[i];
                    break;
                }
            }
        }
        uint32_t heroPhaseStart = 0; // animation-clock time the current phase began
        // While a step is in progress the hero still belongs to the tile it is leaving
        // (heroRow/heroCol); it is drawn slid towards heroStepTo by this many pixels.
        TileCoord heroStepTo{ heroRow, heroCol };
        int32_t heroPixelX = 0, heroPixelY = 0;
        int32_t heroStepProgress = 0; // 0..1000 through the current step
        // How far into the first step the prewalk carries the army, per mille of a tile (see
        // preWalkShare); 0 plays it standing.
        int32_t heroPreWalkShare = 0;
        // The same for the postwalk at the end of the last step (postWalkShare): the part of that
        // step it covers, per mille; 0 while none is playing or when it is played standing.
        int32_t heroPostWalkShare = 0;
        // The follow camera (followHero): on while the hero walks and until the view has settled
        // on it, off again as soon as the player pans or drags. The time constant is in seconds.
        constexpr double heroFollowTime = 0.12;
        bool heroCameraFollow = false;
        double heroCameraX = 0.0, heroCameraY = 0.0; // the view centre with its sub-pixel part
        auto heroCameraLast = std::chrono::steady_clock::now();
        int32_t heroFrame = -1; // the frame to draw; -1 leaves the clock in charge
        uint32_t heroWalkCycleStart = 0; // animation-clock time the walk cycle of this move began

        // The facing a step from one tile to the next is walked in. Map x (row) runs down-left on
        // screen and map y (col) down-right, so the eight steps map onto the eight facings.
        const auto facingOf = []( const int32_t deltaRow, const int32_t deltaCol ) {
            if ( deltaRow > 0 )
                return deltaCol > 0 ? AdvActor::S : ( deltaCol < 0 ? AdvActor::W : AdvActor::SW );
            if ( deltaRow < 0 )
                return deltaCol > 0 ? AdvActor::E : ( deltaCol < 0 ? AdvActor::N : AdvActor::NE );
            return deltaCol > 0 ? AdvActor::SE : AdvActor::NW;
        };

        // The movement arrows the game lays along the path the hero would take (ADVENTURE_MAP.md
        // 43g): "adv_object.internal.<green|red>_arrow.<shape>.<facing>.h4d", plus a ".dest" cross
        // on the last tile. Green is "reachable this turn", red is beyond the hero's movement.
        // The facing in the name is the direction the path ARRIVES in, and the shape says what it
        // does next: straight on, or one step counter-clockwise (left) or clockwise (right).
        const auto arrowModel = []( const char * shape, const int32_t facing, const bool beyondToday = false ) -> const AdvObject::Model * {
            static constexpr std::array<const char *, AdvActor::FacingCount> dirName{ "ne", "e", "se", "s", "sw", "w", "nw", "n" };
            std::string name = std::string( beyondToday ? "adv_object.internal.red_arrow." : "adv_object.internal.green_arrow." ) + shape;
            if ( facing >= 0 )
                name += std::string( "." ) + dirName[static_cast<size_t>( facing )];
            return AdvObject::model( name + ".h4d" );
        };
        ObjectRenderer::Scene arrowScene;
        arrowScene.mapSize = map.dimension;
        // The arrows are ordinary map objects in heroes4.exe (ADVENTURE_MAP.md 43k): each one is
        // placed like any tree or mine (FUN_007DBB30 -> vtable +0x70 = FUN_004F9590), and is not a
        // background object, so it takes its place in the same painter's order. Whatever stands
        // in front of an arrow covers it, and it covers whatever stands behind.
        const auto mergeArrows = [&]() {
            objectScene.entries = baseScene.entries;
            objectScene.entries.insert( objectScene.entries.end(), arrowScene.entries.begin(), arrowScene.entries.end() );
            ObjectRenderer::sortEntries( objectScene.entries );
        };
        // Boarding or landing ends the day's movement (ADVENTURE_MAP.md 58h): heroes4.exe zeroes every
        // stack's movement left (FUN_0063FD20, through the army's creature array, vtable +0x0C) when
        // it boards (FUN_00522560) or lands (FUN_005214D0) - unless a hero in the army has an artifact
        // with effect 40 (FUN_00641D00 / FUN_00726780), the Seaman's Hat ("no penalty for disembarking
        // or boarding a ship"). 🟡 The engine does not equip artifacts yet: a carried hat counts.
        const auto shipChangePenalty = [&]() {
            if ( heroPlayer >= kingdom.heroes.size() )
                return true;
            const auto hasHat = []( const std::vector<std::string> & artifacts ) {
                return std::any_of( artifacts.begin(), artifacts.end(), []( const std::string & name ) {
                    std::string key;
                    for ( const unsigned char c : name )
                        if ( std::isalnum( c ) )
                            key += static_cast<char>( std::tolower( c ) );
                    return key.find( "seamanshat" ) != std::string::npos;
                } );
            };
            const Kingdom::HeroState & state = kingdom.heroes[heroPlayer];
            if ( !playingArmy && hasHat( state.artifacts ) )
                return false;
            for ( const ArmySlotInfo & slot : state.army )
                if ( slot.hero && slot.heroIndex >= 0 && !( heroPlayed && static_cast<size_t>( slot.heroIndex ) == kingdom.activeHero )
                     && static_cast<size_t>( slot.heroIndex ) < kingdom.parked.size() && hasHat( kingdom.parked[static_cast<size_t>( slot.heroIndex )].artifacts ) )
                    return false;
            return true;
        };
        // Whether the step from `from` to `to` boards a ship or lands from one (the played army's
        // element changes): a land army stepping onto an empty ship, a ship stepping onto land that
        // is not an object it visits from the water.
        const auto changesElement = [&]( const TileCoord & from, const TileCoord & to ) {
            if ( !seaMode )
                return boardableShips.count( to ) != 0 && friendAt.count( to ) == 0;
            return seaWater( map, heroLevel, from.row, from.col ) && !seaWater( map, heroLevel, to.row, to.col ) && visitableAt.count( to ) == 0
                   && friendAt.count( to ) == 0;
        };
        // Lays the arrows out for a path that starts next to (heroRow, heroCol). An empty path
        // clears them.
        const auto layOutArrows = [&]( const std::deque<TileCoord> & path ) {
            arrowScene.entries.clear();
            // The "Show Movement Path" option: heroes4.exe (FUN_004BB2C0) lays out no arrows when it is
            // off (show_move_path, DAT_00A7565F via FUN_007C91C0). The path itself - destination,
            // second click to go - works the same; 🟡 whether the original also skips the arrows of a
            // freshly clicked destination is not checked.
            if ( path.empty() || viewLevel != heroLevel || !Configuration::instance().isShowMovementPathEnabled() )
                return;
            const H4Map::VertexGrid * vertices = heroLevel < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( heroLevel )] : nullptr;
            // heroes4.exe (FUN_004D8250) gives every path tile the arrow of its step in and its step
            // out, and the last tile the X - into a town too: the X sits on the gate cell and the
            // town's art covers part of it, as in the original (ADVENTURE_MAP.md 43v).
            // An arrow is red where the path's cost from the hero so far is more than the movement
            // it has left today (FUN_004D8250: colour 2 when the node's total cost exceeds it).
            // ❓ Not yet: the yellow arrows (colour 1, a per-tile flag not traced).
            TileCoord previous{ heroRow, heroCol };
            int64_t spent = 0;
            bool stopped = false; // boarded or landed on the way: the day's movement is gone (shipChangePenalty)
            const bool penalty = shipChangePenalty();
            const int32_t available = heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].movement : dailyLandMovement;
            for ( size_t i = 0; i < path.size(); ++i ) {
                const int32_t arriving = facingOf( path[i].row - previous.row, path[i].col - previous.col );
                spent += stepCost( map, heroLevel, previous, path[i] );
                // Red exactly where the walk stops (outOfMovement): the first step past what is
                // left, except a first step from a full day's movement, which is always taken.
                const bool beyondToday = stopped || ( spent > available && !( i == 0 && available >= dailyLandMovement ) );
                stopped = beyondToday || ( penalty && changesElement( previous, path[i] ) );
                const AdvObject::Model * model = nullptr;
                if ( i + 1 == path.size() ) {
                    model = arrowModel( "dest", -1, beyondToday );
                }
                else {
                    const int32_t leaving = facingOf( path[i + 1].row - path[i].row, path[i + 1].col - path[i].col );
                    // heroes4.exe's name table (0x00A76430, FUN_007DBC90) by turn = (leaving -
                    // arriving) & 7, in eighths clockwise: 0 "straight.<arriving>", 1
                    // "right.<arriving>", 7 "left.<arriving>", and any sharper turn (2..6) a
                    // "straight.<leaving>" - there is no curved art for them. Curving a 90-degree turn
                    // put a stray bent arrow outside a town gate.
                    const int32_t turn = ( ( leaving - arriving ) % 8 + 8 ) % 8;
                    if ( turn == 1 )
                        model = arrowModel( "right", arriving, beyondToday );
                    else if ( turn == 7 )
                        model = arrowModel( "left", arriving, beyondToday );
                    else
                        model = arrowModel( "straight", turn == 0 ? arriving : leaving, beyondToday );
                }
                // ObjectRenderer entries are zero-based game coordinates; paths are TileGrid (+1).
                const int32_t x = path[i].row - 1, y = path[i].col - 1;
                // A step on a bridge's deck (plane 1) is a point on the deck: FUN_004D8250 places its
                // arrow at the path point, plane included (FUN_004F9590 -> FUN_004CE8C0), so it stands
                // on the planks at the deck's height, as the hero does - not on the water under them.
                const int32_t deck = bridgeDeckHeight( heroLevel, path[i] );
                if ( model != nullptr ) {
                    arrowScene.entries.push_back( { model, x, y, deck >= 0 ? deck : vertices != nullptr ? vertices->height( x, y ) : 0, 0 } );
                    arrowScene.entries.back().onDeck = deck >= 0;
                }
                previous = path[i];
            }
        };
        const auto buildArrowScene = [&]( const std::deque<TileCoord> & path ) {
            layOutArrows( path );
            mergeArrows();
        };

        // The models are cached by the actor code, so asking per frame is cheap.
        const auto heroModelFor = [&heroActor]( const char * action, const int32_t facing ) -> const AdvObject::Model * {
            return heroActor.empty() ? nullptr : AdvActor::objectModel( heroActor, action, facing );
        };
        const AdvObject::Model * heroModel = heroModelFor( "wait", heroFacing );
        // The share of a step the prewalk covers, per mille (ADVENTURE_MAP.md 58e): the actor's
        // prewalk distance (header1) over the distance the walk covers in a tile - its cycle
        // distance (header2) spread over the cycle's frames, walkFramesPerTile of them a tile.
        const auto preWalkShare = [&]() -> int32_t {
            const AdvActor::Model * actor = heroActor.empty() ? nullptr : AdvActor::model( heroActor );
            const AdvObject::Model * walk = heroModelFor( "walk", heroFacing );
            if ( actor == nullptr || walk == nullptr || actor->header1 <= 0 || actor->header2 <= 0 || walk->frameCount() <= 0 )
                return 0;
            return std::clamp( actor->header1 * 1000 * walk->frameCount() / ( actor->header2 * walkFramesPerTile ), 0, 1000 );
        };
        // The postwalk's share of the last step, per mille: header3 (the postwalk distance) the same
        // way. heroes4.exe's mover (FUN_00544720) plans the last step as walk cycles plus this
        // distance, so the army is still moving while the postwalk plays and arrives - and the
        // visit fires (FUN_00544CE0, "finish_path" / "Activate trigger") - as it ends.
        const auto postWalkShare = [&]() -> int32_t {
            const AdvActor::Model * actor = heroActor.empty() ? nullptr : AdvActor::model( heroActor );
            const AdvObject::Model * walk = heroModelFor( "walk", heroFacing );
            if ( actor == nullptr || walk == nullptr || actor->header3 <= 0 || actor->header2 <= 0 || walk->frameCount() <= 0 )
                return 0;
            return std::clamp( actor->header3 * 1000 * walk->frameCount() / ( actor->header2 * walkFramesPerTile ), 0, 1000 );
        };

        ObjectRenderer::Scene heroScene;
        heroScene.mapSize = map.dimension;
        if ( heroModel != nullptr )
            heroScene.entries.push_back( { heroModel, heroRow - 1, heroCol - 1, 0, 0 } );
        // The hero's anchor height. Between two tiles it rises or falls with the ground: it runs
        // from the tile it left to the one it is entering, in step with the slide.
        const auto heroHeight = [&]() {
            const H4Map::VertexGrid * vertices = heroLevel < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( heroLevel )] : nullptr;
            if ( vertices == nullptr )
                return 0;
            // On a bridge's deck, the deck's height (ADVENTURE_MAP.md 57).
            const int32_t fromDeck = bridgeDeckHeight( heroLevel, TileCoord{ heroRow, heroCol, standingPlane( map, heroLevel, heroRow, heroCol ) } );
            const int32_t toDeck = heroStepTo == TileCoord{ heroRow, heroCol } ? fromDeck : bridgeDeckHeight( heroLevel, heroStepTo );
            const int32_t fromHeight = fromDeck >= 0 ? fromDeck : vertices->height( heroRow - 1, heroCol - 1 );
            const int32_t toHeight = toDeck >= 0 ? toDeck : vertices->height( heroStepTo.row - 1, heroStepTo.col - 1 );
            return fromHeight + ( toHeight - fromHeight ) * heroStepProgress / 1000;
        };
        // Where the hero is drawn on the view surface: what an animated neighbour's repaint is
        // tested against. It must be the rectangle drawHero really covers - raised by the terrain
        // height, shadow included (AdvActor bounds) - or a repaint that only clips the hero erases
        // that part and never redraws it (the "hero invisible / shadow gone / cut" report).
        const auto heroMarkerRect = [&]() {
            const auto heroPos = tileScreenPos( heroRow, heroCol );
            if ( heroModel == nullptr )
                return engine4heroes::Rect{ heroPos.x - 10, heroPos.y + tileHalfHeight - 10, 20, 20 };
            const int32_t originY = heroPos.y + heroPixelY - heroHeight();
            return engine4heroes::Rect{ heroPos.x + heroPixelX + heroModel->boundsLeft, originY + heroModel->boundsTop,
                                        heroModel->boundsRight - heroModel->boundsLeft, heroModel->boundsBottom - heroModel->boundsTop };
        };
        // The hero as an extra renderer entry, sorted in among the objects' column slices (so a
        // building in front of it covers it, ADVENTURE_MAP.md 43m) rather than drawn over
        // everything. Empty when it is on the other level or has no actor art.
        const auto heroEntries = [&]() {
            std::vector<ObjectRenderer::Entry> entries;
            if ( idle || viewLevel != heroLevel || heroModel == nullptr )
                return entries;
            ObjectRenderer::Entry & entry = heroScene.entries.front();
            entry.model = heroModel;
            // heroRow/heroCol are TileGrid (one-based); entries are zero-based game coordinates.
            // Passing them straight drew the hero - and the arrows - one tile down the screen
            // from the tile it occupies (ADVENTURE_MAP.md 43j).
            entry.x = heroRow - 1;
            entry.y = heroCol - 1;
            entry.pixelX = heroPixelX;
            entry.pixelY = heroPixelY;
            entry.frame = heroFrame;
            entry.height = heroHeight();
            // On a deck its shadow falls on the planks, drawn with it (ObjectRenderer::Entry::onDeck).
            entry.onDeck = bridgeDeckHeight( heroLevel, TileCoord{ heroRow, heroCol, standingPlane( map, heroLevel, heroRow, heroCol ) } ) >= 0
                           || ( !( heroStepTo == TileCoord{ heroRow, heroCol } ) && bridgeDeckHeight( heroLevel, heroStepTo ) >= 0 );
            // While it steps onto a tile further forward it already sorts with that tile, so what
            // stands between the two does not cut through it.
            entry.depthBoost = std::max( 0, ( heroStepTo.row + heroStepTo.col ) - ( heroRow + heroCol ) );
            entry.seeThrough = true; // shows through whatever stands in front of it (43u)
            // The player's flag over the hero, like every owned army's (ADVENTURE_MAP.md 47).
            entry.flag = heroPlayer < 6 ? AdvActor::flagModel( heroPlayer ) : nullptr;
            entries.push_back( entry );
            // The selected army's golden ring: the map object "adv_object.internal.selected.army"
            // (type selection_ring - an animated flat decal, 8 frames at 6 fps), which heroes4.exe
            // places on the army's tile like any object (FUN_004D8520 -> FUN_0083CF50, vtable +0x70),
            // takes away when the army sets off (FUN_004D84E0, from the move command FUN_004B41E0) and
            // puts back where it stops (FUN_005085E0). So: under the hero while it stands.
            const AdvObject::Model * selectionRing = AdvObject::model( "adv_object.internal.selected.army.h4d" );
            if ( selectionRing != nullptr && heroPhase == HeroPhase::Stand && pendingPath.empty() )
                entries.push_back( { selectionRing, heroRow - 1, heroCol - 1, heroHeight(), 0 } );
            return entries;
        };
        // Only for a hero without actor art: the coloured marker, drawn over the finished view.
        const auto drawHero = [&]() {
            if ( idle || viewLevel != heroLevel || heroModel != nullptr )
                return;
            const engine4heroes::Rect r = heroMarkerRect();
            const int32_t left = std::max( r.x, 0 ), top = std::max( r.y, 0 );
            const int32_t right = std::min( r.x + r.width, viewport.width ), bottom = std::min( r.y + r.height, viewport.height );
            if ( left >= right || top >= bottom )
                return;
            engine4heroes::Image marker( right - left, bottom - top );
            marker.fill( playerColor( heroPlayer ) );
            engine4heroes::Blit( marker, display, viewport.x + left, viewport.y + top );
        };

        // Moves the hero on to `nowMs` and keeps its model, facing, frame and position in step.
        // Returns true when anything about it changed, so the caller redraws. `cameraMoved` is set
        // when the hero pulled the view with it, which also needs the terrain re-rendered.
        // Set when the objects on the map change (a pile picked up): the next frame is composed in full.
        bool sceneChanged = false;
        // The "+400 gold" a picked-up pile leaves over the map (heroes4.exe FUN_007914D0 ->
        // FUN_0088C930): "+%i " and the material's name, font size 25 (Antique 26), white, its top left
        // on the pile's tile; it drifts 1 px up and left per 100 ms and is gone after 3000 ms
        // (FUN_0088CB70). Kept on its map spot if the view moves meanwhile.
        // Deliberate differences from the original (user decision, 2026-09-24/25): the drift drawn
        // between pixels every frame instead of whole-pixel steps every 100 ms, and a linear fade over
        // the last 1000 ms. The letters themselves look as in the original (white over the font's own
        // black drop shadow); only their position is blended between pixels.
        struct FloatingText
        {
            engine4heroes::Image image;
            engine4heroes::Point position; // top left, in map pixels
            std::chrono::steady_clock::time_point start;
        };
        constexpr int32_t floatingTextMs = 3000;
        constexpr int32_t floatingFadeMs = 1000;
        constexpr double floatingDriftPxPerMs = 0.01; // 1 px up and left per 100 ms
        // All at once: piles picked up in quick succession each leave their own, as in the original.
        std::vector<FloatingText> floatingTexts;
        engine4heroes::Image floatingFrame; // the text as drawn this frame
        const auto showFloatingText = [&]( const std::string & value, const engine4heroes::Point & position ) {
            // Built from the glyphs directly, not through Text::draw: each glyph byte holds two 4-bit
            // layers - the high nibble is the letter, the low nibble its drop shadow (the letter again,
            // one pixel down and right). The original draws the letter white over a black shadow,
            // which gives its white-to-grey shading and thin dark lower-right edge. Text::draw reads
            // the byte as one alpha and blends onto the transparent image as if it were black, which
            // gave a blurred letter in a black ring.
            constexpr int32_t spaceWidth = 8; // FontSize::LARGE, as Text lays it out
            std::vector<std::pair<int32_t, const engine4heroes::Sprite *>> glyphs;
            int32_t width = 0, height = 0;
            for ( const unsigned char c : value ) {
                if ( c == ' ' ) {
                    width += spaceWidth;
                    continue;
                }
                const engine4heroes::Sprite & glyph = Assets::getImage( ImageId::FONT_PROSE_ANTIQUE_26, c );
                if ( glyph.empty() )
                    continue;
                glyphs.emplace_back( width + glyph.x(), &glyph );
                width += glyph.width() + glyph.x();
                height = std::max( height, glyph.height() );
            }
            width = std::max( width, 1 );
            height = std::max( height, 1 );
            // Each layer's coverage, 0-1, over the whole text.
            std::vector<double> letter( static_cast<size_t>( width ) * height, 0.0 ), shadow( letter.size(), 0.0 );
            for ( const auto & [left, glyph] : glyphs ) {
                const uint32_t * in = glyph->image();
                for ( int32_t gy = 0; gy < glyph->height(); ++gy ) {
                    for ( int32_t gx = 0; gx < glyph->width(); ++gx ) {
                        const int32_t x = left + gx;
                        if ( x < 0 || x >= width )
                            continue;
                        const uint32_t byte = in[static_cast<size_t>( gy ) * glyph->width() + gx] >> 24;
                        const size_t at = static_cast<size_t>( gy ) * width + x;
                        letter[at] = std::max( letter[at], ( byte >> 4 ) / 15.0 );
                        shadow[at] = std::max( shadow[at], ( byte & 0x0Fu ) / 15.0 );
                    }
                }
            }
            FloatingText floating;
            floating.image.resize( width, height );
            uint32_t * pixels = floating.image.image();
            for ( size_t i = 0; i < letter.size(); ++i ) {
                // White letter over black shadow.
                const double alpha = letter[i] + shadow[i] * ( 1.0 - letter[i] );
                if ( alpha <= 0.0 ) {
                    pixels[i] = 0;
                    continue;
                }
                const uint32_t grey = static_cast<uint32_t>( 255.0 * letter[i] / alpha + 0.5 );
                pixels[i] = ( static_cast<uint32_t>( alpha * 255.0 + 0.5 ) << 24 ) | ( grey << 16 ) | ( grey << 8 ) | grey;
            }
            floating.position = position;
            floating.start = std::chrono::steady_clock::now();
            floatingTexts.push_back( std::move( floating ) );
        };
        const auto drawOneFloatingText = [&]( const FloatingText & floating ) {
            const double elapsed = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - floating.start ).count();
            const double opacity = std::clamp( ( floatingTextMs - elapsed ) / floatingFadeMs, 0.0, 1.0 );
            if ( opacity <= 0.0 )
                return;

            // Where it is now, between pixels: drawn one pixel larger, each pixel a blend of the four
            // it lies between (colours weighted by their alpha, so the blend adds no dark edge).
            const double drift = elapsed * floatingDriftPxPerMs;
            const double exactX = floating.position.x - camera.viewLeft - drift;
            const double exactY = floating.position.y - camera.viewTop - drift;
            const int32_t x = static_cast<int32_t>( std::floor( exactX ) );
            const int32_t y = static_cast<int32_t>( std::floor( exactY ) );
            const double fx = exactX - x, fy = exactY - y;
            const engine4heroes::Image & source = floating.image;
            const int32_t sw = source.width(), sh = source.height();
            const int32_t w = sw + 1, h = sh + 1;
            const uint32_t * in = source.image();
            floatingFrame.resize( w, h );
            uint32_t * out = floatingFrame.image();
            for ( int32_t py = 0; py < h; ++py ) {
                for ( int32_t px = 0; px < w; ++px ) {
                    double a = 0.0, c0 = 0.0, c1 = 0.0, c2 = 0.0;
                    const auto add = [&]( const int32_t sx, const int32_t sy, const double weight ) {
                        if ( sx < 0 || sy < 0 || sx >= sw || sy >= sh || weight <= 0.0 )
                            return;
                        const uint32_t pixel = in[static_cast<size_t>( sy ) * sw + sx];
                        const double alpha = ( pixel >> 24 ) * weight;
                        a += alpha;
                        c0 += ( pixel & 0xFFu ) * alpha;
                        c1 += ( ( pixel >> 8 ) & 0xFFu ) * alpha;
                        c2 += ( ( pixel >> 16 ) & 0xFFu ) * alpha;
                    };
                    add( px, py, ( 1.0 - fx ) * ( 1.0 - fy ) );
                    add( px - 1, py, fx * ( 1.0 - fy ) );
                    add( px, py - 1, ( 1.0 - fx ) * fy );
                    add( px - 1, py - 1, fx * fy );
                    const uint32_t alpha = static_cast<uint32_t>( a * opacity + 0.5 );
                    if ( alpha == 0 ) {
                        out[static_cast<size_t>( py ) * w + px] = 0;
                        continue;
                    }
                    const auto channel = [a]( const double sum ) { return static_cast<uint32_t>( std::clamp( sum / a + 0.5, 0.0, 255.0 ) ); };
                    out[static_cast<size_t>( py ) * w + px] = ( std::min( alpha, 255u ) << 24 ) | ( channel( c2 ) << 16 ) | ( channel( c1 ) << 8 ) | channel( c0 );
                }
            }

            const int32_t left = std::max( x, 0 ), top = std::max( y, 0 );
            const int32_t right = std::min( x + w, viewport.width ), bottom = std::min( y + h, viewport.height );
            if ( left < right && top < bottom )
                engine4heroes::Blit( floatingFrame, left - x, top - y, display, viewport.x + left, viewport.y + top, right - left, bottom - top );
        };
        const auto drawFloatingText = [&]() {
            for ( const FloatingText & floating : floatingTexts )
                drawOneFloatingText( floating );
        };
        // Visiting a material pile (heroes4.exe FUN_007914D0): its amount goes to the visiting
        // player (FUN_007E3DD0), "+amount material" floats over the map, one of the six
        // miscellaneous.pick_up sounds plays (LCG r % 6) and the pile leaves it.
        // What a visit shows once the hero stands (like a town's screen): a campfire's or a treasure
        // object's message, a treasure chest's choice. Run with the object already gone from the map.
        std::function<void()> visitDialog;
        // Where a portal or tunnel sends the army once its dialog is done (heroes4.exe FUN_00723E70):
        // the tile (TileGrid) and level. The screen is rebuilt there.
        struct Relocation
        {
            TileCoord tile;
            int32_t level{};
        };
        std::optional<Relocation> pendingRelocation;
        // The Sanctuary (a map.objects index) the played army goes into once its dialog is done
        // (ADVENTURE_MAP.md 56d): it leaves the map and another army is played.
        std::optional<size_t> pendingShelter;
        // The played army goes into pendingShelter's Sanctuary: off the map as a garrisoned hero is
        // (level -1, hideHero; an army without a hero hidden the same way), a ship with it, its
        // state parked; it stays in the army list and comes out onto the tile it stands on now.
        const auto shelterPlayedArmy = [&]() {
            H4Map::PlacedObject & sanctuary = map.objects[*pendingShelter];
            pendingShelter.reset();
            sanctuary.shelterRow = heroRow;
            sanctuary.shelterCol = heroCol;
            sanctuary.shelterLevel = heroLevel;
            if ( playingArmy ) {
                const size_t index = *kingdom.activeArmy;
                H4Map::ArmyStack & stack = map.armies[index];
                stack.row = -2000 - static_cast<int32_t>( index );
                stack.col = 0;
                stack.level = -1;
                sanctuary.shelterArmy = static_cast<int32_t>( index );
                kingdom.parkedArmies[index] = kingdom.heroes[heroPlayer];
            }
            else {
                hideHero( kingdom.activeHero );
                sanctuary.shelterHero = static_cast<int32_t>( kingdom.activeHero );
            }
            std::cout << "Sheltered in the " << sanctuary.majorType << " at " << sanctuary.row + 1 << "," << sanctuary.col + 1 << std::endl;
        };
        // The dialog's sound (FUN_005022A0): dialogue.treasure (0x1B), or dialogue.treasure_chest
        // (0x1C) for a treasure chest. The music is held while the dialog is open.
        int visitDialogSound = AudioId::NONE;
        std::minstd_rand pickUpSoundRandom( static_cast<uint32_t>( std::chrono::steady_clock::now().time_since_epoch().count() ) );
        // After a visit changed the map (an object claimed, built or taken away): the scene, the
        // materials panel and what can be heard.
        const auto refreshAfterVisit = [&]() {
            baseScene = ObjectRenderer::prepare( map, viewLevel );
            ObjectRenderer::addArmies( baseScene, map, viewLevel, viewLevel == heroLevel && !idle ? startingHero.row : -1, viewLevel == heroLevel && !idle ? startingHero.col : -1 );
            buildArrowScene( pendingPath );
            drawMaterials( true );
            sceneChanged = true;
            updateAmbientSounds();
        };
        // An object that leaves the map once visited (an ocean bottle, flotsam): off every level for
        // the rest of the game, and out of this screen's blocking and drawing now.
        const auto takeOffMap = [&]( const Visitable & visited ) {
            map.objects[visited.object].level = -1;
            for ( const TileCoord & cell : visited.cells ) {
                visitableAt.erase( cell );
                occupied.erase( cell );
                objectBlocked.erase( cell );
            }
        };
        constexpr std::array<const char *, H4Map::MATERIAL_COUNT> materialWords{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
        // "%i %s" - an amount and its material ("1000 gold", "5 gems"), FUN_0079CF30 / FUN_007503E0.
        const auto materialAmountText = [&]( const int32_t material, const int32_t amount ) {
            return std::to_string( amount ) + " " + materialWords[static_cast<size_t>( material )];
        };
        const auto replaceToken = []( std::string text, const std::string & token, const std::string & value ) {
            for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                text.replace( at, token.size(), value );
            return text;
        };
        // The resource and ownership objects (ADVENTURE_MAP.md 44): mines, veins, windmills and weekly
        // generators, signs, ocean bottles and flotsam. False for any other object.
        const auto visitResourceSite = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || heroPlayer >= kingdom.materials.size() )
                return false;
            const std::string & type = object.majorType;
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            const uint8_t player = heroPlayer;

            if ( type == "mine" ) {
                // heroes4.exe FUN_0079C7F0: a mine of the visitor's own is only its garrison (not in
                // the engine yet). Guards must be beaten first (FUN_0080EB70); otherwise
                // FUN_0079CF30 claims it, with miscellaneous.flag_mine, and says what it gives per day.
                const H4Map::MaterialSite site = H4Map::mineSite( object.name );
                if ( site.material < 0 || object.owner == player )
                    return true;
                static constexpr std::array<int32_t, H4Map::MATERIAL_COUNT> perDay{ 1000, 2, 2, 1, 1, 1, 1 }; // 0x0098CBB8
                const int32_t amount = perDay[static_cast<size_t>( site.material )];
                const std::string name = adventureObjectText( "mine", site.textKey, "name" );
                if ( !object.guards.empty() ) {
                    std::vector<std::string> stacks;
                    for ( const auto & [creature, count] : object.guards )
                        stacks.push_back( std::to_string( count ) + " " + creatureName( creature, count != 1 ) );
                    const std::string text
                        = replaceToken( replaceToken( adventureObjectText( "mine", "", "initial_guarded" ), "%object_name", name ), "%creatures", joinList( stacks ) );
                    std::cout << name << where << " (guarded): " << text << std::endl;
                    visitDialogSound = AudioId::NONE;
                    visitDialog = [name, text]() {
                        // ❓ Not yet: combat. Accepting the fight changes nothing until it exists.
                        if ( Game::askAdventureQuestion( name, text ) )
                            std::cout << "The fight for the " << name << " needs combat, which the engine does not have yet." << std::endl;
                    };
                    return true;
                }
                object.owner = player;
                std::string text = adventureObjectText( "mine", site.textKey, "initial" );
                if ( text.empty() )
                    text = adventureObjectText( "mine", "", "initial" );
                text = replaceToken( replaceToken( text, "%object_name", name ), "%material", materialAmountText( site.material, amount ) );
                std::cout << name << where << ": " << text << std::endl;
                const int32_t material = site.material;
                visitDialogSound = AudioId::NONE;
                visitDialog = [name, text, material, amount]() {
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_FLAG_MINE );
                    Game::showAdventureMessage( name, text, { { material, amount } } );
                };
                refreshAfterVisit();
                return true;
            }

            if ( type == "creature_dwelling" ) {
                // heroes4.exe FUN_0043CF10 / FUN_0043D8E0 (ADVENTURE_MAP.md 50): someone else's guarded
                // dwelling asks to fight its guards; an unguarded one becomes the visitor's - only an
                // army with a hero can claim it ("no_heroes") - then, with 14ths enough for one
                // creature, the recruit dialog (FUN_0043DEE0) hires into the visiting army; else
                // "Empty", or "no_room.dwelling" when the army has no slot for them.
                // ❓ Not yet: an ally's dwelling ("refused_ally" - no alliances in the engine).
                const int32_t creature = H4Map::dwellingCreature( object );
                if ( creature < 0 )
                    return true;
                if ( object.dwellingPopulation < 0 )
                    object.dwellingPopulation = 0;
                std::string name = adventureObjectText( "creature_dwelling", object.minorType, "name" );
                if ( name.empty() || object.minorType.empty() ) {
                    // A dwelling rolled from a random one keeps only its model: the name from that.
                    name = object.name.substr( object.name.find( '.' ) + 1 );
                    for ( size_t i = 0; i < name.size(); ++i )
                        if ( i == 0 || name[i - 1] == ' ' )
                            name[i] = static_cast<char>( std::toupper( static_cast<unsigned char>( name[i] ) ) );
                }
                const std::string creatures = creatureName( creature, true );
                // By value: the recruiting part runs later, after this visit returns.
                const auto fill = [name, creatures, replaceToken]( std::string text ) {
                    for ( const auto & [token, value] : { std::pair<const char *, std::string>{ "%creature_name", creatures }, { "%object_name", name }, { "%name", name } } )
                        text = replaceToken( text, token, value );
                    return text;
                };
                if ( object.owner != player && !object.guards.empty() ) {
                    std::vector<std::string> stacks;
                    for ( const auto & [guard, count] : object.guards )
                        stacks.push_back( std::to_string( count ) + " " + creatureName( guard, count != 1 ) );
                    const std::string text = replaceToken( fill( adventureObjectText( "creature_dwelling", "", "Guarded" ) ), "%creatures", joinList( stacks ) );
                    std::cout << name << where << " (guarded): " << text << std::endl;
                    visitDialogSound = AudioId::DIALOGUE_RECRUIT;
                    visitDialog = [name, text]() {
                        // ❓ Not yet: combat. Accepting the fight changes nothing until it exists.
                        if ( Game::askAdventureQuestion( name, text ) )
                            std::cout << "The fight for the " << name << " needs combat, which the engine does not have yet." << std::endl;
                    };
                    return true;
                }
                if ( object.owner != player ) {
                    const bool withHero = std::any_of( army.begin(), army.end(), []( const ArmySlotInfo & slot ) { return slot.hero; } );
                    if ( !withHero ) {
                        const std::string text = fill( adventureObjectText( "creature_dwelling", "", "no_heroes" ) );
                        std::cout << name << where << ": " << text << std::endl;
                        visitDialogSound = AudioId::DIALOGUE_RECRUIT;
                        visitDialog = [name, text]() { Game::showAdventureMessage( name, text, {} ); };
                        return true;
                    }
                    object.owner = player; // its flag turns the visitor's colour
                    refreshAfterVisit();
                }
                const size_t objectIndex = visited.object;
                visitDialogSound = AudioId::DIALOGUE_RECRUIT;
                visitDialog = [&map, &kingdom, &army, &drawArmyInfo, &refreshAfterVisit, name, fill, creature, objectIndex, player]() {
                    H4Map::PlacedObject & dwelling = map.objects[objectIndex];
                    const int32_t ready = dwelling.dwellingPopulation / 14;
                    if ( ready <= 0 ) {
                        Game::showAdventureMessage( name, fill( adventureObjectText( "creature_dwelling", "", "Empty" ) ), {} );
                        return;
                    }
                    // A slot that takes them: the one already holding that creature, else an empty one
                    // (FUN_0063FC50).
                    ArmySlotInfo * slot = nullptr;
                    for ( ArmySlotInfo & candidate : army )
                        if ( !candidate.hero && !candidate.empty() && candidate.creature == creature )
                            slot = &candidate;
                    for ( ArmySlotInfo & candidate : army )
                        if ( slot == nullptr && candidate.empty() )
                            slot = &candidate;
                    if ( slot == nullptr ) {
                        Game::showAdventureMessage( name, fill( "Unfortunately, you have no room in your army to add %creature_name." ), {} ); // no_room.dwelling
                        return;
                    }
                    // 🟡 The army's recruiting discount (FUN_00641CC0: skills, artifacts) is not in yet.
                    const int32_t hired = Game::showRecruitDialog( creature, ready, kingdom.materials[player] );
                    if ( hired <= 0 )
                        return;
                    dwelling.dwellingPopulation -= hired * 14;
                    if ( slot->empty() )
                        *slot = { false, creature, hired };
                    else
                        slot->count += hired;
                    std::cout << "Recruited " << hired << " " << creatureName( creature, hired != 1 ) << " at the " << name << std::endl;
                    refreshAfterVisit(); // the materials paid
                    drawArmyInfo( true );
                };
                std::cout << name << where << ": " << object.dwellingPopulation / 14 << " " << creatures << " ready" << std::endl;
                return true;
            }

            if ( type == "vein" ) {
                // heroes4.exe FUN_0079DCA0: the vein's "Initial" question; on Okay the cost (set by its
                // constructor FUN_0079DA70 from the vein's material) is paid and the vein becomes that
                // mine, owned by the visitor ("paid"), or the "insufficient.materials" text lists
                // what is missing.
                const H4Map::MaterialSite site = H4Map::veinSite( object.name );
                const std::string mineName = H4Map::mineOfVein( object.name );
                if ( site.material < 0 || mineName.empty() )
                    return true;
                Materials cost{};
                switch ( site.material ) {
                case H4Map::MATERIAL_GOLD:
                    cost = { 15000, 20, 20, 0, 0, 0, 0 };
                    break;
                case H4Map::MATERIAL_WOOD:
                case H4Map::MATERIAL_ORE:
                    cost = { 2500, 0, 0, 0, 0, 0, 0 };
                    break;
                case H4Map::MATERIAL_MERCURY:
                    cost = { 5000, 0, 0, 0, 0, 0, 0 };
                    break;
                default:
                    cost = { 4000, 10, 0, 0, 0, 0, 0 };
                    break;
                }
                const std::string name = adventureObjectText( "vein", site.textKey, "name" );
                const std::string question = adventureObjectText( "vein", site.textKey, "Initial" );
                std::cout << name << where << ": " << question << std::endl;
                const size_t objectIndex = visited.object;
                const char * textKey = site.textKey;
                visitDialogSound = AudioId::NONE;
                visitDialog = [&map, &kingdom, &refreshAfterVisit, name, question, cost, mineName, objectIndex, textKey, player]() {
                    if ( !Game::askAdventureQuestion( name, question ) )
                        return;
                    Materials & owned = kingdom.materials[player];
                    std::vector<std::pair<int32_t, int32_t>> missing;
                    std::vector<std::string> missingText;
                    for ( size_t material = 0; material < owned.size(); ++material ) {
                        if ( owned[material] >= cost[material] )
                            continue;
                        const int32_t short_ = cost[material] - owned[material];
                        missing.emplace_back( static_cast<int32_t>( material ), short_ );
                        missingText.push_back( std::to_string( short_ ) + " " + std::array<const char *, 7>{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" }[material] );
                    }
                    if ( !missing.empty() ) {
                        std::string text = adventureObjectText( "vein", textKey, "insufficient.materials" );
                        const size_t at = text.find( "%material_list" );
                        if ( at != std::string::npos )
                            text.replace( at, std::string( "%material_list" ).size(), joinList( missingText ) );
                        Game::showAdventureMessage( name, text, missing );
                        return;
                    }
                    for ( size_t material = 0; material < owned.size(); ++material )
                        owned[material] -= cost[material];
                    H4Map::PlacedObject & vein = map.objects[objectIndex];
                    vein.name = mineName;
                    vein.majorType = "mine";
                    vein.minorType = H4Map::mineSite( mineName ).textKey;
                    vein.owner = player;
                    refreshAfterVisit();
                    std::cout << name << " became " << mineName << std::endl;
                    Game::showAdventureMessage( name, adventureObjectText( "vein", textKey, "paid" ), {} );
                };
                return true;
            }

            if ( type == "windmill" || type == "weekly_material_generator" ) {
                // heroes4.exe FUN_00477F70 (windmill) / FUN_008CC130 (weekly generator): the visitor
                // becomes the owner; a waiting stock (days counter 0) is handed over with the
                // "Initial" text and the counter set to 7, otherwise the "empty" text. The windmill
                // plays dialogue.treasure; the generators play nothing.
                const bool windmill = type == "windmill";
                const H4Map::MaterialSite site = windmill ? H4Map::MaterialSite{ object.material, "" } : H4Map::weeklyGeneratorSite( object.name );
                const char * textType = windmill ? "Windmill" : "weekly_material_generator";
                const std::string name = windmill ? adventureObjectText( "Windmill", "", "name" ) : adventureObjectText( textType, site.textKey, "name" );
                object.owner = player;
                std::string text;
                std::vector<std::pair<int32_t, int32_t>> given;
                if ( object.stockDays == 0 && object.material >= 0 && object.materialAmount > 0 ) {
                    kingdom.materials[player][static_cast<size_t>( object.material )] += object.materialAmount;
                    given.emplace_back( object.material, object.materialAmount );
                    text = replaceToken( adventureObjectText( textType, site.textKey, "Initial" ), "%material", materialAmountText( object.material, object.materialAmount ) );
                    object.stockDays = 7;
                }
                else {
                    text = replaceToken( adventureObjectText( textType, site.textKey, "empty" ), "%material_name",
                                         site.material >= 0 ? materialWords[static_cast<size_t>( site.material )] : "gold" );
                    text = replaceToken( text, "%material", site.material >= 0 ? materialWords[static_cast<size_t>( site.material )] : "gold" );
                }
                std::cout << name << where << ": " << text << std::endl;
                visitDialogSound = windmill ? AudioId::DIALOGUE_TREASURE : AudioId::NONE;
                visitDialog = [name, text, given]() { Game::showAdventureMessage( name, text, given ); };
                refreshAfterVisit();
                return true;
            }

            if ( type == "sign" || type == "ocean_bottle" ) {
                // heroes4.exe FUN_0046DB80: the map's own text for it, with dialogue.sign; an ocean
                // bottle (FUN_004677E0) then leaves the map.
                const std::string name = adventureObjectText( type, "", "name" );
                const std::string text = object.message;
                std::cout << name << where << ": " << text << std::endl;
                visitDialogSound = AudioId::DIALOGUE_SIGN;
                visitDialog = [name, text]() { Game::showAdventureMessage( name, text, {} ); };
                if ( type == "ocean_bottle" ) {
                    takeOffMap( visited );
                    refreshAfterVisit();
                }
                return true;
            }

            if ( type == "flotsam" ) {
                // heroes4.exe FUN_0071B1E0: its gold and wood go to the visitor, the "Initial" text
                // lists them over their icons, dialogue.treasure plays, and the flotsam leaves.
                std::vector<std::pair<int32_t, int32_t>> given;
                std::vector<std::string> list;
                for ( int32_t material = H4Map::MATERIAL_GEMS; material >= H4Map::MATERIAL_GOLD; --material ) {
                    const int32_t amount = object.contents[static_cast<size_t>( material )];
                    if ( amount <= 0 )
                        continue;
                    kingdom.materials[player][static_cast<size_t>( material )] += amount;
                    given.insert( given.begin(), std::make_pair( material, amount ) );
                    list.push_back( materialAmountText( material, amount ) );
                }
                const std::string name = adventureObjectText( "flotsam", "", "name" );
                const std::string text = list.empty() ? adventureObjectText( "flotsam", "", "Initial.nothing" )
                                                      : replaceToken( adventureObjectText( "flotsam", "", "Initial" ), "%material_list", joinList( list ) );
                std::cout << name << where << ": " << text << std::endl;
                visitDialogSound = AudioId::DIALOGUE_TREASURE;
                visitDialog = [name, text, given]() { Game::showAdventureMessage( name, text, given ); };
                takeOffMap( visited );
                refreshAfterVisit();
                return true;
            }

            if ( type == "lighthouse" ) {
                // t_lighthouse, visit FUN_0075BF60 (ADVENTURE_MAP.md 56b): one of the visitor's own
                // says "Empty"; an army with no living hero (FUN_0063FA40) "no_heroes"; otherwise
                // vtable +0xB4 (FUN_0075C450) makes it the visitor's - its flag, and the owners'
                // lighthouse counts (player +0x104) moved - with "Initial". No sound. ❓ Not yet:
                // "refused_ally" (no alliances) and the count's effect on boats (no boats).
                const std::string name = adventureObjectText( "lighthouse", "", "name" );
                std::string keyword = "Initial";
                if ( object.owner == player )
                    keyword = "Empty";
                else if ( playingArmy || std::none_of( army.begin(), army.end(), []( const ArmySlotInfo & slot ) { return slot.hero; } ) )
                    keyword = "no_heroes";
                else
                    object.owner = player;
                const std::string text = replaceToken( adventureObjectText( "lighthouse", "", keyword ), "%object_name", name );
                std::cout << name << where << ": " << text << std::endl;
                visitDialogSound = AudioId::NONE;
                visitDialog = [name, text]() { Game::showAdventureMessage( name, text, {} ); };
                if ( keyword == "Initial" )
                    refreshAfterVisit();
                return true;
            }
            return false;
        };
        // The played hero's record starts from what the map gives it: its level's experience and the
        // editor's bonuses. 🟡 The bonuses are taken as t_hero's +0x18 / +0x20 / +0x28 / +0x2C.
        if ( heroPlayer < kingdom.heroes.size() && !kingdom.heroes[heroPlayer].started ) {
            Kingdom::HeroState & hero = kingdom.heroes[heroPlayer];
            hero.started = true;
            hero.experience = std::max( hero.experience, experienceForLevel( startingHero.startLevel ) );
            hero.damage += startingHero.attackBonus;
            hero.defense += startingHero.defenseBonus;
            hero.speed += startingHero.speedBonus;
            hero.spellPoints += startingHero.spellPointsBonus;
        }
        if ( heroPlayer < kingdom.heroes.size() && !playingArmy && !kingdom.heroes[heroPlayer].skillsSet ) {
            kingdom.heroes[heroPlayer].skills = startingSkills( startingHero );
            kingdom.heroes[heroPlayer].skillsSet = true;
        }
        if ( startedAboard )
            kingdom.heroes[heroPlayer].movement = kingdom.heroes[heroPlayer].dailySea();
        easedTerrainMask = !playingArmy && heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].terrainEaseMask() : 0;
        // The hero boosters (ADVENTURE_MAP.md 45): Learning Stone, Arena, Training Grounds, Mercenary
        // Camp, Dream Teacher, the magic gems and the Tree of Knowledge. False for any other object.
        const auto visitHeroBooster = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || heroPlayer >= kingdom.heroes.size() )
                return false;
            // An army without a hero gets nothing from them (the visit is spent: nothing else may
            // take the object). 🟡 The original's message for it is not traced.
            if ( playingArmy ) {
                static constexpr std::array<const char *, 8> heroOnly{ "academy", "arena", "training_grounds", "mercenary_camp", "magic_gem", "tree_of_knowledge",
                                                                     "learning_stone", "dream_teacher" };
                for ( const char * type : heroOnly )
                    if ( object.majorType == type ) {
                        std::cout << object.name << ": an army without a hero cannot use it." << std::endl;
                        return true;
                    }
            }
            const std::string & type = object.majorType;
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            const uint8_t player = heroPlayer;
            Kingdom::HeroState & hero = kingdom.heroes[player];
            // The hero's name and pronouns in a text (%hero_name, %he, %his, %him, %himself).
            // H4HeroGender: 0 female, 1 male.
            const bool female = startingHero.gender == 0;
            const auto heroText = [&]( std::string text ) {
                const std::string name = heroDisplayName( startingHero, map.gameSeed );
                for ( const auto & [token, value] : std::vector<std::pair<std::string, std::string>>{ { "%hero_names", name },
                                                                                                     { "%Hero_names", name },
                                                                                                     { "%hero_name", name },
                                                                                                     { "%Hero_name", name },
                                                                                                     { "%himself", female ? "herself" : "himself" },
                                                                                                     { "%him", female ? "her" : "him" },
                                                                                                     { "%His", female ? "Her" : "His" },
                                                                                                     { "%his", female ? "her" : "his" },
                                                                                                     { "%he", female ? "she" : "he" } } )
                    text = replaceToken( text, token, value );
                return text;
            };
            const int32_t maxExperience = experienceForLevel( 70 );

            // heroes4.exe FUN_00849520, shared by these four and the Dream Teacher: every hero in the
            // army who has not used this object gets its effect (vtable +0xBC) and is marked; the
            // message is "one_hero" / "several_heroes", else "visited", or "heroes_full" when the
            // object gives experience and every hero is at the top (+0xB8, FUN_0072C3A0). No sound.
            struct Booster
            {
                const char * type;
                const char * icon;
                const char * caption; // strings.text "<stat>.dialog"
                bool experience;
            };
            static constexpr std::array<Booster, 5> boosters{ { { "academy", "experience", "experience", true },
                                                                { "arena", "melee_defense", "Melee Defense", false },
                                                                { "training_grounds", "melee_attack", "damage", false },
                                                                { "mercenary_camp", "speed", "speed", false },
                                                                { "sphinx", "experience", "experience", true } } };
            for ( const Booster & booster : boosters ) {
                if ( type != booster.type )
                    continue;
                const std::string name = adventureObjectText( type, "", "name" );
                std::string text;
                std::vector<Game::AdventureStat> stats;
                if ( hero.visited.count( visited.object ) != 0 ) {
                    text = adventureObjectText( type, "", "visited" );
                }
                else if ( booster.experience && hero.experience >= maxExperience ) {
                    text = adventureObjectText( type, "", "heroes_full" );
                }
                else {
                    int32_t amount = 0;
                    if ( type == "academy" ) {
                        amount = 1000; // FUN_0041A4F0
                        hero.experience += amount;
                    }
                    else if ( type == "arena" ) {
                        amount = 3; // FUN_0042F150
                        hero.defense += amount;
                    }
                    else if ( type == "training_grounds" ) {
                        amount = 3; // FUN_00474760
                        hero.damage += amount;
                    }
                    else if ( type == "mercenary_camp" ) {
                        amount = 1; // FUN_004482D0
                        hero.speed += amount;
                    }
                    else {
                        // FUN_0046E470: each Dream Teacher gives more than the one before.
                        ++hero.dreamTeacherVisits;
                        amount = hero.dreamTeacherVisits * 500;
                        hero.experience += amount;
                    }
                    hero.visited.insert( visited.object );
                    text = heroText( adventureObjectText( type, "", "one_hero" ) );
                    stats.push_back( { booster.icon, amount, booster.caption } );
                }
                std::cout << name << where << ": " << text << " (experience " << hero.experience << ", level " << levelOfExperience( hero.experience ) << ", damage +"
                          << hero.damage << ", defense +" << hero.defense << ", speed +" << hero.speed << ")" << std::endl;
                visitDialogSound = AudioId::NONE;
                visitDialog = [name, text, stats]() { Game::showAdventureStatMessage( name, text, stats ); };
                return true;
            }

            if ( type == "magic_gem" ) {
                // heroes4.exe FUN_004453D0: a human picks the hero who takes it (t_dialog_magic_gem; the
                // engine has one hero), dialogue.power_up plays, FUN_006BFFE0 gives the boost and
                // the gem leaves the map. The Ruby's message shows +3 damage although it gives +6
                // (FUN_0055BBD0(3)) - reproduced.
                std::string lowerName = object.name;
                std::transform( lowerName.begin(), lowerName.end(), lowerName.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                const char * key = nullptr;
                Game::AdventureStat stat;
                if ( lowerName.find( "opal" ) != std::string::npos ) {
                    key = "opal_of_magic";
                    hero.spellPoints += 6;
                    stat = { "spell_points", 6, "spell points" };
                }
                else if ( lowerName.find( "sapphire" ) != std::string::npos ) {
                    key = "sapphire_of_health";
                    hero.defense += 6;
                    stat = { "melee_defense", 6, "Melee Defense" };
                }
                else if ( lowerName.find( "ruby" ) != std::string::npos ) {
                    key = "ruby_of_offense";
                    hero.damage += 6;
                    stat = { "melee_attack", 3, "damage" };
                }
                else if ( lowerName.find( "emerald" ) != std::string::npos ) {
                    key = "emerald_of_speed";
                    hero.speed += 2;
                    stat = { "speed", 2, "speed" };
                }
                if ( key == nullptr )
                    return true;
                const std::string name = adventureObjectText( "magic_gem", key, "name" );
                const std::string text = heroText( adventureObjectText( "magic_gem", key, "Initial" ) );
                std::cout << name << where << ": " << text << " (damage +" << hero.damage << ", defense +" << hero.defense << ", speed +" << hero.speed
                          << ", spell points +" << hero.spellPoints << ")" << std::endl;
                visitDialogSound = AudioId::DIALOGUE_POWER_UP;
                visitDialog = [name, text, stat]() { Game::showAdventureStatMessage( name, text, { stat } ); };
                takeOffMap( visited );
                refreshAfterVisit();
                return true;
            }

            if ( type == "tree_of_knowledge" ) {
                // heroes4.exe FUN_00475BD0: dialogue.experience plays; a hero who has not used this
                // tree and can still rise is offered one level for its price (+0x4C, one draw at game
                // start: 2500 gold or 5 gems, FUN_00476DF0), else the "Empty" text. Paying buries the
                // price and the hero reaches the next level ("Paid"). ❓ Not yet: the level-up's
                // skill choice.
                const std::string name = adventureObjectText( "tree_of_knowledge", "", "name" );
                visitDialogSound = AudioId::DIALOGUE_EXPERIENCE;
                const int32_t level = levelOfExperience( hero.experience );
                if ( hero.visited.count( visited.object ) != 0 || level >= 70 ) {
                    const std::string text = adventureObjectText( "tree_of_knowledge", "", level >= 70 ? "heroes_full" : "Empty" );
                    std::cout << name << where << ": " << text << std::endl;
                    visitDialog = [name, text]() { Game::showAdventureMessage( name, text, {} ); };
                    return true;
                }
                const int32_t material = object.material >= 0 ? object.material : H4Map::MATERIAL_GOLD;
                const int32_t price = object.materialAmount > 0 ? object.materialAmount : 2500;
                const std::string priceText = materialAmountText( material, price );
                const std::string question = replaceToken( adventureObjectText( "tree_of_knowledge", "", "Initial" ), "%material", priceText );
                std::cout << name << where << ": " << question << std::endl;
                const size_t objectIndex = visited.object;
                visitDialog = [&kingdom, &drawMaterials, name, question, priceText, material, price, player, objectIndex, level]() {
                    if ( !Game::askAdventureQuestion( name, question, { { material, price } } ) )
                        return;
                    Kingdom::HeroState & buyer = kingdom.heroes[player];
                    int32_t & owned = kingdom.materials[player][static_cast<size_t>( material )];
                    if ( owned < price ) {
                        std::cout << "Tree of Knowledge: " << priceText << " needed, " << owned << " owned" << std::endl;
                        return;
                    }
                    owned -= price;
                    const int32_t gained = experienceForLevel( level + 1 ) - buyer.experience;
                    buyer.experience += gained;
                    buyer.visited.insert( objectIndex );
                    drawMaterials( true );
                    std::string paid = adventureObjectText( "tree_of_knowledge", "", "Paid" );
                    const size_t at = paid.find( "%material" );
                    if ( at != std::string::npos )
                        paid.replace( at, std::string( "%material" ).size(), priceText );
                    std::cout << "Tree of Knowledge: level " << level + 1 << ", experience " << buyer.experience << std::endl;
                    Game::showAdventureStatMessage( name, paid, { { "experience", gained, "experience" } } );
                };
                return true;
            }
            return false;
        };
        // Luck, morale, fountains, mana sources, movement boosters, the Sacred Fountain and temples
        // (ADVENTURE_MAP.md 52). False for any other object.
        const auto visitBonusSite = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || heroPlayer >= kingdom.heroes.size() )
                return false;
            const std::string & type = object.majorType;
            const std::string & minor = object.minorType;
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            Kingdom::HeroState & state = kingdom.heroes[heroPlayer];
            // The object's type key (t_adv_object type +0x48): one bonus per type, not per object.
            const std::string source = minor.empty() ? type : type + "." + minor;
            std::string name = objectTextFor( type, minor, "name" );
            if ( name.empty() )
                name = object.name.substr( object.name.find( '.' ) + 1 );
            const auto heroText = [&]( std::string text ) {
                const bool female = startingHero.gender == 0;
                const std::string heroName = heroDisplayName( startingHero, map.gameSeed );
                for ( const auto & [token, value] : std::vector<std::pair<std::string, std::string>>{ { "%hero_names", heroName },
                                                                                                     { "%hero_name", heroName },
                                                                                                     { "%Hero_name", heroName },
                                                                                                     { "%himself", female ? "herself" : "himself" },
                                                                                                     { "%him", female ? "her" : "him" },
                                                                                                     { "%His", female ? "Her" : "His" },
                                                                                                     { "%his", female ? "her" : "his" },
                                                                                                     { "%he", female ? "she" : "he" },
                                                                                                     { "%object_name", name } } ) {
                    for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                        text.replace( at, token.size(), value );
                }
                return text;
            };
            const bool hasHero = !playingArmy && std::any_of( army.begin(), army.end(), []( const ArmySlotInfo & slot ) { return slot.hero; } );

            // Luck and morale objects: t_luck_object / t_morale_object / t_adv_idol_of_fortune /
            // t_adv_blattner_stone, all visited by FUN_0075DBE0. Every army member without this type's
            // bonus gets it (vtable +0xB4 -> FUN_006518F0); "initial" when someone did, else "empty",
            // with the bonus icons (+0xB8), sound 6 (dialogue.luck) - also for the morale ones.
            // Amounts: the registrations at 0x0075D79C.. (ADVENTURE_MAP.md 51).
            struct LuckObject
            {
                const char * type;
                const char * minor;
                int32_t luck;
                int32_t morale;
            };
            static constexpr std::array<LuckObject, 10> luckObjects{ { { "oyster", "", 1, 0 },
                                                                       { "clover_field", "", 1, 0 },
                                                                       { "dolphin_school", "", 2, 0 },
                                                                       { "faerie_ring", "", 1, 0 },
                                                                       { "fountain", "fountain_of_fortune", 1, 0 },
                                                                       { "rainbow", "", 2, 0 },
                                                                       { "buoy", "", 0, 1 },
                                                                       { "fountain", "fountain_of_youth", 0, 1 },
                                                                       { "blattner_stone", "", 1, 1 },
                                                                       { "idol_of_fortune", "", 1, 1 } } };
            for ( const LuckObject & entry : luckObjects ) {
                if ( type != entry.type || ( entry.minor[0] != '\0' && minor != entry.minor ) )
                    continue;
                int32_t luck = entry.luck;
                int32_t morale = entry.morale;
                if ( type == "idol_of_fortune" ) {
                    // FUN_0075E650: one global-LCG draw per visit, bit 0 of (s >> 16): 1 luck, 0 morale.
                    // 🟡 The engine's own random numbers stand in for the game LCG here.
                    const bool lucky = ( pickUpSoundRandom() & 1u ) == 1u;
                    luck = lucky ? 1 : 0;
                    morale = lucky ? 0 : 1;
                }
                bool gained = false;
                for ( ArmySlotInfo & slot : army ) {
                    if ( slot.empty() || slot.hasBonusFrom( source ) )
                        continue;
                    if ( morale != 0 )
                        slot.bonuses.push_back( { 1, morale, source } );
                    if ( luck != 0 )
                        slot.bonuses.push_back( { 0, luck, source } );
                    gained = true;
                }
                std::vector<Game::AdventureStat> stats;
                if ( gained ) {
                    if ( morale != 0 )
                        stats.push_back( Game::moraleStat( morale ) );
                    if ( luck != 0 )
                        stats.push_back( Game::luckStat( luck ) );
                }
                const std::string text = heroText( objectTextFor( type, minor, gained ? "initial" : "empty" ) );
                std::cout << name << where << ": " << text << " (luck +" << luck << ", morale +" << morale << ( gained ? "" : ", already had it" ) << ")" << std::endl;
                visitDialogSound = AudioId::DIALOGUE_LUCK;
                visitDialog = [name, text, stats]() { Game::showAdventureStatMessage( name, text, stats ); };
                drawArmyInfo( true );
                return true;
            }

            if ( type == "fountain" ) {
                // t_adv_fountain, visit FUN_00441950, by minor type: 0 Fountain of Strength (effect
                // 0x99, "+20% damage"), 1 Spring of Speed (0x92, "+2 speed"), 2 Fountain of Vigor
                // (0x39, "+20% hit points"), 3 Pool of Power (0x99 and 0x39). Each living hero gets it
                // until the next battle (vtable +0xE4); "no_heroes" without a hero, "empty" when every
                // hero had it, else "initial" with the icons. Sound 8 (dialogue.mana).
                std::vector<int32_t> effects;
                std::vector<Game::AdventureStat> icons;
                if ( minor == "fountain_of_strength" || minor == "pool_of_power" ) {
                    effects.push_back( 0x99 );
                    icons.push_back( { "damage", 20, "damage", "+20% damage" } );
                }
                if ( minor == "fountain_of_vigor" || minor == "pool_of_power" ) {
                    effects.push_back( 0x39 );
                    icons.push_back( { "hit_points", 20, "hit points", "+20% hit points" } );
                }
                if ( minor == "spring_of_speed" ) {
                    effects.push_back( 0x92 );
                    icons.push_back( { "speed", 2, "speed" } );
                }
                if ( effects.empty() )
                    return true; // the fountains the original has no class for (❓ fountain_of_life and the others)
                bool gained = false;
                if ( hasHero ) {
                    for ( const int32_t effect : effects )
                        gained = state.fountainEffects.insert( effect ).second || gained;
                }
                const std::string text = heroText( objectTextFor( type, minor, !hasHero ? "no_heroes" : gained ? "initial" : "empty" ) );
                std::cout << name << where << ": " << text << std::endl;
                const std::vector<Game::AdventureStat> stats = gained ? icons : std::vector<Game::AdventureStat>{};
                visitDialogSound = AudioId::DIALOGUE_MANA;
                visitDialog = [name, text, stats]() { Game::showAdventureStatMessage( name, text, stats ); };
                return true;
            }

            if ( type == "movement_booster" ) {
                // t_adv_move_booster, visit FUN_00448950: vtable +0xB4 (FUN_00448BE0) gives the amount
                // and days by minor type - Stables 500 for 7 days, Oasis 1000 for 1, Trough 750 for 1,
                // Rally Flag 100 for 28. FUN_00641FC0: every member without this type's effect gets the
                // amount now (movement +0x70) and the timed effect (kind 5); one that has it only has
                // its days raised to the full count (FUN_00651E90). "initial" when anything changed,
                // else "empty"; the movement icon shows amount / 100. Sound 0x0F (dialogue.power_up).
                static const std::map<std::string, std::pair<int32_t, int32_t>> boosts{
                    { "stables", { 500, 7 } }, { "oasis", { 1000, 1 } }, { "watering_hole", { 750, 1 } }, { "rally_flag", { 100, 28 } } };
                const auto boost = boosts.find( minor );
                if ( boost == boosts.end() )
                    return true;
                const auto [amount, days] = boost->second;
                bool changed = false;
                const auto running = std::find_if( state.movementBonuses.begin(), state.movementBonuses.end(),
                                                   [&source]( const Kingdom::HeroState::TimedBonus & bonus ) { return bonus.source == source; } );
                if ( running == state.movementBonuses.end() ) {
                    state.movement += amount;
                    state.movementBonuses.push_back( { amount, days, source } );
                    changed = true;
                }
                else if ( days > running->days ) {
                    running->days = days;
                    changed = true;
                }
                const std::string text = heroText( objectTextFor( type, minor, changed ? "initial" : "empty" ) );
                std::cout << name << where << ": " << text << " (movement " << state.movement << ", " << state.movementBonuses.size() << " boosts)" << std::endl;
                std::vector<Game::AdventureStat> stats;
                if ( changed )
                    stats.push_back( { "movement", amount / 100, "movement" } );
                visitDialogSound = AudioId::DIALOGUE_POWER_UP;
                visitDialog = [name, text, stats]() { Game::showAdventureStatMessage( name, text, stats ); };
                drawArmyInfo( true );
                buildArrowScene( pendingPath.empty() ? shownPath : pendingPath ); // more of the path is reachable today
                return true;
            }

            if ( type == "pathfinder" ) {
                // t_adv_pathfinder, visit FUN_00448EA0: by minor type the terrain its mounts cross at
                // the plain cost - Brimstone Lodge lava, Winter Lodge snow, Desert Hut sand, Barbarian's
                // Camp rough, Wet Log Inn swamp (effect kinds 11, 12, 13, 9, 10: FUN_00651E90(kind, 1,
                // key, 7) on every member) - for 7 days, then the movement booster's FUN_00448610 with
                // 200 for 7 days ("initial" / "empty", the movement icon, dialogue.power_up).
                static const std::map<std::string, int32_t> terrains{
                    { "brimstone_lodge", 4 }, { "winter_lodge", 5 }, { "desert_hut", 6 }, { "barbarians_camp", 2 }, { "wet_log_inn", 3 } };
                std::string key = minor;
                if ( terrains.count( key ) == 0 ) {
                    std::string lower = object.name;
                    std::transform( lower.begin(), lower.end(), lower.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    for ( const auto & [candidate, terrain] : terrains )
                        if ( lower.find( candidate.substr( 0, candidate.find( '_' ) ) ) != std::string::npos )
                            key = candidate;
                }
                const auto terrain = terrains.find( key );
                if ( terrain == terrains.end() )
                    return true;
                int32_t & days = state.terrainEase[terrain->second];
                days = std::max( days, 7 );
                bool changed = false;
                const std::string boostSource = "pathfinder." + key;
                const auto running = std::find_if( state.movementBonuses.begin(), state.movementBonuses.end(),
                                                   [&boostSource]( const Kingdom::HeroState::TimedBonus & bonus ) { return bonus.source == boostSource; } );
                if ( running == state.movementBonuses.end() ) {
                    state.movement += 200;
                    state.movementBonuses.push_back( { 200, 7, boostSource } );
                    changed = true;
                }
                else if ( running->days < 7 ) {
                    running->days = 7;
                    changed = true;
                }
                easedTerrainMask = !playingArmy ? state.terrainEaseMask() : 0;
                const std::string text = heroText( adventureObjectText( "pathfinder", key, changed ? "initial" : "empty" ) );
                std::cout << adventureObjectText( "pathfinder", key, "name" ) << where << ": " << text << std::endl;
                const std::string title = adventureObjectText( "pathfinder", key, "name" );
                std::vector<Game::AdventureStat> stats;
                if ( changed )
                    stats.push_back( { "movement", 2, "movement" } );
                visitDialogSound = AudioId::DIALOGUE_POWER_UP;
                visitDialog = [title, text, stats]() { Game::showAdventureStatMessage( title, text, stats ); };
                drawArmyInfo( true );
                buildArrowScene( pendingPath.empty() ? shownPath : pendingPath );
                return true;
            }

            if ( type == "mana_recharger" && minor != "mana_vortex" ) {
                // t_mana_source, visit FUN_00778DC0. Its share by minor type (the table at 0x0098BC58):
                // Magic Well 35%, Fountain of Magic 50%, Magician's Pool 65%, Lake of the Scarlet Swan
                // 80%, Magic Spring 100%. A living hero whose day's share (+0x7E8) is below it gains
                // (share - taken) x maximum / 100 spell points, capped at the maximum, and the share
                // taken grows by what it gained. "no_heroes", "initial" (%percentage) with each
                // refreshed hero's spell points, else "full". Sound 8 (dialogue.mana).
                static const std::map<std::string, int32_t> shares{
                    { "magic_well", 35 }, { "fountain_of_magic", 50 }, { "magicians_pool", 65 }, { "scarlet_swan_lake", 80 }, { "magic_spring", 100 } };
                const auto share = shares.find( minor );
                const int32_t percent = share != shares.end() ? share->second : 35;
                int32_t gained = 0;
                if ( hasHero && state.manaRestoredPercent < percent ) {
                    const int32_t maximum = state.maxSpellPoints();
                    const int32_t current = state.currentSpellPoints();
                    gained = std::min( ( percent - state.manaRestoredPercent ) * maximum / 100, maximum - current );
                    if ( gained > 0 ) {
                        state.spellPointsLeft = current + gained;
                        state.manaRestoredPercent += gained * 100 / std::max( 1, maximum );
                    }
                }
                std::string text = objectTextFor( type, minor, !hasHero ? "no_heroes" : gained > 0 ? "initial" : "full" );
                text = heroText( text );
                for ( size_t at = text.find( "%percentage" ); at != std::string::npos; at = text.find( "%percentage" ) )
                    text.replace( at, std::string( "%percentage" ).size(), std::to_string( percent ) + "%" );
                std::cout << name << where << ": " << text << " (spell points " << state.currentSpellPoints() << " / " << state.maxSpellPoints() << ")" << std::endl;
                std::vector<Game::AdventureStat> stats;
                if ( gained > 0 )
                    stats.push_back( { "spell_points", gained, "spell points" } );
                visitDialogSound = AudioId::DIALOGUE_MANA;
                visitDialog = [name, text, stats]() { Game::showAdventureStatMessage( name, text, stats ); };
                drawArmyInfo( true );
                return true;
            }

            if ( type == "mana_recharger" ) {
                // t_adv_mana_vortex, visit FUN_00445BF0, its days counter at +0x48 (daily FUN_00446690
                // counts it down; object.stockDays here). While it runs: "help_empty". Otherwise a hero
                // below twice its maximum is offered to have it doubled ("Initial"; the original lets
                // a human pick among such heroes, FUN_006C1BA0); taking it doubles the spell points
                // (FUN_004BB0F0), "Accepted", and the counter becomes 7. Else "empty", or "no_heroes".
                // Sound 8 (dialogue.mana).
                visitDialogSound = AudioId::DIALOGUE_MANA;
                if ( object.stockDays > 0 ) {
                    const std::string text = heroText( objectTextFor( type, minor, "help_empty" ) );
                    std::cout << name << where << ": " << text << std::endl;
                    visitDialog = [name, text]() { Game::showAdventureMessage( name, text, {} ); };
                    return true;
                }
                if ( !hasHero || state.currentSpellPoints() >= 2 * state.maxSpellPoints() ) {
                    const std::string text = heroText( objectTextFor( type, minor, !hasHero ? "no_heroes" : "empty" ) );
                    std::cout << name << where << ": " << text << std::endl;
                    visitDialog = [name, text]() { Game::showAdventureMessage( name, text, {} ); };
                    return true;
                }
                const std::string question = heroText( objectTextFor( type, minor, "Initial" ) );
                const std::string accepted = heroText( objectTextFor( type, minor, "Accepted" ) );
                std::cout << name << where << ": " << question << std::endl;
                const size_t objectIndex = visited.object;
                const uint8_t player = heroPlayer;
                visitDialog = [&kingdom, &map, &drawArmyInfo, name, question, accepted, objectIndex, player]() {
                    Kingdom::HeroState & hero = kingdom.heroes[player];
                    if ( !Game::askAdventureStatQuestion( name, question, { { "spell_points", 2 * hero.maxSpellPoints() - hero.currentSpellPoints(), "spell points" } } ) )
                        return;
                    const int32_t before = hero.currentSpellPoints();
                    hero.spellPointsLeft = 2 * hero.maxSpellPoints();
                    map.objects[objectIndex].stockDays = 7;
                    std::cout << name << ": spell points " << before << " -> " << hero.spellPointsLeft << std::endl;
                    drawArmyInfo( true );
                    Game::showAdventureMessage( name, accepted, {} );
                };
                return true;
            }

            if ( type == "sacred_grove" ) {
                // t_adv_sacred_fountain: the shared booster visit FUN_00849520 (ADVENTURE_MAP.md 45) with
                // effect +0xBC = FUN_00468AD0 -> FUN_006BFFA0(hero, 3): +3 spell points (🟡 raised
                // like the Opal's: the maximum, and the current points by as much), icon
                // "spell_points" 3 (FUN_00468980). Once per hero. No sound.
                std::string text;
                std::vector<Game::AdventureStat> stats;
                if ( !hasHero )
                    text = objectTextFor( type, "", "no_heroes" );
                else if ( state.visited.count( visited.object ) != 0 )
                    text = objectTextFor( type, "", "visited" );
                else {
                    const int32_t before = state.currentSpellPoints();
                    state.spellPoints += 3;
                    state.spellPointsLeft = std::min( state.maxSpellPoints(), before + 3 );
                    state.visited.insert( visited.object );
                    text = objectTextFor( type, "", "one_hero" );
                    stats.push_back( { "spell_points", 3, "spell points" } );
                }
                text = heroText( text );
                std::cout << name << where << ": " << text << " (spell points " << state.currentSpellPoints() << " / " << state.maxSpellPoints() << ")" << std::endl;
                visitDialogSound = AudioId::NONE;
                visitDialog = [name, text, stats]() { Game::showAdventureStatMessage( name, text, stats ); };
                drawArmyInfo( true );
                return true;
            }

            if ( type == "temple" ) {
                // t_adv_temple, visit FUN_004727E0; the temple's alignment is its minor type. Every
                // member without this temple type's bonus that is not undead (ability 0x2A) or
                // mechanical (0x4D) prays: the same alignment +2 morale, a neighbouring one +1
                // (FUN_0051ECF0 0 / 1, FUN_00472D70). "pray.negative" when no member is of a friendly
                // alignment, "pray.positive" when someone gained, else "pray.empty". Sound 0x0B
                // (dialogue.morale). A hero's alignment is its class's (the class pairs of heroClassNames).
                const int32_t templeAlignment = alignmentOfName( minor );
                if ( templeAlignment < 0 )
                    return true;
                bool friendly = false;
                std::set<int32_t> gainedAmounts;
                for ( ArmySlotInfo & slot : army ) {
                    if ( slot.empty() )
                        continue;
                    int32_t alignment = -1;
                    bool soulless = false;
                    if ( slot.hero ) {
                        const H4Map::Hero & rider = slot.heroIndex >= 0 && static_cast<size_t>( slot.heroIndex ) < map.heroes.size()
                                                        ? map.heroes[static_cast<size_t>( slot.heroIndex )]
                                                        : startingHero;
                        alignment = std::min<int32_t>( rider.mainClass / 2, 5 );
                    }
                    else {
                        if ( const std::vector<std::string> * row = creatureRow( slot.creature ); row != nullptr && row->size() > 6 )
                            alignment = alignmentOfName( ( *row )[6] );
                        for ( const char * ability : creatureAbilities( slot.creature ) )
                            soulless = soulless || std::string( ability ) == "undead" || std::string( ability ) == "mechanical";
                    }
                    if ( alignment < 0 )
                        continue;
                    const int32_t relation = alignmentRelation( alignment, templeAlignment );
                    if ( relation > 1 )
                        continue;
                    friendly = true;
                    if ( soulless || slot.hasBonusFrom( source ) )
                        continue;
                    const int32_t amount = relation == 0 ? 2 : 1;
                    slot.bonuses.push_back( { 1, amount, source } );
                    gainedAmounts.insert( amount );
                }
                const char * key = !friendly ? "pray.negative" : !gainedAmounts.empty() ? "pray.positive" : "pray.empty";
                const std::string text = heroText( objectTextFor( type, minor, key ) );
                std::vector<Game::AdventureStat> stats;
                for ( auto amount = gainedAmounts.rbegin(); amount != gainedAmounts.rend(); ++amount )
                    stats.push_back( Game::moraleStat( *amount ) );
                std::cout << name << where << ": " << text << std::endl;
                visitDialogSound = AudioId::DIALOGUE_MORALE;
                visitDialog = [name, text, stats]() { Game::showAdventureStatMessage( name, text, stats ); };
                drawArmyInfo( true );
                return true;
            }
            return false;
        };
        // Portals, one-way portals, tunnels, keymaster tents, border gates and border guards
        // (ADVENTURE_MAP.md 53). False for any other object.
        const auto visitTravelSite = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || heroPlayer >= kingdom.heroes.size() )
                return false;
            const std::string & type = object.majorType;
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            const uint8_t player = heroPlayer;

            // Where an army can come out of an object: in front of one of its entrances, on land, not
            // on an object's blocked cell, not on another army (FUN_004F9EA0). Empty when every
            // entrance is taken; `blocker` then says whether an army stands there.
            const auto landingTile = [&]( const size_t objectIndex, bool & armyInTheWay, const bool water = false ) -> std::optional<TileCoord> {
                armyInTheWay = false;
                const H4Map::PlacedObject & target = map.objects[objectIndex];
                const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( target.name ) );
                if ( model == nullptr || target.level < 0 || target.level >= static_cast<int32_t>( map.levels.size() ) )
                    return std::nullopt;
                const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( target.level )];
                const auto blockedByObject = [&]( const TileCoord & tile ) {
                    if ( target.level == viewLevel )
                        return objectBlocked.count( tile ) != 0;
                    for ( const H4Map::PlacedObject & other : map.objects ) {
                        if ( other.level != target.level )
                            continue;
                        const AdvObject::Model * m = AdvObject::model( AdvObject::resourceName( other.name ) );
                        if ( m == nullptr )
                            continue;
                        const int32_t dx = tile.row - ( other.row + 1 ), dy = tile.col - ( other.col + 1 );
                        if ( dx >= 0 && dy >= 0 && dx < m->footprintHeight && dy < m->footprintWidth && m->blocksCell( dx, dy ) )
                            return true;
                    }
                    return false;
                };
                const auto armyThere = [&]( const TileCoord & tile ) {
                    for ( const H4Map::Hero & hero : map.heroes )
                        if ( hero.level == target.level && hero.row == tile.row && hero.col == tile.col && !( target.level == heroLevel && tile == TileCoord{ heroRow, heroCol } ) )
                            return true;
                    for ( const H4Map::ArmyStack & stack : map.armies )
                        if ( stack.level == target.level && stack.row == tile.row && stack.col == tile.col && !( target.level == heroLevel && tile == TileCoord{ heroRow, heroCol } ) )
                            return true;
                    return false;
                };
                for ( const AdvObject::Model::Entrance & e : model->entrances() ) {
                    const TileCoord tile{ target.row + 1 + e.outsideDx, target.col + 1 + e.outsideDy };
                    const H4Map::Tile & terrain = grid.at( tile.row, tile.col );
                    if ( !terrain.exists || ( water ? isLandTerrain( terrain ) : !isLandTerrain( terrain ) ) || blockedByObject( tile ) )
                        continue;
                    if ( armyThere( tile ) ) {
                        armyInTheWay = true;
                        continue;
                    }
                    return tile;
                }
                return std::nullopt;
            };
            const std::string name = objectTextFor( type, "", "name" );
            const auto show = [&]( const std::string & title, const std::string & text, const int sound ) {
                std::cout << title << where << ": " << text << std::endl;
                visitDialogSound = sound;
                visitDialog = [title, text]() { Game::showAdventureMessage( title, text, {} ); };
            };

            if ( type == "whirlpool" ) {
                // t_adv_whirlpool, visit FUN_00477220 (ADVENTURE_MAP.md 58c): the other whirlpools that have
                // room at an entrance (FUN_004F9EA0), one drawn by the global LCG. None: "Denied" (an army
                // of one's own in every exit's way: "Denied_own_army"). Otherwise "initial", the ship is taken
                // there (FUN_00723E70) and the callback FUN_004776E0 costs the troops.
                const std::string title = objectTextFor( "whirlpool", "", "name" );
                std::vector<std::pair<size_t, TileCoord>> exits;
                bool blocked = false;
                for ( size_t i = 0; i < map.objects.size(); ++i ) {
                    if ( i == visited.object || map.objects[i].majorType != "whirlpool" || map.objects[i].level < 0 )
                        continue;
                    bool inTheWay = false;
                    if ( const std::optional<TileCoord> tile = landingTile( i, inTheWay, true ) )
                        exits.emplace_back( i, *tile );
                    else
                        blocked = blocked || inTheWay;
                }
                if ( exits.empty() ) {
                    show( title, objectTextFor( "whirlpool", "", blocked ? "Denied_own_army" : "Denied" ), AudioId::NONE );
                    return true;
                }
                // 🟡 The original draws from the game's global LCG; the engine seeds one per visit.
                uint32_t lcg = map.gameSeed ^ ( static_cast<uint32_t>( kingdom.day ) * 0x9E3779B9u ) ^ ( static_cast<uint32_t>( visited.object ) * 7919u );
                lcg = lcg * 0x343FDu + 0x269EC3u;
                const auto & [otherIndex, exit] = exits[( ( lcg >> 16 ) & 0x7FFF ) % exits.size()];
                const std::string text = objectTextFor( "whirlpool", "", "initial" );
                const int32_t level = map.objects[otherIndex].level;
                const TileCoord to = exit;
                std::cout << title << where << ": " << text << " -> " << to.row << "," << to.col << std::endl;
                visitDialogSound = AudioId::NONE;
                visitDialog = [&, title, text, to, level]() {
                    if ( std::getenv( "H4_AUTO_YES" ) == nullptr )
                        Game::showAdventureMessage( title, text, {} );
                    // FUN_004776E0: every creature type in the army loses a tenth of its number (rounded
                    // up; one creature alone is spared unless something else in the army was hurt).
                    // ❓ Not yet: the hero's own health, and the battle an enemy at the exit means.
                    bool heroAffected = false, reduced = false;
                    for ( const ArmySlotInfo & slot : army )
                        heroAffected = heroAffected || slot.hero;
                    std::vector<int32_t> types;
                    for ( const ArmySlotInfo & slot : army )
                        if ( !slot.hero && slot.count > 0 && std::find( types.begin(), types.end(), slot.creature ) == types.end() )
                            types.push_back( slot.creature );
                    for ( size_t t = 0; t < types.size(); ++t ) {
                        int32_t total = 0;
                        for ( const ArmySlotInfo & slot : army )
                            if ( !slot.hero && slot.creature == types[t] )
                                total += slot.count;
                        int32_t kill = total < 2 ? 1 : ( total + 9 ) / 10;
                        if ( kill < total )
                            reduced = true;
                        else if ( !heroAffected && !reduced && t + 1 == types.size() )
                            kill = total - 1;
                        for ( ArmySlotInfo & slot : army ) {
                            if ( kill <= 0 )
                                break;
                            if ( slot.hero || slot.creature != types[t] || slot.count <= 0 )
                                continue;
                            if ( kill < slot.count ) {
                                slot.count -= kill;
                                kill = 0;
                            }
                            else {
                                kill -= slot.count;
                                slot = ArmySlotInfo{};
                            }
                        }
                    }
                    pendingRelocation = Relocation{ to, level };
                };
                return true;
            }

            if ( type == "subterranean_gate" ) {
                // t_adv_subterranean_gate, visit FUN_0046E8B0: the tunnel paired with it at game start
                // (+0x58, pairTunnels). None: "Denied". Otherwise FUN_00723E70 takes the army there
                // with the "Initial" message first; an exit that is taken: "Denied_no_room" (an enemy
                // there means a battle, "start_battle" - ❓ not yet, no combat).
                if ( !kingdom.tunnels )
                    kingdom.tunnels = pairTunnels( map );
                const std::map<size_t, size_t> & partners = *kingdom.tunnels;
                const auto partner = partners.find( visited.object );
                if ( partner == partners.end() ) {
                    show( name, objectTextFor( type, "", "Denied" ), AudioId::NONE );
                    return true;
                }
                bool armyInTheWay = false;
                const std::optional<TileCoord> exit = landingTile( partner->second, armyInTheWay );
                if ( !exit ) {
                    show( name, objectTextFor( type, "", "Denied_no_room" ), AudioId::NONE );
                    return true;
                }
                const std::string text = objectTextFor( type, "", "Initial" );
                const Relocation to{ *exit, map.objects[partner->second].level };
                std::cout << name << where << ": " << text << " -> " << exit->row << "," << exit->col << " on level " << to.level << std::endl;
                visitDialogSound = AudioId::NONE;
                pendingRelocation = to; // taken once the message is closed
                visitDialog = [name, text]() { Game::showAdventureMessage( name, text, {} ); };
                return true;
            }

            if ( type == "ferry" ) {
                // t_adv_ferry, visit FUN_00440170: the destinations are the other ferries on the same
                // body of water (FUN_004DC1D0, the map's water regions of FUN_004DAFF0); then as a
                // portal: "denied" without one, else the picker ("Initial") and the crossing.
                // The water region here: a flood fill over the level's water tiles from those next
                // to the ferry's footprint. 🟡 The original's region split (+0x220..+0x234) is not
                // traced in detail; the Help.Denied text's %material cost is not found in the visit.
                const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( object.level )];
                const auto waterNextTo = [&]( const H4Map::PlacedObject & ferry ) {
                    std::vector<TileCoord> water;
                    const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( ferry.name ) );
                    const int32_t h = model != nullptr ? model->footprintHeight : 1, w = model != nullptr ? model->footprintWidth : 1;
                    for ( int32_t r = ferry.row; r <= ferry.row + h + 1; ++r )
                        for ( int32_t c = ferry.col; c <= ferry.col + w + 1; ++c ) {
                            const H4Map::Tile & tile = grid.at( r, c );
                            if ( tile.exists && !isLandTerrain( tile ) )
                                water.push_back( TileCoord{ r, c } );
                        }
                    return water;
                };
                std::unordered_set<TileCoord, TileCoordHash> region;
                std::vector<TileCoord> frontier = waterNextTo( object );
                for ( const TileCoord & tile : frontier )
                    region.insert( tile );
                while ( !frontier.empty() ) {
                    const TileCoord tile = frontier.back();
                    frontier.pop_back();
                    for ( int32_t dr = -1; dr <= 1; ++dr )
                        for ( int32_t dc = -1; dc <= 1; ++dc ) {
                            const TileCoord next{ tile.row + dr, tile.col + dc };
                            const H4Map::Tile & terrain = grid.at( next.row, next.col );
                            if ( !terrain.exists || isLandTerrain( terrain ) || region.count( next ) != 0 )
                                continue;
                            region.insert( next );
                            frontier.push_back( next );
                        }
                }
                const std::string title = objectTextFor( "Ferry", "", "name" );
                std::vector<size_t> destinations;
                for ( size_t i = 0; i < map.objects.size(); ++i ) {
                    const H4Map::PlacedObject & other = map.objects[i];
                    if ( i == visited.object || other.majorType != "ferry" || other.level != object.level )
                        continue;
                    const std::vector<TileCoord> water = waterNextTo( other );
                    if ( std::any_of( water.begin(), water.end(), [&region]( const TileCoord & tile ) { return region.count( tile ) != 0; } ) )
                        destinations.push_back( i );
                }
                if ( destinations.empty() ) {
                    show( title, objectTextFor( "Ferry", "", "Denied" ), AudioId::DIALOGUE_PORTAL );
                    return true;
                }
                engine4heroes::Sprite smallMap;
                if ( !minimapTerrain.empty() && minimapBox.width > 0 && minimapBox.height > 0 )
                    smallMap = scaledSprite( engine4heroes::Sprite( minimapTerrain ), std::min( 58.0 / minimapTerrain.width(), 63.0 / minimapTerrain.height() ) );
                std::vector<Game::TeleportDestination> choices;
                std::vector<std::optional<TileCoord>> exits;
                for ( size_t i = 0; i < destinations.size(); ++i ) {
                    const H4Map::PlacedObject & other = map.objects[destinations[i]];
                    Game::TeleportDestination choice;
                    choice.name = title + " " + std::to_string( i + 1 );
                    if ( !smallMap.empty() ) {
                        const engine4heroes::Point at = tileOnMinimap( other.row + 1, other.col + 1 );
                        choice.marker = { ( at.x - minimapBox.x ) * smallMap.width() / minimapBox.width, ( at.y - minimapBox.y ) * smallMap.height() / minimapBox.height };
                    }
                    choices.push_back( choice );
                    bool armyInTheWay = false;
                    exits.push_back( landingTile( destinations[i], armyInTheWay ) );
                    std::cout << "  " << choice.name << ": " << ( exits.back() ? std::to_string( exits.back()->row ) + "," + std::to_string( exits.back()->col ) : std::string( "no room" ) )
                              << std::endl;
                }
                const std::string text = objectTextFor( "Ferry", "", "Initial" );
                std::cout << title << where << ": " << text << " (" << destinations.size() << " destinations)" << std::endl;
                const int32_t level = object.level;
                visitDialogSound = AudioId::DIALOGUE_PORTAL;
                visitDialog = [&pendingRelocation, title, text, choices, smallMap, exits, level]() {
                    const int32_t picked = Game::showTeleporterDialog( title, text, choices, smallMap );
                    if ( picked < 0 )
                        return;
                    if ( !exits[static_cast<size_t>( picked )] ) {
                        Game::showAdventureMessage( title, objectTextFor( "Ferry", "", "Denied_no_room" ), {} );
                        return;
                    }
                    pendingRelocation = Relocation{ *exits[static_cast<size_t>( picked )], level };
                };
                return true;
            }

            if ( type == "gateway" || type == "teleporter_entrance" ) {
                // t_gateway (two-way, visit FUN_00722270) and t_adv_teleporter_entrance (one-way,
                // FUN_00471280): the destinations are the map's other portals of this kind and
                // colour (the map's lists at +0x250, FUN_004DC470 / FUN_004DC510): the gateways with
                // the same number, or the one-way exits of the same colour. None: "Denied". A human
                // picks one in the teleporter dialog (FUN_006F8690, "Initial"; sound 0x0E
                // dialogue.portal), and FUN_00723E70 takes the army there.
                const bool twoWay = type == "gateway";
                const char * textType = twoWay ? "Gateway" : "teleporter_entrance";
                const std::string title = objectTextFor( textType, "", "name" );
                std::string lowerName = object.name;
                std::transform( lowerName.begin(), lowerName.end(), lowerName.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                // "Gateways.Gateway 3" -> "3"; "Teleporters.In.Blue" -> "blue".
                const auto groupOf = [twoWay]( std::string model ) {
                    std::transform( model.begin(), model.end(), model.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    const size_t cut = twoWay ? model.find_last_of( ' ' ) : model.find_last_of( '.' );
                    return cut == std::string::npos ? model : model.substr( cut + 1 );
                };
                const std::string group = groupOf( object.name );
                std::vector<size_t> destinations;
                for ( size_t i = 0; i < map.objects.size(); ++i ) {
                    const H4Map::PlacedObject & other = map.objects[i];
                    if ( i == visited.object || other.level < 0 || other.majorType != ( twoWay ? "gateway" : "teleporter_exit" ) || groupOf( other.name ) != group )
                        continue;
                    destinations.push_back( i );
                }
                if ( destinations.empty() ) {
                    show( title, objectTextFor( textType, "", "Denied" ), AudioId::DIALOGUE_PORTAL );
                    return true;
                }
                const std::string text = objectTextFor( textType, "", "Initial" );
                std::vector<Game::TeleportDestination> choices;
                engine4heroes::Sprite smallMap;
                if ( !minimapTerrain.empty() && minimapBox.width > 0 && minimapBox.height > 0 ) {
                    const double mapScale = std::min( 58.0 / minimapTerrain.width(), 63.0 / minimapTerrain.height() );
                    smallMap = scaledSprite( engine4heroes::Sprite( minimapTerrain ), mapScale );
                }
                const std::string destinationName = objectTextFor( twoWay ? "Gateway" : "teleporter_exit", "", "name" );
                for ( size_t i = 0; i < destinations.size(); ++i ) {
                    const H4Map::PlacedObject & other = map.objects[destinations[i]];
                    Game::TeleportDestination choice;
                    // 🟡 The original names each by the object's +0x48 string; the engine numbers them.
                    choice.name = destinationName + " " + std::to_string( i + 1 );
                    if ( !smallMap.empty() && other.level == viewLevel ) {
                        const engine4heroes::Point at = tileOnMinimap( other.row + 1, other.col + 1 );
                        choice.marker = { ( at.x - minimapBox.x ) * smallMap.width() / minimapBox.width, ( at.y - minimapBox.y ) * smallMap.height() / minimapBox.height };
                    }
                    choices.push_back( choice );
                }
                std::cout << title << where << ": " << text << " (" << destinations.size() << " destinations)" << std::endl;
                // Where each destination would put the army, worked out now (the screen's blocking sets).
                std::vector<std::optional<TileCoord>> exits;
                std::vector<bool> blockedByArmy;
                for ( const size_t destination : destinations ) {
                    bool armyInTheWay = false;
                    exits.push_back( landingTile( destination, armyInTheWay ) );
                    blockedByArmy.push_back( armyInTheWay );
                }
                std::vector<int32_t> levels;
                for ( size_t i = 0; i < destinations.size(); ++i ) {
                    levels.push_back( map.objects[destinations[i]].level );
                    std::cout << "  " << choices[i].name << ": " << ( exits[i] ? std::to_string( exits[i]->row ) + "," + std::to_string( exits[i]->col ) : std::string( "no room" ) )
                              << " on level " << levels.back() << std::endl;
                }
                visitDialogSound = AudioId::DIALOGUE_PORTAL;
                visitDialog = [&pendingRelocation, title, text, choices, smallMap, exits, blockedByArmy, levels, textType]() {
                    const int32_t picked = Game::showTeleporterDialog( title, text, choices, smallMap );
                    if ( picked < 0 )
                        return;
                    const size_t index = static_cast<size_t>( picked );
                    if ( !exits[index] ) {
                        // An army of one's own on the exit ("Denied_own_army", one-way portals), else no room.
                        const bool ownArmy = blockedByArmy[index] && std::string( textType ) == "teleporter_entrance";
                        Game::showAdventureMessage( title, objectTextFor( textType, "", ownArmy ? "Denied_own_army" : "Denied_no_room" ), {} );
                        return;
                    }
                    pendingRelocation = Relocation{ *exits[index], levels[index] };
                };
                return true;
            }

            if ( type == "teleporter_exit" ) {
                // FUN_00472060: only its "Initial" message.
                show( objectTextFor( type, "", "name" ), objectTextFor( type, "", "Initial" ), AudioId::NONE );
                return true;
            }

            const int32_t colour = keyColour( object.name );
            const std::string tentName = objectTextFor( "keymaster_tent", keyColourMinor( colour ), "name" );
            const bool hasKey = colour >= 0 && ( kingdom.keys[player] >> colour & 1 ) != 0;

            if ( type == "keymaster_tent" ) {
                // t_adv_keymaster_tent, visit FUN_00443310: sound 0x11 (dialogue.quest); a player
                // without this colour's words gets them (FUN_007E10A0) and the "Initial" text, else
                // "Empty". The border gates of that colour open for the player's armies at once.
                if ( colour < 0 )
                    return true;
                if ( !hasKey ) {
                    kingdom.keys[player] = static_cast<uint8_t>( kingdom.keys[player] | ( 1u << colour ) );
                    for ( size_t i = 0; i < map.objects.size(); ++i ) {
                        const H4Map::PlacedObject & gate = map.objects[i];
                        if ( gate.majorType != "border_gate" || gate.level != viewLevel || keyColour( gate.name ) != colour )
                            continue;
                        const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( gate.name ) );
                        if ( model == nullptr )
                            continue;
                        for ( int32_t dx = 0; dx < model->footprintHeight; ++dx )
                            for ( int32_t dy = 0; dy < model->footprintWidth; ++dy )
                                if ( model->blocksCell( dx, dy ) ) {
                                    const TileCoord cell{ gate.row + 1 + dx, gate.col + 1 + dy };
                                    occupied.erase( cell );
                                    objectBlocked.erase( cell );
                                    visitableAt.erase( cell );
                                }
                    }
                }
                show( tentName, objectTextFor( type, "", hasKey ? "Empty" : "Initial" ), AudioId::DIALOGUE_QUEST );
                return true;
            }

            if ( type == "border_gate" || type == "border_guard" ) {
                // t_adv_border_gate (FUN_00438F90) / t_adv_border_guard (FUN_004396E0), sound 0x11:
                // without the colour's words, "Denied" with %keymaster_tent_name. A gate with them is
                // simply walked through (it never gets here); a guard asks "Accepted" and, on Yes,
                // leaves the map for good.
                const std::string title = objectTextFor( type, "", "name" );
                if ( !hasKey ) {
                    std::string text = objectTextFor( type, "", "Denied" );
                    for ( size_t at = text.find( "%keymaster_tent_name" ); at != std::string::npos; at = text.find( "%keymaster_tent_name" ) )
                        text.replace( at, std::string( "%keymaster_tent_name" ).size(), tentName );
                    show( title, text, AudioId::DIALOGUE_QUEST );
                    return true;
                }
                if ( type == "border_gate" )
                    return true;
                const std::string question = objectTextFor( type, "", "Accepted" );
                std::cout << title << where << ": " << question << std::endl;
                const size_t objectIndex = visitableIndex;
                visitDialogSound = AudioId::DIALOGUE_QUEST;
                visitDialog = [&takeOffMap, &refreshAfterVisit, &visitables, title, question, objectIndex]() {
                    if ( !Game::askAdventureQuestion( title, question ) )
                        return;
                    takeOffMap( visitables[objectIndex] );
                    refreshAfterVisit();
                };
                return true;
            }
            return false;
        };
        // The skill teachers: the eight kinds of "school" and the altars ("teacher"), ADVENTURE_MAP.md 54.
        // False for any other object.
        const auto visitSkillSite = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || heroPlayer >= kingdom.heroes.size() || ( object.majorType != "school" && object.majorType != "teacher" ) )
                return false;
            std::string lowerName = object.name;
            std::transform( lowerName.begin(), lowerName.end(), lowerName.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            const uint8_t player = heroPlayer;
            const size_t objectIndex = visited.object;
            Kingdom::HeroState & hero = kingdom.heroes[player];
            if ( !hero.skillsSet && !playingArmy ) {
                hero.skills = startingSkills( startingHero );
                hero.skillsSet = true;
            }
            const bool hasHero = !playingArmy && std::any_of( army.begin(), army.end(), []( const ArmySlotInfo & slot ) { return slot.hero; } );
            const bool female = startingHero.gender == 0;
            const std::string heroName = hasHero ? heroDisplayName( startingHero, map.gameSeed ) : std::string();
            // The tokens of these texts (%hero_name, %He, %skill_name ...).
            const auto fill = [heroName, female]( std::string text, const std::vector<std::pair<std::string, std::string>> & more = {} ) {
                std::vector<std::pair<std::string, std::string>> tokens = more;
                for ( const auto & pair : std::vector<std::pair<std::string, std::string>>{ { "%Hero_name", heroName },
                                                                                          { "%hero_name", heroName },
                                                                                          { "%He", female ? "She" : "He" },
                                                                                          { "%he", female ? "she" : "he" },
                                                                                          { "%His", female ? "Her" : "His" },
                                                                                          { "%his", female ? "her" : "his" } } )
                    tokens.push_back( pair );
                for ( const auto & [token, value] : tokens )
                    for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                        text.replace( at, token.size(), value );
                return text;
            };
            const auto skillStat = [&]( const int32_t skill, const int32_t mastery ) {
                static constexpr std::array<const char *, 9> trees{ "tactics", "combat", "scouting", "nobility", "life", "order", "death", "chaos", "nature" };
                std::string image = skillDisplayName( skill, 0 );
                if ( const size_t space = image.find( ' ' ); space != std::string::npos )
                    image = image.substr( space + 1 );
                return Game::AdventureStat{ image, 0, "", skillDisplayName( skill, mastery ),
                                            std::string( "layers.icons.skills." ) + trees[static_cast<size_t>( primarySkillOf( skill ) )] + ".52.h4d" };
            };
            // The rolled offer of a school (vtable +0x70, from its mask and the map's allowed skills
            // with FUN_0083CE40): `count` different skills of `category`, fixed for the game.
            const auto offer = [&]( const uint64_t category, const size_t count ) {
                if ( object.offeredSkills.empty() ) {
                    const uint64_t mask = ( object.skillMask != 0 ? object.skillMask : category ) & category;
                    std::vector<int32_t> pool;
                    for ( int32_t skill = 0; skill < 36; ++skill )
                        if ( ( mask >> skill & 1u ) != 0 )
                            pool.push_back( skill );
                    uint32_t seed = map.gameSeed ^ ( static_cast<uint32_t>( objectIndex ) * 0x9E3779B9u );
                    while ( !pool.empty() && object.offeredSkills.size() < count ) {
                        seed = seed * 0x343FDu + 0x269EC3u;
                        const size_t pick = ( seed >> 16 & 0x7FFFu ) % pool.size();
                        object.offeredSkills.push_back( pool[pick] );
                        pool.erase( pool.begin() + static_cast<std::ptrdiff_t>( pick ) );
                    }
                    std::sort( object.offeredSkills.begin(), object.offeredSkills.end() );
                }
                return object.offeredSkills;
            };
            constexpr uint64_t mightPrimaries = 0x0Fu, magicPrimaries = 0x1F0u;
            constexpr uint64_t mightSecondaries = 0x1FFE00u, magicSecondaries = 0xFFFE00000ull;

            if ( object.majorType == "teacher" ) {
                // t_adv_altar, visit FUN_0042D830: the altar's tree (+0x48). The first skill of that
                // tree, in id order, that the hero can take one mastery further (FUN_0072A730), is
                // what it teaches; the altars dialog (FUN_0066CDE0 / FUN_0066CF80: its icon, OK,
                // Cancel) and, on OK, the altar is used up (vtable +0x1C). Nothing to learn, or no hero:
                // "Denied" / "no_heroes", which ask whether to destroy it. Sound 0x1D.
                static const std::map<std::string, int32_t> trees{ { "tactician", 0 }, { "trainer", 1 }, { "combat", 1 }, { "scout", 2 },   { "noble", 3 },
                                                                   { "priest", 4 },    { "scholar", 5 }, { "lich", 6 },   { "sorcerer", 7 }, { "druid", 8 } };
                std::string key = object.minorType;
                if ( trees.count( key ) == 0 ) {
                    key = lowerName.substr( lowerName.find( '.' ) + 1 );
                }
                const auto tree = trees.find( key );
                if ( tree == trees.end() )
                    return true;
                const std::string minor = tree->first == "combat" ? "trainer" : tree->first;
                const std::string name = adventureObjectText( "teacher", minor, "name" );
                int32_t skill = -1;
                if ( hasHero )
                    for ( int32_t id = 0; id < 36 && skill < 0; ++id )
                        if ( primarySkillOf( id ) == tree->second && masteryOf( hero.skills, id ) != 4 && canLearnSkill( hero.skills, id, masteryOf( hero.skills, id ) + 1 ) )
                            skill = id;
                visitDialogSound = AudioId::DIALOGUE_UNIVERSITY;
                if ( skill < 0 ) {
                    const std::string question = fill( adventureObjectText( "teacher", minor, hasHero ? "Denied" : "no_heroes" ) );
                    std::cout << name << where << ": " << question << std::endl;
                    visitDialog = [&takeOffMap, &refreshAfterVisit, &visitables, name, question, visitableIndex]() {
                        if ( Game::askAdventureQuestion( name, question ) ) {
                            takeOffMap( visitables[visitableIndex] );
                            refreshAfterVisit();
                        }
                    };
                    return true;
                }
                const int32_t mastery = masteryOf( hero.skills, skill ) + 1;
                const std::string text = fill( adventureObjectText( "teacher", minor, "Initial" ) );
                std::cout << name << where << ": " << text << " (teaches " << skillDisplayName( skill, mastery ) << ")" << std::endl;
                visitDialog = [&kingdom, &takeOffMap, &refreshAfterVisit, &visitables, &drawArmyInfo, name, text, skill, mastery, minor, player, visitableIndex, skillStat]() {
                    const std::vector<Game::TeacherOffer> offers{ { skillIconSprite( skill, mastery, 82 ), skillDisplayName( skill, mastery ) } };
                    if ( Game::showTeacherDialog( "altars", name, text, offers, "" ) < 0 )
                        return;
                    setSkillMastery( kingdom.heroes[player].skills, skill, mastery );
                    takeOffMap( visitables[visitableIndex] );
                    refreshAfterVisit();
                    drawArmyInfo( true );
                    std::cout << name << ": learned " << skillDisplayName( skill, mastery ) << std::endl;
                    Game::showAdventureStatMessage( name, adventureObjectText( "teacher", minor, "learned_skill" ), { skillStat( skill, mastery ) } );
                };
                return true;
            }

            // The kind of school, by its model ("Skill Enhancer.Magic University").
            struct SchoolKind
            {
                const char * model;
                const char * minor; // its rows in table.adventure object
                uint64_t category;
            };
            static constexpr std::array<SchoolKind, 8> kinds{ { { "magic university", "magic_university", magicSecondaries },
                                                                { "war college", "war_college", mightSecondaries },
                                                                { "school of magic", "school_of_magic", magicPrimaries },
                                                                { "school of war", "school_of_war", mightPrimaries },
                                                                { "library", "library", magicPrimaries | magicSecondaries },
                                                                { "veteran", "war_institute", mightPrimaries | mightSecondaries },
                                                                { "witch", "witchs_hut", magicPrimaries },
                                                                { "beastmaster", "beastmasters_hut", mightPrimaries } } };
            const SchoolKind * kind = nullptr;
            for ( const SchoolKind & candidate : kinds )
                if ( lowerName.find( candidate.model ) != std::string::npos )
                    kind = &candidate;
            if ( kind == nullptr )
                return true;
            const std::string minor = kind->minor;
            const std::string name = adventureObjectText( "school", minor, "name" );
            const auto text = [&]( const char * key ) { return fill( objectTextFor( "school", minor, key ) ); };
            const int32_t fee = 2000;

            if ( minor == "magic_university" || minor == "war_college" ) {
                // t_magic_university / t_war_college, visit FUN_007660A0: four courses (+0x5C, rolled
                // at game start from the object's mask: magic or combat secondaries), 2000 gold each,
                // in FUN_0083D7F0 (layers.dialog.magic_university). Sound 0x1D.
                const std::vector<int32_t> courses = offer( kind->category, 4 );
                visitDialogSound = AudioId::DIALOGUE_UNIVERSITY;
                if ( !hasHero ) {
                    const std::string message = text( "university_no_heroes" );
                    std::cout << name << where << ": " << message << std::endl;
                    visitDialog = [name, message]() { Game::showAdventureMessage( name, message, {} ); };
                    return true;
                }
                std::cout << name << where << ": " << text( "Initial" ) << " (";
                for ( const int32_t course : courses )
                    std::cout << skillDisplayName( course, 0 ) << ( course == courses.back() ? ")" : ", " );
                std::cout << std::endl;
                const std::string initial = text( "Initial" );
                visitDialog = [&kingdom, &drawMaterials, &drawArmyInfo, name, initial, courses, player, objectIndex, fee, fill, minor, skillStat]() {
                    Kingdom::HeroState & student = kingdom.heroes[player];
                    // What a course means for the hero (the university_* texts) and what it would teach.
                    const auto status = [&]( const int32_t course, int32_t & teaches ) -> std::string {
                        teaches = -1;
                        const std::vector<std::pair<std::string, std::string>> names{ { "%skill_name", skillDisplayName( course, 0 ) } };
                        if ( masteryOf( student.skills, course ) >= 0 )
                            return fill( objectTextFor( "school", "", "university_skill_known" ), names );
                        if ( student.studied.count( { objectIndex, course } ) != 0 )
                            return fill( objectTextFor( "school", "", "university_learned_here" ), names );
                        if ( masteryOf( student.skills, primarySkillOf( course ) ) < 0 && primaryCount( student.skills ) >= 5 )
                            return fill( objectTextFor( "school", "", "university_brain_full" ), names );
                        int32_t candidate = course;
                        if ( !canLearnSkill( student.skills, course, 0 ) ) {
                            // What it needs first: taught instead when the hero can take it.
                            for ( const auto & [needed, level] : skillRequirements( course, 0 ) )
                                if ( masteryOf( student.skills, needed ) < level ) {
                                    if ( !canLearnSkill( student.skills, needed, level ) )
                                        return fill( objectTextFor( "school", "", "university_not_qualified" ),
                                                     { { "%skill_name", skillDisplayName( course, 0 ) }, { "%required_skill_name", skillDisplayName( needed, level ) } } );
                                    candidate = needed;
                                    break;
                                }
                        }
                        const std::string candidateName = skillDisplayName( candidate, masteryOf( student.skills, candidate ) + 1 );
                        if ( kingdom.materials[player][0] < fee )
                            return fill( objectTextFor( "school", "", "university_no_money" ), { { "%skill_name", candidateName } } );
                        teaches = candidate;
                        if ( candidate != course )
                            return fill( objectTextFor( "school", "", "university_alternate_skill" ),
                                         { { "%advanced_skill_name", skillDisplayName( course, 0 ) }, { "%skill_name", candidateName } } );
                        return fill( objectTextFor( "school", "", "university_legal_skill" ), names );
                    };
                    while ( true ) {
                        std::vector<Game::TeacherOffer> offers;
                        for ( const int32_t course : courses )
                            offers.push_back( { skillIconSprite( course, 0, 82 ), skillDisplayName( course, 0 ) } );
                        const int32_t picked = Game::showTeacherDialog( "magic_university", name, initial, offers, std::to_string( fee ), [&]( const int32_t index ) {
                            int32_t teaches = -1;
                            return status( courses[static_cast<size_t>( index )], teaches );
                        } );
                        if ( picked < 0 )
                            return;
                        int32_t teaches = -1;
                        const std::string message = status( courses[static_cast<size_t>( picked )], teaches );
                        if ( teaches < 0 ) {
                            Game::showAdventureMessage( name, message, {} );
                            continue;
                        }
                        const int32_t mastery = masteryOf( student.skills, teaches ) + 1;
                        setSkillMastery( student.skills, teaches, mastery );
                        student.studied.insert( { objectIndex, courses[static_cast<size_t>( picked )] } );
                        kingdom.materials[player][0] -= fee;
                        drawMaterials( true );
                        drawArmyInfo( true );
                        std::cout << name << ": learned " << skillDisplayName( teaches, mastery ) << std::endl;
                        Game::showAdventureStatMessage( name, fill( objectTextFor( "school", minor, "Paid" ), { { "%skill_name", skillDisplayName( teaches, mastery ) } } ),
                                                        { skillStat( teaches, mastery ) } );
                    }
                };
                return true;
            }

            if ( minor == "school_of_magic" || minor == "school_of_war" ) {
                // t_school_of_magic / t_school_of_war, visit FUN_00819560: two primary skills (+0x5C,
                // +0x60), one course a hero, 2000 gold, basic. A hero qualifies with fewer than five
                // trees, neither skill known and this school not attended (FUN_0072C480);
                // layers.dialog.school_of_magic (FUN_006F0040). Sound 0x1D.
                const std::vector<int32_t> courses = offer( kind->category, 2 );
                visitDialogSound = AudioId::DIALOGUE_UNIVERSITY;
                std::string message;
                if ( !hasHero )
                    message = fill( objectTextFor( "school", "", "university_no_heroes" ) );
                else if ( hero.visited.count( objectIndex ) != 0 || std::all_of( courses.begin(), courses.end(), [&]( const int32_t c ) { return masteryOf( hero.skills, c ) >= 0; } ) )
                    message = text( "Empty" );
                else if ( primaryCount( hero.skills ) >= 5 )
                    message = text( "Rejected" );
                if ( !message.empty() ) {
                    std::cout << name << where << ": " << message << std::endl;
                    visitDialog = [name, message]() { Game::showAdventureMessage( name, message, {} ); };
                    return true;
                }
                const std::string initial = text( "Initial" );
                std::cout << name << where << ": " << initial << std::endl;
                visitDialog = [&kingdom, &drawMaterials, &drawArmyInfo, name, initial, courses, player, objectIndex, fee, text, minor, skillStat, fill]() {
                    Kingdom::HeroState & student = kingdom.heroes[player];
                    std::vector<Game::TeacherOffer> offers;
                    for ( const int32_t course : courses )
                        offers.push_back( { skillIconSprite( course, 0, 52 ), skillDisplayName( course, 0 ) } );
                    const int32_t picked = Game::showTeacherDialog( "school_of_magic", name, initial, offers, std::to_string( fee ), [&]( const int32_t index ) {
                        return masteryOf( student.skills, courses[static_cast<size_t>( index )] ) >= 0 ? objectTextFor( "school", minor, "help.already_knows" )
                                                                                                      : objectTextFor( "school", minor, "help.learn" );
                    } );
                    if ( picked < 0 )
                        return;
                    const int32_t course = courses[static_cast<size_t>( picked )];
                    if ( masteryOf( student.skills, course ) >= 0 )
                        return;
                    if ( kingdom.materials[player][0] < fee ) {
                        Game::showAdventureMessage( name, text( "denied" ), {} );
                        return;
                    }
                    setSkillMastery( student.skills, course, 0 );
                    student.visited.insert( objectIndex );
                    kingdom.materials[player][0] -= fee;
                    drawMaterials( true );
                    drawArmyInfo( true );
                    std::cout << name << ": learned " << skillDisplayName( course, 0 ) << std::endl;
                    Game::showAdventureStatMessage( name, fill( objectTextFor( "school", minor, "paid" ), { { "%skill_name", skillDisplayName( course, 0 ) } } ),
                                                    { skillStat( course, 0 ) } );
                };
                return true;
            }

            if ( minor == "library" || minor == "war_institute" ) {
                // t_library / t_war_institute, visit FUN_008C9FD0: a hero who has not studied here and
                // has a skill of the object's kind it can take one mastery further (FUN_00729E30:
                // mastery Basic..Master with the next one's needs met) may pay 2000 gold
                // (FUN_00703260 adds 2000 per such hero) to have one raised (FUN_008CB4F0).
                // layers.dialog.war_institute. Sound 0x0A (dialogue.military).
                // 🟡 Which of several such skills is raised is not traced: one of them at random.
                visitDialogSound = AudioId::DIALOGUE_MILITARY;
                const uint64_t mask = ( object.skillMask != 0 ? object.skillMask : kind->category ) & kind->category;
                std::vector<int32_t> raisable;
                for ( const auto & [skill, mastery] : hero.skills )
                    if ( ( mask >> skill & 1u ) != 0 && mastery >= 0 && mastery < 4 && canLearnSkill( hero.skills, skill, mastery + 1 ) )
                        raisable.push_back( skill );
                std::string message;
                if ( !hasHero )
                    message = text( minor == "library" ? "no_heroes" : "need_hero" );
                else if ( hero.visited.count( objectIndex ) != 0 )
                    message = text( minor == "library" ? "visited" : "Empty" );
                else if ( raisable.empty() )
                    message = text( minor == "library" ? "no_magic_skills" : "Rejected" );
                if ( !message.empty() ) {
                    std::cout << name << where << ": " << message << std::endl;
                    visitDialog = [name, message]() { Game::showAdventureMessage( name, message, {} ); };
                    return true;
                }
                const std::string initial = text( "Initial" );
                std::cout << name << where << ": " << initial << " (" << raisable.size() << " skills can be raised)" << std::endl;
                const uint32_t roll = map.gameSeed ^ static_cast<uint32_t>( objectIndex * 2654435761u ) ^ static_cast<uint32_t>( kingdom.day );
                visitDialog = [&kingdom, &drawMaterials, &drawArmyInfo, name, initial, raisable, player, objectIndex, fee, text, skillStat, roll]() {
                    if ( Game::showTeacherDialog( "war_institute", name, initial, {}, std::to_string( fee ) ) < 0 )
                        return;
                    if ( kingdom.materials[player][0] < fee ) {
                        Game::showAdventureMessage( name, text( "denied" ), {} );
                        return;
                    }
                    Kingdom::HeroState & student = kingdom.heroes[player];
                    const int32_t skill = raisable[roll % raisable.size()];
                    const int32_t mastery = masteryOf( student.skills, skill ) + 1;
                    setSkillMastery( student.skills, skill, mastery );
                    student.visited.insert( objectIndex );
                    kingdom.materials[player][0] -= fee;
                    drawMaterials( true );
                    drawArmyInfo( true );
                    std::cout << name << ": raised " << skillDisplayName( skill, mastery ) << std::endl;
                    Game::showAdventureStatMessage( name, text( "accept" ), { skillStat( skill, mastery ) } );
                };
                return true;
            }

            // t_witch_hut / t_beastmaster_hut, visit FUN_0058AE80: the hut's one primary skill (+0x58,
            // rolled from its mask), free, basic, for a hero without it and with fewer than five
            // trees (FUN_0072A860); layers.dialog.beastmaster (FUN_0066EF60) with "Initial"; then
            // "accept". Otherwise "already_known", "cannot_learn" or "no_heroes". Sound 0x1D.
            const std::vector<int32_t> taught = offer( kind->category, 1 );
            if ( taught.empty() )
                return true;
            const int32_t skill = taught.front();
            visitDialogSound = AudioId::DIALOGUE_UNIVERSITY;
            const std::vector<std::pair<std::string, std::string>> skillToken{ { "%skill_name", skillDisplayName( skill, 0 ) } };
            std::string message;
            if ( !hasHero )
                message = text( "no_heroes" );
            else if ( masteryOf( hero.skills, skill ) >= 0 )
                message = fill( objectTextFor( "school", minor, "already_known" ), skillToken );
            else if ( !canLearnSkill( hero.skills, skill, 0 ) )
                message = fill( objectTextFor( "school", minor, "cannot_learn" ), skillToken );
            if ( !message.empty() ) {
                std::cout << name << where << ": " << message << std::endl;
                visitDialog = [name, message]() { Game::showAdventureMessage( name, message, {} ); };
                return true;
            }
            const std::string initial = fill( objectTextFor( "school", minor, "Initial" ), skillToken );
            std::cout << name << where << ": " << initial << " (" << skillDisplayName( skill, 0 ) << ")" << std::endl;
            visitDialog = [&kingdom, &drawArmyInfo, name, initial, skill, player, minor, fill, skillToken, skillStat]() {
                const std::vector<Game::TeacherOffer> offers{ { skillIconSprite( skill, 0, 82 ), skillDisplayName( skill, 0 ) } };
                if ( Game::showTeacherDialog( "beastmaster", name, initial, offers, "" ) < 0 )
                    return;
                setSkillMastery( kingdom.heroes[player].skills, skill, 0 );
                drawArmyInfo( true );
                std::cout << name << ": learned " << skillDisplayName( skill, 0 ) << std::endl;
                Game::showAdventureStatMessage( name, fill( objectTextFor( "school", minor, "accept" ), skillToken ), { skillStat( skill, 0 ) } );
            };
            return true;
        };
        // A prison (t_adv_prison, visit FUN_00467B00; ADVENTURE_MAP.md 56): a human sees "Initial" with
        // the prisoner's portrait (FUN_0055CE90); the hero joins the visitor's army (FUN_0063FAA0) and
        // the prison is removed (vtable +0x1C). With the army full (FUN_0063FC80) the original makes a
        // new army for the hero next to it (FUN_0051FA90); 🟡 the engine says "Denied" and keeps the
        // prison instead. False for any other object.
        const auto visitPrison = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || object.majorType != "prison" || heroPlayer >= kingdom.heroes.size() )
                return false;
            const std::string title = adventureObjectText( "prison", "", "name" );
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            if ( !object.prisoner ) {
                std::cout << title << where << ": empty" << std::endl;
                return true;
            }
            H4Map::Hero freed = *object.prisoner;
            uint32_t roll = map.gameSeed ^ ( static_cast<uint32_t>( visited.object ) * 0x9E3779B9u );
            roll = roll * 0x343FDu + 0x269EC3u;
            if ( freed.mainClass > 10 ) {
                // A random class (255): one of the eleven, as the map's own random heroes get.
                freed.mainClass = static_cast<uint8_t>( ( roll >> 16 & 0x7FFFu ) % 11u );
                freed.randomClass = true;
            }
            if ( freed.gender > 1 ) {
                freed.gender = static_cast<uint8_t>( ( roll >> 20 ) & 1u );
                freed.randomGender = true;
            }
            freed.player = heroPlayer;
            freed.keyword = heroKeyword( freed, map.gameSeed ^ roll );
            const std::string heroName = heroDisplayName( freed, map.gameSeed );
            const bool female = freed.gender == 0;
            const auto fill = [&]( std::string text ) {
                static constexpr std::array<const char *, 11> classNames{ "Knight", "Priest", "Lord", "Mage", "Death Knight", "Necromancer",
                                                                          "Thief", "Sorcerer", "Archer", "Druid", "Barbarian" };
                for ( const auto & [token, value] : std::vector<std::pair<std::string, std::string>>{ { "%hero_name", heroName },
                                                                                                     { "%hero_class", classNames[freed.mainClass] },
                                                                                                     { "%him", female ? "her" : "him" },
                                                                                                     { "%he", female ? "she" : "he" } } )
                    for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                        text.replace( at, token.size(), value );
                return text;
            };
            ArmySlotInfo * slot = nullptr;
            for ( ArmySlotInfo & candidate : army )
                if ( slot == nullptr && candidate.empty() )
                    slot = &candidate;
            visitDialogSound = AudioId::DIALOGUE_TAVERN; // 🟡 the prison's own sound index is not traced
            if ( slot == nullptr ) {
                const std::string text = fill( adventureObjectText( "prison", "", "Denied" ) );
                std::cout << title << where << ": " << text << std::endl;
                visitDialog = [title, text]() { Game::showAdventureMessage( title, text, {} ); };
                return true;
            }
            // The hero rides with the army, off the map like a garrison's (level -1).
            freed.level = -1;
            freed.row = 0;
            freed.col = 0;
            map.heroes.push_back( freed );
            const size_t index = map.heroes.size() - 1;
            if ( kingdom.parked.size() < map.heroes.size() )
                kingdom.parked.resize( map.heroes.size() );
            Kingdom::HeroState & state = kingdom.parked[index];
            state.started = true;
            state.experience = experienceForLevel( std::max<int32_t>( 1, freed.startLevel ) );
            state.damage += freed.attackBonus;
            state.defense += freed.defenseBonus;
            state.speed += freed.speedBonus;
            state.spellPoints += freed.spellPointsBonus;
            state.skills = startingSkills( freed );
            state.skillsSet = true;
            state.armyFilled = true;
            *slot = ArmySlotInfo{};
            slot->hero = true;
            slot->heroIndex = static_cast<int32_t>( index );
            const std::string text = fill( adventureObjectText( "prison", "", "Initial" ) );
            std::cout << title << where << ": " << text << " (" << heroName << " joins, map hero " << index << ")" << std::endl;
            visitDialog = [title, text]() { Game::showAdventureMessage( title, text, {} ); };
            takeOffMap( visited );
            refreshAfterVisit();
            drawArmyInfo( true );
            return true;
        };
        // Trading Posts, Blacksmiths, Conservatories and Taverns (ADVENTURE_MAP.md 56). False for any
        // other object.
        const auto visitShopSite = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || heroPlayer >= kingdom.materials.size() )
                return false;
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            const uint8_t player = heroPlayer;
            if ( object.majorType == "trading_post" ) {
                // t_adv_trading_post, visit FUN_00474110: the marketplace dialog (FUN_006C3940 /
                // FUN_006C3B40) at factor 2 - better than a town's 3 - with dialogue.marketplace (9).
                const std::string title = adventureObjectText( "trading_post", "", "name" );
                std::cout << title << where << ": the marketplace at factor 2" << std::endl;
                visitDialogSound = AudioId::DIALOGUE_MARKETPLACE;
                visitDialog = [&kingdom, &drawMaterials, title, player]() {
                    // Its text is trading_post.misc (static 0x00A97F48, FUN_00474110).
                    Game::showMarketplaceDialog( title, Game::Town::stringsText( "trading_post.misc" ), kingdom.materials[player], 2 );
                    drawMaterials( true );
                };
                return true;
            }
            if ( object.majorType == "blacksmith" ) {
                // t_adv_blacksmith, visit FUN_00435A50 (ADVENTURE_MAP.md 56a): marks the player as having
                // seen its stock (+0x38C, for its right-click help), plays sound 9 (dialogue.marketplace)
                // and opens the shop (FUN_00670D90) on the visiting army. Its stock never runs out.
                // contentArtifacts: 5 potions, the three plain pieces, the better one; the top row shows
                // plain, better, plain, plain (FUN_00670D90 puts +0x32C second).
                const std::vector<std::string> & stock = object.contentArtifacts;
                if ( stock.size() < 9 )
                    return true;
                const std::vector<std::string> gear{ stock[5], stock[8], stock[6], stock[7] };
                const std::vector<std::string> potions( stock.begin(), stock.begin() + 5 );
                const std::string title = adventureObjectText( "blacksmith", "", "name" );
                std::cout << title << where << ": selling";
                for ( const std::string & artifact : gear )
                    std::cout << " " << Game::artifactDisplayName( artifact ) << " (" << Game::artifactCost( artifact ) << ")";
                for ( const std::string & artifact : potions )
                    std::cout << " " << Game::artifactDisplayName( artifact ) << " (" << Game::artifactCost( artifact ) << ")";
                std::cout << std::endl;
                visitDialogSound = AudioId::DIALOGUE_MARKETPLACE;
                visitDialog = [&, title, gear, potions, player]() {
                    const int32_t playedHero = heroPlayed ? static_cast<int32_t>( kingdom.activeHero ) : -1;
                    const Game::TownArmy visitors = toTownArmy( kingdom.heroes[player], playedHero );
                    std::map<int32_t, engine4heroes::Sprite> large;
                    const auto portrait52 = [&]( const int32_t index ) -> const engine4heroes::Sprite * {
                        ArmySlotInfo slot{};
                        slot.hero = true;
                        slot.heroIndex = index;
                        return slotHeroPortrait( slot );
                    };
                    const auto portrait82 = [&]( const int32_t index ) -> const engine4heroes::Sprite * {
                        if ( index < 0 || static_cast<size_t>( index ) >= map.heroes.size() )
                            return nullptr;
                        auto found = large.find( index );
                        if ( found == large.end() )
                            found = large.emplace( index, heroPortrait52( heroKeyword( map.heroes[static_cast<size_t>( index )], map.gameSeed ), 82 ) ).first;
                        return &found->second;
                    };
                    int32_t gold = kingdom.materials[player][H4Map::MATERIAL_GOLD];
                    Game::showBlacksmithDialog( title, gear, potions, gold, visitors, portrait52, portrait82,
                                                [&]( const int32_t, const int32_t slot, const std::vector<std::string> & artifacts ) {
                                                    kingdom.materials[player][H4Map::MATERIAL_GOLD] = gold;
                                                    // A creature stack keeps what it buys in its own pack.
                                                    if ( !visitors[static_cast<size_t>( slot )].hero ) {
                                                        ArmySlotInfo & stack = kingdom.heroes[player].army[static_cast<size_t>( slot )];
                                                        stack.artifacts.insert( stack.artifacts.end(), artifacts.begin(), artifacts.end() );
                                                        std::cout << "Bought " << artifacts.size() << " artifacts for a creature stack" << std::endl;
                                                        return;
                                                    }
                                                    Kingdom::HeroState * buyer = heroStateOf( visitors[static_cast<size_t>( slot )].heroIndex );
                                                    if ( buyer == nullptr )
                                                        return;
                                                    buyer->artifacts.insert( buyer->artifacts.end(), artifacts.begin(), artifacts.end() );
                                                    std::cout << "Bought " << artifacts.size() << " artifacts; " << buyer->artifacts.size() << " carried, " << gold
                                                              << " gold left" << std::endl;
                                                } );
                    kingdom.materials[player][H4Map::MATERIAL_GOLD] = gold;
                    drawMaterials( true );
                };
                return true;
            }
            if ( object.majorType == "sanctuary" || object.majorType == "port" ) {
                // t_sanctuary / t_sea_sanctuary ("port"), both visited by FUN_0080B120 (ADVENTURE_MAP.md
                // 56d): the dialog FUN_0080C0D0 with sound 0x13 (dialogue.sanctuary) and one of three
                // texts - "Denied" with Enter disabled while an army is inside (FUN_0063FCB0), "paid"
                // when the visitor's player paid today (+0x9C + player), else "Initial" with Enter
                // disabled under 200 gold. Enter (result 1): 200 gold unless paid (FUN_007E3D80, the
                // paid byte set), the Sanctuary becomes the visitor's (vtable +0xB4, FUN_0080BCE0) and
                // the army goes inside (FUN_004BAF30).
                const std::string type = object.majorType;
                const std::string title = adventureObjectText( type, "", "name" );
                visitDialogSound = AudioId::DIALOGUE_SANCTUARY;
                const bool full = object.sheltering();
                const bool paid = ( object.sanctuaryPaid & ( 1u << player ) ) != 0;
                const std::string text = adventureObjectText( type, "", full ? "Denied" : paid ? "paid" : "Initial" );
                const bool canEnter = !full && ( paid || kingdom.materials[player][H4Map::MATERIAL_GOLD] >= 200 );
                std::cout << title << where << ": " << text << ( canEnter ? "" : " (Enter disabled)" ) << std::endl;
                const size_t objectIndex = visited.object;
                visitDialog = [&, title, text, canEnter, paid, objectIndex, player]() {
                    const bool enter = std::getenv( "H4_AUTO_YES" ) != nullptr ? canEnter : Game::showSanctuaryDialog( title, text, canEnter );
                    if ( !enter )
                        return;
                    H4Map::PlacedObject & sanctuary = map.objects[objectIndex];
                    if ( !paid ) {
                        kingdom.materials[player][H4Map::MATERIAL_GOLD] -= 200;
                        sanctuary.sanctuaryPaid |= static_cast<uint8_t>( 1u << player );
                    }
                    sanctuary.owner = player;
                    pendingShelter = objectIndex;
                    drawMaterials( true );
                };
                return true;
            }
            if ( object.majorType == "shipyard" ) {
                // t_adv_shipyard, visit FUN_0046A3B0 (ADVENTURE_MAP.md 58a): a visitor who is not the
                // owner and has no living hero gets "no_heroes"; otherwise the shipyard becomes the
                // visitor's (vtable +0xB4) and FUN_00469CA0 runs: no free water beside it - "full"; not
                // enough of 1000 gold and 10 wood - "denied"; else the question "initial" with the price
                // and, on Okay, a new ship of the visitor's faction on the free water (FUN_005200B0).
                const std::string title = adventureObjectText( "shipyard", "", "name" );
                visitDialogSound = AudioId::DIALOGUE_SHIPYARD;
                const bool hasHero = !playingArmy && std::any_of( army.begin(), army.end(), []( const ArmySlotInfo & slot ) { return slot.hero; } );
                const auto say = [&]( const char * keyword, const std::vector<std::pair<int32_t, int32_t>> & list = {} ) {
                    std::string text = adventureObjectText( "shipyard", "", keyword );
                    std::vector<std::string> names;
                    for ( const auto & [material, amount] : list )
                        names.push_back( std::to_string( amount ) + " " + std::array<const char *, 7>{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" }[static_cast<size_t>( material )] );
                    text = replaceToken( text, "%material_list", joinList( names ) );
                    text = replaceToken( text, "%object_name", title );
                    std::cout << title << where << ": " << text << std::endl;
                    visitDialog = [title, text]() { Game::showAdventureMessage( title, text, {} ); };
                };
                if ( object.owner != player && !hasHero ) {
                    say( "no_heroes" );
                    return true;
                }
                object.owner = player;
                // The free water: within 2 tiles of the yard's footprint, nearest first (🟡 the original
                // scans the ring in its own order, FUN_0046A770 / FUN_004DE5E0).
                const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
                const int32_t h = model != nullptr ? model->footprintHeight : 1, w = model != nullptr ? model->footprintWidth : 1;
                const int32_t r0 = object.row + 1, c0 = object.col + 1;
                std::optional<TileCoord> spot;
                int32_t best = 1 << 30;
                for ( int32_t r = r0 - 2; r < r0 + h + 2; ++r )
                    for ( int32_t c = c0 - 2; c < c0 + w + 2; ++c ) {
                        if ( r < 0 || c < 0 || r >= map.dimension || c >= map.dimension || ( r >= r0 && r < r0 + h && c >= c0 && c < c0 + w ) )
                            continue;
                        const TileCoord tile{ r, c };
                        if ( !seaWater( map, object.level, r, c ) || occupied.count( tile ) != 0 || objectBlocked.count( tile ) != 0 || boardableShips.count( tile ) != 0 )
                            continue;
                        const int32_t distance = std::max( std::max( r0 - r, r - ( r0 + h - 1 ) ), std::max( c0 - c, c - ( c0 + w - 1 ) ) );
                        if ( distance < best ) {
                            best = distance;
                            spot = tile;
                        }
                    }
                const std::vector<std::pair<int32_t, int32_t>> price{ { H4Map::MATERIAL_GOLD, 1000 }, { H4Map::MATERIAL_WOOD, 10 } };
                if ( !spot ) {
                    say( "full" );
                    return true;
                }
                if ( kingdom.materials[player][H4Map::MATERIAL_GOLD] < 1000 || kingdom.materials[player][H4Map::MATERIAL_WOOD] < 10 ) {
                    say( "Denied", price );
                    return true;
                }
                const std::string question = replaceToken( replaceToken( adventureObjectText( "shipyard", "", "Initial" ), "%material_list", "1000 gold and 10 wood" ), "%object_name", title );
                std::cout << title << where << ": " << question << std::endl;
                // The ship takes its faction from the visiting hero's class (Knight/Priest life ... Barbarian
                // might); 🟡 not traced in FUN_005200B0.
                int32_t alignment = 6; // the archive's generic ship, for a hero whose class the map left random
                if ( heroPlayed && !startingHero.randomClass && startingHero.mainClass < 11 )
                    alignment = std::min<int32_t>( startingHero.mainClass / 2, 5 );
                const TileCoord launch = *spot;
                const int32_t level = object.level;
                visitDialog = [&, title, question, price, alignment, launch, level, player]() {
                    if ( std::getenv( "H4_AUTO_YES" ) == nullptr && !Game::askAdventureQuestion( title, question, price ) )
                        return;
                    kingdom.materials[player][H4Map::MATERIAL_GOLD] -= 1000;
                    kingdom.materials[player][H4Map::MATERIAL_WOOD] -= 10;
                    map.ships.push_back( { launch.row, launch.col, level, player, static_cast<int8_t>( alignment ), false } );
                    boardableShips.insert( launch );
                    occupied.insert( launch );
                    std::cout << "A ship is launched at " << launch.row << "," << launch.col << std::endl;
                    refreshAfterVisit();
                };
                return true;
            }
            if ( object.majorType == "tavern" ) {
                // t_adv_tavern, visit FUN_004705E0 (ADVENTURE_MAP.md 56c): "empty" once a hero was hired
                // here (until the restock, FUN_00470DF0), "denied" with no free army slot (FUN_0063FC80),
                // otherwise the hire-hero dialog (FUN_00743F40) with every class at 2000 gold
                // (FUN_007373E0 with no alignment). The hero bought joins the army (FUN_0063FAA0) and
                // is paid for (FUN_007E3D80).
                const std::string title = adventureObjectText( "tavern", "", "name" );
                visitDialogSound = AudioId::DIALOGUE_TAVERN;
                bool room = false;
                for ( const ArmySlotInfo & slot : army )
                    room = room || slot.empty();
                if ( object.tavernHired || !room ) {
                    const std::string text = adventureObjectText( "tavern", "", object.tavernHired ? "empty" : "denied" );
                    std::cout << title << where << ": " << text << std::endl;
                    visitDialog = [title, text]() { Game::showAdventureMessage( title, text, {} ); };
                    return true;
                }
                std::cout << title << where << ": hire a hero for 2000 gold" << std::endl;
                const size_t objectIndex = visited.object;
                visitDialog = [&, objectIndex, player]() {
                    const std::array<Game::HireHeroClass, 11> classes = hireHeroClasses( -1, map.heroes, map.gameSeed );
                    // 🟡 The original draws from the game's global LCG; the engine seeds one per visit.
                    uint32_t lcg = map.gameSeed ^ ( static_cast<uint32_t>( kingdom.day ) * 0x9E3779B9u ) ^ ( static_cast<uint32_t>( objectIndex ) * 7919u );
                    int32_t & gold = kingdom.materials[player][H4Map::MATERIAL_GOLD];
                    const Game::HireHeroChoice choice = runHireHeroDialog( adventureObjectText( "tavern", "", "name" ), classes, gold, lcg );
                    if ( choice.heroClass < 0 )
                        return;
                    ArmySlotInfo * slot = nullptr;
                    for ( ArmySlotInfo & candidate : army )
                        if ( slot == nullptr && candidate.empty() )
                            slot = &candidate;
                    if ( slot == nullptr )
                        return;
                    H4Map::Hero hired;
                    hired.mainClass = static_cast<uint8_t>( choice.heroClass );
                    hired.gender = choice.gender;
                    hired.player = player;
                    hired.keyword = choice.keyword;
                    for ( int32_t portraitIndex = 0; !AdvActor::portraitKeyword( portraitIndex ).empty(); ++portraitIndex ) {
                        std::string key = AdvActor::portraitKeyword( portraitIndex );
                        std::transform( key.begin(), key.end(), key.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                        if ( key == choice.keyword ) {
                            hired.portrait = static_cast<uint16_t>( portraitIndex );
                            break;
                        }
                    }
                    // The hero rides with the army, off the map (level -1), as a freed prisoner does.
                    hired.level = -1;
                    map.heroes.push_back( hired );
                    const size_t index = map.heroes.size() - 1;
                    if ( kingdom.parked.size() < map.heroes.size() )
                        kingdom.parked.resize( map.heroes.size() );
                    Kingdom::HeroState & state = kingdom.parked[index];
                    state.started = true;
                    state.experience = experienceForLevel( 1 );
                    state.skills = startingSkills( hired );
                    state.skillsSet = true;
                    state.armyFilled = true;
                    *slot = ArmySlotInfo{};
                    slot->hero = true;
                    slot->heroIndex = static_cast<int32_t>( index );
                    gold -= classes[static_cast<size_t>( choice.heroClass )].price;
                    map.objects[objectIndex].tavernHired = true;
                    std::cout << "Hired " << heroDisplayName( hired, map.gameSeed ) << " (" << baseClassNames[static_cast<size_t>( choice.heroClass )]
                              << ", map hero " << index << "); " << gold << " gold left" << std::endl;
                    drawMaterials( true );
                    drawArmyInfo( true );
                };
                return true;
            }
            return false;
        };
        // Towers, the Cartographer, the Window of the Magi and oracles (ADVENTURE_MAP.md 55). False for
        // any other object.
        const auto visitLookoutSite = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            const std::string & type = object.majorType;
            if ( object.level < 0 || heroPlayer >= kingdom.heroes.size()
                 || ( type != "tower" && type != "cartographer" && type != "hut_of_the_magi" && type != "obelisk" ) )
                return false;
            std::string lowerName = object.name;
            std::transform( lowerName.begin(), lowerName.end(), lowerName.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            const std::string where = " at " + std::to_string( object.row + 1 ) + "," + std::to_string( object.col + 1 );
            const uint8_t player = heroPlayer;
            const auto show = [&]( const std::string & title, const std::string & text, const int sound ) {
                std::cout << title << where << ": " << text << std::endl;
                visitDialogSound = sound;
                visitDialog = [title, text]() { Game::showAdventureMessage( title, text, {} ); };
            };
            if ( type == "tower" || type == "cartographer" ) {
                // t_tower / t_cartographer, shared visit FUN_008423B0: vtable +0xBC reveals its area to
                // the visitor's team, +0xB4 marks the team (a bit per team at +0x48, the AI's value
                // FUN_00842120 is 0 then), +0xB8 shows its text: a tower's "Initial" by minor type
                // (tower, redwood_tree, ice_spire), the Cartographer's "Initial" or "Empty".
                // ❓ Not yet: the shroud (the engine draws the whole map), so nothing is revealed.
                const bool seen = kingdom.lookouts[player].count( visited.object ) != 0;
                kingdom.lookouts[player].insert( visited.object );
                if ( type == "cartographer" ) {
                    show( adventureObjectText( "cartographer", "", "name" ), adventureObjectText( "cartographer", "", seen ? "Empty" : "Initial" ), AudioId::DIALOGUE_TOWER );
                    return true;
                }
                std::string minor = object.minorType;
                if ( adventureObjectText( "tower", minor, "name" ).empty() )
                    minor = lowerName.find( "redwood" ) != std::string::npos ? "redwood_tree" : lowerName.find( "ice" ) != std::string::npos ? "ice_spire" : "tower";
                show( adventureObjectText( "tower", minor, "name" ), adventureObjectText( "tower", minor, "Initial" ), AudioId::DIALOGUE_TOWER );
                return true;
            }
            if ( type == "hut_of_the_magi" ) {
                // t_magi_hut, visit FUN_00842B60: the view moves over each Eye of the Magi of the hut's
                // colour (FUN_00843FC0 / FUN_00842E70) and reveals around it; "Initial". 🟡 The engine
                // has no shroud to lift and does not tour the eyes; it lists them.
                const int32_t colour = keyColour( object.name );
                std::vector<std::string> eyes;
                for ( const H4Map::PlacedObject & eye : map.objects )
                    if ( eye.majorType == "eye_of_the_magi" && eye.level >= 0 && keyColour( eye.name ) == colour )
                        eyes.push_back( std::to_string( eye.row + 1 ) + "," + std::to_string( eye.col + 1 ) );
                kingdom.lookouts[player].insert( visited.object );
                std::cout << "  eyes of its colour:";
                for ( const std::string & eye : eyes )
                    std::cout << " " << eye;
                std::cout << std::endl;
                const std::array<const char *, 6> hutMinors{ "red", "blue", "green", "orange", "purple", "teal" };
                const std::string colouredName = colour >= 0 ? adventureObjectText( "hut_of_the_magi", hutMinors[static_cast<size_t>( colour )], "name" ) : std::string();
                show( colouredName.empty() ? objectTextFor( "hut_of_the_magi", "", "name" ) : colouredName,
                      adventureObjectText( "hut_of_the_magi", "", "Initial" ), AudioId::DIALOGUE_MAGI );
                return true;
            }
            // Oracles (t_adv_obelisk, visit FUN_004495C0), grouped by colour (type +0x4C): once the
            // colour's treasure is claimed (FUN_004DFA40) "completed"; a player who has seen this one
            // (a byte per player at +0x4C) "Empty"; else it is marked, the player's count for the
            // colour grows (FUN_007E10E0 / FUN_007E10D0) and, with every oracle of the colour seen,
            // the treasure's place is shown (FUN_00449C60); "Initial". Sound 0x10 (dialogue.puzzle).
            // ❓ Not yet: the puzzle map and digging for the treasure.
            const size_t dot = lowerName.find_last_of( '.' );
            const std::string colour = dot == std::string::npos ? lowerName : lowerName.substr( dot + 1 );
            const std::string title = adventureObjectText( "obelisk", colour, "name" ).empty() ? adventureObjectText( "obelisk", "", "name" )
                                                                                               : adventureObjectText( "obelisk", colour, "name" );
            if ( kingdom.lookouts[player].count( visited.object ) != 0 ) {
                show( title, adventureObjectText( "obelisk", "", "Empty" ), AudioId::DIALOGUE_PUZZLE );
                return true;
            }
            kingdom.lookouts[player].insert( visited.object );
            size_t seen = 0, total = 0;
            std::string marker;
            for ( size_t i = 0; i < map.objects.size(); ++i ) {
                const H4Map::PlacedObject & other = map.objects[i];
                std::string otherName = other.name;
                std::transform( otherName.begin(), otherName.end(), otherName.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                const size_t otherDot = otherName.find_last_of( '.' );
                if ( otherDot == std::string::npos || otherName.substr( otherDot + 1 ) != colour )
                    continue;
                if ( other.majorType == "obelisk" ) {
                    ++total;
                    seen += kingdom.lookouts[player].count( i );
                }
                else if ( other.majorType == "obelisk_marker" )
                    marker = std::to_string( other.row + 1 ) + "," + std::to_string( other.col + 1 ) + " on level " + std::to_string( other.level );
            }
            std::cout << "  " << seen << " of " << total << " " << colour << " oracles seen" << ( seen == total && !marker.empty() ? ": the treasure lies at " + marker : "" )
                      << std::endl;
            show( title, adventureObjectText( "obelisk", "", "Initial" ), AudioId::DIALOGUE_PUZZLE );
            return true;
        };
        // Shrines of Magic (t_adv_shrine, visit FUN_0046B8A0; ADVENTURE_MAP.md 54): the shrine's spell
        // (+0x48, rolled at game start among the allowed spells of its school and level); every hero
        // who does not know it (FUN_0046D240) tries to learn it (hero vtable +0xFC, FUN_0072DD30:
        // spell level <= the school's magic skill mastery + 1). "initial" with the spell when someone
        // learned it, "empty" when they knew it already, else "denied". False for any other object.
        const auto visitShrine = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || object.majorType != "shrine" || heroPlayer >= kingdom.heroes.size() )
                return false;
            std::string lowerName = object.name;
            std::transform( lowerName.begin(), lowerName.end(), lowerName.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            // "shrines.Chaos 1": the school and the spell level.
            int32_t school = alignmentOfName( object.minorType );
            for ( const char * word : { "life", "order", "death", "chaos", "nature" } )
                if ( school < 0 && lowerName.find( word ) != std::string::npos )
                    school = alignmentOfName( word );
            int32_t spellLevel = 0;
            for ( const char c : lowerName )
                if ( c >= '1' && c <= '5' )
                    spellLevel = c - '0';
            if ( school < 0 || spellLevel == 0 )
                return true;
            if ( object.taughtSpell < 0 ) {
                const auto allowed = [&object]( const int32_t spell ) {
                    const size_t byte = static_cast<size_t>( spell ) / 8u;
                    return object.spellMask.size() <= byte || ( object.spellMask[byte] >> ( spell % 8 ) & 1 ) != 0;
                };
                std::vector<int32_t> candidates;
                for ( int32_t spell = 0; spell < 188; ++spell ) {
                    const SpellInfo info = spellInfo( spell );
                    if ( info.school == school && info.level == spellLevel && info.teachable && allowed( spell ) )
                        candidates.push_back( spell );
                }
                if ( candidates.empty() )
                    return true;
                uint32_t seed = map.gameSeed ^ ( static_cast<uint32_t>( visited.object ) * 0x85EBCA6Bu );
                seed = seed * 0x343FDu + 0x269EC3u;
                object.taughtSpell = candidates[( seed >> 16 & 0x7FFFu ) % candidates.size()];
            }
            const SpellInfo spell = spellInfo( object.taughtSpell );
            static constexpr std::array<const char *, 5> schoolNames{ "Life", "Order", "Death", "Chaos", "Nature" };
            std::string title = objectTextFor( "shrine", "", "name" );
            for ( const auto & [token, value] : { std::pair<std::string, std::string>{ "%spell_level", std::to_string( spellLevel ) },
                                                  { "%magic_type", schoolNames[static_cast<size_t>( school )] } } )
                for ( size_t at = title.find( token ); at != std::string::npos; at = title.find( token ) )
                    title.replace( at, token.size(), value );
            Kingdom::HeroState & hero = kingdom.heroes[heroPlayer];
            if ( !hero.skillsSet && !playingArmy ) {
                hero.skills = startingSkills( startingHero );
                hero.skillsSet = true;
            }
            const bool hasHero = !playingArmy && std::any_of( army.begin(), army.end(), []( const ArmySlotInfo & slot ) { return slot.hero; } );
            const char * key = "denied";
            std::vector<Game::AdventureStat> stats;
            if ( hasHero && hero.spells.count( object.taughtSpell ) != 0 )
                key = "Empty";
            else if ( hasHero && spell.level <= masteryOf( hero.skills, 4 + school ) + 1 ) {
                hero.spells.insert( object.taughtSpell );
                key = "Initial";
                static constexpr std::array<const char *, 5> sets{ "life", "order", "death", "chaos", "nature" };
                stats.push_back( { spell.name, 0, "", spell.name, std::string( "layers.icons.spells." ) + sets[static_cast<size_t>( school )] + ".52.h4d" } );
            }
            std::string text = objectTextFor( "shrine", "", key );
            for ( size_t at = text.find( "%spell_name" ); at != std::string::npos; at = text.find( "%spell_name" ) )
                text.replace( at, std::string( "%spell_name" ).size(), spell.name );
            // "denied": the magic skill it needs (level L: that school's mastery L - 1).
            const std::string needed = skillDisplayName( 4 + school, std::max( 0, spell.level - 1 ) );
            for ( size_t at = text.find( "%skill_name" ); at != std::string::npos; at = text.find( "%skill_name" ) )
                text.replace( at, std::string( "%skill_name" ).size(), needed );
            std::cout << title << " at " << object.row + 1 << "," << object.col + 1 << ": " << text << " (" << spell.name << ", " << hero.spells.size() << " spells known)"
                      << std::endl;
            visitDialogSound = AudioId::DIALOGUE_SHRINE;
            visitDialog = [title, text, stats]() { Game::showAdventureStatMessage( title, text, stats ); };
            return true;
        };
        // An artifact lying on the map (t_adv_artifact / t_adv_spell_artifact, heroes4.exe FUN_00430070,
        // ADVENTURE_MAP.md 46): it leaves the map, a human sees its "Pick Up Text" under its name with
        // its icon and dialogue.treasure, and it goes to the army (FUN_0051DBF0) - here the hero.
        const auto visitArtifact = [&]( const size_t visitableIndex ) -> bool {
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            if ( object.level < 0 || object.majorType != "artifact" || heroPlayer >= kingdom.heroes.size() )
                return false;
            const std::string artifact = object.name;
            kingdom.heroes[heroPlayer].artifacts.push_back( artifact );
            const std::string title = Game::artifactDisplayName( artifact );
            const std::string text = Game::artifactPickUpText( artifact );
            std::cout << title << " at " << object.row + 1 << "," << object.col + 1 << ": " << text << " (" << kingdom.heroes[heroPlayer].artifacts.size()
                      << " artifacts carried)" << std::endl;
            visitDialogSound = AudioId::DIALOGUE_TREASURE;
            visitDialog = [title, text, artifact]() { Game::showAdventureMessage( title, text, {}, { artifact } ); };
            takeOffMap( visited );
            refreshAfterVisit();
            return true;
        };
        const auto pickUpMaterial = [&]( const size_t visitableIndex ) {
            if ( visitArtifact( visitableIndex ) || visitResourceSite( visitableIndex ) || visitHeroBooster( visitableIndex ) || visitBonusSite( visitableIndex )
                 || visitTravelSite( visitableIndex ) || visitSkillSite( visitableIndex )
                 || visitShrine( visitableIndex ) || visitLookoutSite( visitableIndex )
                 || visitPrison( visitableIndex ) || visitShopSite( visitableIndex ) )
                return;
            const Visitable & visited = visitables[visitableIndex];
            H4Map::PlacedObject & object = map.objects[visited.object];
            const bool campfire = object.majorType == "campfire";
            std::string lowerName = object.name;
            std::transform( lowerName.begin(), lowerName.end(), lowerName.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            const bool chest = object.majorType == "treasure" && lowerName == "resources.treasure chest";
            const bool seaChest = object.majorType == "treasure" && lowerName == "water objects.sea chest";
            // A backpack, skeleton or mage's chest (t_adv_travelers_backpack / t_adv_skeleton /
            // t_adv_mages_chest): one artifact, shown by their shared visit FUN_00443E20. The key
            // their texts are filed under in table.adventure object.
            std::pair<const char *, const char *> artifactHolder{};
            if ( object.majorType == "treasure" && lowerName == "resources.traveler's backpack" )
                artifactHolder = { "treasure", "travelers_backpack" };
            else if ( object.majorType == "treasure" && lowerName == "resources.mage's chest" )
                artifactHolder = { "treasure", "mages_chest" };
            else if ( object.majorType == "corpse" )
                artifactHolder = { "corpse", "" };
            else if ( object.majorType == "shipwreck_survivor" )
                artifactHolder = { "shipwreck_survivor", "" }; // t_adv_shipwreck_survivor: the same visit, FUN_00443E20
            const bool wagon = object.majorType == "medicine_wagon";
            const bool treasure = chest || seaChest || artifactHolder.first != nullptr || wagon;
            if ( ( object.material < 0 && !campfire && !treasure ) || object.level < 0 || heroPlayer >= kingdom.materials.size() )
                return;
            const auto replace = []( std::string text, const std::string & token, const std::string & value ) {
                const size_t at = text.find( token );
                if ( at != std::string::npos )
                    text.replace( at, token.size(), value );
                return text;
            };
            Materials & owned = kingdom.materials[heroPlayer];
            // What a treasure object held goes to the hero (FUN_0051DBF0).
            const auto giveArtifacts = [&]( const std::vector<std::string> & given ) {
                std::vector<std::string> & carried = kingdom.heroes[heroPlayer].artifacts;
                carried.insert( carried.end(), given.begin(), given.end() );
            };
            visitDialogSound = chest ? AudioId::DIALOGUE_TREASURE_CHEST : AudioId::DIALOGUE_TREASURE;
            constexpr std::array<const char *, H4Map::MATERIAL_COUNT> materialNames{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
            if ( campfire ) {
                // heroes4.exe FUN_005AEDA0: the gold and the other material go to the visitor, and a
                // human sees the campfire's "Initial" text with %material_list filled in, the materials
                // shown as icons (FUN_00558050), with sound 0x1B.
                std::vector<std::pair<int32_t, int32_t>> given;
                std::string list;
                for ( size_t material = 0; material < owned.size(); ++material ) {
                    if ( object.contents[material] <= 0 )
                        continue;
                    owned[material] += object.contents[material];
                    given.emplace_back( static_cast<int32_t>( material ), object.contents[material] );
                    list += ( list.empty() ? "" : " and " ) + std::to_string( object.contents[material] ) + " " + materialNames[material];
                }
                std::string text = adventureObjectText( "campfire", "", "Initial" );
                const size_t token = text.find( "%material_list" );
                if ( token != std::string::npos )
                    text.replace( token, std::string( "%material_list" ).size(), list );
                std::cout << "Campfire at " << object.row + 1 << "," << object.col + 1 << ": " << text << std::endl;
                visitDialog = [text, given]() { Game::showAdventureMessage( "Campfire", text, given ); };
            }
            else if ( artifactHolder.first != nullptr ) {
                // heroes4.exe FUN_00443E20: the object leaves the map and a human sees its "Initial" text,
                // %artifact_name the artifact's name and %an_artifact its name with article, above the
                // artifact, with sound 0x1B; the artifact goes to the hero.
                const std::string artifact = object.contentArtifacts.empty() ? std::string() : object.contentArtifacts.front();
                const std::string title = adventureObjectText( artifactHolder.first, artifactHolder.second, "name" );
                const std::string text = replace( replace( adventureObjectText( artifactHolder.first, artifactHolder.second, "Initial" ), "%artifact_name",
                                                           Game::artifactDisplayName( artifact ) ),
                                                  "%an_artifact", Game::artifactDisplayName( artifact, true ) );
                std::cout << title << " at " << object.row + 1 << "," << object.col + 1 << ": " << text << std::endl;
                std::vector<std::string> artifacts;
                if ( !artifact.empty() )
                    artifacts.push_back( artifact );
                giveArtifacts( artifacts );
                visitDialog = [title, text, artifacts]() { Game::showAdventureMessage( title, text, {}, artifacts ); };
            }
            else if ( wagon ) {
                // heroes4.exe FUN_00446B30: the potions go to the hero, the wagon leaves the map, and a human
                // sees its "Initial" text with %artifact_list = the names, "A, B and C", above the potions.
                // Sound 0x1B. ❓ Not yet: the "empty" text (the wagon's list is never empty here).
                std::string list;
                for ( size_t i = 0; i < object.contentArtifacts.size(); ++i ) {
                    list += Game::artifactDisplayName( object.contentArtifacts[i] );
                    if ( i + 2 < object.contentArtifacts.size() )
                        list += ", ";
                    else if ( i + 1 < object.contentArtifacts.size() )
                        list += " and ";
                }
                const std::string title = adventureObjectText( "medicine_wagon", "", "name" );
                const std::string text = replace( adventureObjectText( "medicine_wagon", "", "Initial" ), "%artifact_list", list );
                std::cout << title << " at " << object.row + 1 << "," << object.col + 1 << ": " << text << std::endl;
                const std::vector<std::string> potions = object.contentArtifacts;
                giveArtifacts( potions );
                visitDialog = [title, text, potions]() { Game::showAdventureMessage( title, text, {}, potions ); };
            }
            else if ( seaChest ) {
                // heroes4.exe FUN_00468D90. Gold: it goes to the player, text "gold" with %material
                // ("1000 gold", FUN_007503E0) above the gold. Otherwise text "Artifact", whose
                // %an_artifact the original fills with the bare name (FUN_00430430 mode 0 - no
                // article), above the artifact. Sound 0x1B. ❓ Not yet: only a hero on a boat can
                // reach one, and boats are not in yet.
                const int32_t gold = object.contents[H4Map::MATERIAL_GOLD];
                const std::string title = adventureObjectText( "treasure", "sea_chest", "name" );
                if ( gold > 0 ) {
                    owned[H4Map::MATERIAL_GOLD] += gold;
                    const std::string text = replace( adventureObjectText( "treasure", "sea_chest", "gold" ), "%material", std::to_string( gold ) + " gold" );
                    std::cout << title << " at " << object.row + 1 << "," << object.col + 1 << ": " << text << std::endl;
                    visitDialog = [title, text, gold]() { Game::showAdventureMessage( title, text, { { H4Map::MATERIAL_GOLD, gold } } ); };
                }
                else {
                    const std::string artifact = object.contentArtifacts.empty() ? std::string() : object.contentArtifacts.front();
                    const std::string text = replace( adventureObjectText( "treasure", "sea_chest", "artifact" ), "%an_artifact", Game::artifactDisplayName( artifact ) );
                    std::cout << title << " at " << object.row + 1 << "," << object.col + 1 << ": " << text << std::endl;
                    std::vector<std::string> artifacts;
                    if ( !artifact.empty() )
                        artifacts.push_back( artifact );
                    giveArtifacts( artifacts );
                    visitDialog = [title, text, artifacts]() { Game::showAdventureMessage( title, text, {}, artifacts ); };
                }
            }
            else if ( chest ) {
                // heroes4.exe FUN_00475400. Gold: a human hero chooses (FUN_008C7260) - keep it, or
                // donate it for gold - 500 experience (FUN_00641310). No gold: the chest held an
                // artifact (FUN_00474A70). Both play sound 0x1C. The donated experience goes to the
                // hero's record (Kingdom::HeroState), and so does the artifact.
                const int32_t gold = object.contents[H4Map::MATERIAL_GOLD];
                if ( gold > 0 ) {
                    const int32_t experience = gold - 500;
                    const std::string text = adventureObjectText( "treasure", "treasure_chest", "Initial" );
                    const std::vector<Game::AdventureChoice> choices{
                        { ImageId::LAYERS_ICONS_MATERIALS_64, 3, std::to_string( gold ),
                          replace( adventureObjectText( "treasure", "treasure_chest", "gold" ), "%material", std::to_string( gold ) + " gold" ) },
                        { ImageId::LAYERS_ICONS_STATS_44, 2, std::to_string( experience ),
                          replace( adventureObjectText( "treasure", "treasure_chest", "experience" ), "%experience", std::to_string( experience ) ) } };
                    std::cout << "Treasure chest at " << object.row + 1 << "," << object.col + 1 << ": " << gold << " gold or " << experience << " experience - \"" << choices[0].description << "\" / \""
                              << choices[1].description << "\"" << std::endl;
                    const uint8_t player = heroPlayer;
                    // Keep the reward text at the chest's map position after its dialog closes.
                    const H4Map::VertexGrid * vertices = heroLevel < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( heroLevel )] : nullptr;
                    engine4heroes::Point at = tileTopPixel( object.row + 1, object.col + 1 );
                    at.y -= vertices != nullptr ? vertices->height( object.row, object.col ) : 0;
                    visitDialog = [&kingdom, &drawMaterials, &showFloatingText, text, choices, gold, experience, player, at]() {
                        if ( Game::showAdventureChoice( text, choices ) == 0 ) {
                            kingdom.materials[player][H4Map::MATERIAL_GOLD] += gold;
                            showFloatingText( "+" + std::to_string( gold ) + " gold", at );
                        }
                        else {
                            kingdom.heroes[player].experience += experience;
                            showFloatingText( "+" + std::to_string( experience ) + " experience", at );
                        }
                        drawMaterials( true );
                    };
                }
                else {
                    // %an_artifact: the artifact's "Name With Article" (FUN_00430430 mode 1).
                    const std::string artifact = object.contentArtifacts.empty() ? std::string() : object.contentArtifacts.front();
                    const std::string title = adventureObjectText( "treasure", "treasure_chest", "name" );
                    const std::string text
                        = replace( adventureObjectText( "treasure", "treasure_chest", "artifact" ), "%an_artifact", Game::artifactDisplayName( artifact, true ) );
                    std::cout << "Treasure chest at " << object.row + 1 << "," << object.col + 1 << ": " << text << std::endl;
                    std::vector<std::string> artifacts;
                    if ( !artifact.empty() )
                        artifacts.push_back( artifact );
                    giveArtifacts( artifacts );
                    visitDialog = [title, text, artifacts]() { Game::showAdventureMessage( title, text, {}, artifacts ); };
                }
            }
            else {
                owned[static_cast<size_t>( object.material )] += object.materialAmount;
            }
            // Off every level for the rest of the game (this screen is rebuilt from `map` after a
            // dialog or a level change), and out of this one's blocking and drawing now.
            object.level = -1;
            for ( const TileCoord & cell : visited.cells ) {
                visitableAt.erase( cell );
                occupied.erase( cell );
                objectBlocked.erase( cell );
            }
            baseScene = ObjectRenderer::prepare( map, viewLevel );
            ObjectRenderer::addArmies( baseScene, map, viewLevel, viewLevel == heroLevel && !idle ? startingHero.row : -1, viewLevel == heroLevel && !idle ? startingHero.col : -1 );
            buildArrowScene( pendingPath );
            if ( !campfire && !treasure ) {
                // The pile's tile, raised to its terrain height like the pile itself.
                const H4Map::VertexGrid * vertices = heroLevel < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( heroLevel )] : nullptr;
                engine4heroes::Point at = tileTopPixel( object.row + 1, object.col + 1 );
                at.y -= vertices != nullptr ? vertices->height( object.row, object.col ) : 0;
                showFloatingText( "+" + std::to_string( object.materialAmount ) + " " + materialNames[static_cast<size_t>( object.material )], at );
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_PICK_UP_01 + static_cast<int>( pickUpSoundRandom() % 6 ) );
            }
            drawMaterials( true );
            sceneChanged = true;
            // A campfire or a chest had its own ambient loop.
            updateAmbientSounds();
        };

        // A town the hero walks into (heroes4.exe t_town, vtable 0x00995F4C, visit FUN_00897230,
        // ADVENTURE_MAP.md 48): its own player's opens (FUN_00897170). Anyone else's - another
        // player's or a neutral one - is attacked (FUN_00896480): with an empty garrison
        // (FUN_0063FCB0) there is no fight and FUN_00896830 takes it at once, "You have captured
        // %town_name." (strings.text town_captured_town.misc), and it opens as the hero's own. False
        // when it does not open.
        const auto enterTown = [&]( const size_t visitableIndex ) -> bool {
            H4Map::PlacedObject & object = map.objects[visitables[visitableIndex].object];
            if ( object.owner == heroPlayer )
                return true;
            const int32_t townIndex = visitables[visitableIndex].town;
            const std::string townName = townIndex >= 0 && !towns[static_cast<size_t>( townIndex )].name.empty() ? towns[static_cast<size_t>( townIndex )].name
                                                                                                                  : std::string( "the town" );
            if ( !object.guards.empty() || object.garrisonHero ) {
                // ❓ Not yet: combat. A garrisoned town cannot be taken until it exists.
                std::cout << townName << " at " << object.row + 1 << "," << object.col + 1 << " is defended by its garrison (" << object.guards.size()
                          << " stacks" << ( object.garrisonHero ? ", a hero" : "" ) << "); taking it needs combat, which the engine does not have yet." << std::endl;
                return false;
            }
            const uint8_t previous = object.owner;
            object.owner = heroPlayer;
            // The town list gains it (it keeps the town that was selected, if any).
            if ( townIndex >= 0 ) {
                const int32_t selected = selectedTown >= 0 && static_cast<size_t>( selectedTown ) < townSelectionChoices.size()
                                             ? static_cast<int32_t>( townSelectionChoices[static_cast<size_t>( selectedTown )] )
                                             : -1;
                towns[static_cast<size_t>( townIndex )].owner = heroPlayer;
                collectTownChoices();
                updateTownScroll();
                selectedTown = -1;
                for ( size_t i = 0; i < townSelectionChoices.size(); ++i )
                    if ( static_cast<int32_t>( townSelectionChoices[i] ) == selected )
                        selectedTown = static_cast<int>( i );
                drawTownSelections( true );
            }
            for ( MinimapMarker & marker : minimapMarkers )
                if ( marker.radius == 3 && marker.at.x == tileOnMinimap( object.row, object.col ).x && marker.at.y == tileOnMinimap( object.row, object.col ).y )
                    marker.colour = minimapPlayerColour( heroPlayer );
            refreshAfterVisit();
            const std::string text = "You have captured " + townName + ".";
            std::cout << text << " (from player " << static_cast<int>( previous ) << ")" << std::endl;
            // The message first, then the town opens as the hero's own.
            visitDialogSound = AudioId::NONE;
            visitDialog = [&townToOpen, text, townIndex]() {
                Game::showAdventureMessage( "", text, {} );
                townToOpen = townIndex;
            };
            return false;
        };
        // Boarding and landing (ADVENTURE_MAP.md 58). A ship is an army object of its own; a hero
        // steps onto its tile and it becomes the hero's, drawn in its place from then on and moving
        // with it on the sea pool of movement. Stepping ashore leaves the ship standing on the tile
        // it was on, free for any hero to board, and the hero walks on as itself on the land pool.
        std::optional<TileCoord> droppedShip; // the tile a ship was left on, until the step ashore is done
        const auto embark = [&]() {
            if ( idle || heroPlayer >= kingdom.heroes.size() || kingdom.heroes[heroPlayer].aboard() )
                return;
            const auto boat = std::find_if( map.ships.begin(), map.ships.end(),
                                            [&]( const H4Map::Ship & ship ) { return !ship.heroOnBoard && ship.level == heroLevel && ship.row == heroRow && ship.col == heroCol; } );
            if ( boat == map.ships.end() )
                return;
            Kingdom::HeroState & state = kingdom.heroes[heroPlayer];
            state.ship = boat->alignment < 0 ? 6 : boat->alignment; // never "not aboard"
            map.ships.erase( boat );
            boardableShips.erase( TileCoord{ heroRow, heroCol } );
            state.lighthouse = std::any_of( map.objects.begin(), map.objects.end(), [player = heroPlayer]( const H4Map::PlacedObject & object ) {
                return object.level >= 0 && object.majorType == "lighthouse" && object.owner == player;
            } );
            state.swapMovementPools( true );
            // Boarding ends the day's movement unless the army has the Seaman's Hat (FUN_00522560, 58h).
            if ( shipChangePenalty() ) {
                state.movement = 0;
                state.restMovement = 0;
            }
            seaMode = true;
            heroActor = AdvActor::shipResource( state.ship );
            heroModel = heroModelFor( "wait", heroFacing );
            heroFrame = -1;
            std::cout << "Boarded a ship at " << heroRow << "," << heroCol << ": movement " << state.movement << " at sea (" << state.restMovement << " left on land)" << std::endl;
            refreshAfterVisit();
        };
        const auto disembark = [&]( const TileCoord & to ) {
            if ( idle || heroPlayer >= kingdom.heroes.size() || !kingdom.heroes[heroPlayer].aboard() || seaWater( map, heroLevel, to.row, to.col ) )
                return;
            Kingdom::HeroState & state = kingdom.heroes[heroPlayer];
            map.ships.push_back( { heroRow, heroCol, heroLevel, heroPlayer, static_cast<int8_t>( state.ship ), false } );
            boardableShips.insert( TileCoord{ heroRow, heroCol } );
            droppedShip = TileCoord{ heroRow, heroCol };
            state.ship = -1;
            state.swapMovementPools( false );
            seaMode = false;
            heroActor = landActor;
            heroModel = heroModelFor( "wait", heroFacing );
            heroFrame = -1;
            std::cout << "Landed at " << to.row << "," << to.col << ": movement " << state.movement << " on land (" << state.restMovement << " left at sea)" << std::endl;
            refreshAfterVisit();
        };
        // Out of movement also means the next step costs more than is left today: the hero stops
        // on the last green arrow instead of spending the remainder on a red one. A hero with a
        // full day's movement may always take a step, so no single step can strand it.
        const auto outOfMovement = [&]() {
            if ( heroPlayer >= kingdom.heroes.size() )
                return false;
            const int32_t left = kingdom.heroes[heroPlayer].movement;
            if ( left <= 0 )
                return true;
            if ( pendingPath.empty() || left >= dailyLandMovement )
                return false;
            return stepCost( map, heroLevel, TileCoord{ heroRow, heroCol }, pendingPath.front() ) > left;
        };
        const auto stepHero = [&]( const uint32_t nowMs ) -> bool {
            // The camera glides after the hero (followHero) rather than jumping a tile at a time.
            const auto centerCameraOnHero = [&]() {
                if ( !heroCameraFollow ) {
                    heroCameraFollow = true;
                    heroCameraX = viewCenter.x;
                    heroCameraY = viewCenter.y;
                    heroCameraLast = std::chrono::steady_clock::now();
                    panVelocityX = panVelocityY = 0.0; // no coasting pan fighting the follow
                }
            };

            // The hero's tile, and the camera if it is following it, after a step lands.
            const auto finishStep = [&]() {
                // The step's cost comes off today's movement (FUN_004FF180: cost < left ? left - cost
                // : the day is over). Deliberate difference: outOfMovement stops the hero before a
                // step it cannot pay in full, so the clamp to 0 only hits a full-day first step.
                if ( heroPlayer < kingdom.heroes.size() ) {
                    int32_t & left = kingdom.heroes[heroPlayer].movement;
                    const int32_t cost = stepCost( map, heroLevel, TileCoord{ heroRow, heroCol }, heroStepTo );
                    left = cost < left ? left - cost : 0;
                }
                occupied.erase( TileCoord{ heroRow, heroCol } );
                deckStands.erase( { heroLevel, heroRow, heroCol } );
                heroRow = heroStepTo.row;
                heroCol = heroStepTo.col;
                if ( heroStepTo.plane == 1 )
                    deckStands.insert( { heroLevel, heroRow, heroCol } );
                occupied.insert( TileCoord{ heroRow, heroCol } );
                if ( droppedShip ) { // the ship the hero stepped off stays where it was, blocking the tile
                    occupied.insert( *droppedShip );
                    droppedShip.reset();
                    // Landing ends the day's movement unless the army has the Seaman's Hat (FUN_005214D0, 58h).
                    if ( heroPlayer < kingdom.heroes.size() && shipChangePenalty() ) {
                        kingdom.heroes[heroPlayer].movement = 0;
                        kingdom.heroes[heroPlayer].restMovement = 0;
                    }
                }
                // A new tile can mean new terrain music (heroes4.exe FUN_004D7800).
                playTerrainMusic( heroTerrainType() );
                // ... and other objects in earshot (FUN_005039F0).
                updateAmbientSounds();
                heroPixelX = 0;
                heroPixelY = 0;
                heroStepProgress = 0;
                // The arrows the hero has walked past are gone; the rest of the path stays lit.
                buildArrowScene( pendingPath );
                // Onto a free ship: the hero boards it (the path ends there).
                if ( boardableShips.count( TileCoord{ heroRow, heroCol } ) != 0 )
                    embark();
                // The follow camera, started with the walk, keeps the hero centred from here; a
                // player who panned away during the walk is not pulled back on every tile.
            };

            // When the next step is into a visitable object it is not walked: the journey ends in
            // front of the entrance, facing it; a town then opens once the hero stands (townToOpen).
            const auto enterObjectIfNext = [&]() {
                if ( pendingPath.empty() )
                    return false;
                // The next step is onto another of the player's armies: stop and meet it.
                if ( const auto other = friendAt.find( pendingPath.front() ); other != friendAt.end() ) {
                    heroFacing = facingOf( pendingPath.front().row - heroRow, pendingPath.front().col - heroCol );
                    armyToMeet = other->second;
                    pendingPath.clear();
                    buildArrowScene( pendingPath );
                    return true;
                }
                const auto visitable = visitableAt.find( pendingPath.front() );
                if ( visitable == visitableAt.end() )
                    return false;
                heroFacing = facingOf( pendingPath.front().row - heroRow, pendingPath.front().col - heroCol );
                townToOpen = visitables[visitable->second].town;
                if ( townToOpen >= 0 && !enterTown( visitable->second ) )
                    townToOpen = -1;
                pendingPath.clear();
                buildArrowScene( pendingPath );
                pickUpMaterial( visitable->second );
                return true;
            };

            // No actor art for this hero (a random hero the map never resolved): the coloured
            // marker just hops from tile to tile.
            if ( heroModel == nullptr ) {
                if ( !outOfMovement() && enterObjectIfNext() )
                    return true;
                if ( stopRequested || outOfMovement() ) {
                    stopRequested = false;
                    if ( !pendingPath.empty() ) {
                        shownPath = pendingPath;
                        shownDestination = shownPath.back();
                        pendingPath.clear();
                        buildArrowScene( shownPath );
                        return true;
                    }
                }
                if ( pendingPath.empty() || nowMs - heroPhaseStart < static_cast<uint32_t>( tileWalkMs ) )
                    return false;
                heroPhaseStart = nowMs;
                heroStepTo = pendingPath.front();
                pendingPath.pop_front();
                disembark( heroStepTo );
                finishStep();
                centerCameraOnHero(); // no walk phases to start the follow from: every hop does
                return true;
            }

            // Switches to another action group, keeping the facing. A group an actor does not have
            // (not every actor has prewalk/postwalk) leaves the model alone and is reported missing
            // so the state machine can skip that phase.
            const auto useGroup = [&]( const char * action ) {
                const AdvObject::Model * next = heroModelFor( action, heroFacing );
                if ( next != nullptr )
                    heroModel = next;
                return next != nullptr;
            };

            // Honours a stop request: what is left of the walk becomes the shown path, arrows and
            // all, waiting for the click on its destination that sends the hero on.
            const auto haltIfRequested = [&]() {
                // Out of movement stops the hero like a click: the rest of the path stays on screen.
                if ( !stopRequested && !outOfMovement() )
                    return;
                stopRequested = false;
                if ( pendingPath.empty() )
                    return;
                shownPath = pendingPath;
                shownDestination = shownPath.back();
                pendingPath.clear();
                buildArrowScene( shownPath );
            };

            // Whether the army stops at the end of the step it is taking (heroStepTo): the path ends,
            // a stop was asked for, the next tile is an object or army it meets (enterObjectIfNext),
            // or this step leaves too little movement for the next (outOfMovement; landing leaves
            // none without the Seaman's Hat).
            const auto stepEndsWalk = [&]() {
                if ( pendingPath.empty() || stopRequested )
                    return true;
                const TileCoord & next = pendingPath.front();
                if ( friendAt.count( next ) != 0 || visitableAt.count( next ) != 0 )
                    return true;
                if ( heroPlayer >= kingdom.heroes.size() )
                    return false;
                int32_t left = kingdom.heroes[heroPlayer].movement;
                const int32_t cost = stepCost( map, heroLevel, TileCoord{ heroRow, heroCol }, heroStepTo );
                left = cost < left ? left - cost : 0;
                if ( droppedShip && shipChangePenalty() )
                    left = 0;
                if ( left <= 0 )
                    return true;
                return left < dailyLandMovement && stepCost( map, heroLevel, heroStepTo, next ) > left;
            };

            const auto beginStep = [&]() {
                heroStepTo = pendingPath.front();
                pendingPath.pop_front();
                heroFacing = facingOf( heroStepTo.row - heroRow, heroStepTo.col - heroCol );
                disembark( heroStepTo ); // a step onto land leaves the ship behind and the hero walks as itself
                useGroup( "walk" );
                // A step straight after another starts where that one ended exactly, not at this
                // frame, so no time is lost at tile boundaries and the pace stays even; the walk
                // cycle carries on across the steps of one move.
                if ( heroPhase == HeroPhase::Walk ) {
                    heroPhaseStart += static_cast<uint32_t>( tileWalkMs );
                }
                else {
                    heroPhaseStart = nowMs;
                    heroWalkCycleStart = nowMs;
                }
                heroPhase = HeroPhase::Walk;
                heroStepProgress = 0;
            };

            switch ( heroPhase ) {
            case HeroPhase::Stand: {
                if ( ( stopRequested || outOfMovement() ) && !pendingPath.empty() ) {
                    haltIfRequested();
                    return true;
                }
                if ( pendingPath.empty() )
                    return false;
                if ( enterObjectIfNext() ) { // already in front of the gate
                    useGroup( "wait" );
                    return true;
                }
                // The camera starts gliding to the hero as soon as movement starts, and follows it
                // for the whole walk (followHero).
                centerCameraOnHero();
                // Face the first step before the legs start: prewalk is the hero rising out of its
                // standing pose, so it is played in the direction it is about to walk.
                heroFacing = facingOf( pendingPath.front().row - heroRow, pendingPath.front().col - heroCol );
                heroPhaseStart = nowMs;
                // The army sets off at once: heroes4.exe's step timing (FUN_00544720) gives the
                // prewalk a distance of its own - the actor's first header value, against the walk
                // cycle's second (ADVENTURE_MAP.md 58e) - so the prewalk frames already carry it
                // into the first step. A ship's is 16 of a 96-unit, 24-frame cycle: two thirds of a
                // tile, which it used to spend standing still.
                beginStep();
                heroPreWalkShare = preWalkShare();
                if ( useGroup( "prewalk" ) ) {
                    heroPhase = HeroPhase::PreWalk;
                    heroPhaseStart = nowMs;
                    heroFrame = 0;
                }
                return true;
            }
            case HeroPhase::PreWalk: {
                // The step already begun (beginStep): the prewalk's frames play while it covers its
                // share of the step, at the option's travel speed; then the walk goes on from
                // there. An actor whose prewalk covers nothing plays it standing, at the animation
                // speed, as before.
                const int32_t frameCount = std::max( 1, heroModel->frameCount() );
                const int32_t duration = heroPreWalkShare > 0 ? std::max( 1, heroPreWalkShare * tileWalkMs / 1000 ) : frameCount * heroFrameMs;
                const int32_t elapsed = static_cast<int32_t>( nowMs - heroPhaseStart );
                if ( elapsed < duration ) {
                    const int32_t frame = std::min( frameCount - 1, elapsed * frameCount / duration );
                    const int32_t progress = heroPreWalkShare * elapsed / duration;
                    const engine4heroes::Point from = tileTopPixel( heroRow, heroCol );
                    const engine4heroes::Point to = tileTopPixel( heroStepTo.row, heroStepTo.col );
                    const int32_t pixelX = ( to.x - from.x ) * progress / 1000;
                    const int32_t pixelY = ( to.y - from.y ) * progress / 1000;
                    const bool changed = pixelX != heroPixelX || pixelY != heroPixelY || frame != heroFrame;
                    heroPixelX = pixelX;
                    heroPixelY = pixelY;
                    heroStepProgress = progress;
                    heroFrame = frame;
                    return changed;
                }
                useGroup( "walk" );
                heroPhase = HeroPhase::Walk;
                heroPhaseStart = nowMs - static_cast<uint32_t>( heroPreWalkShare * tileWalkMs / 1000 );
                heroWalkCycleStart = nowMs;
                return true;
            }
            case HeroPhase::PostWalk: {
                // The postwalk carrying the end of the last step (heroPostWalkShare, see
                // postWalkShare): its frames spread over that share of the step at the option's
                // travel speed, then the army has arrived and whatever it walked to happens.
                if ( heroPostWalkShare > 0 ) {
                    const int32_t frameCount = std::max( 1, heroModel->frameCount() );
                    const int32_t duration = std::max( 1, heroPostWalkShare * tileWalkMs / 1000 );
                    const int32_t elapsed = static_cast<int32_t>( nowMs - heroPhaseStart );
                    if ( elapsed < duration ) {
                        const int32_t frame = std::min( frameCount - 1, elapsed * frameCount / duration );
                        const int32_t progress = 1000 - heroPostWalkShare + heroPostWalkShare * elapsed / duration;
                        const engine4heroes::Point from = tileTopPixel( heroRow, heroCol );
                        const engine4heroes::Point to = tileTopPixel( heroStepTo.row, heroStepTo.col );
                        const int32_t pixelX = ( to.x - from.x ) * progress / 1000;
                        const int32_t pixelY = ( to.y - from.y ) * progress / 1000;
                        const bool changed = pixelX != heroPixelX || pixelY != heroPixelY || frame != heroFrame;
                        heroPixelX = pixelX;
                        heroPixelY = pixelY;
                        heroStepProgress = progress;
                        heroFrame = frame;
                        return changed;
                    }
                    heroPostWalkShare = 0;
                    finishStep();
                    haltIfRequested();
                    enterObjectIfNext();
                    if ( !pendingPath.empty() ) { // the walk goes on after all
                        beginStep();
                        return true;
                    }
                    heroPhase = HeroPhase::Stand;
                    heroFrame = -1;
                    useGroup( "wait" );
                    return true;
                }
                // A one-shot sequence: its frames are played once, driven off the phase's own start
                // rather than the map clock, and then the next phase begins.
                const int32_t frameCount = std::max( 1, heroModel->frameCount() );
                const int32_t index = static_cast<int32_t>( nowMs - heroPhaseStart ) / heroFrameMs;
                if ( index < frameCount ) {
                    if ( index == heroFrame )
                        return false;
                    heroFrame = index;
                    return true;
                }
                heroPhase = HeroPhase::Stand;
                heroFrame = -1;
                useGroup( "wait" );
                return true;
            }
            case HeroPhase::Walk: {
                const int32_t elapsed = static_cast<int32_t>( nowMs - heroPhaseStart );
                const int32_t progress = std::min( 1000, elapsed * 1000 / tileWalkMs );
                // The walk cycle runs on the clock at the fixed animation speed, independent of how
                // fast the option moves the army, and carries on across tiles so a path of several
                // steps is one continuous gait.
                const int32_t frameCount = std::max( 1, heroModel->frameCount() );
                const int32_t frame = static_cast<int32_t>( ( nowMs - heroWalkCycleStart ) / static_cast<uint32_t>( heroFrameMs ) % static_cast<uint32_t>( frameCount ) );
                // The tile's top vertex moves by half a tile on each axis per step.
                const engine4heroes::Point from = tileTopPixel( heroRow, heroCol );
                const engine4heroes::Point to = tileTopPixel( heroStepTo.row, heroStepTo.col );
                // The last step ends in the postwalk, which carries its last part (postWalkShare):
                // the army arrives as the postwalk ends instead of playing it standing. It takes over
                // where its share begins (or where the walk was, when a fast tick went past that
                // point), never before the prewalk ended: a ship's two cover 4/3 of a tile.
                if ( const int32_t share = postWalkShare(); share > 0 && progress >= 1000 - share && stepEndsWalk() && useGroup( "postwalk" ) ) {
                    const int32_t begin = std::min( 999, std::max( 1000 - share, heroStepProgress ) );
                    heroPixelX = ( to.x - from.x ) * begin / 1000;
                    heroPixelY = ( to.y - from.y ) * begin / 1000;
                    heroStepProgress = begin;
                    heroPostWalkShare = 1000 - begin;
                    heroPhase = HeroPhase::PostWalk;
                    heroPhaseStart = nowMs;
                    heroFrame = 0;
                    return true;
                }
                const int32_t pixelX = ( to.x - from.x ) * progress / 1000;
                const int32_t pixelY = ( to.y - from.y ) * progress / 1000;
                const bool changed = pixelX != heroPixelX || pixelY != heroPixelY || frame != heroFrame;
                heroPixelX = pixelX;
                heroPixelY = pixelY;
                heroStepProgress = progress;
                heroFrame = frame;
                if ( progress < 1000 )
                    return changed;

                finishStep();
                haltIfRequested(); // a click stops the hero on the tile it has just reached
                enterObjectIfNext();
                if ( !pendingPath.empty() ) {
                    beginStep();
                    return true;
                }
                heroPhaseStart = nowMs;
                if ( useGroup( "postwalk" ) ) {
                    heroPhase = HeroPhase::PostWalk;
                    heroFrame = 0;
                }
                else {
                    heroPhase = HeroPhase::Stand;
                    heroFrame = -1;
                    useGroup( "wait" );
                }
                return true;
            }
            }
            return false;
        };

        // The follow camera: while the hero walks, the view eases towards where the hero is drawn
        // - its tile plus the slide towards the next one - every frame, so it moves as smoothly as
        // the hero instead of jumping a tile at a time. It trails slightly at walking speed and
        // settles on the hero once it stands. Wall-clock time, so the frame rate does not change it.
        const auto followHero = [&]( bool & cameraMoved ) {
            if ( !heroCameraFollow )
                return;
            const auto clockNow = std::chrono::steady_clock::now();
            const double seconds = std::min( std::chrono::duration<double>( clockNow - heroCameraLast ).count(), 0.1 );
            heroCameraLast = clockNow;

            const engine4heroes::Point previousCenter = viewCenter;
            const engine4heroes::Point heroTile = tileTopPixel( heroRow, heroCol );
            viewCenter = { heroTile.x + heroPixelX, heroTile.y + heroPixelY };
            clampView(); // aim at where the camera may actually go
            const double targetX = viewCenter.x;
            const double targetY = viewCenter.y;
            const double blend = 1.0 - std::exp( -seconds / heroFollowTime );
            heroCameraX += ( targetX - heroCameraX ) * blend;
            heroCameraY += ( targetY - heroCameraY ) * blend;

            const bool heroStill = pendingPath.empty() && heroPhase != HeroPhase::Walk;
            if ( heroStill && std::abs( targetX - heroCameraX ) < 0.5 && std::abs( targetY - heroCameraY ) < 0.5 ) {
                heroCameraX = targetX;
                heroCameraY = targetY;
                heroCameraFollow = false;
            }
            viewCenter = { static_cast<int32_t>( std::lround( heroCameraX ) ), static_cast<int32_t>( std::lround( heroCameraY ) ) };
            clampView();
            cameraMoved = cameraMoved || viewCenter != previousCenter;
        };

        // The camera glide: smoothstep from the start to the target, on wall-clock time.
        const auto glideCamera = [&]( bool & cameraMoved ) {
            if ( !cameraGlide.active )
                return;
            if ( heroCameraFollow ) {
                cameraGlide.active = false; // the hero's follow camera has the view
                return;
            }
            const double t = std::min( 1.0, std::chrono::duration<double>( std::chrono::steady_clock::now() - cameraGlide.start ).count() / cameraGlideSeconds );
            const double eased = t * t * ( 3.0 - 2.0 * t );
            const engine4heroes::Point previousCenter = viewCenter;
            viewCenter = { static_cast<int32_t>( std::lround( cameraGlide.fromX + ( cameraGlide.to.x - cameraGlide.fromX ) * eased ) ),
                           static_cast<int32_t>( std::lround( cameraGlide.fromY + ( cameraGlide.to.y - cameraGlide.fromY ) * eased ) ) };
            clampView();
            if ( t >= 1.0 )
                cameraGlide.active = false;
            cameraMoved = cameraMoved || viewCenter != previousCenter;
        };

        // Moves the hero on and lets the camera follow it. Returns true when anything about the
        // hero changed; `cameraMoved` is set when the view moved, which needs the terrain re-rendered.
        // An army on the move plays its walk sound in a loop - a ship "hero ship.walk", a hero "hero horse.walk" (🟡 the
        // horse for a hero is inferred from the resource; a creature army has none yet) (FUN_00545AC0 loads "hero ship.walk" for the
        // mover, FUN_00545D90 starts it as the move begins; ADVENTURE_MAP.md 58b); it ends with the move
        // and with this screen.
        struct MoveSoundGuard
        {
            ~MoveSoundGuard()
            {
                AudioManager::stopMoveSound();
            }
        } moveSoundGuard;
        const auto advanceHero = [&]( const uint32_t nowMs, bool & cameraMoved ) -> bool {
            const bool changed = stepHero( nowMs );
            AudioManager::setMoveSound( heroPhase == HeroPhase::Stand ? std::string()
                                        : seaMode ? "sound.hero ship.walk.h4d" : !playingArmy && !idle ? "sound.hero horse.walk.h4d" : std::string() );
            followHero( cameraMoved );
            glideCamera( cameraMoved );
            return changed;
        };

        // Converts a region of frameSurface into the display.
        const auto present = [&]( const TerrainRaster::ClipRect & r ) {
            uint32_t * out = display.image();
            for ( int32_t y = r.top; y < r.bottom; ++y ) {
                const size_t row = static_cast<size_t>( y ) * static_cast<size_t>( frameSurface.width );
                uint32_t * outRow = out + static_cast<size_t>( viewport.y + y ) * static_cast<size_t>( display.width() ) + viewport.x;
                for ( int32_t x = r.left; x < r.right; ++x )
                    outRow[x] = TerrainRaster::rgb565ToImagePixel( frameSurface.pixels[row + static_cast<size_t>( x )] );
            }
        };

        // Debug FPS counter, toggled with F11 (ours, not the original's): presented frames in the
        // last second, the current frame cap, and the average time a tick spent drawing. It is
        // drawn on top of the map's top-left corner as part of whatever present covers it, so it
        // does not cost a present of its own. Remembered for the rest of the run.
        static bool fpsVisible = false;
        std::string fpsLabel = "FPS: ...";
        bool fpsLabelChanged = true;
        int32_t fpsFrames = 0;
        double fpsWorkSeconds = 0.0;
        auto fpsWindowStart = std::chrono::steady_clock::now();
        const auto fpsBox = [&]() {
            const engine4heroes::Text text{ fpsLabel, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::WHITE } };
            return engine4heroes::Rect{ viewport.x + 6, viewport.y + 6, text.width() + 12, text.height() + 8 };
        };
        const auto drawFps = [&]() {
            const engine4heroes::Rect box = fpsBox();
            engine4heroes::Image backing( box.width, box.height );
            backing.fill( 0xFF000000u );
            engine4heroes::Blit( backing, display, box.x, box.y );
            const engine4heroes::Text text{ fpsLabel, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::WHITE } };
            text.draw( box.x + 6, box.y + 5, display );
            fpsLabelChanged = false;
            return box;
        };

        // Whole view: terrain copy, every object, the hero, then present.
        const auto compose = [&]( const uint32_t timeMs ) {
            frameSurface = terrainSurface;
            // The path arrows are part of objectScene (ADVENTURE_MAP.md 43k) and the hero is
            // sorted in with it (43m).
            ObjectRenderer::render( frameSurface, objectScene, camera, sceneTime( timeMs ), { 0, 0, frameSurface.width, frameSurface.height }, heroEntries() );
            drawMapBorder( frameSurface, camera, { 0, 0, frameSurface.width, frameSurface.height } );
            present( { 0, 0, frameSurface.width, frameSurface.height } );
            drawHero();
            drawFloatingText();
            drawFramePieces( viewport );
            drawMinimap();
            if ( fpsVisible )
                drawFps();
            display.render();
        };

        redrawPanelOverlays = [&]( const engine4heroes::Rect & area ) {
            const auto touches = [&area]( const engine4heroes::Rect & r ) {
                return r.width > 0 && r.x < area.x + area.width && area.x < r.x + r.width && r.y < area.y + area.height && area.y < r.y + r.height;
            };
            const engine4heroes::Rect & dayScroll = adventureFrame.dayScroll;
            if ( touches( { dayScroll.x, dayScroll.y, std::max( dayScroll.width, 200 ), std::max( dayScroll.height, dayScrollArt.background.height() ) } ) )
                drawDate( false );
            // The End Turn art and the flip reach a few pixels past the marker.
            const engine4heroes::Rect & endTurn = adventureFrame.endTurn;
            if ( touches( { endTurn.x - 8, endTurn.y - 8, endTurn.width + 16, endTurn.height + 16 } ) )
                drawEndTurnButton( false );
            const std::vector<engine4heroes::Rect> rings = ringRects();
            if ( !rings.empty() && touches( { rings.front().x, rings.front().y, rings.front().width, rings.back().y + rings.back().height - rings.front().y } ) )
                drawArmyList( false );
            if ( touches( armyInfoArea ) )
                drawArmyInfo( false );
            const int32_t townX = townListBox.x;
            if ( touches( { townX, townListBox.y, townSelectionArt.rowWidth + 8, townListBox.height } ) )
                drawTownSelections( false );
        };

        // Only the rectangles of objects whose animation frame changed (the game invalidates just
        // those, FUN_00782350): per rectangle, restore terrain, redraw every object overlapping it
        // in painter's order, present that area.
        std::vector<TerrainRaster::ClipRect> dirty;
        const auto composeChanged = [&]( const uint32_t fromMs, const uint32_t toMs, const bool presentFrame ) {
            if ( !showAnimations )
                return;
            dirty.clear();
            objectScene.changedRects( camera, frameSurface.width, frameSurface.height, fromMs, toMs, dirty );
            const std::vector<ObjectRenderer::Entry> hero = heroEntries();
            // The hero is not in objectScene, so its flag (and a standing hero's idle frames) are
            // checked on their own - otherwise the flag over a standing hero never waved.
            ObjectRenderer::Scene heroOnly;
            heroOnly.mapSize = map.dimension;
            heroOnly.entries = hero;
            heroOnly.changedRects( camera, frameSurface.width, frameSurface.height, fromMs, toMs, dirty );
            if ( dirty.empty() )
                return;
            TerrainRaster::ClipRect united = dirty.front();
            for ( const TerrainRaster::ClipRect & r : dirty ) {
                for ( int32_t y = r.top; y < r.bottom; ++y ) {
                    const size_t row = static_cast<size_t>( y ) * static_cast<size_t>( frameSurface.width );
                    std::copy_n( terrainSurface.pixels.data() + row + r.left, r.right - r.left, frameSurface.pixels.data() + row + r.left );
                }
                // The hero is culled and clipped like any other entry (43l, 43m).
                ObjectRenderer::render( frameSurface, objectScene, camera, toMs, r, hero );
                drawMapBorder( frameSurface, camera, r );
                present( r );
                united = { std::min( united.left, r.left ), std::min( united.top, r.top ), std::max( united.right, r.right ), std::max( united.bottom, r.bottom ) };
                drawFramePieces( { viewport.x + r.left, viewport.y + r.top, r.right - r.left, r.bottom - r.top } );
            }
            // The counter goes back on top when a changed object overlapped it.
            if ( fpsVisible && presentFrame ) {
                const engine4heroes::Rect box = fpsBox();
                const bool overlaps = viewport.x + united.left < box.x + box.width && box.x < viewport.x + united.right
                                      && viewport.y + united.top < box.y + box.height && box.y < viewport.y + united.bottom;
                if ( overlaps || fpsLabelChanged ) {
                    drawFps();
                    united = { std::min( united.left, box.x - viewport.x ), std::min( united.top, box.y - viewport.y ),
                               std::max( united.right, box.x + box.width - viewport.x ), std::max( united.bottom, box.y + box.height - viewport.y ) };
                }
            }
            // One present per tick: its cost barely depends on the area.
            if ( presentFrame )
                display.render( engine4heroes::Rect{ viewport.x + united.left, viewport.y + united.top, united.right - united.left, united.bottom - united.top } );
        };

        const auto redraw = [&]() {
            renderTerrain();
            lastAnimationTime = animationClock();
            compose( lastAnimationTime );
        };
        std::function<void()> updateMenuBackground;
        if ( showAnimations ) {
            updateMenuBackground = [&]() {
                const uint32_t now = animationClock();
                composeChanged( lastAnimationTime, now, false );
                lastAnimationTime = now;
            };
        }

        // Mouse panning uses the outer 20 pixels of the physical window on all four sides,
        // including the top and bottom of the right-hand UI pane.
        constexpr int32_t horizontalBand = 20;
        constexpr int32_t verticalBand = 20;
        const int32_t rightBandStart = display.width() - horizontalBand;
        const int32_t bottomBandStart = display.height() - verticalBand;
        const auto inScrollBand = [&]( const engine4heroes::Point & p ) {
            if ( p.x < 0 || p.x >= display.width() || p.y < 0 || p.y >= display.height() )
                return false;
            return p.x < horizontalBand || p.x >= rightBandStart || p.y < verticalBand || p.y >= bottomBandStart;
        };

        // Pan direction this frame, as -1/0/1 per axis: held arrow keys, or the mouse over the
        // decorative border - which is also where the arrow cursor shows.
        struct PanIntent
        {
            engine4heroes::Point step;
            bool fromFrame;
        };
        const auto panDirection = [&]() {
            PanIntent pan{ { 0, 0 }, false };
            const bool * keys = SDL_GetKeyboardState( nullptr );
            if ( keys[SDL_SCANCODE_LEFT] )
                --pan.step.x;
            if ( keys[SDL_SCANCODE_RIGHT] )
                ++pan.step.x;
            if ( keys[SDL_SCANCODE_UP] )
                --pan.step.y;
            if ( keys[SDL_SCANCODE_DOWN] )
                ++pan.step.y;
            if ( pan.step.x == 0 && pan.step.y == 0 && SDL_GetMouseFocus() != nullptr && inScrollBand( events.getMouseCursorPos() ) ) {
                const engine4heroes::Point & mouse = events.getMouseCursorPos();
                pan.fromFrame = true;
                if ( mouse.x < horizontalBand )
                    --pan.step.x;
                else if ( mouse.x >= rightBandStart )
                    ++pan.step.x;
                if ( mouse.y < verticalBand )
                    --pan.step.y;
                else if ( mouse.y >= bottomBandStart )
                    ++pan.step.y;
            }
            return pan;
        };

        // Edge scrolling starts at keyboard speed on the band's inner pixel and rises linearly
        // to twice that speed on the outermost screen pixel.
        const auto framePanSpeed = [&]( const int32_t position, const int32_t bandStart, const int32_t bandEnd, const int32_t direction ) {
            if ( direction < 0 )
                return panSpeed + panSpeed * ( bandEnd - 1 - position ) / std::max( 1, bandEnd - bandStart - 1 );
            if ( direction > 0 )
                return panSpeed + panSpeed * ( position - bandStart ) / std::max( 1, bandEnd - bandStart - 1 );
            return panSpeed;
        };

        // The scroll arrow over the border, the horse over a tile the hero can reach, the pointer
        // anywhere else. `shownCursor` is 0..8 for a scroll arrow, -1 for the pointer and -3 for
        // the horse; -2 only until the first update.
        constexpr int32_t cursorPointer = -1;
        constexpr int32_t cursorMove = -3;
        constexpr int32_t cursorActivate = -4; // the rearing horse: the path ends by visiting an object
        constexpr int32_t cursorExchange = -6; // the path ends by meeting another of the player's armies
        // On a ship (layers.cursor.boat_move / boat_activate / anchor, the same layout as the horses):
        // over water the ship can sail to, over an object it can visit, over a free shore tile it can
        // land on (ADVENTURE_MAP.md 58).
        constexpr int32_t cursorBoatMove = -7;
        constexpr int32_t cursorBoatActivate = -8;
        constexpr int32_t cursorAnchor = -9;
        int32_t shownCursor = -2;
        int32_t shownCursorTurns = 1;
        // A stack being dragged in the army strip: the pressed slot (-1 for none), whether the
        // cursor has moved off it yet, and whether it is a Shift split. The cursor carries the
        // stack's portrait meanwhile (t_drag_creature, FUN_00706CC0: its "portrait").
        int32_t armyDragFrom = -1;
        bool armyDragActive = false;
        bool armyDragSplit = false;
        bool armyLeftWasDown = false;
        engine4heroes::Point armyDragStart{ 0, 0 };
        constexpr int32_t cursorDrag = -5;
        const auto updateCursor = [&]( const engine4heroes::Point & step ) {
            if ( armyDragActive && armyDragFrom >= 0 ) {
                if ( shownCursor == cursorDrag )
                    return;
                const ArmySlotInfo & stack = army[static_cast<size_t>( armyDragFrom )];
                const engine4heroes::Sprite * portrait = stack.hero ? slotHeroPortrait( stack ) : creatureIcon( stack.creature );
                if ( portrait != nullptr && !portrait->empty() ) {
                    shownCursor = cursorDrag;
                    Cursor::Get().setCustomImage( *portrait, { portrait->width() / 2, portrait->height() / 2 } );
                    return;
                }
            }
            const bool overBorder = SDL_GetMouseFocus() != nullptr && inScrollBand( events.getMouseCursorPos() );
            int32_t wanted = cursorPointer;
            if ( overBorder && scrollCursors.valid() && ( step.x != 0 || step.y != 0 ) )
                wanted = ( step.y + 1 ) * 3 + ( step.x + 1 );
            // The exchange cursor also over an empty ship a land army boards: heroes4.exe boards by
            // meeting the ship, an army of its own (FUN_00522560, ADVENTURE_MAP.md 58f/58h).
            else if ( exchangeCursor.valid() && !hoverPath.empty() && ( friendAt.count( hoverTile ) != 0 || boardableShips.count( hoverTile ) != 0 ) )
                wanted = cursorExchange;
            else if ( seaMode && boatActivateCursor.valid() && !hoverPath.empty() && visitableAt.count( hoverTile ) != 0 )
                wanted = cursorBoatActivate;
            // The anchor over any land tile the ship's path ends on: the path sails to the shore
            // beside it and lands from there, from any distance (ADVENTURE_MAP.md 58d).
            else if ( seaMode && anchorCursor.valid() && !hoverPath.empty() && !seaWater( map, heroLevel, hoverTile.row, hoverTile.col ) )
                wanted = cursorAnchor;
            else if ( seaMode && boatMoveCursor.valid() && !hoverPath.empty() )
                wanted = cursorBoatMove;
            else if ( activateCursor.valid() && !hoverPath.empty() && visitableAt.count( hoverTile ) != 0 )
                wanted = cursorActivate;
            else if ( moveCursor.valid() && !hoverPath.empty() )
                wanted = cursorMove;
            // The horse carries the number of turns the journey takes (no number for this one, then
            // 2, 3, 4+): the path walked day by day with today's movement left and 1500 each day
            // after, every step paid in full or ending the day (ADVENTURE_MAP.md 49).
            int32_t turns = 1;
            const bool isJourney = wanted == cursorMove || wanted == cursorActivate || wanted == cursorExchange || wanted == cursorBoatMove || wanted == cursorBoatActivate || wanted == cursorAnchor;
            if ( isJourney ) {
                int32_t left = heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].movement : dailyLandMovement;
                // At sea a day brings the sea pool (ADVENTURE_MAP.md 58).
                const int32_t daily = heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].dailyMovement() : dailyLandMovement;
                TileCoord previous{ heroRow, heroCol };
                const bool penalty = shipChangePenalty();
                for ( const TileCoord & tile : hoverPath ) {
                    const int32_t cost = stepCost( map, heroLevel, previous, tile );
                    // A step that costs more than is left waits for tomorrow (see outOfMovement).
                    if ( left <= 0 || ( cost > left && left < daily ) ) {
                        ++turns;
                        left = daily;
                    }
                    left = cost < left ? left - cost : 0;
                    if ( penalty && changesElement( previous, tile ) ) // boarding or landing ends the day
                        left = 0;
                    previous = tile;
                }
                turns = std::min( turns, 4 );
            }
            if ( wanted == shownCursor && turns == shownCursorTurns )
                return;
            shownCursor = wanted;
            shownCursorTurns = turns;
            if ( isJourney ) {
                const MoveCursor & cursor = wanted == cursorMove ? moveCursor : wanted == cursorExchange ? exchangeCursor : wanted == cursorBoatMove ? boatMoveCursor : wanted == cursorBoatActivate ? boatActivateCursor : wanted == cursorAnchor ? anchorCursor : activateCursor;
                const engine4heroes::Sprite * horse = cursor.forTurns( turns );
                if ( horse != nullptr ) {
                    Cursor::Get().setCustomImage( *horse, { cursor.hotspot.x - horse->x(), cursor.hotspot.y - horse->y() } );
                    return;
                }
            }
            else if ( wanted >= 0 && scrollCursors.arrow[static_cast<size_t>( wanted )] != nullptr ) {
                const engine4heroes::Sprite & arrow = *scrollCursors.arrow[static_cast<size_t>( wanted )];
                const engine4heroes::Point & hotspot = scrollCursors.hotspot[static_cast<size_t>( wanted )];
                Cursor::Get().setCustomImage( arrow, { hotspot.x - arrow.x(), hotspot.y - arrow.y() } );
                return;
            }
            Cursor::Get().SetThemes( Cursor::POINTER, true );
        };

        drawFrame(); // static: later redraws only touch the viewport
        drawArmyList( false );
        drawArmyInfo( false );
        int hoveredMenuButton = -1;
        int pressedMenuButton = -1;
        drawMenuButtons( hoveredMenuButton, pressedMenuButton );
        redraw();
        // Help texts (UI.md 5, "Help texts"). Each panel element has a balloon text - shown after
        // the cursor has rested on it for a second (FUN_0071DBF0 -> FUN_007209E0 -> t_help_balloon)
        // - and a right-click text, shown in a message box while the right button is held
        // (FUN_007200A0 -> FUN_00845290). The texts are table.interface.h4d's, keyed as heroes4.exe
        // keys them; the skill holders' are table.skills' and table.creature_abilities'.
        // ❓ Not yet: the army strip's slots, the name and class line, the army list's column and
        // the town list.
        struct PanelHelp
        {
            engine4heroes::Rect area{ 0, 0, 0, 0 };
            std::string balloon;
            std::string rightClick;
        };
        const auto panelHelpAt = [&]( const engine4heroes::Point & point ) -> PanelHelp {
            const auto contains = []( const engine4heroes::Rect & r, const engine4heroes::Point & p ) {
                return r.width > 0 && p.x >= r.x && p.x < r.x + r.width && p.y >= r.y && p.y < r.y + r.height;
            };
            const auto fromTable = [&]( const engine4heroes::Rect & area, const char * window, const char * item,
                                        const std::vector<std::pair<std::string, std::string>> & values = {} ) {
                const auto [balloon, rightClick] = interfaceHelp( window, item );
                return PanelHelp{ area, fillText( balloon, values ), fillText( rightClick, values ) };
            };
            // The menu strip's buttons, in their spec order (the adventure_map rows).
            static constexpr std::array<const char *, 7> menuItems{ "system_menu", "game_menu", "underground", "cast_spell", "move_army", "marketplace", "kingdom_overview" };
            for ( size_t i = 0; i < menuButtons.size() && i < menuItems.size(); ++i )
                if ( contains( menuButtons[i].hit, point ) )
                    return fromTable( menuButtons[i].hit, "adventure_map", i == 2 && viewLevel != 0 ? "surface" : menuItems[i] );
            if ( endTurnButtonLoaded && contains( endTurnButton.hit, point ) )
                return fromTable( endTurnButton.hit, "adventure_map", "end_turn" );
            if ( contains( { adventureFrame.dayScroll.x, adventureFrame.dayScroll.y, 193, 48 }, point ) )
                return fromTable( { adventureFrame.dayScroll.x, adventureFrame.dayScroll.y, 193, 48 }, "adventure_map", "calendar" );
            if ( contains( minimapBox, point ) )
                return fromTable( minimapBox, "adventure_map", "mini_map" );
            for ( size_t slot = 0; slot < townSelectionHitRects.size(); ++slot ) {
                const size_t choice = townListOffset + slot;
                if ( choice < townSelectionChoices.size() && contains( townSelectionHitRects[slot], point ) ) {
                    const Town & town = towns[townSelectionChoices[choice]];
                    return { townSelectionHitRects[slot], town.name.empty() ? Game::townName( town.faction ) : town.name, {} };
                }
            }
            static constexpr std::array<const char *, 7> materialItems{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
            for ( size_t i = 0; i < adventureFrame.materialValues.size(); ++i )
                if ( contains( adventureFrame.materialValues[i], point ) )
                    return fromTable( adventureFrame.materialValues[i], "shared", materialItems[i] );

            // The army list: each hero's ring (FUN_00541830's help texts).
            const std::vector<engine4heroes::Rect> rings = ringRects();
            for ( size_t i = 0; i < rings.size() && armyListOffset + i < ownHeroes.size(); ++i ) {
                const engine4heroes::Rect & ring = rings[i];
                const size_t heroIndex = ownHeroes[armyListOffset + i];
                const bool played = heroIndex == kingdom.activeHero;
                const H4Map::Hero & hero = map.heroes[heroIndex];
                const engine4heroes::Rect moveBar{ ring.x + ringArt.moveBar.x(), ring.y + ringArt.moveBar.y(), ringArt.moveBar.width(), ringArt.moveBar.height() };
                const engine4heroes::Rect strengthBar{ ring.x + ringArt.strengthBar.x(), ring.y + ringArt.strengthBar.y(), ringArt.strengthBar.width(),
                                                       ringArt.strengthBar.height() };
                if ( contains( moveBar, point ) ) {
                    const int32_t movement = played ? ringMovement() : kingdom.parked[heroIndex].movement;
                    return fromTable( moveBar, "shared", "army_ring_distance", { { "distance", std::to_string( movement / 100 ) } } );
                }
                if ( contains( strengthBar, point ) )
                    return fromTable( strengthBar, "shared", "army_ring_strength" );
                const engine4heroes::Rect portrait{ ring.x + ringArt.portrait.x, ring.y + ringArt.portrait.y, ringArt.portrait.width, ringArt.portrait.height };
                if ( contains( portrait, point ) ) {
                    // "<name>, level <level> <class>". 🟡 The exact format string is not traced.
                    const int32_t experience = played ? ( heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].experience : 0 )
                                                      : std::max( kingdom.parked[heroIndex].experience, experienceForLevel( hero.startLevel ) );
                    return { portrait,
                             heroDisplayName( hero, map.gameSeed ) + ", level " + std::to_string( levelOfExperience( experience ) )
                                 + ( hero.mainClass < heroClassNames.size() ? std::string( " " ) + heroClassNames[hero.mainClass] : std::string() ),
                             {} };
                }
            }
            // ... and each heroless army's: its bars, and its creatures' names on the portrait.
            for ( size_t i = 0; i < rings.size(); ++i ) {
                const size_t k = armyListOffset + i;
                if ( k < ownHeroes.size() || k >= listCount )
                    continue;
                const engine4heroes::Rect & ring = rings[i];
                const engine4heroes::Rect moveBar{ ring.x + ringArt.moveBar.x(), ring.y + ringArt.moveBar.y(), ringArt.moveBar.width(), ringArt.moveBar.height() };
                const engine4heroes::Rect strengthBar{ ring.x + ringArt.strengthBar.x(), ring.y + ringArt.strengthBar.y(), ringArt.strengthBar.width(),
                                                       ringArt.strengthBar.height() };
                if ( contains( moveBar, point ) )
                    return fromTable( moveBar, "shared", "army_ring_distance", { { "distance", std::to_string( dailyLandMovement / 100 ) } } );
                if ( contains( strengthBar, point ) )
                    return fromTable( strengthBar, "shared", "army_ring_strength" );
                const engine4heroes::Rect portrait{ ring.x + ringArt.portrait.x, ring.y + ringArt.portrait.y, ringArt.portrait.width, ringArt.portrait.height };
                if ( contains( portrait, point ) ) {
                    std::string names;
                    for ( const auto & [creature, count] : map.armies[ownArmies[k - ownHeroes.size()]].creatures )
                        names += ( names.empty() ? "" : ", " ) + std::to_string( count ) + " " + creatureName( creature, count != 1 );
                    return { portrait, names, {} };
                }
            }

            // The army info area: the stat icons, morale, luck and the eight holders.
            for ( const auto & [marker, item] : { std::pair<const char *, const char *>{ "health_icon", "hit_points" },
                                                  { "damage_icon", "damage" },
                                                  { "move_icon", "movement" },
                                                  { "mana_icon", "spell_points" },
                                                  { "morale", "morale" },
                                                  { "luck", "luck" } } )
                if ( const engine4heroes::Sprite * piece = namedPiece( marker ); piece != nullptr && contains( pieceRect( *piece ), point ) )
                    return fromTable( pieceRect( *piece ), "shared", item );
            const std::vector<ArmySlotInfo> slots = armySlots();
            if ( selectedArmySlot >= 0 && selectedArmySlot < static_cast<int32_t>( slots.size() ) ) {
                const std::vector<std::pair<int32_t, std::string>> icons = armyHolderIcons( slots[static_cast<size_t>( selectedArmySlot )] );
                for ( size_t i = 0; i < icons.size(); ++i ) {
                    const std::string marker = "creature_skill_" + std::to_string( i + 1 );
                    const engine4heroes::Sprite * holder = namedPiece( marker.c_str() );
                    if ( holder == nullptr || !contains( pieceRect( *holder ), point ) )
                        continue;
                    const auto & [id, keyword] = icons[i];
                    // A skill: its table.skills row "<keyword>_<mastery>" (FUN_008544C0). An ability:
                    // its table.creature_abilities row (FUN_0063EEC0). Both are Name, Help Text.
                    const std::string key = id >= 0 ? keyword + "_" + masteryKeywords[static_cast<size_t>( id % 5 )] : keyword;
                    const auto & table = keywordTable( id >= 0 ? "table.skills.h4d" : "table.creature_abilities.h4d" );
                    const auto row = table.find( key );
                    if ( row == table.end() || row->second.size() < 2 )
                        return { pieceRect( *holder ), {}, {} };
                    return { pieceRect( *holder ), row->second[0], row->second[1] };
                }
            }
            return {};
        };
        // Drops the stack dragged from slot `from` on slot `to` (FUN_00646D40; see the strip's drag
        // handling below). A split asks for the counts at `anchor`.
        // The move itself, between any two slots (the strip's, or the army screen's two rows): an
        // empty target takes the stack, the same creature merges, anything else swaps. A split asks
        // for the counts and leaves the source's rest behind. False when nothing moved.
        const auto moveStack = [&]( ArmySlotInfo & source, ArmySlotInfo & target, const bool split, const engine4heroes::Point & mouse ) {
            const bool sameCreature = !source.hero && !target.hero && !target.empty() && source.creature == target.creature;
            if ( split ) {
                if ( !target.empty() && !sameCreature )
                    return false;
                const std::string title = fillText( "Split %creatures", { { "creatures", creatureName( source.creature, true ) } } );
                std::string keyword = AdvActor::creatureKeyword( source.creature );
                std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                const auto icon = creatureIcons82.find( keyword );
                const int32_t dest = Game::showSplitDialog( title, icon == creatureIcons82.end() ? nullptr : &icon->second, source.count,
                                                            target.empty() ? 0 : target.count, mouse.x, mouse.y, {}, creatureBoxPainter( source.creature ) );
                if ( dest <= 0 )
                    return false;
                const int32_t total = source.count + ( target.empty() ? 0 : target.count );
                // The target keeps its pack; a new stack starts without one (🟡 the original's split
                // of a stack's pack is not traced).
                target = { false, source.creature, dest, -1, {}, target.empty() ? std::vector<std::string>{} : target.artifacts };
                source.count = total - dest;
                if ( source.count <= 0 )
                    source = {};
                return true;
            }
            if ( sameCreature ) {
                target.count += source.count;
                target.artifacts.insert( target.artifacts.end(), source.artifacts.begin(), source.artifacts.end() );
                source = {};
            }
            else
                std::swap( source, target );
            return true;
        };
        const auto dropArmyStack = [&]( const int32_t from, const int32_t to, const bool split, const engine4heroes::Point & mouse ) {
            ArmySlotInfo & source = army[static_cast<size_t>( from )];
            ArmySlotInfo & target = army[static_cast<size_t>( to )];
            const bool splitShown = split && ( target.empty() || ( !target.hero && target.creature == source.creature ) );
            if ( moveStack( source, target, split, mouse ) )
                selectedArmySlot = to;
            if ( splitShown ) {
                // The dialog covered the map and the panel.
                drawFrame();
                drawArmyList( false );
                drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                redraw();
            }
        };
        // The army screen (t_army_dialog: constructor FUN_00527E70, opened by FUN_004B63E0 - from
        // the army list's ring, FUN_0053EC10 - and run modally; the texts FUN_005319F0 builds).
        // An 800x600 layout, layers.dialog.army.layout.h4d (the same as layers.dialog.army.h4d),
        // centred on larger screens (UI.md 5, "The army screen"):
        //   - the top: Portrait_Border with the portrait in creature_portrait, name_text,
        //     class_text, and the statistics - an icon and a "_Text" box each;
        //   - a hero: Hero_Background, its skills in Skill_Frame (skill_1..4, then the rows),
        //     its equipment doll in hero_inventory (layers.dialog.army.<alignment>_<magic|might>_
        //     <gender>.h4d: Background plus the 14 slot markers) and the backpack slots;
        //   - a creature: Creature_Background, its abilities in Abilities_Frame, the creature in
        //     creature_box and its description in creature_text;
        //   - the army: the seven rings on Double_Ring_Background (creature_circles), where stacks
        //     drag as in the adventure panel;
        //   - the buttons: ok_button closes it, dismiss removes the selected stack.
        // ❓ Not yet: the army list on the right, equipping artifacts, the spell book, the
        // formation and move-army buttons, the Split button (Shift-drag splits), the biography.
        // Set when the army screen left the lower row to set off as a new army: its tile and slots.
        std::optional<std::pair<TileCoord, std::array<ArmySlotInfo, 7>>> armySplit;
        // Another of the player's armies met on the map: its slots fill the screen's lower row, and
        // its hero (none for an army without one) is shown for that row.
        struct ArmyMeeting
        {
            std::array<ArmySlotInfo, 7> * slots{ nullptr };
            const H4Map::Hero * hero{ nullptr };
            Kingdom::HeroState * state{ nullptr };
        };
        const auto showArmyScreen = [&]( const std::string & previewPath, ArmyMeeting * meeting = nullptr, std::array<ArmySlotInfo, 7> * upperRow = nullptr,
                                         const int32_t firstSelected = -1 ) {
            // `upperRow`: another row than the played army above (a town's garrison, with the army at its
            // gate as `meeting`: heroes4.exe FUN_00538B70 opens the army screen on the two town rows with
            // the slot clicked selected, `firstSelected` 0-13).
            std::array<ArmySlotInfo, 7> & upperArmy = upperRow != nullptr ? *upperRow : army;
            const std::map<std::string, engine4heroes::Sprite> layout = layerByName( "layers.dialog.army.layout.h4d" );
            if ( layout.empty() )
                return;
            const int32_t ox = std::max( 0, ( display.width() - 800 ) / 2 ), oy = std::max( 0, ( display.height() - 600 ) / 2 );
            const auto part = [&layout]( const char * name ) -> const engine4heroes::Sprite * {
                std::string key = name; // layerByName keeps the names lower-cased
                std::transform( key.begin(), key.end(), key.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                const auto found = layout.find( key );
                return found == layout.end() ? nullptr : &found->second;
            };
            const auto area = [&]( const char * name ) {
                const engine4heroes::Sprite * piece = part( name );
                return piece == nullptr ? engine4heroes::Rect{ 0, 0, 0, 0 } : engine4heroes::Rect{ ox + piece->x(), oy + piece->y(), piece->width(), piece->height() };
            };
            const auto blitPart = [&]( const char * name ) {
                if ( const engine4heroes::Sprite * piece = part( name ) )
                    engine4heroes::Blit( *piece, display, ox + piece->x(), oy + piece->y() );
            };
            // What the screen shows of a hero: the doll (the class's alignment and kind, and the
            // hero's gender) and the 82 px portrait. When two armies meet, the lower row's hero is
            // another one than the played hero.
            static constexpr std::array<const char *, 11> dollNames{ "life_might",  "life_magic",   "order_might", "order_magic",  "death_might", "death_magic",
                                                                     "chaos_might", "chaos_magic", "nature_might", "nature_magic", "might_might" };
            const engine4heroes::Rect portraitBorder = area( "Portrait_Border" );
            struct HeroView
            {
                const H4Map::Hero * hero{ nullptr };
                const Kingdom::HeroState * state{ nullptr };
                std::map<std::string, engine4heroes::Sprite> doll;
                engine4heroes::Sprite portrait82;
                engine4heroes::Sprite portrait52;
                int32_t portraitX{ 0 };
                int32_t portraitY{ 0 };
            };
            const auto heroView = [&]( const H4Map::Hero & hero, const Kingdom::HeroState * state ) {
                HeroView view;
                view.hero = &hero;
                view.state = state;
                if ( hero.mainClass < dollNames.size() )
                    view.doll = layerByName( std::string( "layers.dialog.army." ) + dollNames[hero.mainClass] + ( hero.gender == 1 ? "_male" : "_female" ) + ".h4d" );
                view.portrait82 = heroPortrait52( heroKeyword( hero, map.gameSeed ), 82 );
                view.portraitX = portraitBorder.x + ( portraitBorder.width - view.portrait82.width() ) / 2;
                view.portraitY = portraitBorder.y + ( portraitBorder.height - view.portrait82.height() ) / 2;
                if ( const engine4heroes::Sprite * border = part( "Portrait_Border" ); border != nullptr && !view.portrait82.empty() ) {
                    // The 82 px portrait reaches beneath the translucent gold rim. Clip it to the
                    // border's opening so bright portrait edges do not show through the rim.
                    for ( int32_t y = 0; y < view.portrait82.height(); ++y ) {
                        const int32_t by = view.portraitY + y - portraitBorder.y;
                        for ( int32_t x = 0; x < view.portrait82.width(); ++x ) {
                            const int32_t bx = view.portraitX + x - portraitBorder.x;
                            if ( bx < 0 || by < 0 || bx >= border->width() || by >= border->height() )
                                continue;
                            uint32_t & pixel = view.portrait82.image()[y * view.portrait82.width() + x];
                            const uint32_t borderAlpha = border->image()[by * border->width() + bx] >> 24;
                            const uint32_t alpha = ( ( pixel >> 24 ) * ( 255 - borderAlpha ) ) / 255;
                            pixel = ( pixel & 0x00ffffff ) | ( alpha << 24 );
                        }
                    }
                }
                return view;
            };
            Kingdom::HeroState * heroState = heroPlayer < kingdom.heroes.size() ? &kingdom.heroes[heroPlayer] : nullptr;
            // The views of the heroes in the rings, by map.heroes index, built when first shown:
            // an army can carry several heroes, and a meeting brings the other army's.
            std::map<int32_t, HeroView> heroViews;
            const auto heroViewOf = [&]( const int32_t index ) -> const HeroView & {
                auto found = heroViews.find( index );
                if ( found == heroViews.end() ) {
                    const H4Map::Hero & hero = index >= 0 && static_cast<size_t>( index ) < map.heroes.size() ? map.heroes[static_cast<size_t>( index )] : startingHero;
                    HeroView view = heroView( hero, heroStateOf( index ) );
                    ArmySlotInfo slot;
                    slot.hero = true;
                    slot.heroIndex = index;
                    view.portrait52 = *slotHeroPortrait( slot );
                    found = heroViews.emplace( index, std::move( view ) ).first;
                }
                return found->second;
            };
            engine4heroes::Image snapshot;
            engine4heroes::Copy( display, snapshot );

            // The screen's fourteen slots: 0-6 the army, 7-13 the lower row, where the original
            // gathers the troops that leave as a new army (FUN_00527E70 builds the screen over
            // Double_Ring_Background when opened from the adventure map). What is left in the
            // lower row sets off as an army of its own when the screen closes (closeRows).
            // When two of the player's armies meet (`meeting`), the lower row is the other army.
            std::array<ArmySlotInfo, 7> lower{};
            if ( meeting != nullptr )
                lower = *meeting->slots;
            // Every hero ring names its hero, so heroes keep who they are as they change rows.
            for ( ArmySlotInfo & slot : upperArmy )
                if ( slot.hero && slot.heroIndex < 0 )
                    slot.heroIndex = slotHero( slot );
            if ( meeting != nullptr && meeting->hero != nullptr )
                for ( ArmySlotInfo & slot : lower )
                    if ( slot.hero && slot.heroIndex < 0 )
                        slot.heroIndex = static_cast<int32_t>( meeting->hero - map.heroes.data() );
            const auto slotAt = [&]( const int32_t i ) -> ArmySlotInfo & { return i < 7 ? upperArmy[static_cast<size_t>( i )] : lower[static_cast<size_t>( i - 7 )]; };
            // A ring's hero portrait.
            const auto ringHeroPortrait = [&]( const int32_t i ) { return &heroViewOf( slotAt( i ).heroIndex ).portrait52; };
            int32_t selected = firstSelected >= 0 ? firstSelected : selectedArmySlot;
            int32_t lifted = -1;
            // The rings in two rows on Double_Ring_Background, from the corner of creature_circles:
            // the upper row top_left, five tops, top_right; the lower row bottom_left, five bottoms,
            // bottom_right, starting where the upper row's pieces end (ring style table at
            // 0x00984B50: each piece starts where the previous one ends). The rows interlock: the
            // lower rings sit 64 px under the upper ones and 59 px apart, as on the original screen.
            // 🟡 The style index the screen passes to FUN_006439C0 is not traced; the spacing
            // matches screenshots of heroes4.exe.
            const std::vector<CreatureRingPlace> screenRings = [&creatureRingArt]() {
                std::vector<CreatureRingPlace> places;
                for ( const char * row : { "top", "bottom" } ) {
                    int32_t x = 0;
                    for ( size_t i = 0; i < 7; ++i ) {
                        const std::string name = i == 0 ? std::string( row ) + "_left" : i == 6 ? std::string( row ) + "_right" : std::string( row );
                        const auto piece = creatureRingArt.pieces.find( name );
                        const auto highlight = creatureRingArt.pieces.find( name + "_highlight" );
                        const auto top = creatureRingArt.pieces.find( "top" );
                        if ( piece == creatureRingArt.pieces.end() || top == creatureRingArt.pieces.end() )
                            return std::vector<CreatureRingPlace>{};
                        const int32_t y = std::string( row ) == "top" ? 0 : top->second.height(); // a top piece moves the point down by its height
                        places.push_back( { &piece->second, highlight == creatureRingArt.pieces.end() ? nullptr : &highlight->second, x, y } );
                        x += piece->second.width();
                    }
                }
                return places;
            }();
            const engine4heroes::Rect circles = area( "creature_circles" );
            const auto ringPortraitRect = [&]( const size_t i ) {
                const CreatureRingPlace & place = screenRings[i];
                return engine4heroes::Rect{ circles.x + place.x - place.piece->x() + creatureRingArt.portrait.x, circles.y + place.y - place.piece->y() + creatureRingArt.portrait.y,
                                            creatureRingArt.portrait.width, creatureRingArt.portrait.height };
            };
            engine4heroes::Button okButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
            okButton.setPosition( area( "ok_button" ).x, area( "ok_button" ).y );
            std::vector<engine4heroes::Sprite> dismissArt = loadLayers( "layers.button.dismiss.h4d" ); // Disabled, Highlighted, Pressed, Released
            const engine4heroes::Rect dismissArea{ area( "dismiss" ).x, area( "dismiss" ).y, dismissArt.size() >= 4 ? dismissArt[3].width() : 52,
                                                   dismissArt.size() >= 4 ? dismissArt[3].height() : 36 };
            // Its state: none for the hero (a hero is not dismissed; the original hides the button),
            // Disabled for an empty slot, else Pressed while held, Highlighted under the pointer, Released.
            int32_t shownDismissState = -1;
            // Split mode's pointer over the rings (heroes4.exe: cursor.split, set by the creature array
            // window, 0x0064545E, while split mode is on and nothing is dragged). The art has no
            // hot-spot image: 🟡 its centre is taken.
            const std::vector<engine4heroes::Sprite> splitCursorArt = loadLayers( "layers.cursor.split.h4d" );
            bool splitCursorShown = false;
            const auto dismissState = [&]() -> int32_t {
                if ( slotAt( selected ).hero )
                    return -1;
                if ( slotAt( selected ).empty() )
                    return 0;
                if ( events.isMouseLeftButtonPressedAndHeldInArea( dismissArea ) )
                    return 2;
                return SDL_GetMouseFocus() != nullptr && ( dismissArea & events.getMouseCursorPos() ) ? 1 : 3;
            };
            // The other buttons: their own resources at the layout's markers (the markers
            // Move_Army_Down / Move_Army_Up / split_button / Hide_Potions_Button are empty frames).
            //   - move_down / move_up: every troop of one row to the other; disabled while the
            //     source row is empty;
            //   - split: toggles split mode - the next drag asks for the counts (as Shift-drag);
            //   - hide_potion: Show_Potions (help "hide_potions", sort potions to the bottom of the
            //     backpack) and, when sorting, Hide_Potions (help "undo_hide_potions");
            //   - the formations loose / tight / square: the army's formation shows pressed.
            const std::map<std::string, engine4heroes::Sprite> moveDownArt = layerByName( "layers.button.move_down.h4d" );
            const std::map<std::string, engine4heroes::Sprite> moveUpArt = layerByName( "layers.button.move_up.h4d" );
            const std::map<std::string, engine4heroes::Sprite> splitArt = layerByName( "layers.button.split.h4d" );
            const std::map<std::string, engine4heroes::Sprite> potionArt = layerByName( "layers.button.hide_potion.h4d" );
            const std::map<std::string, engine4heroes::Sprite> armyListArt = layerByName( "layers.adventure.army_rings.h4d" );
            const auto artSize = []( const std::map<std::string, engine4heroes::Sprite> & art, const char * state, const engine4heroes::Rect & at ) {
                const auto found = art.find( state );
                return found == art.end() ? engine4heroes::Rect{ at.x, at.y, 0, 0 }
                                          : engine4heroes::Rect{ at.x + found->second.x(), at.y + found->second.y(), found->second.width(), found->second.height() };
            };
            const engine4heroes::Rect moveDownArea = artSize( moveDownArt, "released", area( "Move_Army_Down" ) );
            const engine4heroes::Rect moveUpArea = artSize( moveUpArt, "released", area( "Move_Army_Up" ) );
            const engine4heroes::Rect splitArea = artSize( splitArt, "released", area( "split_button" ) );
            const engine4heroes::Rect potionArea = artSize( potionArt, "show_potions_released", area( "Hide_Potions_Button" ) );
            static constexpr std::array<const char *, 3> formationNames{ "loose", "tight", "square" };
            const auto formationArea = [&]( const size_t i ) { return area( ( std::string( formationNames[i] ) + "_Released" ).c_str() ); };
            bool splitMode = false;
            const auto rowEmpty = [&]( const int32_t first ) {
                for ( int32_t i = first; i < first + 7; ++i )
                    if ( !slotAt( i ).empty() )
                        return false;
                return true;
            };
            // Every stack of one row to the other: onto the same creature, else into its own
            // column when free, else the first free slot. False when something did not fit.
            const auto moveRow = [&]( const int32_t from, const int32_t to ) {
                bool all = true;
                for ( int32_t i = 0; i < 7; ++i ) {
                    ArmySlotInfo & source = slotAt( from + i );
                    if ( source.empty() )
                        continue;
                    int32_t place = -1;
                    for ( int32_t j = 0; j < 7 && place < 0 && !source.hero; ++j )
                        if ( !slotAt( to + j ).empty() && !slotAt( to + j ).hero && slotAt( to + j ).creature == source.creature )
                            place = to + j;
                    if ( place < 0 && slotAt( to + i ).empty() )
                        place = to + i;
                    for ( int32_t j = 0; j < 7 && place < 0; ++j )
                        if ( slotAt( to + j ).empty() )
                            place = to + j;
                    if ( place < 0 ) {
                        all = false;
                        continue;
                    }
                    moveStack( source, slotAt( place ), false, { 0, 0 } );
                    if ( selected == from + i )
                        selected = place;
                }
                return all;
            };

            // A word-wrapped block in a box, from its top.
            const auto writeBlock = [&]( const engine4heroes::Rect & box, const std::string & text, const engine4heroes::FontType font ) {
                std::vector<std::string> lines;
                std::string line;
                std::istringstream words( text );
                for ( std::string word; words >> word; ) {
                    const std::string candidate = line.empty() ? word : line + " " + word;
                    if ( !line.empty() && engine4heroes::Text{ candidate, font }.width() > box.width ) {
                        lines.push_back( line );
                        line = word;
                    }
                    else
                        line = candidate;
                }
                if ( !line.empty() )
                    lines.push_back( line );
                int32_t y = box.y;
                for ( const std::string & l : lines ) {
                    const engine4heroes::Text t{ l, font };
                    if ( y + t.height() > box.y + box.height )
                        break;
                    t.draw( box.x + ( box.width - t.width() ) / 2, y, display );
                    y += t.height() + 1;
                }
            };
            const auto writeCentred = [&]( const engine4heroes::Rect & box, const std::string & text, const engine4heroes::FontSize size ) {
                if ( box.width <= 0 || text.empty() )
                    return;
                // "22\n(22)": the lines stacked, the block centred in the box.
                std::vector<engine4heroes::Text> lines;
                int32_t height = 0;
                for ( size_t start = 0; start <= text.size(); ) {
                    const size_t end = std::min( text.find( '\n', start ), text.size() );
                    lines.emplace_back( text.substr( start, end - start ), engine4heroes::FontType{ size, engine4heroes::FontColor::GRAY } );
                    height += lines.back().height();
                    start = end + 1;
                }
                const int32_t lineHeight = lines.size() > 1 ? std::max( 1, ( box.height + 2 ) / static_cast<int32_t>( lines.size() ) ) : 0;
                int32_t y = lines.size() > 1 ? box.y + ( box.height - lineHeight * static_cast<int32_t>( lines.size() ) ) / 2 : box.y + ( box.height - height ) / 2;
                for ( const engine4heroes::Text & t : lines ) {
                    t.draw( box.x + ( box.width - t.width() ) / 2, lines.size() > 1 ? y + ( lineHeight - t.height() ) / 2 : y, display );
                    y += lines.size() > 1 ? lineHeight : t.height();
                }
            };

            // The creature in creature_box: heroes4.exe's creature model window, which
            // FUN_0052C5D0 builds at the marker (FUN_00604D10; CreaturePreview).
            CreaturePreview preview;
            const engine4heroes::Rect creatureBox = area( "creature_box" );

            const auto paint = [&]() {
                engine4heroes::Copy( snapshot, display );
                blitPart( "Background" );
                const ArmySlotInfo & slot = slotAt( selected );
                const HeroView & view = heroViewOf( slotAt( selected ).hero ? slotAt( selected ).heroIndex : slotHero( upperArmy[0] ) );
                const Kingdom::HeroState * state = view.state;
                std::map<std::string, std::string> values;
                std::string name, classLine;
                if ( slot.hero ) {
                    blitPart( "Hero_Background" );
                    blitPart( "Skill_Frame" );
                    const int32_t level = state != nullptr ? levelOfExperience( state->experience ) : 1;
                    name = heroDisplayName( *view.hero, map.gameSeed );
                    classLine = "Level " + std::to_string( level )
                                + ( view.hero->mainClass < heroClassNames.size() ? std::string( " " ) + heroClassNames[view.hero->mainClass] : std::string() );
                    if ( !view.portrait82.empty() ) {
                        engine4heroes::Blit( view.portrait82, display, view.portraitX, view.portraitY );
                    }
                    // Skills: the panel's order, four to a row (skill_1..4, then skill_row_2..5).
                    const std::vector<std::pair<int32_t, int32_t>> all = state != nullptr && state->skillsSet ? state->skills : startingSkills( *view.hero );
                    const std::vector<std::pair<int32_t, int32_t>> ordered = panelSkillOrder( all );
                    for ( size_t i = 0; i < ordered.size() && i < 20; ++i ) {
                        const auto & [skill, mastery] = ordered[i];
                        const std::map<std::string, engine4heroes::Sprite> & icons = skillIcons[static_cast<size_t>( primarySkillOf( skill ) )];
                        const auto icon = icons.find( skillKeywords[static_cast<size_t>( skill )] );
                        if ( icon == icons.end() )
                            continue;
                        const engine4heroes::Rect cell = i < 4 ? area( ( "skill_" + std::to_string( i + 1 ) ).c_str() )
                                                               : engine4heroes::Rect{ area( ( "skill_" + std::to_string( i % 4 + 1 ) ).c_str() ).x,
                                                                                      area( ( "skill_row_" + std::to_string( i / 4 + 1 ) ).c_str() ).y, 52, 52 };
                        engine4heroes::Blit( icon->second, display, cell.x + icon->second.x(), cell.y + icon->second.y() );
                        if ( mastery > 0 ) {
                            const auto mark = icons.find( masteryKeywords[static_cast<size_t>( mastery )] );
                            if ( mark != icons.end() )
                                engine4heroes::Blit( mark->second, display, cell.x + mark->second.x(), cell.y + mark->second.y() );
                        }
                    }
                    // The doll and the backpack. ❓ Not yet: equipped artifacts - the hero carries
                    // what it found in the backpack.
                    const auto dollBackground = view.doll.find( "background" );
                    const engine4heroes::Rect inventory = area( "hero_inventory" );
                    if ( dollBackground != view.doll.end() )
                        engine4heroes::Blit( dollBackground->second, display, inventory.x + dollBackground->second.x(), inventory.y + dollBackground->second.y() );
                    if ( state != nullptr ) {
                        // Sorting keeps the order but moves the potions ("artifacts.potions.*") last.
                        std::vector<std::string> carried = state->artifacts;
                        if ( state->sortPotions )
                            std::stable_partition( carried.begin(), carried.end(), []( const std::string & artifact ) {
                                std::string lowered = artifact;
                                std::transform( lowered.begin(), lowered.end(), lowered.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                                return lowered.find( ".potions." ) == std::string::npos;
                            } );
                        for ( size_t i = 0; i < carried.size() && i < 10; ++i ) {
                            const engine4heroes::Rect cell = area( ( "backpack " + std::to_string( i + 1 ) + " slot" ).c_str() );
                            const engine4heroes::Sprite icon = Game::artifactIcon( carried[i] );
                            if ( !icon.empty() && cell.width > 0 )
                                engine4heroes::Blit( icon, display, cell.x + ( cell.width - icon.width() ) / 2, cell.y + ( cell.height - icon.height() ) / 2 );
                        }
                    }
                    // The statistics. Hit points and damage as the info area; attack and defense
                    // are 10 x the skill tables' multipliers (0x009891B8 Melee, 0x009891D0 Archery,
                    // 0x00989188 Combat - their help texts give the same numbers) plus the
                    // hero's bonuses; speed is 6 + its bonus (FUN_0072A270); shots 12 with Archery,
                    // 24 from Master (FUN_0072A2F0). 🟡 That the screen shows 10 x the multiplier,
                    // and what raises them with level, is not traced.
                    int32_t melee = -1, archery = -1, combat = -1;
                    for ( const auto & [skill, mastery] : all ) {
                        if ( skill == 12 )
                            melee = mastery;
                        if ( skill == 13 )
                            archery = mastery;
                        if ( skill == 1 )
                            combat = mastery;
                    }
                    static constexpr std::array<int32_t, 6> meleeAttack{ 10, 15, 20, 30, 40, 40 };
                    static constexpr std::array<int32_t, 6> rangedAttack{ 7, 10, 15, 20, 30, 30 };
                    static constexpr std::array<int32_t, 6> defense{ 10, 15, 20, 30, 40, 60 };
                    const int32_t attackBonus = state != nullptr ? state->damage : 0;
                    const int32_t defenseBonus = state != nullptr ? state->defense : 0;
                    values["Melee_Attack_Text"] = std::to_string( meleeAttack[static_cast<size_t>( melee + 1 )] + attackBonus );
                    // Without Archery a hero cannot shoot: Ranged Attack and Shots read "N/A", as in heroes4.exe.
                    values["Ranged_Attack_Text"] = archery < 0 ? "N/A" : std::to_string( rangedAttack[static_cast<size_t>( archery + 1 )] + attackBonus );
                    values["Melee_Defense_Text"] = std::to_string( defense[static_cast<size_t>( combat + 1 )] + defenseBonus );
                    values["Ranged_Defense_Text"] = values["Melee_Defense_Text"];
                    values["Hit_Points_Text"] = std::to_string( ( 100 * ( ( 100 * level - 100 ) / 10 + 100 ) ) / 100 );
                    values["Damage_Text"] = std::to_string( 16 + ( 16 * level - 16 ) / 10 ) + "-" + std::to_string( 24 + ( 24 * level - 24 ) / 10 );
                    values["Speed_Text"] = std::to_string( std::max( 1, 6 + ( state != nullptr ? state->speed : 0 ) ) );
                    values["Shots_Text"] = archery < 0 ? "N/A" : std::to_string( archery > 3 ? 24 : 12 );
                    values["Experience_Text"] = formatMaterial( state != nullptr ? state->experience : 0 );
                    Kingdom::HeroState shown = state != nullptr ? *state : Kingdom::HeroState{};
                    shown.skills = all;
                    // Spell points and movement: what is left over the maximum in brackets, two lines.
                    values["Spell_Points_Text"] = std::to_string( shown.currentSpellPoints() ) + "\n(" + std::to_string( shown.maxSpellPoints() ) + ")";
                    values["Move_Text"] = std::to_string( ( state != nullptr ? state->movement : 0 ) / 100 ) + "\n(" + std::to_string( ( state != nullptr ? state->dailyMovement() : dailyLandMovement ) / 100 ) + ")";
                }
                else {
                    blitPart( "Creature_Background" );
                    blitPart( "Abilities_Frame" );
                    name = std::to_string( slot.count ) + " " + creatureName( slot.creature, slot.count != 1 );
                    std::string keyword = AdvActor::creatureKeyword( slot.creature );
                    std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    const auto icon82 = creatureIcons82.find( keyword );
                    // The icon in the portrait; the animated figures in creature_box (CreaturePreview),
                    // or the icon there too when the creature has no combat figure.
                    if ( preview.creature() != slot.creature )
                        preview.build( slot.creature, creatureBox );
                    const bool previewShown = preview.draw( display, true );
                    if ( icon82 != creatureIcons82.end() ) {
                        // The portrait sits in Portrait_Border exactly as the hero's does: centred on
                        // the border and cut to its opening (centring it in the creature_portrait
                        // marker, which is not centred on the border, put it off to one side).
                        engine4heroes::Sprite portrait = icon82->second;
                        const int32_t px = portraitBorder.x + ( portraitBorder.width - portrait.width() ) / 2;
                        const int32_t py = portraitBorder.y + ( portraitBorder.height - portrait.height() ) / 2;
                        if ( const engine4heroes::Sprite * border = part( "Portrait_Border" ) ) {
                            for ( int32_t y = 0; y < portrait.height(); ++y ) {
                                const int32_t by = py + y - portraitBorder.y;
                                for ( int32_t x = 0; x < portrait.width(); ++x ) {
                                    const int32_t bx = px + x - portraitBorder.x;
                                    if ( bx < 0 || by < 0 || bx >= border->width() || by >= border->height() )
                                        continue;
                                    uint32_t & pixel = portrait.image()[y * portrait.width() + x];
                                    const uint32_t borderAlpha = border->image()[by * border->width() + bx] >> 24;
                                    pixel = ( pixel & 0x00ffffff ) | ( ( ( ( pixel >> 24 ) * ( 255 - borderAlpha ) ) / 255 ) << 24 );
                                }
                            }
                        }
                        engine4heroes::Blit( portrait, display, px, py );
                        if ( !previewShown ) {
                            const engine4heroes::Rect r = area( "creature_box" );
                            engine4heroes::Blit( icon82->second, display, r.x + ( r.width - icon82->second.width() ) / 2, r.y + ( r.height - icon82->second.height() ) / 2 );
                        }
                    }
                    const std::vector<const char *> & abilities = creatureAbilities( slot.creature );
                    for ( size_t i = 0; i < abilities.size() && i < 4; ++i ) {
                        const auto icon = abilityIcons.find( abilities[i] );
                        const engine4heroes::Rect cell = area( ( "skill_" + std::to_string( i + 1 ) ).c_str() );
                        if ( icon != abilityIcons.end() )
                            engine4heroes::Blit( icon->second, display, cell.x + icon->second.x(), cell.y + icon->second.y() );
                    }
                    if ( const std::vector<std::string> * row = creatureRow( slot.creature ) ) {
                        values["Hit_Points_Text"] = ( *row )[7];
                        values["Damage_Text"] = ( *row )[8] + "-" + ( *row )[9];
                        values["Melee_Attack_Text"] = values["Ranged_Attack_Text"] = ( *row )[10];
                        values["Melee_Defense_Text"] = values["Ranged_Defense_Text"] = ( *row )[11];
                        values["Move_Text"] = ( *row )[12];
                        values["Speed_Text"] = ( *row )[13];
                        values["Shots_Text"] = ( *row )[14];
                        values["Spell_Points_Text"] = ( *row )[15] + "/" + ( *row )[15];
                        if ( row->size() > 27 )
                            writeBlock( area( "creature_text" ), ( *row )[27], { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } );
                    }
                }
                blitPart( "Portrait_Border" );
                writeCentred( area( "name_text" ), name, engine4heroes::FontSize::NORMAL );
                writeCentred( area( "class_text" ), classLine, engine4heroes::FontSize::NORMAL );
                for ( const char * icon : { "Damage", "Hit Points", "Melee_Attack", "Melee_Defense", "Ranged_Attack", "Ranged_Defense", "Speed", "Move", "Spell_Points", "Shots" } )
                    blitPart( icon );
                if ( slot.hero )
                    blitPart( "Experience" );
                values["Morale_Text"] = std::to_string( slot.bonusTotal( 1 ) );
                values["Luck_Text"] = std::to_string( slot.bonusTotal( 0 ) );
                for ( const auto & [box, text] : values )
                    writeCentred( area( box.c_str() ), text, engine4heroes::FontSize::SMALL );
                for ( const auto & [marker, icon] : { std::pair<const char *, std::string>{ "Morale", std::to_string( std::clamp( slot.bonusTotal( 1 ), -10, 10 ) ) + " morale" },
                                                      { "Luck", std::to_string( std::clamp( slot.bonusTotal( 0 ), -10, 10 ) ) + " luck" } } ) {
                    const engine4heroes::Rect r = area( marker );
                    const auto found = moraleIcons.find( icon );
                    if ( found != moraleIcons.end() )
                        engine4heroes::Blit( found->second, display, r.x + ( r.width - found->second.width() ) / 2, r.y + ( r.height - found->second.height() ) / 2 );
                }

                // The army rings, both rows.
                blitPart( "Double_Ring_Background" );
                for ( size_t i = 0; i < screenRings.size(); ++i ) {
                    const CreatureRingPlace & place = screenRings[i];
                    const int32_t originX = circles.x + place.x - place.piece->x(), originY = circles.y + place.y - place.piece->y();
                    const ArmySlotInfo & s = slotAt( static_cast<int32_t>( i ) );
                    if ( !s.empty() && static_cast<int32_t>( i ) != lifted ) {
                        const engine4heroes::Sprite * portrait = s.hero ? ringHeroPortrait( static_cast<int32_t>( i ) ) : creatureIcon( s.creature );
                        if ( portrait != nullptr && !portrait->empty() )
                            engine4heroes::Blit( *portrait, display, originX + creatureRingArt.portrait.x, originY + creatureRingArt.portrait.y );
                    }
                    const engine4heroes::Sprite & ring = static_cast<int32_t>( i ) == selected && place.highlight != nullptr ? *place.highlight : *place.piece;
                    engine4heroes::Blit( ring, display, originX + ring.x(), originY + ring.y() );
                }
                const auto inset = creatureRingArt.pieces.find( "inset" );
                const auto insetText = creatureRingArt.pieces.find( "inset_text" );
                for ( size_t i = 0; i < screenRings.size(); ++i ) {
                    const ArmySlotInfo & s = slotAt( static_cast<int32_t>( i ) );
                    if ( s.empty() || static_cast<int32_t>( i ) == lifted || inset == creatureRingArt.pieces.end() || insetText == creatureRingArt.pieces.end() )
                        continue;
                    const CreatureRingPlace & place = screenRings[i];
                    const int32_t originX = circles.x + place.x - place.piece->x(), originY = circles.y + place.y - place.piece->y();
                    if ( s.hero ) {
                        drawHeroInset( display, originX, originY );
                        continue;
                    }
                    engine4heroes::Blit( inset->second, display, originX + inset->second.x(), originY + inset->second.y() );
                    const engine4heroes::Text count{ std::to_string( s.count ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                    count.draw( originX + insetText->second.x() + ( insetText->second.width() - count.width() ) / 2,
                                originY + insetText->second.y() + ( insetText->second.height() - count.height() ) / 2 - 1, display );
                }

                // The buttons. The formation in use shows pressed.
                const int32_t formation = heroState != nullptr ? heroState->formation : 0;
                for ( size_t i = 0; i < formationNames.size(); ++i )
                    blitPart( ( std::string( formationNames[i] ) + ( static_cast<int32_t>( i ) == formation ? "_Pressed" : "_Released" ) ).c_str() );
                blitPart( "SpellBook_Released" );
                const auto blitButton = [&]( const std::map<std::string, engine4heroes::Sprite> & art, const char * state, const engine4heroes::Rect & marker ) {
                    const auto found = art.find( state );
                    if ( found != art.end() )
                        engine4heroes::Blit( found->second, display, marker.x + found->second.x(), marker.y + found->second.y() );
                };
                blitButton( moveDownArt, rowEmpty( 0 ) ? "disabled" : "released", area( "Move_Army_Down" ) );
                blitButton( moveUpArt, rowEmpty( 7 ) ? "disabled" : "released", area( "Move_Army_Up" ) );
                blitButton( splitArt, splitMode ? "pressed" : "released", area( "split_button" ) );
                blitButton( potionArt, heroState != nullptr && heroState->sortPotions ? "hide_potions_released" : "show_potions_released", area( "Hide_Potions_Button" ) );
                okButton.draw( display );

                // The army list down the right edge (Army_list): a ring per army of the player,
                // the art of the adventure panel's list at full size - the leader's portrait, the
                // movement and strength bars, army_frame_highlight on the army shown. Rings are
                // 77 px apart, as on the panel; the scroll arrows (Army_Up / Army_Down) only show
                // when there are more armies than rings. The engine plays one army.
                const engine4heroes::Rect list = area( "Army_list" );
                const auto frame = armyListArt.find( "army_frame_highlight" );
                if ( list.width > 0 && frame != armyListArt.end() ) {
                    const engine4heroes::Rect ring{ list.x + ( list.width - frame->second.width() ) / 2, list.y, frame->second.width(), frame->second.height() };
                    const auto portraitMarker = armyListArt.find( "portrait" );
                    if ( !heroPortrait52Art.empty() && portraitMarker != armyListArt.end() )
                        engine4heroes::Blit( heroPortrait52Art, display, ring.x + portraitMarker->second.x(), ring.y + portraitMarker->second.y() );
                    for ( const char * barName : { "move_bar", "mana_bar" } ) {
                        const auto bar = armyListArt.find( barName );
                        if ( bar == armyListArt.end() )
                            continue;
                        const int32_t height = bar->second.height();
                        const int32_t shown = std::string( barName ) == "move_bar" ? moveFill( ringMovement(), height ) : strengthFill( armyStrength(), height );
                        if ( shown > 0 )
                            engine4heroes::Blit( bar->second, 0, height - shown, display, ring.x + bar->second.x(), ring.y + bar->second.y() + height - shown, bar->second.width(),
                                                 shown );
                    }
                    engine4heroes::Blit( frame->second, display, ring.x + frame->second.x(), ring.y + frame->second.y() );
                }
                shownDismissState = dismissState();
                if ( dismissArt.size() >= 4 && shownDismissState >= 0 ) {
                    engine4heroes::Blit( dismissArt[static_cast<size_t>( shownDismissState )], display, dismissArea.x, dismissArea.y );
                }
                display.render();
            };
            paint();
            // A capture with H4_PREVIEW_MS=<ms> runs the creature preview that long first.
            if ( !previewPath.empty() && std::getenv( "H4_PREVIEW_MS" ) != nullptr ) {
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds( std::atoi( std::getenv( "H4_PREVIEW_MS" ) ) );
                while ( std::chrono::steady_clock::now() < until ) {
                    preview.draw( display, false );
                    std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
                }
            }
            if ( !previewPath.empty() ) {
                engine4heroes::save( display, previewPath );
                engine4heroes::Copy( snapshot, display );
                return;
            }

            // The screen's own help texts (table.interface "army_screen", then "shared").
            const auto helpAt = [&]( const engine4heroes::Point & point ) -> std::pair<engine4heroes::Rect, std::string> {
                const auto inside = []( const engine4heroes::Rect & r, const engine4heroes::Point & p ) {
                    return r.width > 0 && p.x >= r.x && p.x < r.x + r.width && p.y >= r.y && p.y < r.y + r.height;
                };
                for ( const auto & [marker, item] : { std::pair<const char *, const char *>{ "Damage", "damage" },
                                                      { "Hit Points", "hit_points" },
                                                      { "Melee_Attack", "melee_attack" },
                                                      { "Melee_Defense", "melee_defense" },
                                                      { "Ranged_Attack", "ranged_attack" },
                                                      { "Ranged_Defense", "ranged_defense" },
                                                      { "Speed", "speed" },
                                                      { "Move", "movement" },
                                                      { "Experience", "experience" },
                                                      { "Spell_Points", "spell_points" },
                                                      { "Shots", "shots" },
                                                      { "Morale", "morale" },
                                                      { "Luck", "luck" },
                                                      { "dismiss", "dismiss" },
                                                      { "ok_button", "ok" } } ) {
                    const engine4heroes::Rect r = area( marker );
                    if ( !inside( r, point ) )
                        continue;
                    std::string text = interfaceHelp( "army_screen", item ).second;
                    if ( text.empty() )
                        text = interfaceHelp( "shared", item ).second;
                    return { r, text };
                }
                const bool sorting = heroState != nullptr && heroState->sortPotions;
                for ( const auto & [r, item] : { std::pair<engine4heroes::Rect, const char *>{ formationArea( 0 ), "spread" },
                                                 { formationArea( 1 ), "tight" },
                                                 { formationArea( 2 ), "square" },
                                                 { area( "SpellBook_Released" ), "spellbook" },
                                                 { moveDownArea, "move_army_down" },
                                                 { moveUpArea, "move_army_up" },
                                                 { splitArea, "split" },
                                                 { potionArea, sorting ? "undo_hide_potions" : "hide_potions" } } )
                    if ( inside( r, point ) )
                        return { r, interfaceHelp( "army_screen", item ).second };
                return { {}, {} };
            };
            // Closing: what is left in the lower row sets off as a new army on a free tile next to
            // this one (settleArmies, after the screen). When the played hero was moved down and
            // no other hero stays up, the rows swap, so the hero's army stays where it stands and
            // the upper row's troops are the ones that leave. A lower row alone just moves up.
            // When no tile around is free, the screen stays open.
            // 🟡 Where heroes4.exe puts the new army is not traced; it stands next to the old one,
            // as in the game.
            // When two armies meet, the lower row is the other army's, as it was left.
            const auto closeRows = [&]() {
                if ( meeting != nullptr ) {
                    *meeting->slots = lower;
                    lower = {};
                    return true;
                }
                const auto hasHero = []( const std::array<ArmySlotInfo, 7> & row, const std::optional<int32_t> which ) {
                    return std::any_of( row.begin(), row.end(), [which]( const ArmySlotInfo & slot ) { return slot.hero && ( !which || slot.heroIndex == *which ); } );
                };
                if ( heroPlayed && hasHero( lower, static_cast<int32_t>( kingdom.activeHero ) ) && !hasHero( upperArmy, std::nullopt ) ) {
                    std::swap( upperArmy, lower );
                    selected = selected < 7 ? selected + 7 : selected - 7;
                }
                if ( rowEmpty( 7 ) )
                    return true;
                if ( rowEmpty( 0 ) )
                    return moveRow( 7, 0 );
                std::optional<TileCoord> place;
                if ( viewLevel == heroLevel ) {
                    const int32_t size = map.levels[static_cast<size_t>( heroLevel )].size();
                    constexpr std::array<std::pair<int32_t, int32_t>, 8> around{
                        { { 1, 0 }, { 0, 1 }, { 0, -1 }, { -1, 0 }, { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } } };
                    // The troops split off stand on land: from a ship they go ashore beside it (open
                    // water has no ship for them), and never onto an empty ship (ADVENTURE_MAP.md 58f).
                    const bool fromShip = seaMode;
                    seaMode = false;
                    for ( const auto & [dRow, dCol] : around ) {
                        const TileCoord tile{ heroRow + dRow, heroCol + dCol };
                        if ( tile.row < 0 || tile.col < 0 || tile.row >= size || tile.col >= size || visitableAt.count( tile ) != 0
                             || boardableShips.count( tile ) != 0 || !isPassable( map, heroLevel, tile.row, tile.col, occupied ) )
                            continue;
                        place = tile;
                        break;
                    }
                    seaMode = fromShip;
                }
                if ( !place ) {
                    Game::showAdventureMessage( "", "There is no room next to the army for the troops in the lower row.", {} );
                    return false;
                }
                armySplit = { *place, lower };
                lower = {};
                return true;
            };

            int32_t dragFrom = -1;
            bool dragMoved = false;
            bool dragSplit = false;
            bool wasDown = false;
            engine4heroes::Point pressedAt{ 0, 0 };
            bool rightWasDown = false;
            while ( events.HandleEvents( true, true ) ) {
                // The selected creature's figures move on (only the box is redrawn).
                if ( preview.ready() && !slotAt( selected ).hero && slotAt( selected ).creature == preview.creature() && dragFrom < 0 && preview.draw( display, false ) )
                    display.render( creatureBox );
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                const uint32_t buttons = SDL_GetMouseState( nullptr, nullptr );
                const bool down = ( buttons & SDL_BUTTON_MASK( SDL_BUTTON_LEFT ) ) != 0;
                const bool rightDown = ( buttons & SDL_BUTTON_MASK( SDL_BUTTON_RIGHT ) ) != 0;
                if ( rightDown && !rightWasDown ) {
                    const auto [r, text] = helpAt( mouse );
                    if ( !text.empty() )
                        Game::showRightClickHelp( text, r.x + r.width / 2, r.y + r.height );
                }
                rightWasDown = rightDown;
                okButton.drawOnState( events.isMouseLeftButtonPressedAndHeldInArea( okButton.area() ) );
                // The Dismiss button follows the pointer (Highlighted / Pressed / Released).
                if ( dismissArt.size() >= 4 && dismissState() >= 0 && dismissState() != shownDismissState ) {
                    shownDismissState = dismissState();
                    engine4heroes::Blit( dismissArt[static_cast<size_t>( shownDismissState )], display, dismissArea.x, dismissArea.y );
                    display.render( dismissArea );
                }
                // Split mode's pointer over the rings.
                {
                    const bool wanted = splitMode && dragFrom < 0 && !splitCursorArt.empty() && SDL_GetMouseFocus() != nullptr && ( circles & mouse );
                    if ( dragFrom >= 0 )
                        splitCursorShown = false; // the drag has the pointer (its creature)
                    else if ( wanted != splitCursorShown ) {
                        splitCursorShown = wanted;
                        if ( wanted )
                            Cursor::Get().setCustomImage( splitCursorArt.front(), { splitCursorArt.front().width() / 2, splitCursorArt.front().height() / 2 } );
                        else
                            Cursor::Get().SetThemes( Cursor::POINTER, true );
                    }
                }
                // The slot shown falls back to the hero's when its stack is gone.
                const auto keepSelection = [&]() {
                    if ( !slotAt( selected ).empty() )
                        return;
                    for ( int32_t i = 0; i < 14; ++i )
                        if ( slotAt( i ).hero || ( playingArmy && !slotAt( selected ).hero && slotAt( selected ).empty() && !slotAt( i ).empty() ) )
                            selected = i;
                };
                if ( events.MouseClickLeft( okButton.area() ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER )
                     || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                    if ( closeRows() )
                        break;
                    keepSelection();
                    paint();
                    continue;
                }
                // Dismiss: "Are you sure you want to dismiss these creatures?" (strings.text
                // dismiss_creature.misc), then the stack is gone.
                if ( !slotAt( selected ).hero && events.MouseClickLeft( dismissArea ) ) {
                    if ( Game::confirmDismissCreatures() ) {
                        slotAt( selected ) = {};
                        keepSelection();
                    }
                    paint();
                    continue;
                }
                // The formations, the row moves, split mode and potion sorting.
                bool changed = false;
                for ( size_t i = 0; i < formationNames.size(); ++i )
                    if ( heroState != nullptr && events.MouseClickLeft( formationArea( i ) ) ) {
                        heroState->formation = static_cast<int32_t>( i );
                        changed = true;
                    }
                if ( !rowEmpty( 0 ) && events.MouseClickLeft( moveDownArea ) ) {
                    moveRow( 0, 7 );
                    changed = true;
                }
                if ( !rowEmpty( 7 ) && events.MouseClickLeft( moveUpArea ) ) {
                    moveRow( 7, 0 );
                    changed = true;
                }
                if ( events.MouseClickLeft( splitArea ) ) {
                    splitMode = !splitMode;
                    changed = true;
                }
                if ( heroState != nullptr && events.MouseClickLeft( potionArea ) ) {
                    heroState->sortPotions = !heroState->sortPotions;
                    changed = true;
                }
                if ( changed ) {
                    keepSelection();
                    paint();
                    continue;
                }
                // The rings: click to select, drag to move, merge, swap or (with Shift) split.
                int32_t under = -1;
                for ( size_t i = 0; i < screenRings.size(); ++i )
                    if ( ringPortraitRect( i ) & mouse )
                        under = static_cast<int32_t>( i );
                if ( down && !wasDown && under >= 0 && !slotAt( under ).empty() ) {
                    dragFrom = under;
                    pressedAt = mouse;
                    dragMoved = false;
                    const ArmySlotInfo & s = slotAt( under );
                    dragSplit = ( splitMode || ( SDL_GetModState() & SDL_KMOD_SHIFT ) != 0 ) && !s.hero && s.count >= 2;
                }
                wasDown = down;
                if ( dragFrom >= 0 ) {
                    if ( !dragMoved && down && ( std::abs( mouse.x - pressedAt.x ) > 3 || std::abs( mouse.y - pressedAt.y ) > 3 ) ) {
                        dragMoved = true;
                        const ArmySlotInfo & s = slotAt( dragFrom );
                        const engine4heroes::Sprite * portrait = s.hero ? ringHeroPortrait( dragFrom ) : creatureIcon( s.creature );
                        if ( portrait != nullptr && !portrait->empty() )
                            Cursor::Get().setCustomImage( *portrait, { portrait->width() / 2, portrait->height() / 2 } );
                        if ( !dragSplit ) {
                            lifted = dragFrom;
                            paint();
                        }
                    }
                    if ( !down ) {
                        const int32_t from = dragFrom;
                        dragFrom = -1;
                        lifted = -1;
                        Cursor::Get().SetThemes( Cursor::POINTER, true );
                        events.MouseClickLeft();
                        if ( !dragMoved )
                            selected = from;
                        else if ( under >= 0 && under != from ) {
                            if ( moveStack( slotAt( from ), slotAt( under ), dragSplit, mouse ) )
                                selected = under;
                            // Split mode lasts one split.
                            if ( dragSplit )
                                splitMode = false;
                        }
                        keepSelection();
                        paint();
                    }
                }
            }
            if ( splitCursorShown )
                Cursor::Get().SetThemes( Cursor::POINTER, true );
            // The adventure panel's selected slot follows the played army's screen, not a town's.
            if ( upperRow == nullptr ) {
                selectedArmySlot = selected < 7 ? selected : 0;
                for ( size_t i = 0; i < upperArmy.size() && upperArmy[static_cast<size_t>( selectedArmySlot )].empty(); ++i )
                    if ( upperArmy[i].hero || ( playingArmy && !upperArmy[i].empty() ) )
                        selectedArmySlot = static_cast<int32_t>( i );
            }
            engine4heroes::Copy( snapshot, display );
            display.render();
        };
        // A played army without a hero whose last stack was dismissed is gone: its record leaves
        // the map (no creatures, no level, so nothing draws, blocks or lists it) and another of the
        // player's armies is played - the first hero, else the next heroless army. True when the
        // screen must hand over (-7).
        const auto disbandIfEmpty = [&]() -> bool {
            if ( !playingArmy || std::any_of( army.begin(), army.end(), []( const ArmySlotInfo & slot ) { return !slot.empty(); } ) )
                return false;
            H4Map::ArmyStack & stack = map.armies[*kingdom.activeArmy];
            stack.creatures.clear();
            stack.level = -1;
            kingdom.parkedArmies.erase( *kingdom.activeArmy );
            // (Not one sheltering in a Sanctuary, which is off the map but in the list.)
            for ( const size_t hero : ownHeroes )
                if ( map.heroes[hero].level >= 0 ) {
                    kingdom.requestedHero = hero;
                    return true;
                }
            for ( const size_t other : ownArmies )
                if ( other != *kingdom.activeArmy && !map.armies[other].creatures.empty() && map.armies[other].level >= 0 ) {
                    kingdom.requestedArmy = other;
                    return true;
                }
            goIdle(); // the player's last army: nothing is left to play (🟡 defeat is not modelled)
            return true;
        };
        // A played army without a hero walks as its leader (armyLeader, taken when the screen was
        // built): true when its slots now have another one, so the screen must be rebuilt (-6) to
        // draw and list it by that one.
        const auto playedLeaderChanged = [&]() {
            if ( !playingArmy )
                return false;
            std::vector<std::pair<uint16_t, uint16_t>> live; // in slot order
            for ( const ArmySlotInfo & slot : army )
                if ( !slot.empty() && !slot.hero )
                    live.emplace_back( static_cast<uint16_t>( slot.creature ), static_cast<uint16_t>( slot.count ) );
            const int32_t leader = AdvActor::leaderCreature( live );
            return leader >= 0 && leader != armyLeader;
        };
        // One of the two rows the army screen leaves behind: its slots, the tile its army stands on,
        // and the army it was when the screen opened - a hero's (`hero`) or one without a hero
        // (`army`), or none for troops splitting off - with the movement that army had left and
        // its slots then (`before`).
        struct SettledRow
        {
            std::array<ArmySlotInfo, 7> slots{};
            TileCoord tile{};
            std::optional<size_t> hero;
            std::optional<size_t> army;
            int32_t movement{ 0 };
            std::array<ArmySlotInfo, 7> before{};
            // The row's army is on a ship (its alignment, -1 ashore), and the movement it has left
            // in its other pool (HeroState::restMovement, -1 a whole day's).
            int32_t ship{ -1 };
            int32_t restMovement{ -1 };
        };
        // Turns the two rows into armies on the map (a split, or two armies meeting). A row with
        // heroes is led by its highest-level hero, of equal ones the earliest slot (heroes4.exe
        // FUN_0063FF00, SKILLS.md 6i); the leader stands on the row's tile and holds the slots, the other
        // heroes ride along off the map. A row of creatures only is an army without a hero (its old
        // record, or a new one). An empty row's army leaves the map. A row that changed moves as
        // far as the slower of the two armies still can (🟡 heroes4.exe gives each creature its
        // own movement). Then the played hero's army is played on - else the upper row's - and the
        // screen returns -6 (the map rebuilt) or -7 (another army played).
        // A row on a ship keeps the ship (ADVENTURE_MAP.md 58f): whoever ends up in it is aboard, on
        // the sea pool, and an emptied row leaves the ship empty on its tile, free to board. The
        // slower army's movement is taken pool by pool (land with land, sea with sea).
        const auto settleArmies = [&]( std::array<SettledRow, 2> rows ) -> int32_t {
            if ( kingdom.parked.size() < map.heroes.size() )
                kingdom.parked.resize( map.heroes.size() );
            const std::optional<size_t> playedHero = heroPlayed ? std::optional<size_t>( kingdom.activeHero ) : std::nullopt;
            // The played army's record goes where it walked to, and its state joins the others.
            if ( playedHero ) {
                placeHero( *playedHero, heroRow, heroCol, heroLevel );
                kingdom.parked[*playedHero] = kingdom.heroes[heroPlayer];
            }
            else {
                map.armies[*kingdom.activeArmy].row = heroRow;
                map.armies[*kingdom.activeArmy].col = heroCol;
                kingdom.parkedArmies[*kingdom.activeArmy] = kingdom.heroes[heroPlayer];
            }
            // The slower of the two armies, in one pool: a row's `movement` is the pool of where it is,
            // `restMovement` the other one (-1, untouched today, loses to any number).
            const auto slowerPool = [&rows]( const bool sea ) {
                int32_t slowest = -1;
                for ( const SettledRow & row : rows ) {
                    const int32_t pool = ( row.ship >= 0 ) == sea ? row.movement : row.restMovement;
                    if ( pool >= 0 && ( slowest < 0 || pool < slowest ) )
                        slowest = pool;
                }
                return slowest;
            };
            const bool ownsLighthouse = std::any_of( map.objects.begin(), map.objects.end(), [player = heroPlayer]( const H4Map::PlacedObject & object ) {
                return object.level >= 0 && object.majorType == "lighthouse" && object.owner == player;
            } );
            // A ship a row stands on comes off the map while the rows settle; it goes back, with its
            // new crew or empty, once they have.
            for ( const SettledRow & row : rows )
                if ( row.ship >= 0 )
                    map.ships.erase( std::remove_if( map.ships.begin(), map.ships.end(),
                                                     [&]( const H4Map::Ship & ship ) {
                                                         // an empty ship's row (no army) stands on an empty one
                                                         return ( ship.heroOnBoard || ( !row.hero && !row.army ) ) && ship.level == heroLevel && ship.row == row.tile.row
                                                                && ship.col == row.tile.col;
                                                     } ),
                                     map.ships.end() );
            // Every hero in the rows goes off the map first (each to a place of its own), so no two
            // records share a tile while the leaders are put back.
            std::array<std::vector<size_t>, 2> heroes;
            for ( size_t r = 0; r < 2; ++r )
                for ( const ArmySlotInfo & slot : rows[r].slots )
                    if ( slot.hero && slot.heroIndex >= 0 && static_cast<size_t>( slot.heroIndex ) < map.heroes.size() ) {
                        heroes[r].push_back( static_cast<size_t>( slot.heroIndex ) );
                        hideHero( static_cast<size_t>( slot.heroIndex ) );
                    }
            std::array<std::optional<size_t>, 2> leader, heroless;
            for ( size_t r = 0; r < 2; ++r ) {
                SettledRow & row = rows[r];
                bool changed = false;
                for ( size_t i = 0; i < row.slots.size(); ++i ) {
                    const ArmySlotInfo & now = row.slots[i];
                    const ArmySlotInfo & was = row.before[i];
                    changed = changed || now.hero != was.hero || now.heroIndex != was.heroIndex || now.creature != was.creature || now.count != was.count;
                }
                const bool sea = row.ship >= 0;
                const int32_t movement = changed ? slowerPool( sea ) : row.movement;
                const int32_t restMovement = changed ? slowerPool( !sea ) : row.restMovement;
                // Who ends up in the row is where the row is: aboard its ship, or ashore.
                const auto putAboard = [&]( Kingdom::HeroState & state ) {
                    state.ship = row.ship;
                    state.lighthouse = sea && ownsLighthouse;
                    state.movement = movement;
                    state.restMovement = restMovement;
                };
                const bool anyStack = std::any_of( row.slots.begin(), row.slots.end(), []( const ArmySlotInfo & slot ) { return !slot.empty(); } );
                if ( !heroes[r].empty() ) {
                    // The highest-level hero leads, of equal ones the earliest slot (heroes4.exe
                    // FUN_0063FF00, SKILLS.md 6i) - not the one played. heroes[r] is in slot order and
                    // every state is in kingdom.parked by now.
                    int32_t bestLevel = -1;
                    for ( const size_t hero : heroes[r] ) {
                        const int32_t level = levelOfExperience( std::max( kingdom.parked[hero].experience, experienceForLevel( map.heroes[hero].startLevel ) ) );
                        if ( level > bestLevel ) {
                            bestLevel = level;
                            leader[r] = hero;
                        }
                    }
                    placeHero( *leader[r], row.tile.row, row.tile.col, heroLevel );
                    Kingdom::HeroState & state = kingdom.parked[*leader[r]];
                    state.army = row.slots;
                    state.armyFilled = true;
                    putAboard( state );
                    // The heroes riding along change element with the row too (their pools trade
                    // places), so whichever of them leads later is where the army is.
                    for ( const size_t rider : heroes[r] ) {
                        Kingdom::HeroState & other = kingdom.parked[rider];
                        if ( rider == *leader[r] || other.aboard() == sea )
                            continue;
                        other.ship = row.ship;
                        other.lighthouse = sea && ownsLighthouse;
                        other.swapMovementPools( sea );
                    }
                }
                else if ( anyStack ) {
                    if ( row.army ) {
                        H4Map::ArmyStack & stack = map.armies[*row.army];
                        syncArmyRecord( stack, row.slots );
                        stack.row = row.tile.row;
                        stack.col = row.tile.col;
                        stack.level = heroLevel;
                        Kingdom::HeroState & state = kingdom.parkedArmies[*row.army];
                        state.army = row.slots;
                        state.armyFilled = true;
                        putAboard( state );
                        heroless[r] = *row.army;
                    }
                    else {
                        Game::TownArmy troops{};
                        for ( size_t i = 0; i < troops.size(); ++i )
                            troops[i] = { false, row.slots[i].creature, row.slots[i].count, -1 };
                        heroless[r] = addHeroless( troops, row.tile.row, row.tile.col, heroLevel, movement );
                        putAboard( kingdom.parkedArmies[*heroless[r]] );
                    }
                }
                // An army without a hero that no longer holds this row leaves the map.
                if ( row.army && heroless[r] != row.army ) {
                    H4Map::ArmyStack & stack = map.armies[*row.army];
                    stack.creatures.clear();
                    stack.slots.clear();
                    stack.level = -1;
                    kingdom.parkedArmies.erase( *row.army );
                }
            }
            savedViewCenter = viewCenter;
            // The army played on: the played hero's, wherever it went, else the upper row's.
            std::optional<size_t> nextHero, nextArmy;
            for ( size_t r = 0; r < 2 && playedHero && !nextHero; ++r )
                if ( std::find( heroes[r].begin(), heroes[r].end(), *playedHero ) != heroes[r].end() )
                    nextHero = leader[r];
            for ( size_t r = 0; r < 2 && !nextHero && !nextArmy; ++r ) {
                nextHero = leader[r];
                if ( !nextHero )
                    nextArmy = heroless[r];
            }
            // The ships go back: under the army now in the row, or empty. The army played on carries
            // its own (it is drawn as the ship and is not in map.ships while played).
            for ( size_t r = 0; r < 2; ++r ) {
                if ( rows[r].ship < 0 )
                    continue;
                const bool playedOn = ( playedHero && nextHero == playedHero && leader[r] == playedHero )
                                      || ( !playedHero && nextArmy == kingdom.activeArmy && heroless[r] == kingdom.activeArmy );
                if ( playedOn )
                    continue;
                const bool crewed = leader[r].has_value() || heroless[r].has_value();
                map.ships.push_back( { rows[r].tile.row, rows[r].tile.col, heroLevel, heroPlayer, static_cast<int8_t>( rows[r].ship ), crewed } );
                std::cout << "Ship at " << rows[r].tile.row << "," << rows[r].tile.col << ( crewed ? " keeps an army on board" : " left empty" ) << std::endl;
            }
            if ( playedHero && nextHero == playedHero ) {
                kingdom.heroes[heroPlayer] = kingdom.parked[*playedHero];
                heroRow = map.heroes[*playedHero].row;
                heroCol = map.heroes[*playedHero].col;
                return -6;
            }
            if ( !playedHero && nextArmy == kingdom.activeArmy ) {
                kingdom.heroes[heroPlayer] = kingdom.parkedArmies[*kingdom.activeArmy];
                kingdom.parkedArmies.erase( *kingdom.activeArmy );
                return -6;
            }
            // Another army is played. The hand-over (-7) parks the one played until now from
            // kingdom.heroes and the hero's place: give it its settled state and tile.
            if ( playedHero ) {
                kingdom.heroes[heroPlayer] = kingdom.parked[*playedHero];
                if ( map.heroes[*playedHero].level >= 0 ) {
                    heroRow = map.heroes[*playedHero].row;
                    heroCol = map.heroes[*playedHero].col;
                }
            }
            else if ( const auto parked = kingdom.parkedArmies.find( *kingdom.activeArmy ); parked != kingdom.parkedArmies.end() )
                kingdom.heroes[heroPlayer] = parked->second;
            if ( nextHero )
                kingdom.requestedHero = *nextHero;
            else if ( nextArmy )
                kingdom.requestedArmy = *nextArmy;
            else if ( !requestAnotherArmy( playedHero, kingdom.activeArmy ) )
                goIdle(); // nothing is left to play
            return -7;
        };
        // The played army as the upper row.
        const auto playedRow = [&]() {
            SettledRow row;
            row.slots = army;
            row.before = army;
            row.tile = TileCoord{ heroRow, heroCol };
            if ( playingArmy )
                row.army = *kingdom.activeArmy;
            else
                row.hero = kingdom.activeHero;
            row.movement = heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].movement : dailyLandMovement;
            if ( heroPlayer < kingdom.heroes.size() ) {
                row.ship = kingdom.heroes[heroPlayer].ship;
                row.restMovement = kingdom.heroes[heroPlayer].restMovement;
            }
            return row;
        };
        // The army screen left troops in its lower row (armySplit): they set off from their tile
        // with the movement the army had left - from a ship, what it had left on land.
        const auto splitArmy = [&]() -> int32_t {
            SettledRow upper = playedRow(), lower;
            upper.before = upper.slots; // what stayed up keeps its own movement
            lower.slots = armySplit->second;
            lower.tile = armySplit->first;
            lower.movement = upper.ship < 0 ? upper.movement : upper.restMovement >= 0 ? upper.restMovement : dailyLandMovement;
            lower.restMovement = upper.ship < 0 ? upper.restMovement : upper.movement;
            lower.before = lower.slots;
            armySplit.reset();
            return settleArmies( { upper, lower } );
        };
        // The played army meets another of the player's (armyToMeet): the army screen with the other
        // army in the lower row, where stacks and heroes change armies as they change slots
        // (settleArmies).
        // 🟡 heroes4.exe's meeting (FUN_00522560, same owner) is not traced past its entry; the two
        // rows are the army screen's, as the game shows them.
        const auto meetArmy = [&]( const FriendArmy & other ) -> int32_t {
            Kingdom::HeroState * state = nullptr;
            const H4Map::Hero * otherHero = nullptr;
            TileCoord tile{};
            if ( other.hero ) {
                if ( kingdom.parked.size() < map.heroes.size() )
                    kingdom.parked.resize( map.heroes.size() );
                otherHero = &map.heroes[*other.hero];
                tile = TileCoord{ otherHero->row, otherHero->col };
                state = &kingdom.parked[*other.hero];
                // A hero not played yet starts from what the map gives it, as the played one does.
                if ( !state->started ) {
                    state->started = true;
                    state->experience = std::max( state->experience, experienceForLevel( otherHero->startLevel ) );
                    state->damage += otherHero->attackBonus;
                    state->defense += otherHero->defenseBonus;
                    state->speed += otherHero->speedBonus;
                    state->spellPoints += otherHero->spellPointsBonus;
                }
                if ( !state->skillsSet ) {
                    state->skills = startingSkills( *otherHero );
                    state->skillsSet = true;
                }
                fillArmy( *state, otherHero, nullptr );
                for ( ArmySlotInfo & slot : state->army )
                    if ( slot.hero && slot.heroIndex < 0 )
                        slot.heroIndex = static_cast<int32_t>( *other.hero );
            }
            else if ( other.army ) {
                tile = TileCoord{ map.armies[*other.army].row, map.armies[*other.army].col };
                state = &kingdom.parkedArmies[*other.army];
                fillArmy( *state, nullptr, &map.armies[*other.army] );
            }
            // An empty ship, met from a ship (ADVENTURE_MAP.md 58g): a row of no army aboard it, with
            // no movement of its own to share (-1 loses to any pool in settleArmies). settleArmies
            // puts it back as the player's, crewed by what moved down or empty.
            Kingdom::HeroState emptyShip{};
            if ( other.ship ) {
                tile = *other.ship;
                const auto boat = std::find_if( map.ships.begin(), map.ships.end(), [&]( const H4Map::Ship & ship ) {
                    return !ship.heroOnBoard && ship.level == heroLevel && ship.row == tile.row && ship.col == tile.col;
                } );
                emptyShip.armyFilled = true;
                emptyShip.ship = boat == map.ships.end() || boat->alignment < 0 ? 6 : boat->alignment;
                emptyShip.movement = -1;
                emptyShip.restMovement = -1;
                state = &emptyShip;
            }
            // The other army on a ship (ADVENTURE_MAP.md 58f): one the map saves aboard and not played
            // yet goes aboard now, with a whole day at sea.
            if ( !state->aboard() ) {
                const auto boat = std::find_if( map.ships.begin(), map.ships.end(), [&]( const H4Map::Ship & ship ) {
                    return ship.heroOnBoard && ship.level == heroLevel && ship.row == tile.row && ship.col == tile.col;
                } );
                if ( boat != map.ships.end() ) {
                    state->ship = boat->alignment < 0 ? 6 : boat->alignment;
                    state->lighthouse = std::any_of( map.objects.begin(), map.objects.end(), [player = heroPlayer]( const H4Map::PlacedObject & object ) {
                        return object.level >= 0 && object.majorType == "lighthouse" && object.owner == player;
                    } );
                    state->swapMovementPools( true );
                }
            }
            SettledRow upper = playedRow(), lower;
            lower.hero = other.hero;
            lower.army = other.army;
            lower.tile = tile;
            lower.ship = state->ship;
            lower.restMovement = state->restMovement;
            lower.movement = state->movement;
            lower.before = state->army;
            ArmyMeeting meeting{ &state->army, otherHero, state };
            // H4_TEST_MEET=down|up: for tests only - instead of the army screen, everything in the
            // upper row moves to the lower one's free slots (down) or the other way (up).
            if ( const char * script = std::getenv( "H4_TEST_MEET" ) ) {
                const bool down = std::strcmp( script, "down" ) == 0;
                for ( ArmySlotInfo & slot : army )
                    if ( slot.hero && slot.heroIndex < 0 && heroPlayed )
                        slot.heroIndex = static_cast<int32_t>( kingdom.activeHero );
                std::array<ArmySlotInfo, 7> & from = down ? army : state->army;
                std::array<ArmySlotInfo, 7> & to = down ? state->army : army;
                for ( ArmySlotInfo & slot : from )
                    for ( ArmySlotInfo & free : to )
                        if ( !slot.empty() && free.empty() ) {
                            free = slot;
                            slot = ArmySlotInfo{};
                        }
            }
            else
                showArmyScreen( {}, &meeting );
            upper.slots = army;
            lower.slots = state->army;
            return settleArmies( { upper, lower } );
        };

        // Diagnostic capture (Game::setAdventureCapture, engine4heroes.cpp --shot-map): scroll
        // straight into one corner of the map, run the animation ticks the idle handler would,
        // save the screen and leave - so the map edge, the map frame and the objects standing on
        // the boundary rows can be checked without driving the window by hand.
        if ( !capturePath.empty() ) {
            // "tile:<row>,<col>" centres the view on that one-based tile; otherwise "left"/"right"
            // and "top"/"bottom" pull the view to that edge, an axis the name does not mention is
            // centred (so "top" alone is the middle of the top edge), and a trailing percentage
            // moves along the free axis, e.g. "top:25" is a quarter of the way across.
            const int32_t far_ = std::numeric_limits<int32_t>::max() / 4;
            const size_t colon = captureCorner.find( ':' );
            const std::string name = captureCorner.substr( 0, colon );
            if ( name == "path" && colon != std::string::npos ) {
                // "path:<row>,<col>": centres on the hero and lays the movement arrows along the
                // path it would take to that one-based tile - the arrows without a mouse.
                const char * spec = captureCorner.c_str() + colon + 1;
                const char * comma = std::strchr( spec, ',' );
                const TileCoord target{ std::atoi( spec ), comma != nullptr ? std::atoi( comma + 1 ) : 1 };
                const std::vector<TileCoord> path = planPath( target );
                shownPath.assign( path.begin(), path.end() );
                shownDestination = target;
                buildArrowScene( shownPath );
                std::cout << "path from " << heroRow << "," << heroCol << " to " << target.row << "," << target.col << ": " << path.size() << " tiles, "
                          << arrowScene.entries.size() << " arrows:";
                for ( const TileCoord & step : path )
                    std::cout << " " << step.row << "," << step.col;
                std::cout << std::endl;
                viewCenter = tileTopPixel( heroRow, heroCol );
                // "path:<row>,<col>@<row>,<col>" centres on that tile instead (a stretch of the path
                // far from the hero, such as a bridge).
                if ( const char * at = std::strchr( spec, '@' ) ) {
                    const char * atComma = std::strchr( at, ',' );
                    viewCenter = tileTopPixel( std::atoi( at + 1 ), atComma != nullptr ? std::atoi( atComma + 1 ) : 1 );
                }
            }
            else if ( name == "walk" && colon != std::string::npos ) {
                // "walk:<row>,<col>:<ms>": sends the hero towards that tile, clicks after <ms> of
                // simulated time, runs the hero until it stands and reports where it stopped and
                // what is left of the path - the stop-on-click without a mouse.
                const char * spec = captureCorner.c_str() + colon + 1;
                const char * comma = std::strchr( spec, ',' );
                const char * msSpec = std::strchr( spec, ':' );
                const TileCoord target{ std::atoi( spec ), comma != nullptr ? std::atoi( comma + 1 ) : 1 };
                const uint32_t clickAt = msSpec != nullptr ? static_cast<uint32_t>( std::atoi( msSpec + 1 ) ) : 0;
                const std::vector<TileCoord> path = planPath( target );
                pendingPath.assign( path.begin(), path.end() );
                buildArrowScene( pendingPath );
                bool cameraMoved = false;
                uint32_t t = 0;
                for ( ; t < 60000; t += 20 ) {
                    if ( t == clickAt )
                        stopRequested = true;
                    advanceHero( t, cameraMoved );
                    // Stood still with nothing left to walk: stopped by the click, or arrived.
                    if ( t > 0 && heroPhase == HeroPhase::Stand && pendingPath.empty() && ( t > clickAt || shownPath.empty() ) )
                        break;
                }
                std::cout << "walk to " << target.row << "," << target.col << " (" << path.size() << " tiles), click at " << clickAt << " ms: stopped on "
                          << heroRow << "," << heroCol << " at " << t << " ms, movement left " << ( heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].movement : -1 )
                          << ", " << shownPath.size() << " tiles left, destination "
                          << shownDestination.row << "," << shownDestination.col << ", " << arrowScene.entries.size() << " arrows, army speed "
                          << Configuration::instance().armySpeedPercent() << "% (position " << Configuration::instance().getArmySpeed() << ") = " << heroFrameMs << " ms a frame, " << tileWalkMs << " ms a tile" << std::endl;
                viewCenter = tileTopPixel( heroRow, heroCol );
                // "walk:<row>,<col>:<ms>:<days>": then End Turn that many times and report the
                // kingdom's materials and the date - the daily income without a mouse.
                const char * daysSpec = msSpec != nullptr ? std::strchr( msSpec + 1, ':' ) : nullptr;
                if ( daysSpec != nullptr && heroPlayer < kingdom.materials.size() ) {
                    const Materials before = kingdom.materials[heroPlayer];
                    for ( int32_t day = std::atoi( daysSpec + 1 ); day > 0; --day )
                        startNewDay( map, kingdom );
                    easedTerrainMask = !playingArmy && heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].terrainEaseMask() : 0;
                    const Materials & after = kingdom.materials[heroPlayer];
                    std::cout << "after " << std::atoi( daysSpec + 1 ) << " days (day " << kingdom.day % 7 + 1 << " of week " << kingdom.day / 7 % 4 + 1 << ", month "
                              << kingdom.day / 28 + 1 << "): gained";
                    for ( size_t material = 0; material < after.size(); ++material )
                        std::cout << " " << after[material] - before[material];
                    std::cout << " (gold wood ore crystal sulfur mercury gems)" << std::endl;
                    baseScene = ObjectRenderer::prepare( map, viewLevel );
                    ObjectRenderer::addArmies( baseScene, map, viewLevel, viewLevel == heroLevel && !idle ? startingHero.row : -1, viewLevel == heroLevel && !idle ? startingHero.col : -1 );
                }
            }
            else if ( name == "trip" && colon != std::string::npos ) {
                // "trip:<row>,<col>[;<row>,<col>...]": walks to each tile in turn, ending the day
                // whenever the hero runs out of movement (up to 40 days a leg) - to visit objects a
                // day's walk away without a mouse. Visits print their message as a walk's do.
                std::string legs = captureCorner.substr( colon + 1 );
                legs = legs.substr( 0, legs.find( '@' ) );
                size_t start = 0;
                while ( start < legs.size() ) {
                    const size_t end = std::min( legs.find( ';', start ), legs.size() );
                    const std::string leg = legs.substr( start, end - start );
                    start = end + 1;
                    const size_t comma = leg.find( ',' );
                    if ( comma == std::string::npos )
                        continue;
                    TileCoord target{ std::atoi( leg.c_str() ), std::atoi( leg.c_str() + comma + 1 ) };
                    // An object's anchor that is none of its blocked cells stands for the object.
                    if ( visitableAt.count( target ) == 0 )
                        for ( const Visitable & visitable : visitables )
                            if ( TileCoord{ map.objects[visitable.object].row + 1, map.objects[visitable.object].col + 1 } == target && !visitable.cells.empty() )
                                target = visitable.cells.front();
                    int32_t days = 0;
                    for ( ; days < 40; ++days ) {
                        const std::vector<TileCoord> path = planPath( target );
                        if ( path.empty() )
                            break;
                        pendingPath.assign( path.begin(), path.end() );
                        shownPath.clear();
                        bool cameraMoved = false;
                        for ( uint32_t t = 0; t < 120000; t += 20 ) {
                            advanceHero( t, cameraMoved );
                            if ( t > 0 && heroPhase == HeroPhase::Stand && pendingPath.empty() )
                                break;
                        }
                        // H4_AUTO_YES: the dialog a visit left is run at once, its questions answered Okay.
                        if ( visitDialog && std::getenv( "H4_AUTO_YES" ) != nullptr ) {
                            const std::function<void()> dialog = std::move( visitDialog );
                            visitDialog = nullptr;
                            dialog();
                        }
                        if ( shownPath.empty() )
                            break; // arrived, or the visit ended the journey
                        startNewDay( map, kingdom );
                        easedTerrainMask = !playingArmy && heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].terrainEaseMask() : 0;
                    }
                    if ( pendingRelocation ) {
                        std::cout << "  would be taken to " << pendingRelocation->tile.row << "," << pendingRelocation->tile.col << " on level " << pendingRelocation->level << std::endl;
                        pendingRelocation.reset();
                    }
                    // Into a Sanctuary: the army goes in; H4_TEST_SHELTER_GOLD=<n> sets the player's
                    // gold, H4_TEST_SHELTER_DAYS=<n> lets that many days pass (the upkeep or the
                    // eviction), then the army is asked out. The trip ends there.
                    if ( pendingShelter ) {
                        const size_t index = *pendingShelter;
                        shelterPlayedArmy();
                        H4Map::PlacedObject & sanctuary = map.objects[index];
                        int32_t & gold = kingdom.materials[heroPlayer][H4Map::MATERIAL_GOLD];
                        if ( const char * setGold = std::getenv( "H4_TEST_SHELTER_GOLD" ) )
                            gold = std::atoi( setGold );
                        std::cout << "  inside: owner " << static_cast<int>( sanctuary.owner ) << ", gold " << gold << ", hero level " << map.heroes[kingdom.activeHero].level << std::endl;
                        for ( int32_t day = std::getenv( "H4_TEST_SHELTER_DAYS" ) != nullptr ? std::atoi( std::getenv( "H4_TEST_SHELTER_DAYS" ) ) : 0; day > 0; --day ) {
                            const bool evicted = startNewDay( map, kingdom );
                            std::cout << "  new day: gold " << gold << ( evicted ? ", evicted" : sanctuary.sheltering() ? ", still inside" : "" ) << std::endl;
                        }
                        if ( sanctuary.sheltering() ) {
                            const bool left = leaveSanctuary( map, sanctuary );
                            std::cout << "  asked out: " << ( left ? "left" : "blocked" ) << std::endl;
                        }
                        const H4Map::Hero & hero = map.heroes[kingdom.activeHero];
                        std::cout << "  hero at " << hero.row << "," << hero.col << " level " << hero.level << ", sanctuary owner " << static_cast<int>( sanctuary.owner ) << std::endl;
                        break;
                    }
                    std::cout << "trip leg to " << target.row << "," << target.col << ": standing on " << heroRow << "," << heroCol << " after " << days << " new days (day "
                              << kingdom.day + 1 << "), movement left " << ( heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].movement : -1 ) << std::endl;
                }
                // The trip ended by meeting another of the player's armies: the meeting (scripted with
                // H4_TEST_MEET), then where everything ended up.
                if ( armyToMeet && std::getenv( "H4_TEST_MEET" ) != nullptr ) {
                    const FriendArmy other = *armyToMeet;
                    armyToMeet.reset();
                    const int32_t result = meetArmy( other );
                    std::cout << "meeting -> " << result << ": played army at " << heroRow << "," << heroCol;
                    if ( heroPlayer < kingdom.heroes.size() )
                        std::cout << " ship " << kingdom.heroes[heroPlayer].ship << " movement " << kingdom.heroes[heroPlayer].movement << " rest "
                                  << kingdom.heroes[heroPlayer].restMovement;
                    if ( kingdom.requestedHero )
                        std::cout << ", next hero " << *kingdom.requestedHero;
                    if ( kingdom.requestedArmy )
                        std::cout << ", next army " << *kingdom.requestedArmy;
                    std::cout << std::endl;
                    for ( const H4Map::Ship & ship : map.ships )
                        if ( ship.level == heroLevel )
                            std::cout << "  ship at " << ship.row << "," << ship.col << ( ship.heroOnBoard ? " crewed" : " empty" ) << std::endl;
                    for ( const auto & [index, state] : kingdom.parkedArmies )
                        if ( map.armies[index].level >= 0 && map.armies[index].player == heroPlayer )
                            std::cout << "  army " << index << " at " << map.armies[index].row << "," << map.armies[index].col << " ship " << state.ship << " movement "
                                      << state.movement << " rest " << state.restMovement << std::endl;
                    for ( size_t i = 0; i < map.heroes.size(); ++i )
                        if ( map.heroes[i].player == heroPlayer && i < kingdom.parked.size() && kingdom.parked[i].started )
                            std::cout << "  hero " << i << " at " << map.heroes[i].row << "," << map.heroes[i].col << " level " << map.heroes[i].level << " ship "
                                      << kingdom.parked[i].ship << " movement " << kingdom.parked[i].movement << " rest " << kingdom.parked[i].restMovement << std::endl;
                }
                viewCenter = tileTopPixel( heroRow, heroCol );
            }
            else if ( name == "tile" && colon != std::string::npos ) {
                const char * spec = captureCorner.c_str() + colon + 1;
                const char * comma = std::strchr( spec, ',' );
                viewCenter = tileTopPixel( std::atoi( spec ), comma != nullptr ? std::atoi( comma + 1 ) : 1 );
            }
            else {
                const int32_t percent = colon == std::string::npos ? 50 : std::atoi( captureCorner.c_str() + colon + 1 );
                const auto along = [percent]( const int32_t from, const int32_t to ) { return from + ( to - from ) * percent / 100; };
                viewCenter.x = name.find( "left" ) != std::string::npos    ? -far_
                               : name.find( "right" ) != std::string::npos ? far_
                                                                           : along( mapLeft, mapRight );
                viewCenter.y = name.rfind( "top", 0 ) == 0      ? -far_
                               : name.rfind( "bottom", 0 ) == 0 ? far_
                                                                : along( borderTop, bottomLimit );
            }
            clampView();
            // At time 0, not the wall clock redraw() uses: the ticks below count from 0, and how
            // long the map took to load must not decide which animation frame is captured (it
            // did - reopening a map in the same process caught a different frame).
            renderTerrain();
            lastAnimationTime = 0;
            // Each "@drop:<from>,<to>" drags a whole stack in the army strip, in order, and prints the
            // army after it: the drag and drop without a mouse.
            for ( size_t at = captureCorner.find( "@drop:" ); at != std::string::npos; at = captureCorner.find( "@drop:", at + 1 ) ) {
                const char * spec = captureCorner.c_str() + at + 6;
                const char * comma = std::strchr( spec, ',' );
                const int32_t from = std::atoi( spec ), to = comma != nullptr ? std::atoi( comma + 1 ) : -1;
                if ( from >= 0 && from < 7 && to >= 0 && to < 7 && from != to && !army[static_cast<size_t>( from )].empty() )
                    dropArmyStack( from, to, false, { 0, 0 } );
                std::cout << "army after drop " << from << "->" << to << ":";
                for ( const ArmySlotInfo & slot : army )
                    std::cout << " [" << ( slot.hero ? std::string( "hero" ) : slot.empty() ? std::string( "-" ) : std::to_string( slot.count ) + "x" + std::to_string( slot.creature ) ) << "]";
                std::cout << std::endl;
            }
            // A trailing "@slot<n>" shows army slot n (0 = the hero) in the info area.
            if ( const size_t slotAt = captureCorner.find( "@slot" ); slotAt != std::string::npos )
                selectedArmySlot = std::atoi( captureCorner.c_str() + slotAt + 5 );
            // "@listscroll<n>" scrolls the army list n rings down first.
            if ( const size_t at = captureCorner.find( "@listscroll" ); at != std::string::npos )
                armyListOffset = std::min( static_cast<size_t>( std::max( 0, std::atoi( captureCorner.c_str() + at + 11 ) ) ), armyListMaximumOffset() );
            drawArmyList( false ); // after a "walk:", with the movement it left
            drawArmyInfo( false );
            compose( 0 );
            const uint32_t captureTime = static_cast<uint32_t>( captureTicks ) * 20;
            for ( int32_t i = 0; i < captureTicks; ++i )
                composeChanged( static_cast<uint32_t>( i ) * 20, static_cast<uint32_t>( i + 1 ) * 20, true );
            // A trailing "@balloon:<x>,<y>" draws the help balloon for the cursor at that screen
            // point, "@help:<x>,<y>" the right-click help, and prints both texts.
            for ( const char * mode : { "@balloon:", "@help:" } ) {
                const size_t at = captureCorner.find( mode );
                if ( at == std::string::npos )
                    continue;
                const char * spec = captureCorner.c_str() + at + std::strlen( mode );
                const char * comma = std::strchr( spec, ',' );
                const engine4heroes::Point point{ std::atoi( spec ), comma != nullptr ? std::atoi( comma + 1 ) : 0 };
                const PanelHelp help = panelHelpAt( point );
                std::cout << "help at " << point.x << "," << point.y << ": area " << help.area.x << "," << help.area.y << " " << help.area.width << "x"
                          << help.area.height << ", balloon \"" << help.balloon << "\", right click \"" << help.rightClick << "\"" << std::endl;
                if ( std::string( mode ) == "@balloon:" )
                    Game::drawHelpBalloon( help.balloon, point.x, point.y );
                else
                    Game::showRightClickHelp( help.rightClick, help.area.x + help.area.width / 2, help.area.y + help.area.height, capturePath );
            }
            // "@split:<slot>" opens the split dialog for that slot's stack into an empty slot.
            if ( const size_t at = captureCorner.find( "@split:" ); at != std::string::npos ) {
                const size_t slot = static_cast<size_t>( std::atoi( captureCorner.c_str() + at + 7 ) );
                if ( slot < army.size() && !army[slot].hero && army[slot].count > 0 ) {
                    std::string keyword = AdvActor::creatureKeyword( army[slot].creature );
                    std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    const auto icon = creatureIcons82.find( keyword );
                    Game::showSplitDialog( fillText( "Split %creatures", { { "creatures", creatureName( army[slot].creature, true ) } } ),
                                           icon == creatureIcons82.end() ? nullptr : &icon->second, army[slot].count, 0, display.width() / 2,
                                           display.height() * 3 / 4, capturePath, creatureBoxPainter( army[slot].creature ) );
                }
            }
            // "@army" captures the army screen, on the slot "@slot<n>" chose.
            if ( captureCorner.find( "@army" ) != std::string::npos )
                showArmyScreen( capturePath );
            if ( captureCorner.find( "@help:" ) == std::string::npos && captureCorner.find( "@split:" ) == std::string::npos
                 && captureCorner.find( "@army" ) == std::string::npos )
                engine4heroes::save( display, capturePath );

            // "Does the per-rectangle animation repaint leave damage?" After the ticks, the view
            // must be exactly what a full redraw at the same moment gives. Pixels that differ were
            // erased and not redrawn (a hero or shadow cut away) or drawn twice (a darkened
            // shadow) - ADVENTURE_MAP.md 43l.
            if ( captureTicks > 0 ) {
                const TerrainRaster::Surface incremental = frameSurface;
                compose( captureTime );
                int32_t differ = 0;
                TerrainRaster::ClipRect box{ frameSurface.width, frameSurface.height, 0, 0 };
                for ( int32_t y = 0; y < frameSurface.height; ++y ) {
                    for ( int32_t x = 0; x < frameSurface.width; ++x ) {
                        const size_t i = static_cast<size_t>( y ) * static_cast<size_t>( frameSurface.width ) + static_cast<size_t>( x );
                        if ( incremental.pixels[i] == frameSurface.pixels[i] )
                            continue;
                        ++differ;
                        box = { std::min( box.left, x ), std::min( box.top, y ), std::max( box.right, x + 1 ), std::max( box.bottom, y + 1 ) };
                    }
                }
                std::cout << "  incremental repaint vs full redraw: " << differ << " pixels differ";
                if ( differ > 0 )
                    std::cout << " in " << box.left << "," << box.top << ".." << box.right << "," << box.bottom;
                std::cout << std::endl;
            }

            // "Are objects being cut?", measured rather than eyeballed. The objects are drawn
            // twice on two different backgrounds: a pixel that comes out the same in both is a
            // fully OPAQUE object pixel, and every such pixel must survive into the finished
            // frame. Ones that do not were painted over - by the map frame, which is drawn
            // topmost, or (if they came out pure black) swallowed by the map-edge cut.
            TerrainRaster::Surface onMagenta, onGreen;
            onMagenta.resize( frameSurface.width, frameSurface.height );
            onGreen.resize( frameSurface.width, frameSurface.height );
            const uint16_t magenta = TerrainRaster::toRgb565( 255, 0, 255 );
            std::fill( onMagenta.pixels.begin(), onMagenta.pixels.end(), magenta );
            std::fill( onGreen.pixels.begin(), onGreen.pixels.end(), TerrainRaster::toRgb565( 0, 255, 0 ) );
            ObjectRenderer::render( onMagenta, objectScene, camera, captureTime );
            ObjectRenderer::render( onGreen, objectScene, camera, captureTime );
            int32_t overpainted = 0, blackened = 0, top = frameSurface.height, bottom = 0;
            for ( int32_t y = 0; y < frameSurface.height; ++y ) {
                for ( int32_t x = 0; x < frameSurface.width; ++x ) {
                    const size_t i = static_cast<size_t>( y ) * static_cast<size_t>( frameSurface.width ) + static_cast<size_t>( x );
                    if ( onMagenta.pixels[i] != onGreen.pixels[i] || onMagenta.pixels[i] == magenta || frameSurface.pixels[i] == onMagenta.pixels[i] )
                        continue;
                    ++overpainted;
                    if ( frameSurface.pixels[i] == 0 ) {
                        ++blackened;
                        top = std::min( top, y );
                        bottom = std::max( bottom, y );
                    }
                    frameSurface.pixels[i] = TerrainRaster::toRgb565( 255, 0, 0 );
                }
            }
            std::cout << "Saved " << captureCorner << " corner (" << captureTicks << " animation ticks) to " << capturePath << "\n  opaque object pixels overpainted: "
                      << overpainted << ", of them left pure black (cut by the map edge): " << blackened;
            if ( blackened > 0 )
                std::cout << " in surface rows " << top << ".." << bottom;
            std::cout << std::endl;
            // The same frame with every overpainted object pixel in red, to see what was lost.
            present( { 0, 0, frameSurface.width, frameSurface.height } );
            drawFramePieces( viewport );
            engine4heroes::save( display, capturePath.substr( 0, capturePath.rfind( '.' ) ) + ".marked.bmp" );
            // The object layer alone on magenta: what the renderer actually produced, so a shape
            // that looks cut in the finished frame can be checked against it.
            frameSurface = onMagenta;
            present( { 0, 0, frameSurface.width, frameSurface.height } );
            engine4heroes::save( display, capturePath.substr( 0, capturePath.rfind( '.' ) ) + ".objects.bmp" );
            capturePath.clear();
            return -1;
        }

        // The balloon on screen, and what it covers.
        engine4heroes::Rect balloonArea{ 0, 0, 0, 0 };
        engine4heroes::Image balloonUnder;
        engine4heroes::Point lastPointer{ -1, -1 };
        auto pointerStill = std::chrono::steady_clock::now();
        bool balloonDone = false; // shown, or nothing to show, since the cursor last moved
        bool rightWasHeld = false;
        const auto hideBalloon = [&]() {
            if ( balloonArea.width <= 0 )
                return;
            engine4heroes::Copy( balloonUnder, 0, 0, display, balloonArea.x, balloonArea.y, balloonArea.width, balloonArea.height );
            display.render( balloonArea );
            // A balloon reaching over the map view: the map may have moved under it since.
            const engine4heroes::Rect covered = viewport ^ balloonArea;
            const bool overMap = covered.width > 0 && covered.height > 0;
            balloonArea = { 0, 0, 0, 0 };
            if ( overMap )
                redraw();
        };

        auto lastFrame = std::chrono::steady_clock::now();
        auto nextFrame = lastFrame + frameInterval;
        auto lastRateCheck = lastFrame;
        // Opens a town's screen with its army rows (TOWN_SCREEN.md 4h). The army at the town's gate
        // is the visiting army: the played one when it stands there (always so when it walked in,
        // `playedAtGate`); otherwise, if the gate tile is free, an empty row whose stacks form a new
        // army there. Returns the screen's return code when the played army changed (-7: another
        // is played) or the map must be rebuilt (-6), else nothing. `townSwitch` is set to the
        // `towns` index of another town picked in the screen's town list, to be opened next.
        std::optional<size_t> townSwitch;
        // The town list's scroll position while going from town to town through it (TownContext).
        int32_t townScreenListOffset = -1;
        const auto openTown = [&]( const Town & town, bool playedAtGate ) -> std::optional<int32_t> {
            const H4Map::PlacedObject & object = map.objects[town.object];
            // The town's gate: the first entrance's outside tile, or the one the played army stands
            // on - a mirrored town has two entrances, and an army at either one is at the gate.
            std::optional<TileCoord> gate;
            std::vector<TileCoord> gateTiles;
            for ( const Visitable & visitable : visitables )
                if ( visitable.town >= 0 && &towns[static_cast<size_t>( visitable.town )] == &town && !visitable.gates.empty() ) {
                    gate = visitable.gates.front().first;
                    for ( const auto & [outside, inside] : visitable.gates ) {
                        gateTiles.push_back( outside );
                        if ( !idle && object.level == heroLevel && outside.row == heroRow && outside.col == heroCol )
                            gate = outside;
                    }
                }
            if ( !idle && !playedAtGate && gate && object.level == heroLevel && gate->row == heroRow && gate->col == heroCol )
                playedAtGate = true;
            // Another of the viewer's armies at a gate is the visiting army (heroes4.exe FUN_008ABE60,
            // when the town window is opened without one - the town list, a click on the town: for
            // a town of the viewer's or an ally's, every tile the town is entered from (FUN_004F9BE0)
            // is searched for an army of the viewer's, callback LAB_008ABF20). The played army stays
            // the played one: the visiting row is that army's parked state (`otherHero` /
            // `otherArmy`), written back when the screen closes.
            // 🟡 The original keeps the last army found unless one is the town's +0x124 one, and skips
            // armies its vtable +0x38 test rejects (here: those aboard a ship); the engine takes the
            // first, heroes before armies without one.
            std::optional<size_t> otherHero, otherArmy;
            TileCoord otherTile{ -1, -1 };
            if ( !playedAtGate ) {
                const auto atGate = [&]( const int32_t level, const int32_t row, const int32_t col ) {
                    return level == object.level
                           && std::any_of( gateTiles.begin(), gateTiles.end(), [row, col]( const TileCoord & tile ) { return tile.row == row && tile.col == col; } )
                           && std::none_of( map.ships.begin(), map.ships.end(),
                                            [&]( const H4Map::Ship & ship ) { return ship.level == level && ship.row == row && ship.col == col; } );
                };
                for ( size_t i = 0; i < map.heroes.size() && !otherHero; ++i ) {
                    const H4Map::Hero & hero = map.heroes[i];
                    if ( hero.player == heroPlayer && ( !heroPlayed || i != kingdom.activeHero ) && atGate( hero.level, hero.row, hero.col ) ) {
                        otherHero = i;
                        otherTile = TileCoord{ hero.row, hero.col };
                    }
                }
                for ( size_t i = 0; i < map.armies.size() && !otherHero && !otherArmy; ++i ) {
                    const H4Map::ArmyStack & stack = map.armies[i];
                    if ( !stack.hasHero && stack.player == heroPlayer && !stack.creatures.empty() && !( playingArmy && i == *kingdom.activeArmy )
                         && atGate( stack.level, stack.row, stack.col ) ) {
                        otherArmy = i;
                        otherTile = TileCoord{ stack.row, stack.col };
                    }
                }
            }
            bool gateFree = false;
            if ( !playedAtGate && gate ) {
                gateFree = true;
                for ( const H4Map::Hero & hero : map.heroes )
                    gateFree = gateFree && !( hero.level == object.level && hero.row == gate->row && hero.col == gate->col );
                for ( const H4Map::ArmyStack & stack : map.armies )
                    gateFree = gateFree && !( stack.level == object.level && stack.row == gate->row && stack.col == gate->col );
                gateFree = gateFree && !( !idle && heroLevel == object.level && heroRow == gate->row && heroCol == gate->col );
            }
            Kingdom::HeroState * visiting = playedAtGate && heroPlayer < kingdom.heroes.size() ? &kingdom.heroes[heroPlayer] : nullptr;
            const int32_t playedHero = heroPlayed ? static_cast<int32_t>( kingdom.activeHero ) : -1;
            // The hero leading the visiting row: the played one, or the other army's.
            int32_t visitorHero = playedAtGate ? playedHero : -1;
            if ( otherHero ) {
                if ( kingdom.parked.size() < map.heroes.size() )
                    kingdom.parked.resize( map.heroes.size() );
                visiting = &kingdom.parked[*otherHero];
                fillArmy( *visiting, &map.heroes[*otherHero], nullptr ); // its army as the map record has it, until first changed
                visitorHero = static_cast<int32_t>( *otherHero );
            }
            else if ( otherArmy ) {
                const bool parkedBefore = kingdom.parkedArmies.count( *otherArmy ) != 0;
                visiting = &kingdom.parkedArmies[*otherArmy];
                if ( !parkedBefore )
                    visiting->movement = dailyLandMovement; // never played yet: the list shows it with a full day's
                fillArmy( *visiting, nullptr, &map.armies[*otherArmy] );
            }
            Game::TownArmy visitors = visiting != nullptr ? toTownArmy( *visiting, visitorHero ) : Game::TownArmy{};
            Game::TownContext context{ &map.objects[town.object], heroPlayer < kingdom.materials.size() ? &kingdom.materials[heroPlayer] : nullptr, heroPlayer };
            context.visitors = visiting != nullptr || gateFree ? &visitors : nullptr;
            context.visitorsOwned = true;
            // Every army may go in, the last one too (the screen then runs without one: goIdle).
            context.visitorsMustRemain = false;
            context.townListOffset = &townScreenListOffset;
            // Build Ship (TOWN_SCREEN.md 8): a ship of the town's faction for its owner on the first free
            // water round it (townShipSpot); the map is refreshed when the screen closes.
            bool shipLaunched = false;
            context.shipSpotFree = [&map, &town]() { return townShipSpot( map, map.objects[town.object] ).has_value(); };
            context.launchShip = [&]() {
                const H4Map::PlacedObject & yard = map.objects[town.object];
                const std::optional<std::array<int32_t, 3>> spot = townShipSpot( map, yard );
                if ( !spot )
                    return;
                const int32_t alignment = Game::Town::factionIndex( town.faction );
                map.ships.push_back( { ( *spot )[0], ( *spot )[1], ( *spot )[2], static_cast<uint8_t>( yard.owner ), static_cast<int8_t>( alignment >= 0 ? alignment : 6 ), false } );
                if ( ( *spot )[2] == viewLevel ) {
                    boardableShips.insert( TileCoord{ ( *spot )[0], ( *spot )[1] } );
                    occupied.insert( TileCoord{ ( *spot )[0], ( *spot )[1] } );
                }
                std::cout << "A ship is launched at " << ( *spot )[0] << "," << ( *spot )[1] << " by " << town.name << std::endl;
                shipLaunched = true;
            };
            // A hero's skills as the army screen reads them: what it has learned, else what it starts with.
            context.heroSkillMastery = [&]( const int32_t index, const int32_t skill ) {
                const Kingdom::HeroState * state = heroStateOf( index );
                if ( state == nullptr )
                    return -1;
                if ( state->skillsSet )
                    return state->skillMastery( skill );
                for ( const auto & [id, mastery] : startingSkills( map.heroes[static_cast<size_t>( index )] ) )
                    if ( id == skill )
                        return mastery;
                return -1;
            };
            // The equipment shop's large portrait and its purchases (into the hero's pack, as the map's).
            std::map<int32_t, engine4heroes::Sprite> largePortraits;
            context.heroPortraitLarge = [&]( const int32_t index ) -> const engine4heroes::Sprite * {
                if ( index < 0 || static_cast<size_t>( index ) >= map.heroes.size() )
                    return nullptr;
                auto found = largePortraits.find( index );
                if ( found == largePortraits.end() )
                    found = largePortraits.emplace( index, heroPortrait52( heroKeyword( map.heroes[static_cast<size_t>( index )], map.gameSeed ), 82 ) ).first;
                return &found->second;
            };
            context.giveArtifacts = [&]( const int32_t index, const std::vector<std::string> & artifacts ) {
                Kingdom::HeroState * buyer = heroStateOf( index );
                if ( buyer == nullptr )
                    return;
                buyer->artifacts.insert( buyer->artifacts.end(), artifacts.begin(), artifacts.end() );
                std::cout << "Bought " << artifacts.size() << " artifacts in " << town.name << "; " << buyer->artifacts.size() << " carried" << std::endl;
            };
            // The Seminary (Life) and University (Order): FUN_0083D7F0 over the town's rows.
            context.learnSkills = [&]( const std::string & title, const bool seminary, Game::TownArmy & garrison, Game::TownArmy * gate ) {
                H4Map::PlacedObject & place = map.objects[town.object];
                // FUN_0089B8F0 (when the town is made): four different secondary skills (a primary is
                // its own primary, FUN_00856130) of the alignment's trees (FUN_008A99D0) - Life:
                // Tactics, Combat, Nature, Life, Order; Order: Scouting, Nobility, Death, Life, Order;
                // other alignments none - each a random one of what is left (the game LCG % count).
                // 🟡 Not here: the map's own course masks (the town's "custom skills", skipped by the
                // parser) and the scenario's allowed skills, which come first in the original.
                if ( place.townCourses.empty() ) {
                    const int32_t alignment = Game::Town::factionIndex( town.faction );
                    static const std::array<std::array<int32_t, 5>, 2> trees{ { { 0, 1, 8, 4, 5 }, { 2, 3, 6, 4, 5 } } };
                    std::vector<int32_t> pool;
                    if ( alignment == 0 || alignment == 1 )
                        for ( int32_t skill = 9; skill < 36; ++skill )
                            for ( const int32_t tree : trees[static_cast<size_t>( alignment )] )
                                if ( primarySkillOf( skill ) == tree )
                                    pool.push_back( skill );
                    uint32_t lcg = map.gameSeed ^ ( static_cast<uint32_t>( town.object ) * 2654435761u );
                    while ( place.townCourses.size() < 4 && !pool.empty() ) {
                        lcg = lcg * 0x343FDu + 0x269EC3u;
                        const size_t pick = ( ( lcg >> 16 ) & 0x7FFFu ) % pool.size();
                        place.townCourses.push_back( pool[pick] );
                        pool.erase( pool.begin() + static_cast<std::ptrdiff_t>( pick ) );
                    }
                }
                const std::vector<int32_t> courses = place.townCourses;
                if ( courses.empty() || heroPlayer >= kingdom.materials.size() )
                    return;
                const int32_t fee = 2000; // 0x0083FD92
                int32_t & gold = kingdom.materials[heroPlayer][H4Map::MATERIAL_GOLD];
                // FUN_0083D7F0 copies only the heroes of the two armies into arrays of its own, each added
                // to the first free slot (FUN_0063FAA0(hero, -1)): the rings show heroes, packed left.
                // User decision (2026-10-03), unlike heroes4.exe (which gives the gate's heroes a second
                // row whenever there are any, even under an empty garrison row): every hero in one row -
                // the garrison's, then the gate's - and a second row only when they are more than 7.
                std::vector<Game::TownArmySlot> allHeroes;
                for ( const Game::TownArmy * army : { &garrison, gate } )
                    for ( size_t i = 0; army != nullptr && i < army->size(); ++i )
                        if ( ( *army )[i].hero )
                            allHeroes.push_back( ( *army )[i] );
                const bool splitRows = allHeroes.size() > 7;
                Game::TownArmy garrisonHeroes{};
                Game::TownArmy gateHeroes{};
                {
                    size_t up = 0, down = 0;
                    for ( const Game::TownArmy * army : { &garrison, gate } )
                        for ( size_t i = 0; army != nullptr && i < army->size(); ++i )
                            if ( ( *army )[i].hero ) {
                                if ( splitRows && army == gate )
                                    gateHeroes[down++] = ( *army )[i];
                                else if ( up < garrisonHeroes.size() )
                                    garrisonHeroes[up++] = ( *army )[i];
                            }
                }
                const bool gateHasHero = gateHeroes[0].hero;
                Game::TeacherHeroes rows;
                rows.upper = &garrisonHeroes;
                rows.lower = gateHasHero ? &gateHeroes : nullptr;
                rows.portrait = context.heroPortrait;
                // The student starts as the first hero of the garrison, else of the army at the gate.
                if ( garrisonHeroes[0].hero ) {
                    rows.row = 0;
                    rows.slot = 0;
                }
                else if ( gateHasHero ) {
                    rows.row = 1;
                    rows.slot = 0;
                }
                const auto studentIndex = [&]() -> int32_t {
                    const Game::TownArmy * army = rows.row == 0 ? &garrisonHeroes : rows.row == 1 && gateHasHero ? &gateHeroes : nullptr;
                    if ( army == nullptr || rows.slot < 0 || !( *army )[static_cast<size_t>( rows.slot )].hero )
                        return -1;
                    return ( *army )[static_cast<size_t>( rows.slot )].heroIndex;
                };
                // The texts' tokens, then the student's name and pronouns (FUN_0083FA40 ends with
                // FUN_0073ABE0(text, student): %hero_name, %He, %his ...).
                const auto heroText = [&]( std::string text, std::vector<std::pair<std::string, std::string>> tokens ) {
                    const int32_t student = studentIndex();
                    if ( student >= 0 && static_cast<size_t>( student ) < map.heroes.size() ) {
                        const H4Map::Hero & hero = map.heroes[static_cast<size_t>( student )];
                        const bool female = hero.gender == 0; // H4HeroGender: 0 female, 1 male
                        const std::string name = heroDisplayName( hero, map.gameSeed );
                        for ( const auto & pair : std::vector<std::pair<std::string, std::string>>{
                                  { "%hero_name", name }, { "%Hero_name", name }, { "%himself", female ? "herself" : "himself" }, { "%him", female ? "her" : "him" },
                                  { "%His", female ? "Her" : "His" }, { "%his", female ? "her" : "his" }, { "%He", female ? "She" : "He" }, { "%he", female ? "she" : "he" } } )
                            tokens.push_back( pair );
                    }
                    for ( const auto & [token, value] : tokens )
                        for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                            text.replace( at, token.size(), value );
                    return text;
                };
                // The university_* texts (FUN_0083FA40), as the map's Magic University.
                const auto status = [&]( const int32_t course, int32_t & teaches ) -> std::string {
                    teaches = -1;
                    const std::vector<std::pair<std::string, std::string>> names{ { "%skill_name", skillDisplayName( course, 0 ) } };
                    Kingdom::HeroState * student = heroStateOf( studentIndex() );
                    if ( student == nullptr )
                        return heroText( objectTextFor( "school", "", "university_no_heroes" ), names );
                    if ( !student->skillsSet ) {
                        student->skills = startingSkills( map.heroes[static_cast<size_t>( studentIndex() )] );
                        student->skillsSet = true;
                    }
                    if ( masteryOf( student->skills, course ) >= 0 )
                        return heroText( objectTextFor( "school", "", "university_skill_known" ), names );
                    if ( student->studied.count( { town.object, course } ) != 0 )
                        return heroText( objectTextFor( "school", "", "university_learned_here" ), names );
                    if ( masteryOf( student->skills, primarySkillOf( course ) ) < 0 && primaryCount( student->skills ) >= 5 )
                        return heroText( objectTextFor( "school", "", "university_brain_full" ), names );
                    int32_t candidate = course;
                    if ( !canLearnSkill( student->skills, course, 0 ) ) {
                        for ( const auto & [needed, level] : skillRequirements( course, 0 ) )
                            if ( masteryOf( student->skills, needed ) < level ) {
                                if ( !canLearnSkill( student->skills, needed, level ) )
                                    return heroText( objectTextFor( "school", "", "university_not_qualified" ),
                                                     { { "%skill_name", skillDisplayName( course, 0 ) }, { "%required_skill_name", skillDisplayName( needed, level ) } } );
                                candidate = needed;
                                break;
                            }
                    }
                    const std::string candidateName = skillDisplayName( candidate, masteryOf( student->skills, candidate ) + 1 );
                    if ( gold < fee )
                        return heroText( objectTextFor( "school", "", "university_no_money" ), { { "%skill_name", candidateName } } );
                    teaches = candidate;
                    if ( candidate != course )
                        return heroText( objectTextFor( "school", "", "university_alternate_skill" ),
                                         { { "%advanced_skill_name", skillDisplayName( course, 0 ) }, { "%skill_name", candidateName } } );
                    return heroText( objectTextFor( "school", "", "university_legal_skill" ), names );
                };
                const std::string intro = Game::Town::stringsText( seminary ? "intro_seminary.dialog" : "intro_university.dialog" );
                // The gold under the pile (FUN_0083FA40, +0x134): the fee for a course the student can
                // take now (legal or alternate skill), else 0 - and then Learn is disabled.
                rows.feeOf = [&]( const int32_t index ) {
                    int32_t teaches = -1;
                    status( courses[static_cast<size_t>( index )], teaches );
                    return teaches >= 0 ? fee : 0;
                };
                while ( true ) {
                    std::vector<Game::TeacherOffer> offers;
                    for ( const int32_t course : courses )
                        offers.push_back( { skillIconSprite( course, 0, 82 ), skillDisplayName( course, 0 ) } );
                    const int32_t picked = Game::showTeacherDialog( "magic_university", title, intro, offers, std::to_string( fee ),
                                                                    [&]( const int32_t index ) {
                                                                        int32_t teaches = -1;
                                                                        return status( courses[static_cast<size_t>( index )], teaches );
                                                                    },
                                                                    &rows );
                    if ( picked < 0 )
                        return;
                    int32_t teaches = -1;
                    const std::string message = status( courses[static_cast<size_t>( picked )], teaches );
                    if ( teaches < 0 ) {
                        Game::showAdventureMessage( title, message, {} );
                        continue;
                    }
                    Kingdom::HeroState * student = heroStateOf( studentIndex() );
                    const int32_t mastery = masteryOf( student->skills, teaches ) + 1;
                    setSkillMastery( student->skills, teaches, mastery );
                    student->studied.insert( { town.object, courses[static_cast<size_t>( picked )] } );
                    gold -= fee;
                    std::cout << title << ": learned " << skillDisplayName( teaches, mastery ) << std::endl;
                    Game::showAdventureMessage( title, heroText( Game::Town::stringsText( "learned_skill_university.dialog" ),
                                                                 { { "%skill_name", skillDisplayName( teaches, mastery ) } } ),
                                                {} );
                }
            };
            // The Mana Vortex (FUN_008B9F40) past the town screen's checks: every hero of the garrison and
            // of the army at the gate below twice its maximum spell points (current < 2 x maximum, the
            // hero's vtable +0x60 / +0x3C) can take the charge. No hero: mana_vortex.no_heroes.town; none
            // that can: already_full_singular (one hero, %Hero_name, %he) or _plural (%Hero_names, the
            // list as FUN_0073AD10 joins it). Otherwise the choice dialog (FUN_006C1D90) over only the
            // heroes who can, titled with the building, mana_vortex.initial.town; on OK (FUN_006C31B0) the
            // hero's points become twice its maximum (+0x798) and the message box shows
            // mana_vortex.accepted.town with the spell points gained (FUN_00558050).
            context.manaVortex = [&]( const std::string & title, const Game::TownArmy & garrison, const Game::TownArmy * gate ) -> bool {
                const auto stateOf = [&]( const Game::TownArmySlot & slot ) -> Kingdom::HeroState * {
                    Kingdom::HeroState * state = slot.hero ? heroStateOf( slot.heroIndex ) : nullptr;
                    if ( state != nullptr && !state->skillsSet ) {
                        state->skills = startingSkills( map.heroes[static_cast<size_t>( slot.heroIndex )] );
                        state->skillsSet = true;
                    }
                    return state;
                };
                const auto gainOf = [&]( const Game::TownArmySlot & slot ) {
                    const Kingdom::HeroState * state = stateOf( slot );
                    return state != nullptr ? 2 * state->maxSpellPoints() - state->currentSpellPoints() : 0;
                };
                Game::TownArmy upper{};
                Game::TownArmy lower{};
                std::vector<int32_t> full;
                bool anyHero = false;
                for ( int32_t r = 0; r < 2; ++r ) {
                    const Game::TownArmy * army = r == 0 ? &garrison : gate;
                    for ( size_t i = 0; army != nullptr && i < army->size(); ++i ) {
                        const Game::TownArmySlot & slot = ( *army )[i];
                        if ( stateOf( slot ) == nullptr )
                            continue;
                        anyHero = true;
                        if ( gainOf( slot ) > 0 )
                            ( r == 0 ? upper : lower )[i] = slot;
                        else
                            full.push_back( slot.heroIndex );
                    }
                }
                const auto heroName = [&]( const int32_t index ) { return heroDisplayName( map.heroes[static_cast<size_t>( index )], map.gameSeed ); };
                const auto anyIn = []( const Game::TownArmy & army ) {
                    return std::any_of( army.begin(), army.end(), []( const Game::TownArmySlot & slot ) { return slot.hero; } );
                };
                if ( !anyHero ) {
                    Game::showInformationMessage( Game::Town::stringsText( "mana_vortex.no_heroes.town" ) );
                    return false;
                }
                if ( !anyIn( upper ) && !anyIn( lower ) ) {
                    std::string text;
                    if ( full.size() == 1 ) {
                        const bool female = map.heroes[static_cast<size_t>( full[0] )].gender == 0; // H4HeroGender: 0 female
                        text = replaceToken( replaceToken( Game::Town::stringsText( "mana_vortex.already_full_singular.town" ), "%Hero_name", heroName( full[0] ) ), "%he",
                                             female ? "she" : "he" );
                    }
                    else {
                        std::vector<std::string> names;
                        for ( const int32_t index : full )
                            names.push_back( heroName( index ) );
                        text = replaceToken( Game::Town::stringsText( "mana_vortex.already_full_plural.town" ), "%Hero_names", joinList( names ) );
                    }
                    Game::showInformationMessage( text );
                    return false;
                }
                int32_t row = -1;
                int32_t slot = -1;
                if ( !Game::showManaVortexDialog( title, Game::Town::stringsText( "mana_vortex.initial.town" ), upper, gate != nullptr ? &lower : nullptr,
                                                  context.heroPortrait, gainOf, row, slot ) )
                    return false;
                const Game::TownArmySlot & picked = ( row == 0 ? upper : lower )[static_cast<size_t>( slot )];
                Kingdom::HeroState * hero = stateOf( picked );
                if ( hero == nullptr )
                    return false;
                const int32_t gain = gainOf( picked );
                hero->spellPointsLeft = 2 * hero->maxSpellPoints();
                std::cout << title << ": " << heroName( picked.heroIndex ) << " charged to " << hero->spellPointsLeft << " spell points" << std::endl;
                Game::showAdventureStatMessage( title, Game::Town::stringsText( "mana_vortex.accepted.town" ), { { "spell_points", gain, "spell points" } } );
                return true;
            };
            // The town panel's creature scroll (FUN_0064CC00, TOWN_SCREEN.md 5f): what drawArmyInfo shows for a
            // slot, for a garrison or visitor stack. A hero: its name, "Level <L> <class>", hit points,
            // damage, spell points current / maximum and its skills in panel order; a creature: "<count>
            // <name>", its table row and its abilities. Morale and luck: the 0 icons (🟡 nothing sets a
            // town stack's yet). Move "left / day's" in hundreds: a hero's own movement, a creature's the
            // day's land movement (🟡 the original showed 29 / 29 for a garrison - an army's movement from
            // its creatures is not traced).
            context.armyInfo = [&]( const Game::TownArmySlot & slot ) {
                Game::ArmyInfoView view;
                const auto moraleIcon = [&]( const char * kind ) -> const engine4heroes::Sprite * {
                    const auto found = moraleIcons.find( std::string( "0 " ) + kind );
                    return found != moraleIcons.end() ? &found->second : nullptr;
                };
                view.morale = moraleIcon( "morale" );
                view.luck = moraleIcon( "luck" );
                const auto holdersOf = [&]( const std::vector<std::pair<int32_t, std::string>> & icons ) {
                    for ( const auto & [id, keyword] : icons ) {
                        const std::map<std::string, engine4heroes::Sprite> & set = id < 0 ? abilityIcons : skillIcons[static_cast<size_t>( primarySkillOf( id / 5 ) )];
                        std::vector<const engine4heroes::Sprite *> images;
                        if ( const auto icon = set.find( keyword ); icon != set.end() )
                            images.push_back( &icon->second );
                        if ( id >= 0 && id % 5 > 0 )
                            if ( const auto mark = set.find( masteryKeywords[static_cast<size_t>( id % 5 )] ); mark != set.end() )
                                images.push_back( &mark->second );
                        view.holders.push_back( images );
                    }
                };
                if ( slot.hero && slot.heroIndex >= 0 && static_cast<size_t>( slot.heroIndex ) < map.heroes.size() ) {
                    const H4Map::Hero & shownHero = map.heroes[static_cast<size_t>( slot.heroIndex )];
                    const Kingdom::HeroState * state = heroStateOf( slot.heroIndex );
                    Kingdom::HeroState shownState = state != nullptr ? *state : Kingdom::HeroState{};
                    if ( !shownState.skillsSet )
                        shownState.skills = startingSkills( shownHero );
                    const int32_t level = state != nullptr ? levelOfExperience( state->experience ) : 1;
                    view.name = heroDisplayName( shownHero, map.gameSeed );
                    view.classLine = "Level " + std::to_string( level )
                                     + ( shownHero.mainClass < heroClassNames.size() ? std::string( " " ) + heroClassNames[shownHero.mainClass] : std::string() );
                    view.health = std::to_string( ( 100 * ( ( 100 * level - 100 ) / 10 + 100 ) ) / 100 );
                    view.damage = std::to_string( 16 + ( 16 * level - 16 ) / 10 ) + "-" + std::to_string( 24 + ( 24 * level - 24 ) / 10 );
                    view.mana = std::to_string( shownState.currentSpellPoints() ) + " / " + std::to_string( shownState.maxSpellPoints() );
                    const int32_t left = state != nullptr ? state->movement : dailyLandMovement;
                    view.move = std::to_string( left / 100 ) + " / " + std::to_string( shownState.dailyMovement() / 100 );
                    std::vector<std::pair<int32_t, std::string>> icons;
                    for ( const auto & [skill, mastery] : panelSkillOrder( shownState.skills ) )
                        icons.emplace_back( skill * 5 + mastery, skillKeywords[static_cast<size_t>( skill )] );
                    holdersOf( icons );
                }
                else if ( !slot.empty() ) {
                    view.name = std::to_string( slot.count ) + " " + creatureName( slot.creature, slot.count != 1 );
                    if ( const std::vector<std::string> * row = creatureRow( slot.creature ) ) {
                        view.health = ( *row )[7];
                        view.damage = ( *row )[8] + "-" + ( *row )[9];
                        view.mana = ( *row )[15] + " / " + ( *row )[15];
                    }
                    view.move = std::to_string( dailyLandMovement / 100 ) + " / " + std::to_string( dailyLandMovement / 100 );
                    std::vector<std::pair<int32_t, std::string>> icons;
                    for ( const char * ability : creatureAbilities( slot.creature ) )
                        if ( icons.size() < 8 )
                            icons.emplace_back( -1, ability );
                    holdersOf( icons );
                }
                return view;
            };
            // Hire Heroes (FUN_008B57A0, TOWN_SCREEN.md 5c): the hire-hero dialog at the prices of the
            // town's alignment (FUN_007373E0), with the owner's gold (0 without room in the garrison,
            // FUN_0063FC80), then the hero made at level 1 (FUN_004DA3C0) and paid for (FUN_007E3D80).
            // The screen puts it in the garrison (FUN_0063FAA0).
            context.hireHero = [&]( const bool room ) -> int32_t {
                if ( heroPlayer >= kingdom.materials.size() )
                    return -1;
                const std::array<Game::HireHeroClass, 11> classes = hireHeroClasses( Game::Town::factionIndex( town.faction ), map.heroes, map.gameSeed );
                // 🟡 The original draws from the game's global LCG; the engine seeds one per visit.
                uint32_t lcg = map.gameSeed ^ ( static_cast<uint32_t>( kingdom.day ) * 0x9E3779B9u ) ^ ( static_cast<uint32_t>( town.object ) * 104729u );
                int32_t & gold = kingdom.materials[heroPlayer][H4Map::MATERIAL_GOLD];
                const Game::HireHeroChoice choice = runHireHeroDialog( adventureObjectText( "tavern", "", "name" ), classes, room ? gold : 0, lcg );
                if ( choice.heroClass < 0 )
                    return -1;
                H4Map::Hero hired;
                hired.mainClass = static_cast<uint8_t>( choice.heroClass );
                hired.gender = choice.gender;
                hired.player = heroPlayer;
                hired.keyword = choice.keyword;
                for ( int32_t portraitIndex = 0; !AdvActor::portraitKeyword( portraitIndex ).empty(); ++portraitIndex ) {
                    std::string key = AdvActor::portraitKeyword( portraitIndex );
                    std::transform( key.begin(), key.end(), key.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    if ( key == choice.keyword ) {
                        hired.portrait = static_cast<uint16_t>( portraitIndex );
                        break;
                    }
                }
                // In the garrison, off the map (level -1).
                hired.level = -1;
                map.heroes.push_back( hired );
                const size_t index = map.heroes.size() - 1;
                if ( kingdom.parked.size() < map.heroes.size() )
                    kingdom.parked.resize( map.heroes.size() );
                Kingdom::HeroState & state = kingdom.parked[index];
                state.started = true;
                state.experience = experienceForLevel( 1 );
                state.skills = startingSkills( hired );
                state.skillsSet = true;
                state.armyFilled = true;
                gold -= classes[static_cast<size_t>( choice.heroClass )].price;
                std::cout << "Hired " << heroDisplayName( hired, map.gameSeed ) << " (" << baseClassNames[static_cast<size_t>( choice.heroClass )] << ") in "
                          << town.name << ", map hero " << index << "; " << gold << " gold left" << std::endl;
                return static_cast<int32_t>( index );
            };
            // A hero ring's right-click help: strings.text "description_<class>" (FUN_0072B5D0 ->
            // FUN_00737AF0) with the hero's name and pronouns (FUN_0073ABE0).
            context.heroHelp = [&]( const int32_t index ) {
                if ( index < 0 || static_cast<size_t>( index ) >= map.heroes.size() )
                    return std::string();
                const H4Map::Hero & hero = map.heroes[static_cast<size_t>( index )];
                if ( hero.mainClass >= baseClassKeys.size() )
                    return std::string();
                std::string text = Game::Town::stringsText( std::string( "description_" ) + baseClassKeys[hero.mainClass] );
                const bool female = hero.gender == 0; // H4HeroGender: 0 female, 1 male
                const std::string name = heroDisplayName( hero, map.gameSeed );
                for ( const auto & [token, value] : std::vector<std::pair<std::string, std::string>>{
                          { "%hero_name", name }, { "%Hero_name", name }, { "%himself", female ? "herself" : "himself" }, { "%him", female ? "her" : "him" },
                          { "%His", female ? "Her" : "His" }, { "%his", female ? "her" : "his" }, { "%He", female ? "She" : "He" }, { "%he", female ? "she" : "he" } } )
                    for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                        text.replace( at, token.size(), value );
                return text;
            };
            std::map<int32_t, engine4heroes::Sprite> portraits;
            context.heroPortrait = [&]( const int32_t index ) -> const engine4heroes::Sprite * {
                if ( index == playedHero )
                    return &heroPortrait52Art;
                if ( index < 0 || static_cast<size_t>( index ) >= map.heroes.size() )
                    return nullptr;
                auto found = portraits.find( index );
                if ( found == portraits.end() )
                    found = portraits.emplace( index, heroPortrait52( heroKeyword( map.heroes[static_cast<size_t>( index )], map.gameSeed ) ) ).first;
                return &found->second;
            };
            // The mage guild (TOWN_SCREEN.md "Heroes learn the guild's spells"). The heroes in the town -
            // the garrison's in slot order, then the gate's - and a hero's state with its skills set.
            const auto townHeroes = [&]() {
                std::vector<int32_t> heroes;
                for ( const auto & [creature, count] : map.objects[town.object].townGarrison )
                    if ( creature == H4Map::PlacedObject::TOWN_GARRISON_HERO && count >= 0 && static_cast<size_t>( count ) < map.heroes.size() )
                        heroes.push_back( count );
                for ( const Game::TownArmySlot & slot : visitors )
                    if ( slot.hero && slot.heroIndex >= 0 && static_cast<size_t>( slot.heroIndex ) < map.heroes.size() )
                        heroes.push_back( slot.heroIndex );
                return heroes;
            };
            const auto casterState = [&]( const int32_t index ) {
                Kingdom::HeroState * state = heroStateOf( index );
                if ( state != nullptr && !state->skillsSet ) {
                    state->skills = startingSkills( map.heroes[static_cast<size_t>( index )] );
                    state->skillsSet = true;
                }
                return state;
            };
            // FUN_008961A0 -> FUN_006402E0 -> hero +0xBC (FUN_0072DB40): every hero here learns each spell
            // the guild shows whose level is at most its school's magic mastery + 1 (+0xFC).
            const auto learnGuildSpells = [&]() {
                const std::vector<Game::Town::GuildSpell> shown = Game::Town::guildSpells( map.objects[town.object] );
                if ( shown.empty() )
                    return;
                for ( const int32_t index : townHeroes() ) {
                    Kingdom::HeroState * state = casterState( index );
                    if ( state == nullptr )
                        continue;
                    for ( const Game::Town::GuildSpell & spell : shown )
                        if ( state->spells.count( spell.spell ) == 0 && spell.level <= masteryOf( state->skills, 4 + spell.school ) + 1 ) {
                            state->spells.insert( spell.spell );
                            std::cout << heroDisplayName( map.heroes[static_cast<size_t>( index )], map.gameSeed ) << " learns " << Game::Spells::info( spell.spell ).name
                                      << " in " << town.name << std::endl;
                        }
                }
            };
            learnGuildSpells();
            // The spell page's hero list (FUN_00764270): each hero here who knows the spell, with the
            // spell's Mage Guild Hero Text filled in by FUN_00739CB0.
            context.spellKnowers = [&]( const int32_t spell ) {
                learnGuildSpells();
                std::vector<std::pair<int32_t, std::string>> knowers;
                const Game::Spells::Info & info = Game::Spells::info( spell );
                for ( const int32_t index : townHeroes() ) {
                    const Kingdom::HeroState * state = casterState( index );
                    if ( state == nullptr || state->spells.count( spell ) == 0 )
                        continue;
                    const H4Map::Hero & hero = map.heroes[static_cast<size_t>( index )];
                    const int32_t level = levelOfExperience( std::max( state->experience, experienceForLevel( hero.startLevel ) ) );
                    const int32_t percent
                        = Game::Spells::powerPercent( spell, masteryOf( state->skills, Game::Spells::powerSkill( info.school ) ), masteryOf( state->skills, 32 ) );
                    const int32_t power = Game::Spells::power( spell, level, percent );
                    // A summoning spell's power buys its creature at its experience value, at least one
                    // (FUN_00865200); otherwise %creatures and %lives are the power counted in them.
                    std::string creatures = std::to_string( power ) + ( power == 1 ? " creature" : " creatures" );
                    std::string creatureName;
                    if ( const Game::Town::CreatureInfo * creature = info.summoning ? Game::Town::creatureInfo( info.summonedCreature ) : nullptr;
                         creature != nullptr && creature->experience > 0 ) {
                        const int32_t count = std::max( 1, power / creature->experience );
                        creatures = std::to_string( count ) + " " + ( count == 1 ? creature->name : creature->plural );
                        creatureName = creature->plural;
                    }
                    const bool female = hero.gender == 0; // H4HeroGender: 0 female, 1 male
                    const std::string text = fillText( info.guildHeroText, { { "hero_name", heroDisplayName( hero, map.gameSeed ) },
                                                                             { "spell_name", info.name },
                                                                             { "creature_name", creatureName },
                                                                             { "creatures", creatures },
                                                                             { "lives", std::to_string( power ) + ( power == 1 ? " life" : " lives" ) },
                                                                             { "power", std::to_string( power ) },
                                                                             { "His", female ? "Her" : "His" },
                                                                             { "his", female ? "her" : "his" },
                                                                             { "him", female ? "her" : "him" },
                                                                             { "He", female ? "She" : "He" },
                                                                             { "he", female ? "she" : "he" } } );
                    knowers.emplace_back( index, text );
                }
                return knowers;
            };
            // The second click on a selected town stack: the army screen on the garrison (upper row)
            // and the army at the gate (lower row), heroes4.exe FUN_008B0E90 -> FUN_00538B70. With no
            // room at the gate the lower row is scratch space: what is left there goes back up.
            context.openArmyScreen = [&]( Game::TownArmy & garrison, Game::TownArmy * gateArmy, const int32_t row, const int32_t slot ) {
                const auto toSlots = []( const Game::TownArmy & from ) {
                    std::array<ArmySlotInfo, 7> slots{};
                    for ( size_t i = 0; i < from.size(); ++i )
                        if ( !from[i].empty() )
                            slots[i] = { from[i].hero, from[i].hero ? -1 : from[i].creature, from[i].hero ? 0 : from[i].count, from[i].hero ? from[i].heroIndex : -1, {},
                                         from[i].hero ? std::vector<std::string>{} : from[i].artifacts };
                    return slots;
                };
                const auto fromSlots = []( const std::array<ArmySlotInfo, 7> & from ) {
                    Game::TownArmy army{};
                    for ( size_t i = 0; i < from.size(); ++i )
                        if ( !from[i].empty() )
                            army[i] = { from[i].hero, from[i].hero ? -1 : from[i].creature, from[i].hero ? 0 : from[i].count, from[i].hero ? from[i].heroIndex : -1,
                                        from[i].hero ? std::vector<std::string>{} : from[i].artifacts };
                    return army;
                };
                std::array<ArmySlotInfo, 7> upper = toSlots( garrison );
                std::array<ArmySlotInfo, 7> lowerSlots = gateArmy != nullptr ? toSlots( *gateArmy ) : std::array<ArmySlotInfo, 7>{};
                ArmyMeeting meeting{ &lowerSlots, nullptr, nullptr };
                showArmyScreen( {}, &meeting, &upper, row * 7 + slot );
                if ( gateArmy == nullptr ) {
                    for ( ArmySlotInfo & stack : lowerSlots ) {
                        if ( stack.empty() )
                            continue;
                        for ( const bool sameOnly : { true, false } )
                            for ( ArmySlotInfo & place : upper )
                                if ( !stack.empty() && ( sameOnly ? !stack.hero && !place.hero && place.creature == stack.creature && !place.empty() : place.empty() ) ) {
                                    if ( place.empty() )
                                        place = stack;
                                    else {
                                        place.count += stack.count;
                                        place.artifacts.insert( place.artifacts.end(), stack.artifacts.begin(), stack.artifacts.end() );
                                    }
                                    stack = {};
                                }
                    }
                }
                garrison = fromSlots( upper );
                if ( gateArmy != nullptr )
                    *gateArmy = fromSlots( lowerSlots );
            };
            // The town screen's town list: the player's towns, as the adventure screen's list has
            // them, with the whole map fitted into the list's map window and each town's place on it.
            {
                engine4heroes::Sprite smallMap;
                if ( !minimapTerrain.empty() && minimapBox.width > 0 && minimapBox.height > 0 ) {
                    const double mapScale = std::min( 48.0 / minimapTerrain.width(), 48.0 / minimapTerrain.height() );
                    smallMap = scaledSprite( engine4heroes::Sprite( minimapTerrain ), mapScale );
                }
                for ( const size_t choice : townSelectionChoices ) {
                    const Town & listed = towns[choice];
                    Game::TownListEntry entry{ &map.objects[listed.object], listed.faction, listed.terrain };
                    if ( !smallMap.empty() ) {
                        const engine4heroes::Point at = tileOnMinimap( listed.row, listed.col );
                        entry.mapMarker = { ( at.x - minimapBox.x ) * smallMap.width() / minimapBox.width, ( at.y - minimapBox.y ) * smallMap.height() / minimapBox.height };
                    }
                    if ( &listed == &town )
                        context.townListCurrent = static_cast<int32_t>( context.townList.size() );
                    context.townList.push_back( std::move( entry ) );
                }
                context.townListMap = std::move( smallMap );
            }
            // Create Caravan (TOWN_UI_PLAN.md B10b; deliberate differences, user decision 2026-10-03): the
            // player's adventure-map dwellings are the only origins, and no route is ever blocked - the
            // days come from the route's length alone. heroes4.exe FUN_0068DEE0: the cheapest reached cell
            // of the destination, days = (cost + 2999) / 3000, at least 1 (TOWN_SCREEN.md 9).
            {
                const auto dwellingName = []( const H4Map::PlacedObject & object ) {
                    std::string name = adventureObjectText( "creature_dwelling", object.minorType, "name" );
                    if ( name.empty() || object.minorType.empty() ) {
                        name = object.name.substr( object.name.find( '.' ) + 1 );
                        for ( size_t i = 0; i < name.size(); ++i )
                            if ( i == 0 || name[i - 1] == ' ' )
                                name[i] = static_cast<char>( std::toupper( static_cast<unsigned char>( name[i] ) ) );
                    }
                    return name;
                };
                const auto caravanDays = [&]( const size_t originIndex ) { return caravanRouteDays( originIndex, town.object ); };
                // A place's picture (the original's location frame, FUN_0044C460): the map around the
                // object's footprint centre - terrain and objects as the adventure view draws them - at
                // half size, 139x62 (the layout's location_N_picture). 🟡 The original's scale is read from
                // a screenshot.
                const auto renderPlacePicture = [&]( const size_t objectIndex ) {
                    const H4Map::PlacedObject & object = map.objects[objectIndex];
                    if ( object.level < 0 || object.level >= static_cast<int32_t>( map.levels.size() ) )
                        return engine4heroes::Sprite();
                    constexpr int32_t pictureWidth = 139 * 2;
                    constexpr int32_t pictureHeight = 62 * 2;
                    TerrainRenderer::Camera view = TerrainRenderer::defaultCamera( map.dimension );
                    // Centred on the object's art: the union of its images around the anchor's top vertex,
                    // where the renderer puts it (ObjectRenderer: tileTopX/Y of the anchor).
                    int32_t centreX = TerrainRenderer::tileTopX( view, map.dimension, object.row, object.col );
                    int32_t centreY = TerrainRenderer::tileTopY( view, map.dimension, object.row, object.col );
                    if ( const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) ) ) {
                        centreX += ( model->boundsLeft + model->boundsRight ) / 2;
                        centreY += ( model->boundsTop + model->boundsBottom ) / 2;
                    }
                    view.viewLeft = centreX - pictureWidth / 2;
                    view.viewTop = centreY - pictureHeight / 2;
                    TerrainRaster::Surface surface;
                    surface.resize( pictureWidth, pictureHeight );
                    TerrainRenderer::render( surface, map, terrainPatches, object.level, view );
                    ObjectRenderer::render( surface, map, object.level, view, 0 );
                    return scaledSprite( engine4heroes::Sprite( expandSurface( surface ) ), 0.5 );
                };
                const auto placePicture = [&]( const size_t objectIndex ) {
                    const std::pair<size_t, uint8_t> key{ objectIndex, map.objects[objectIndex].owner };
                    auto cached = caravanPictures.find( key );
                    if ( cached == caravanPictures.end() )
                        cached = caravanPictures.emplace( key, renderPlacePicture( objectIndex ) ).first;
                    return cached->second;
                };
                // Its mini-map (FUN_0044BC40's "mini_mini_map"): the adventure panel's mini-map around its
                // spot, 60x65 (location_N_map), the spot marked in yellow. Only for the level shown.
                const auto placeMap = [&]( const size_t objectIndex ) {
                    const H4Map::PlacedObject & object = map.objects[objectIndex];
                    constexpr int32_t mapWidth = 60;
                    constexpr int32_t mapHeight = 65;
                    if ( minimapTerrain.empty() || object.level != viewLevel )
                        return engine4heroes::Sprite();
                    const engine4heroes::Point at = tileOnMinimap( object.row + 1, object.col + 1 );
                    const int32_t cx = at.x - minimapBox.x;
                    const int32_t cy = at.y - minimapBox.y;
                    engine4heroes::Image cut( mapWidth, mapHeight );
                    cut.fill( 0xFF000000u );
                    // The window stays on the mini-map: near its edge it slides inward rather than showing black
                    // beyond it (user report, 2026-10-03), and the spot is marked where the place really is.
                    const int32_t left = minimapTerrain.width() > mapWidth ? std::clamp( cx - mapWidth / 2, 0, minimapTerrain.width() - mapWidth ) : cx - mapWidth / 2;
                    const int32_t top = minimapTerrain.height() > mapHeight ? std::clamp( cy - mapHeight / 2, 0, minimapTerrain.height() - mapHeight ) : cy - mapHeight / 2;
                    const int32_t fromX = std::max( 0, left );
                    const int32_t fromY = std::max( 0, top );
                    const int32_t toX = std::min( minimapTerrain.width(), left + mapWidth );
                    const int32_t toY = std::min( minimapTerrain.height(), top + mapHeight );
                    if ( toX > fromX && toY > fromY )
                        engine4heroes::Blit( minimapTerrain, fromX, fromY, cut, fromX - left, fromY - top, toX - fromX, toY - fromY );
                    engine4heroes::Fill( cut, cx - left - 1, cy - top - 1, 3, 3, 0xFFFFE000u );
                    return engine4heroes::Sprite( std::move( cut ) );
                };
                context.caravansToTown = [&]() { return caravanEntries( town.object ); };
                // Redirect (TOWN_UI_PLAN.md B10f; deliberate difference, user decision 2026-10-03 - it replaces
                // Manage Arrivals): View Caravans in pick mode (one ring and an arrow per caravan) for one of the
                // player's caravans heading for this town, then the portal destination picker (showTeleporterDialog)
                // for another of the player's towns with a caravan (marked, with the days from where the caravan is now).
                context.redirectCaravans = [&]() {
                    const auto nameOfTown = [&]( const size_t object ) {
                        for ( const Town & listed : towns )
                            if ( listed.object == object && !listed.name.empty() )
                                return listed.name;
                        return std::string( "the town" );
                    };
                    // The map fills the dialog's 58x63 window (scaled to cover it, the overflow cut evenly) - fitted
                    // inside it, it left black bands above and below (user report, 2026-10-03).
                    engine4heroes::Sprite smallMap;
                    double mapScale = 0;
                    engine4heroes::Point mapCut{ 0, 0 };
                    if ( !minimapTerrain.empty() && minimapBox.width > 0 && minimapBox.height > 0 ) {
                        mapScale = std::max( 58.0 / minimapTerrain.width(), 63.0 / minimapTerrain.height() );
                        const engine4heroes::Sprite covering = scaledSprite( engine4heroes::Sprite( minimapTerrain ), mapScale );
                        const int32_t width = std::min( 58, covering.width() );
                        const int32_t height = std::min( 63, covering.height() );
                        mapCut = { ( covering.width() - width ) / 2, ( covering.height() - height ) / 2 };
                        engine4heroes::Image window( width, height );
                        engine4heroes::Copy( covering, mapCut.x, mapCut.y, window, 0, 0, width, height );
                        smallMap = engine4heroes::Sprite( std::move( window ) );
                    }
                    const auto markerOf = [&]( const size_t object ) -> engine4heroes::Point {
                        const H4Map::PlacedObject & placed = map.objects[object];
                        if ( smallMap.empty() || placed.level != viewLevel )
                            return { -1, -1 };
                        const engine4heroes::Point at = tileOnMinimap( placed.row + 1, placed.col + 1 );
                        return { static_cast<int32_t>( ( at.x - minimapBox.x ) * minimapTerrain.width() / minimapBox.width * mapScale ) - mapCut.x,
                                 static_cast<int32_t>( ( at.y - minimapBox.y ) * minimapTerrain.height() / minimapBox.height * mapScale ) - mapCut.y };
                    };
                    const auto daysText = []( const int32_t days ) { return std::to_string( days ) + ( days == 1 ? " day" : " days" ); };
                    const std::string title = "Redirect Caravan";
                    // The caravans heading here as View Caravans lists them, the player's own kept (indices into
                    // kingdom.caravans alongside).
                    const std::vector<Game::CaravanEntry> all = caravanEntries( town.object );
                    std::vector<Game::CaravanEntry> caravans;
                    std::vector<size_t> mine;
                    size_t listed = 0;
                    for ( size_t i = 0; i < kingdom.caravans.size(); ++i ) {
                        const Kingdom::Caravan & caravan = kingdom.caravans[i];
                        if ( caravan.town != town.object || caravan.count <= 0 )
                            continue;
                        if ( caravan.player == heroPlayer && listed < all.size() ) {
                            caravans.push_back( all[listed] );
                            mine.push_back( i );
                        }
                        ++listed;
                    }
                    std::string none = Game::Town::stringsText( "caravan_view.no_caravans_town" );
                    if ( const size_t at = none.find( "%town" ); at != std::string::npos )
                        none.replace( at, 5, town.name );
                    // Cancel in the town picker goes back to the caravans (user request, 2026-10-03).
                    for ( ;; ) {
                        const int32_t pickedCaravan = Game::showCaravanView( "Redirect Caravans for " + town.name + ".", none, caravans, true );
                        if ( pickedCaravan < 0 )
                            return;
                        Kingdom::Caravan & caravan = kingdom.caravans[mine[static_cast<size_t>( pickedCaravan )]];
                        const std::string troops = std::to_string( caravan.count ) + " " + creatureName( caravan.creature, caravan.count != 1 );
                        std::vector<size_t> targets;
                        std::vector<Game::TeleportDestination> places;
                        for ( const size_t other : caravanTowns( heroPlayer ) ) {
                            if ( other == town.object )
                                continue;
                            Kingdom::Caravan trial = caravan;
                            Game::TeleportDestination entry;
                            entry.name = nameOfTown( other ) + ": " + daysText( redirectCaravan( trial, other ) );
                            entry.marker = markerOf( other );
                            places.push_back( entry );
                            targets.push_back( other );
                        }
                        if ( targets.empty() ) {
                            Game::showInformationMessage( "None of your other towns has a caravan station to take the " + troops + "." );
                            return;
                        }
                        const int32_t pickedTown = Game::showTeleporterDialog( title, "Choose the town the " + troops + " should go to instead.", places, smallMap, true );
                        if ( pickedTown < 0 )
                            continue;
                        const size_t target = targets[static_cast<size_t>( pickedTown )];
                        const int32_t days = redirectCaravan( caravan, target );
                        std::cout << "Caravan: " << troops << " redirected from " << town.name << " to " << nameOfTown( target ) << ", " << days << " days" << std::endl;
                        Game::showInformationMessage( "The caravan has turned onto a new road and will arrive at " + nameOfTown( target ) + " in " + daysText( days ) + "." );
                        return;
                    }
                };
                context.caravanTarget = [&, placePicture, placeMap]() {
                    Game::CaravanSource target;
                    target.name = town.name;
                    target.picture = placePicture( town.object );
                    target.map = placeMap( town.object );
                    return target;
                };
                const auto sourceObjects = std::make_shared<std::vector<size_t>>();
                context.caravanSources = [&, dwellingName, caravanDays, sourceObjects, placePicture, placeMap]() {
                    std::vector<Game::CaravanSource> sources;
                    sourceObjects->clear();
                    for ( size_t i = 0; i < map.objects.size(); ++i ) {
                        const H4Map::PlacedObject & object = map.objects[i];
                        if ( object.level < 0 || object.majorType != "creature_dwelling" || object.owner != heroPlayer )
                            continue;
                        const int32_t creature = H4Map::dwellingCreature( object );
                        if ( creature < 0 )
                            continue;
                        Game::CaravanSource source;
                        source.name = dwellingName( object );
                        source.creature = creature;
                        source.ready = std::max( 0, object.dwellingPopulation ) / 14;
                        source.days = caravanDays( i );
                        source.picture = placePicture( i );
                        source.map = placeMap( i );
                        if ( !context.townListMap.empty() && minimapBox.width > 0 && minimapBox.height > 0 && object.level == viewLevel ) {
                            const engine4heroes::Point at = tileOnMinimap( object.row + 1, object.col + 1 );
                            source.mapMarker = { ( at.x - minimapBox.x ) * context.townListMap.width() / minimapBox.width,
                                                 ( at.y - minimapBox.y ) * context.townListMap.height() / minimapBox.height };
                        }
                        sources.push_back( std::move( source ) );
                        sourceObjects->push_back( i );
                    }
                    return sources;
                };
                context.sendCaravan = [&, caravanDays, dwellingName, sourceObjects]( const size_t index, const int32_t count ) {
                    if ( index >= sourceObjects->size() || count <= 0 )
                        return;
                    H4Map::PlacedObject & dwelling = map.objects[( *sourceObjects )[index]];
                    Kingdom::Caravan caravan;
                    caravan.player = static_cast<uint8_t>( heroPlayer );
                    caravan.origin = ( *sourceObjects )[index];
                    caravan.town = town.object;
                    caravan.creature = H4Map::dwellingCreature( dwelling );
                    caravan.count = count;
                    caravan.daysLeft = caravanDays( ( *sourceObjects )[index] );
                    caravan.totalDays = caravan.daysLeft;
                    dwelling.dwellingPopulation = std::max( 0, dwelling.dwellingPopulation - count * 14 );
                    kingdom.caravans.push_back( caravan );
                    std::cout << "Caravan: " << count << " " << creatureName( caravan.creature, count != 1 ) << " from the " << dwellingName( dwelling ) << " to "
                              << town.name << " in " << caravan.daysLeft << ( caravan.daysLeft == 1 ? " day" : " days" ) << std::endl;
                };
            }
            const std::string modelBefore = map.objects[town.object].name;
            Game::Town::refreshExternalDwellingGrowth( map ); // the growth popup and castle window show the bonus
            const int32_t picked = Game::showTownScreen( town.faction, town.terrain, town.name, context );
            learnGuildSpells(); // who came out or went in, and what was built, as the original does on each change
            if ( shipLaunched )
                refreshAfterVisit();
            townSwitch.reset();
            if ( picked >= 0 && static_cast<size_t>( picked ) < townSelectionChoices.size() )
                townSwitch = townSelectionChoices[static_cast<size_t>( picked )];
            // A fort, citadel or castle bought changes the town's model on the map (Town::refreshModel,
            // its footprint and gate too): the map is rebuilt around it (-6).
            const auto townRebuilt = [&]() -> std::optional<int32_t> {
                if ( map.objects[town.object].name == modelBefore )
                    return std::nullopt;
                savedViewCenter = viewCenter;
                return -6;
            };
            // The hero who leads the visitors now: the highest-level one, of equal ones the earliest
            // slot (heroes4.exe FUN_0063FF00, SKILLS.md 6i) - not the one played. -1 without a hero.
            const int32_t heroNow = [&]() {
                int32_t leader = -1;
                int32_t bestLevel = -1;
                for ( const Game::TownArmySlot & slot : visitors ) {
                    if ( !slot.hero )
                        continue;
                    const Kingdom::HeroState * state = heroStateOf( slot.heroIndex );
                    const int32_t start = slot.heroIndex >= 0 && static_cast<size_t>( slot.heroIndex ) < map.heroes.size()
                                              ? experienceForLevel( map.heroes[static_cast<size_t>( slot.heroIndex )].startLevel )
                                              : 0;
                    const int32_t level = levelOfExperience( std::max( state != nullptr ? state->experience : 0, start ) );
                    if ( level > bestLevel ) {
                        bestLevel = level;
                        leader = slot.heroIndex;
                    }
                }
                return leader;
            }();
            // Another army at the gate than the played one: its new slots go back to it, and the map
            // is rebuilt to draw it as it is now; the played army stays the played one.
            if ( otherHero || otherArmy ) {
                if ( otherHero && heroNow == visitorHero && anyStack( visitors ) ) {
                    fromTownArmy( visitors, *visiting ); // the same hero's army, rearranged
                    return townRebuilt();
                }
                if ( otherArmy && heroNow < 0 && anyStack( visitors ) ) {
                    fromTownArmy( visitors, *visiting ); // the same army without a hero, rearranged
                    H4Map::ArmyStack & stack = map.armies[*otherArmy];
                    const std::vector<std::pair<uint16_t, uint16_t>> before = stack.creatures;
                    syncArmyRecord( stack, visiting->army );
                    if ( stack.creatures == before )
                        return townRebuilt();
                    savedViewCenter = viewCenter;
                    return -6;
                }
                // The army there is not the same one any more: its hero went in, or a hero came out
                // to lead it, or nothing is left.
                const int32_t movement = visiting->movement;
                if ( otherHero )
                    hideHero( *otherHero );
                else {
                    H4Map::ArmyStack & stack = map.armies[*otherArmy];
                    stack.creatures.clear();
                    stack.slots.clear();
                    stack.level = -1;
                    kingdom.parkedArmies.erase( *otherArmy ); // `visiting` is gone from here on
                }
                if ( heroNow >= 0 ) {
                    placeHero( static_cast<size_t>( heroNow ), otherTile.row, otherTile.col, object.level );
                    if ( kingdom.parked.size() < map.heroes.size() )
                        kingdom.parked.resize( map.heroes.size() );
                    fromTownArmy( visitors, kingdom.parked[static_cast<size_t>( heroNow )] );
                }
                else if ( anyStack( visitors ) )
                    addHeroless( visitors, otherTile.row, otherTile.col, object.level, movement );
                savedViewCenter = viewCenter;
                return -6;
            }
            if ( visiting == nullptr ) {
                // Stacks moved out to an empty gate form a new army there: with a hero, the hero's
                // (it waits parked until picked in the army list); without, an army of its own.
                // 🟡 They set off with a full day's movement.
                if ( !gateFree || !anyStack( visitors ) )
                    return townRebuilt();
                std::optional<size_t> newArmy;
                if ( heroNow >= 0 ) {
                    placeHero( static_cast<size_t>( heroNow ), gate->row, gate->col, object.level );
                    if ( kingdom.parked.size() < map.heroes.size() )
                        kingdom.parked.resize( map.heroes.size() );
                    fromTownArmy( visitors, kingdom.parked[static_cast<size_t>( heroNow )] );
                }
                else {
                    newArmy = addHeroless( visitors, gate->row, gate->col, object.level, dailyLandMovement );
                }
                savedViewCenter = viewCenter;
                // With no army on the map until now, the new one is played.
                if ( idle ) {
                    if ( heroNow >= 0 )
                        kingdom.requestedHero = static_cast<size_t>( heroNow );
                    else
                        kingdom.requestedArmy = newArmy;
                    return -7;
                }
                return -6;
            }
            if ( heroNow == playedHero && anyStack( visitors ) ) {
                fromTownArmy( visitors, *visiting ); // the same army, rearranged
                // An army without a hero walks as its leader: a new one there redraws
                // the map (the rebuilt screen takes its record and actor from the slots).
                if ( playedLeaderChanged() ) {
                    savedViewCenter = viewCenter;
                    return -6;
                }
                return townRebuilt();
            }
            // The army played until now leaves the map: the played hero into the garrison, or an
            // army without a hero emptied or joined by a hero.
            if ( playedHero >= 0 )
                hideHero( static_cast<size_t>( playedHero ) );
            else {
                H4Map::ArmyStack & stack = map.armies[*kingdom.activeArmy];
                stack.creatures.clear();
                stack.level = -1;
                kingdom.parkedArmies.erase( *kingdom.activeArmy );
            }
            if ( heroNow >= 0 ) {
                // A hero came out of the garrison: it leads the army at the gate.
                placeHero( static_cast<size_t>( heroNow ), heroRow, heroCol, heroLevel );
                if ( kingdom.parked.size() < map.heroes.size() )
                    kingdom.parked.resize( map.heroes.size() );
                Kingdom::HeroState & state = kingdom.parked[static_cast<size_t>( heroNow )];
                fromTownArmy( visitors, state );
                kingdom.requestedHero = static_cast<size_t>( heroNow );
            }
            else if ( anyStack( visitors ) ) {
                // The hero stayed in; its creatures wait at the gate on their own.
                kingdom.requestedArmy = addHeroless( visitors, heroRow, heroCol, heroLevel, visiting->movement );
            }
            else {
                // Everything went in: play another of the player's armies, or none is left.
                if ( !requestAnotherArmy( playedHero >= 0 ? std::optional<size_t>( playedHero ) : std::nullopt, kingdom.activeArmy ) )
                    goIdle();
            }
            savedViewCenter = viewCenter;
            return -7;
        };

        // Opens a town, then - while the player picks another in the town screen's town list - that
        // one, as heroes4.exe's list does. A town picked when the map has to be rebuilt first (-6 / -7)
        // is opened by the rebuilt screen (kingdom.reopenTown).
        const auto openTowns = [&]( const Town & first, const bool playedAtGate ) -> std::optional<int32_t> {
            // The town screens play their own music; the map's track resumes after.
            const AudioManager::MusicRestorer restoreMusic( 0, Game::townMusicCrossfadeMs );
            const Town * current = &first;
            bool atGate = playedAtGate;
            townScreenListOffset = -1;
            while ( true ) {
                const std::optional<int32_t> code = openTown( *current, atGate );
                if ( !townSwitch )
                    return code;
                const size_t next = *townSwitch;
                townSwitch.reset();
                if ( code ) {
                    kingdom.reopenTown = towns[next].object;
                    return code;
                }
                current = &towns[next];
                atGate = false;
            }
        };

        // Opens a town's screen from the town list or a double click on the town, then brings the
        // map back as it was. Returns the screen's return code when the map has to be left.
        const auto showTown = [&]( const Town & town ) -> std::optional<int32_t> {
            Cursor::Get().SetThemes( Cursor::POINTER, true );
            AudioManager::setAmbientSounds( {} );
            if ( const std::optional<int32_t> code = openTowns( town, false ) )
                return code;
            updateAmbientSounds();
            shownCursor = -2;
            hoverTile = TileCoord{ -1, -1 };
            hoverPath.clear();
            drawFrame();
            drawArmyList( false );
            drawArmyInfo( false );
            drawMenuButtons( hoveredMenuButton, pressedMenuButton );
            redraw();
            lastFrame = std::chrono::steady_clock::now();
            nextFrame = lastFrame + frameInterval;
            return std::nullopt;
        };
        // A click on one of the player's own towns on the map (its town list index and when), to
        // tell a double click from two single ones. 🟡 500 ms, the Windows default double-click
        // time; heroes4.exe's own test is not traced.
        int32_t lastTownClick = -1;
        uint32_t lastTownClickMs = 0;
        constexpr uint32_t doubleClickMs = 500;

        // H4_TEST_LOST_CARAVANS=<keyword>:<count>,...: for tests only - the played player gets those caravans,
        // arrived at a town not theirs, and they are settled at once (the lost-caravan message on the map).
        const auto testStart = std::chrono::steady_clock::now();
        const auto testLostCaravans = [&]() {
            const char * spec = std::getenv( "H4_TEST_LOST_CARAVANS" );
            if ( spec == nullptr || idle || heroPlayer >= 6 || std::chrono::steady_clock::now() - testStart < std::chrono::seconds( 2 ) )
                return;
            static bool done = false;
            const auto foreign = std::find_if( map.objects.begin(), map.objects.end(), [&]( const H4Map::PlacedObject & object ) { return object.owner != heroPlayer; } );
            if ( !done && foreign != map.objects.end() ) {
                done = true;
                std::string rest = spec;
                while ( !rest.empty() ) {
                    const size_t comma = rest.find( ',' );
                    const std::string item = rest.substr( 0, comma );
                    rest = comma == std::string::npos ? std::string() : rest.substr( comma + 1 );
                    const size_t colon = item.find( ':' );
                    if ( colon == std::string::npos )
                        continue;
                    std::string keyword = item.substr( 0, colon );
                    std::transform( keyword.begin(), keyword.end(), keyword.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    for ( int32_t id = 0; id < 256; ++id ) {
                        std::string known = AdvActor::creatureKeyword( id );
                        std::transform( known.begin(), known.end(), known.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                        if ( known != keyword )
                            continue;
                        Kingdom::Caravan caravan;
                        caravan.player = static_cast<uint8_t>( heroPlayer );
                        caravan.town = static_cast<size_t>( foreign - map.objects.begin() );
                        caravan.creature = id;
                        caravan.count = std::atoi( item.c_str() + colon + 1 );
                        caravan.daysLeft = 0;
                        caravan.totalDays = 1;
                        kingdom.caravans.push_back( caravan );
                        break;
                    }
                }
                settleCaravans();
            }
        };
        // View World (heroes4.exe t_view_world_dialog, FUN_007019C0 / FUN_00700300; the Game Menu's View World): every
        // level drawn whole, opened on the level and the place on screen.
        const auto openViewWorld = [&]() {
            const int32_t levelCount = std::max( 1, static_cast<int32_t>( map.numLevels ) );
            // The extent drawn: the map between its straight-cut edges, with the sky above it
            // that tall objects on the top rows reach into (the pane's limits, FUN_00700260,
            // run from y -255). The same for every level - they have the map's size.
            const int32_t worldWidth = ( mapRight - mapLeft ) & ~1;
            const int32_t worldHeight = ( bottomLimit - borderTop ) & ~1;
            const auto renderWorldLevel = [&, worldWidth, worldHeight]( const int32_t level ) {
                const auto started = std::chrono::steady_clock::now();
                engine4heroes::Image half( worldWidth / 2, worldHeight / 2 );
                half.fill( 0xFF000000u );
                // A cache of its own: the screen's would keep every chunk of the level afterwards.
                TerrainRenderer::ChunkCache levelCache( map, terrainPatches, level, origin );
                TerrainRenderer::ChunkCache * cache = &levelCache;
                ObjectRenderer::Scene scene;
                std::vector<ObjectRenderer::Entry> extra;
                if ( level == viewLevel ) {
                    scene = baseScene; // without the path arrows
                    extra = heroEntries();
                }
                else {
                    scene = ObjectRenderer::prepare( map, level );
                    ObjectRenderer::addArmies( scene, map, level );
                }
                // Full scale, a band at a time, each shrunk to half as it is done.
                constexpr int32_t band = 256;
                TerrainRaster::Surface strip;
                strip.resize( worldWidth, band );
                const uint32_t time = sceneTime( lastAnimationTime );
                uint32_t * out = half.image();
                for ( int32_t y = 0; y < worldHeight; y += band ) {
                    TerrainRenderer::Camera view = origin;
                    view.viewLeft = mapLeft;
                    view.viewTop = borderTop + y;
                    cache->compose( strip, view );
                    cutMapEdges( strip, view, { 0, 0, strip.width, strip.height } );
                    ObjectRenderer::render( strip, scene, view, time, { 0, 0, strip.width, strip.height }, extra );
                    const int32_t rows = std::min( band, worldHeight - y );
                    for ( int32_t sy = 0; sy + 1 < rows; sy += 2 ) {
                        const uint16_t * upper = strip.pixels.data() + static_cast<size_t>( sy ) * strip.width;
                        const uint16_t * lower = upper + strip.width;
                        uint32_t * row = out + static_cast<size_t>( ( y + sy ) / 2 ) * half.width();
                        for ( int32_t x = 0; x < half.width(); ++x ) {
                            const uint32_t a = TerrainRaster::rgb565ToImagePixel( upper[2 * x] ), b = TerrainRaster::rgb565ToImagePixel( upper[2 * x + 1] );
                            const uint32_t c = TerrainRaster::rgb565ToImagePixel( lower[2 * x] ), d = TerrainRaster::rgb565ToImagePixel( lower[2 * x + 1] );
                            uint32_t mixed = 0xFF000000u;
                            for ( const int shift : { 0, 8, 16 } )
                                mixed |= ( ( ( ( a >> shift ) & 0xFFu ) + ( ( b >> shift ) & 0xFFu ) + ( ( c >> shift ) & 0xFFu ) + ( ( d >> shift ) & 0xFFu ) + 2 ) / 4 )
                                         << shift;
                            row[x] = mixed;
                        }
                    }
                }
                std::cout << "View World: level " << level << " drawn at " << half.width() << "x" << half.height() << " in "
                          << std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - started ).count() << " ms" << std::endl;
                return half;
            };
            Game::ViewWorld world;
            world.origin = { mapLeft, borderTop };
            world.miniMapExtent = { miniLeft, miniTop, miniRight - miniLeft, miniBottom - miniTop };
            world.level = viewLevel;
            world.center = viewCenter;
            for ( int32_t level = 0; level < levelCount; ++level ) {
                Game::ViewWorldLevel & shown = world.levels.emplace_back();
                shown.render = [&renderWorldLevel, level]() { return renderWorldLevel( level ); };
                shown.miniMap = level == viewLevel ? minimapTerrain : buildMinimapTerrain( level );
                // The icons (FUN_006FF1B0): each object whose type has one (the table at 0x00976570,
                // by type and, for the mines and piles, by material - heroes4.exe numbers its types
                // alphabetically), standing on the middle of its footprint; and every army.
                const H4Map::VertexGrid * vertices = level < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( level )] : nullptr;
                const auto standingPoint = [&]( const int32_t x, const int32_t y, const int32_t footprintHeight, const int32_t footprintWidth ) {
                    const int32_t height = vertices != nullptr ? vertices->height( x, y ) : 0;
                    return engine4heroes::Point{ TerrainRenderer::tileTopX( origin, n, x, y ) + ( footprintWidth - footprintHeight ) * 16,
                                                 TerrainRenderer::tileTopY( origin, n, x, y ) - height + ( footprintWidth + footprintHeight ) * 8 };
                };
                using Icon = Game::ViewWorldIcon;
                static constexpr std::array<Icon, H4Map::MATERIAL_COUNT> mineIcons{ Icon::GOLD_MINE, Icon::SAWMILL,     Icon::ORE_MINE,      Icon::CRYSTAL_MINE,
                                                                                    Icon::SULFUR_MINE, Icon::ALCHEMISTS_LAB, Icon::GEM_MINE };
                static constexpr std::array<Icon, H4Map::MATERIAL_COUNT> pileIcons{ Icon::GOLD, Icon::WOOD, Icon::ORE, Icon::CRYSTAL, Icon::SULFUR, Icon::MERCURY, Icon::GEMS };
                for ( const H4Map::PlacedObject & object : map.objects ) {
                    if ( object.level != level )
                        continue;
                    const std::string & type = object.majorType;
                    std::optional<Icon> icon;
                    if ( type == "town" )
                        icon = Icon::TOWN;
                    else if ( type == "creature_dwelling" )
                        icon = Icon::DWELLING;
                    else if ( type == "artifact" )
                        icon = Icon::ARTIFACT;
                    else if ( type == "gateway" || type == "teleporter_entrance" || type == "teleporter_exit" )
                        icon = Icon::TELEPORTER;
                    else if ( type == "subterranean_gate" )
                        icon = Icon::GATE;
                    else if ( type == "material_pile" && object.material >= 0 )
                        icon = pileIcons[static_cast<size_t>( object.material )];
                    else if ( type == "mine" || type == "vein" || type == "abandoned_mine" ) {
                        int32_t material = type == "vein" ? H4Map::veinSite( object.name ).material : H4Map::mineSite( object.name ).material;
                        if ( type == "abandoned_mine" ) {
                            // 🟡 Its material from its name (abandoned_alchemists_lab, abandoned_gem_mine, else gold).
                            std::string name = object.name;
                            std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                            material = name.find( "alchemist" ) != std::string::npos ? H4Map::MATERIAL_MERCURY
                                       : name.find( "gem" ) != std::string::npos     ? H4Map::MATERIAL_GEMS
                                                                                     : H4Map::MATERIAL_GOLD;
                        }
                        if ( material >= 0 )
                            icon = mineIcons[static_cast<size_t>( material )];
                    }
                    if ( !icon )
                        continue;
                    const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
                    const int32_t footprintHeight = model != nullptr ? model->footprintHeight : 1;
                    const int32_t footprintWidth = model != nullptr ? model->footprintWidth : 1;
                    shown.markers.push_back( { *icon, object.owner, standingPoint( object.row, object.col, footprintHeight, footprintWidth ) } );
                }
                // The armies: the played one where it stands now (its record still holds the tile it
                // started from, which addArmies skips the same way), the others at their records.
                for ( const H4Map::ArmyStack & stack : map.armies ) {
                    if ( stack.level != level )
                        continue;
                    if ( !idle && level == heroLevel && stack.row == startingHero.row && stack.col == startingHero.col )
                        continue;
                    shown.markers.push_back( { Icon::ARMY, stack.player, standingPoint( stack.row - 1, stack.col - 1, 1, 1 ) } );
                }
                if ( !idle && level == heroLevel )
                    shown.markers.push_back( { Icon::ARMY, static_cast<uint8_t>( heroPlayer ), standingPoint( heroRow - 1, heroCol - 1, 1, 1 ) } );
            }
            // 🟡 heroes4.exe's sound table has dialogue.view_world (0x1E); played here as the dialog opens.
            AudioManager::PlaySound( AudioId::DIALOGUE_VIEW_WORLD );
            Cursor::Get().SetThemes( Cursor::POINTER, true );
            Game::showViewWorld( world );
        };
        // H4_TEST_VIEW_WORLD=<image>: for tests only - View World opens at once, its first frame is
        // saved there (H4_VIEW_WORLD_ZOOM=0..2 and H4_VIEW_WORLD_LEVEL pick what it shows) and the game ends.
        if ( const char * shot = std::getenv( "H4_TEST_VIEW_WORLD" ) ) {
            Game::setObjectDialogPreview( shot );
            openViewWorld();
            std::_Exit( EXIT_SUCCESS ); // no teardown: a test run
        }
        while ( events.HandleEvents( true, true ) ) {
            testLostCaravans();
            // A town picked in a town screen's list just before this screen was rebuilt.
            if ( kingdom.reopenTown ) {
                const size_t object = *kingdom.reopenTown;
                kingdom.reopenTown.reset();
                for ( const Town & town : towns ) {
                    if ( town.object != object )
                        continue;
                    if ( const std::optional<int32_t> code = showTown( town ) )
                        return *code;
                    break;
                }
                continue;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) )
                return -1;
            if ( events.isKeyPressed( engine4heroes::Key::KEY_F11 ) ) {
                fpsVisible = !fpsVisible;
                fpsLabel = "FPS: ...";
                fpsFrames = 0;
                fpsWorkSeconds = 0.0;
                fpsWindowStart = std::chrono::steady_clock::now();
                // Showing it draws it on the next tick; hiding it needs the map under it back.
                fpsLabelChanged = fpsVisible;
                if ( !fpsVisible )
                    redraw();
            }

            // Help: a right press on a panel element shows its right-click text while held; a cursor
            // resting on one for a second shows its balloon, which goes when the cursor moves.
            {
                const engine4heroes::Point pointer = events.getMouseCursorPos();
                const bool focused = SDL_GetMouseFocus() != nullptr;
                const bool rightHeld = focused && ( SDL_GetMouseState( nullptr, nullptr ) & SDL_BUTTON_MASK( SDL_BUTTON_RIGHT ) ) != 0;
                const bool rightPressed = rightHeld && !rightWasHeld;
                rightWasHeld = rightHeld;
                if ( pointer.x != lastPointer.x || pointer.y != lastPointer.y || rightPressed
                     || ( SDL_GetMouseState( nullptr, nullptr ) & SDL_BUTTON_MASK( SDL_BUTTON_LEFT ) ) != 0 ) {
                    hideBalloon();
                    lastPointer = pointer;
                    pointerStill = std::chrono::steady_clock::now();
                    balloonDone = false;
                }
                if ( rightPressed && !( viewport & pointer ) ) {
                    const PanelHelp help = panelHelpAt( pointer );
                    if ( !help.rightClick.empty() ) {
                        Game::showRightClickHelp( help.rightClick, help.area.x + help.area.width / 2, help.area.y + help.area.height );
                        rightWasHeld = false;
                        continue;
                    }
                }
                if ( focused && !balloonDone && pendingPath.empty() && heroPhase == HeroPhase::Stand && std::chrono::steady_clock::now() - pointerStill >= std::chrono::milliseconds( 1000 ) ) {
                    balloonDone = true;
                    const PanelHelp help = viewport & pointer ? PanelHelp{} : panelHelpAt( pointer );
                    if ( !help.balloon.empty() ) {
                        engine4heroes::Image screen;
                        engine4heroes::Copy( display, screen );
                        balloonArea = Game::drawHelpBalloon( help.balloon, pointer.x, pointer.y );
                        balloonUnder.resize( balloonArea.width, balloonArea.height );
                        engine4heroes::Copy( screen, balloonArea.x, balloonArea.y, balloonUnder, 0, 0, balloonArea.width, balloonArea.height );
                        display.render( balloonArea );
                    }
                }
            }

            // The archive's second and third frames are hover and pressed art.
            int nextHoveredMenuButton = -1;
            int nextPressedMenuButton = -1;
            if ( SDL_GetMouseFocus() != nullptr ) {
                const engine4heroes::Point pointer = events.getMouseCursorPos();
                for ( size_t i = 0; i < menuButtons.size(); ++i ) {
                    if ( !menuButtons[i].disabled && ( menuButtons[i].hit & pointer ) ) {
                        nextHoveredMenuButton = static_cast<int>( i );
                        if ( events.isMouseLeftButtonPressedAndHeldInArea( menuButtons[i].hit ) )
                            nextPressedMenuButton = static_cast<int>( i );
                        break;
                    }
                }
            }
            if ( nextHoveredMenuButton != hoveredMenuButton || nextPressedMenuButton != pressedMenuButton ) {
                hoveredMenuButton = nextHoveredMenuButton;
                pressedMenuButton = nextPressedMenuButton;
                drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                display.render( menuStrip );
            }

            // Presentation is capped at 60 FPS or the monitor's refresh rate; movement and
            // animation use elapsed wall-clock time, so changing the cap does not change their speed.
            const auto frameNow = std::chrono::steady_clock::now();
            if ( frameNow - lastRateCheck >= std::chrono::seconds( 1 ) ) {
                lastRateCheck = frameNow;
                frameInterval = wantedFrameInterval();
            }
            if ( frameNow >= nextFrame ) {
                const double elapsedSeconds = std::min( std::chrono::duration<double>( frameNow - lastFrame ).count(), 0.1 );
                lastFrame = frameNow;
                if ( configuration.isVSyncEnabled() && configuration.isHighFpsEnabled() ) {
                    // The cap equals the refresh rate, so the vsync'd present paces the loop: waking
                    // a little early keeps our timer from beating against the refresh and skipping
                    // every other one.
                    nextFrame = frameNow + frameInterval * 0.9;
                }
                else {
                    nextFrame += frameInterval;
                    if ( nextFrame <= frameNow )
                        nextFrame = frameNow + frameInterval;
                }
                const uint32_t now = animationClock();
                bool viewMoved = false;

                // Left-button dragging, on the map and on the mini-map. The held state comes from
                // SDL directly, because LocalEvent only reports the press and release events, not
                // "still held" - the same reason panDirection() reads the arrow keys from
                // SDL_GetKeyboardState. On the map the view follows the cursor (so the camera moves
                // against it); on the mini-map the view centres wherever the cursor is, from the
                // press onwards. Edge scrolling is suppressed while a drag is in progress so the
                // two cannot fight, and a drag that actually moved swallows the click that ends it
                // so the hero does not walk off to wherever the drag finished.
                const bool leftHeld
                    = SDL_GetMouseFocus() != nullptr && ( SDL_GetMouseState( nullptr, nullptr ) & SDL_BUTTON_MASK( SDL_BUTTON_LEFT ) ) != 0;
                const engine4heroes::Point mouseNow = events.getMouseCursorPos();
                if ( leftHeld && !dragging ) {
                    const bool onMinimap = minimapBox.width > 0 && ( minimapBox & mouseNow );
                    if ( onMinimap || ( viewport & mouseNow ) ) {
                        dragging = true;
                        dragOnMinimap = onMinimap;
                        dragFrom = mouseNow;
                        dragMoved = false;
                    }
                }
                else if ( !leftHeld ) {
                    dragging = false;
                }
                if ( dragging ) {
                    const engine4heroes::Point before = viewCenter;
                    if ( dragOnMinimap ) {
                        centreOnMinimap( mouseNow );
                        dragMoved = true; // the press alone has already moved the view
                    }
                    else if ( mouseNow.x != dragFrom.x || mouseNow.y != dragFrom.y ) {
                        viewCenter.x -= mouseNow.x - dragFrom.x;
                        viewCenter.y -= mouseNow.y - dragFrom.y;
                        clampView();
                        dragFrom = mouseNow;
                        dragMoved = true;
                    }
                    viewMoved = viewCenter.x != before.x || viewCenter.y != before.y;
                }

                const PanIntent pan = dragging ? PanIntent{ { 0, 0 }, false } : panDirection();
                // Pan time is advanced in whole frame intervals while the loop keeps to schedule,
                // so a steady pan moves the same distance every frame: the loop's 1 ms sleep
                // granularity otherwise shows up as visible stutter.
                // The remainder is carried over, so the average speed stays exact.
                const double frameSeconds = frameInterval.count();
                panTimeDebt = std::min( panTimeDebt + elapsedSeconds, 0.1 );
                const double panSeconds = std::round( panTimeDebt / frameSeconds ) * frameSeconds;
                panTimeDebt -= panSeconds;
                // The player taking the camera ends the follow for the rest of this walk (a plain
                // click, which also starts a drag, does not).
                if ( ( dragging && dragMoved ) || pan.step.x != 0 || pan.step.y != 0 ) {
                    heroCameraFollow = false;
                    cameraGlide.active = false;
                }
                if ( dragging ) {
                    // The drag owns the camera; any coasting from before it stops dead.
                    panVelocityX = panVelocityY = 0.0;
                }
                {
                    const int32_t speedX = pan.fromFrame ? framePanSpeed( mouseNow.x, pan.step.x < 0 ? 0 : rightBandStart,
                                                                          pan.step.x < 0 ? horizontalBand : display.width(), pan.step.x )
                                                         : panSpeed;
                    const int32_t speedY = pan.fromFrame ? framePanSpeed( mouseNow.y, pan.step.y < 0 ? 0 : bottomBandStart,
                                                                          pan.step.y < 0 ? verticalBand : display.height(), pan.step.y )
                                                         : panSpeed;
                    // Frame-rate independent exponential approach to the wanted velocity.
                    const auto ease = [panSeconds]( double & velocity, const double target ) {
                        const bool speedingUp = target != 0.0 && ( velocity == 0.0 || ( target > 0.0 ) == ( velocity > 0.0 ) ) && std::abs( target ) >= std::abs( velocity );
                        const double tau = speedingUp ? panAccelerateTime : panDecelerateTime;
                        velocity += ( target - velocity ) * ( 1.0 - std::exp( -panSeconds / tau ) );
                        if ( target == 0.0 && std::abs( velocity ) < panRestSpeed )
                            velocity = 0.0;
                    };
                    ease( panVelocityX, static_cast<double>( pan.step.x ) * speedX );
                    ease( panVelocityY, static_cast<double>( pan.step.y ) * speedY );
                }
                if ( panVelocityX != 0.0 || panVelocityY != 0.0 ) {
                    const engine4heroes::Point before = viewCenter;
                    if ( panVelocityX == 0.0 ) panFractionX = 0.0;
                    if ( panVelocityY == 0.0 ) panFractionY = 0.0;
                    panFractionX += panVelocityX * panSeconds;
                    panFractionY += panVelocityY * panSeconds;
                    const int32_t moveX = static_cast<int32_t>( std::lround( panFractionX ) );
                    const int32_t moveY = static_cast<int32_t>( std::lround( panFractionY ) );
                    panFractionX -= moveX;
                    panFractionY -= moveY;
                    viewCenter.x += moveX;
                    viewCenter.y += moveY;
                    clampView();
                    // Against the camera limit the pan stops there rather than pressing on.
                    if ( viewCenter.x != before.x + moveX ) {
                        panFractionX = 0.0;
                        panVelocityX = 0.0;
                    }
                    if ( viewCenter.y != before.y + moveY ) {
                        panFractionY = 0.0;
                        panVelocityY = 0.0;
                    }
                    viewMoved = viewMoved || viewCenter.x != before.x || viewCenter.y != before.y;
                }
                else {
                    panFractionX = 0.0;
                    panFractionY = 0.0;
                }
                // The path to whatever tile the cursor is over, worked out once per tile the cursor
                // enters rather than per frame. It is not drawn - the arrows only appear once the
                // player clicks - but it decides whether the pointer turns into the horse, and a
                // click that picks this tile already has its path in hand.
                bool arrowsChanged = false;
                if ( heroPhase == HeroPhase::Stand && pendingPath.empty() && viewLevel == heroLevel ) {
                    const bool onMap = !dragging && SDL_GetMouseFocus() != nullptr && ( viewport & mouseNow );
                    const TileCoord hovered = onMap ? screenToTile( mouseNow ) : TileCoord{ -1, -1 };
                    if ( !( hovered == hoverTile ) ) {
                        hoverTile = hovered;
                        hoverPath.clear();
                        if ( onMap ) {
                            const std::vector<TileCoord> path = planPath( hovered );
                            hoverPath.assign( path.begin(), path.end() );
                        }
                    }
                }
                else if ( !hoverPath.empty() ) {
                    hoverPath.clear();
                    hoverTile = TileCoord{ -1, -1 };
                }

                // After the hover, so the horse appears the moment the cursor enters a tile the
                // hero can reach.
                updateCursor( pan.step );

                const bool heroChanged = advanceHero( now, viewMoved );
                // A floating "+amount" moves every 100 ms and is gone after 3 s: the frame is composed in
                // full while it is up, and once more to clear it.
                if ( !floatingTexts.empty() ) {
                    const auto clock = std::chrono::steady_clock::now();
                    floatingTexts.erase( std::remove_if( floatingTexts.begin(), floatingTexts.end(),
                                                         [&clock]( const FloatingText & floating ) { return clock - floating.start >= std::chrono::milliseconds( floatingTextMs ); } ),
                                         floatingTexts.end() );
                    sceneChanged = true;
                }
                if ( viewMoved ) {
                    renderTerrain();
                    compose( now );
                }
                else if ( heroChanged || arrowsChanged || sceneChanged ) {
                    // A walking hero moves over the whole view, so its frame is composed in full.
                    sceneChanged = false;
                    compose( now );
                }
                else {
                    composeChanged( lastAnimationTime, now, true );
                }
                lastAnimationTime = now;

                // The army ring's bars follow the hero's movement and the path's next step.
                if ( shownRingFill != std::make_pair( moveFill( ringMovement() ), strengthFill( armyStrength() ) ) )
                    drawArmyList( true );
                // ... and the info area its movement and the hero's level.
                if ( !idle && heroPlayer < kingdom.heroes.size()
                     && shownArmyInfo != std::make_tuple( selectedArmySlot, kingdom.heroes[heroPlayer].movement, kingdom.heroes[heroPlayer].experience ) )
                    drawArmyInfo( true );

                if ( fpsVisible ) {
                    const auto tickEnd = std::chrono::steady_clock::now();
                    ++fpsFrames;
                    fpsWorkSeconds += std::chrono::duration<double>( tickEnd - frameNow ).count();
                    const double windowSeconds = std::chrono::duration<double>( tickEnd - fpsWindowStart ).count();
                    if ( windowSeconds >= 1.0 ) {
                        std::ostringstream label;
                        label << "FPS: " << std::lround( fpsFrames / windowSeconds ) << " / cap " << std::lround( 1.0 / frameInterval.count() ) << "   draw "
                              << std::fixed << std::setprecision( 1 ) << fpsWorkSeconds * 1000.0 / std::max( 1, fpsFrames ) << " ms";
                        fpsLabel = label.str();
                        fpsLabelChanged = true;
                        fpsFrames = 0;
                        fpsWorkSeconds = 0.0;
                        fpsWindowStart = tickEnd;
                    }
                    // A new reading that no redraw has picked up yet gets a present of its own
                    // (once a second).
                    if ( fpsLabelChanged )
                        display.render( drawFps() );
                }

                // The hero has stopped in front of a town gate (enterObjectIfNext): open the town,
                // then bring the map back as it was.
                if ( townToOpen >= 0 && heroPhase == HeroPhase::Stand ) {
                    const Town & town = towns[static_cast<size_t>( townToOpen )];
                    townToOpen = -1;
                    Cursor::Get().SetThemes( Cursor::POINTER, true );
                    // The town screen has no adventure-map ambience; it comes back after.
                    AudioManager::setAmbientSounds( {} );
                    // The army at the gate is the town's visiting army: its stacks can change places
                    // with the garrison's (TOWN_SCREEN.md 4h), and come back here after.
                    if ( const std::optional<int32_t> code = openTowns( town, true ) )
                        return *code;
                    updateAmbientSounds();
                    shownCursor = -2;
                    hoverTile = TileCoord{ -1, -1 };
                    hoverPath.clear();
                    drawFrame();
                    drawArmyList( false );
                    drawArmyInfo( false );
                    drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                    redraw();
                    lastFrame = std::chrono::steady_clock::now();
                    nextFrame = lastFrame + frameInterval;
                }
                // The army has stopped next to another of the player's armies: they meet.
                if ( armyToMeet && heroPhase == HeroPhase::Stand ) {
                    const FriendArmy other = *armyToMeet;
                    armyToMeet.reset();
                    Cursor::Get().SetThemes( Cursor::POINTER, true );
                    return meetArmy( other );
                }
                // The hero has stopped at a campfire or a treasure object: its dialog, over the map with
                // the object already gone.
                if ( visitDialog && heroPhase == HeroPhase::Stand ) {
                    const std::function<void()> dialog = std::move( visitDialog );
                    visitDialog = nullptr;
                    sceneChanged = false;
                    redraw();
                    Cursor::Get().SetThemes( Cursor::POINTER, true );
                    // Deliberate difference from the original (user decision, 2026-09-26): the
                    // terrain music goes on under the dialog's sound. heroes4.exe holds it while
                    // the dialog is open (FUN_007A41B0 / FUN_007A4620, ADVENTURE_MAP.md 43z).
                    AudioManager::PlaySound( std::exchange( visitDialogSound, AudioId::NONE ) );
                    dialog();
                    // A portal or tunnel taken: the army moves (FUN_00723E70 plays teleport_out, moves
                    // it, then teleport_in) and the screen is rebuilt around it on its level.
                    if ( pendingRelocation ) {
                        const Relocation to = *pendingRelocation;
                        pendingRelocation.reset();
                        AudioManager::PlaySound( AudioId::MISCELLANEOUS_TELEPORT_OUT );
                        if ( playingArmy ) {
                            H4Map::ArmyStack & stack = map.armies[*kingdom.activeArmy];
                            stack.row = to.tile.row;
                            stack.col = to.tile.col;
                            stack.level = to.level;
                        }
                        else {
                            placeHero( kingdom.activeHero, to.tile.row, to.tile.col, to.level );
                        }
                        heroRow = to.tile.row;
                        heroCol = to.tile.col;
                        savedViewCenter.reset();
                        AudioManager::PlaySound( AudioId::MISCELLANEOUS_TELEPORT_IN );
                        Cursor::Get().SetThemes( Cursor::POINTER, true );
                        return to.level;
                    }
                    // Into a Sanctuary: the army leaves the map as a garrisoned hero does (level -1,
                    // hideHero), a ship with it; it stays in the army list. It comes out onto the
                    // tile it stands on now. Another army is played, or none is left.
                    if ( pendingShelter ) {
                        shelterPlayedArmy();
                        if ( !requestAnotherArmy( heroPlayed ? std::optional<size_t>( kingdom.activeHero ) : std::nullopt, kingdom.activeArmy ) )
                            goIdle();
                        savedViewCenter = viewCenter;
                        Cursor::Get().SetThemes( Cursor::POINTER, true );
                        return -7;
                    }
                    shownCursor = -2;
                    hoverTile = TileCoord{ -1, -1 };
                    hoverPath.clear();
                    // The whole screen: a dialog can reach past the map onto the panel, and redraw()
                    // alone repaints only the map, which left a strip of it behind.
                    drawFrame();
                    drawArmyList( false );
                    drawArmyInfo( false );
                    drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                    redraw();
                    lastFrame = std::chrono::steady_clock::now();
                    nextFrame = lastFrame + frameInterval;
                }
            }

            // While the hero is on its way, a click anywhere - the map, a panel button - stops it
            // rather than doing what it would otherwise do (the original's behaviour); a drag that
            // scrolled the view, the mini-map included, is not a click. PostWalk is the hero
            // settling after its last step, already stopping.
            const bool heroWalking = !pendingPath.empty() || heroPhase == HeroPhase::PreWalk || heroPhase == HeroPhase::Walk;
            if ( heroWalking && events.MouseClickLeft() ) {
                if ( dragMoved )
                    dragMoved = false;
                else
                    stopRequested = true;
                continue;
            }

            // End Turn: its button or E (strings.text "end_turn.hot_keys"). A day passes for every
            // kingdom (startNewDay) and the date moves on. ❓ Not yet: the other players' turns and
            // the reminder about heroes that can still move (FUN_007C9160).
            // The hourglass and the day scroll run on their own clocks after End Turn.
            if ( hourglassFrame >= 0 ) {
                const int32_t frame = static_cast<int32_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - hourglassStart ).count() / hourglassFrameMs );
                if ( frame != hourglassFrame ) {
                    hourglassFrame = frame < static_cast<int32_t>( hourglassFlip.size() ) ? frame : -1; // done: the button is back
                    drawEndTurnButton( true );
                }
            }
            stepDayScroll();
            if ( endTurnButtonLoaded && hourglassFrame < 0 ) {
                int nextState = 0;
                if ( SDL_GetMouseFocus() != nullptr && ( endTurnButton.hit & events.getMouseCursorPos() ) )
                    nextState = events.isMouseLeftButtonPressedAndHeldInArea( endTurnButton.hit ) ? 2 : 1;
                if ( nextState != endTurnButtonState ) {
                    endTurnButtonState = nextState;
                    drawEndTurnButton( true );
                }
            }
            if ( !heroWalking && !visitDialog && hourglassFrame < 0 && dayScrollState == 0
                 && ( ( endTurnButtonLoaded && events.MouseClickLeft( endTurnButton.hit ) ) || events.isKeyPressed( engine4heroes::Key::KEY_E ) ) ) {
                // The Movement Reminder (heroes4.exe FUN_004B2930 / FUN_007C9160): while an army can
                // still move, ask first.
                // FUN_004B2930 asks when an army has movement left and the first step of its route
                // (FUN_00523220, 0 without one) fits in it. The engine asks the same of the planned
                // route; without one, whether any step from the hero's tile fits - movement below
                // the cheapest step (shown as "0") cannot take the hero anywhere.
                // Whether an army at a tile with `left` points can take a step: its route's first
                // one, or without a route any passable neighbour.
                const auto armyCanMove = [&]( const int32_t level, const TileCoord & here, const int32_t left, const std::deque<TileCoord> * path ) {
                    if ( left <= 0 || level < 0 || level >= static_cast<int32_t>( map.levels.size() ) )
                        return false;
                    if ( path != nullptr && !path->empty() )
                        return stepCost( map, level, here, path->front() ) <= left;
                    const int32_t size = map.levels[static_cast<size_t>( level )].size();
                    for ( int32_t dRow = -1; dRow <= 1; ++dRow )
                        for ( int32_t dCol = -1; dCol <= 1; ++dCol ) {
                            const TileCoord to{ here.row + dRow, here.col + dCol };
                            if ( ( dRow == 0 && dCol == 0 ) || to.row < 0 || to.col < 0 || to.row >= size || to.col >= size )
                                continue;
                            if ( ( isPassable( map, level, to.row, to.col, occupied ) || isPassable( map, level, to.row, to.col, occupied, 1 ) )
                                 && stepCost( map, level, here, to ) <= left )
                                return true;
                        }
                    return false;
                };
                // Every army of the player: the played hero, and the others where they stand.
                const auto heroCanStillMove = [&]() {
                    if ( heroPlayer < kingdom.heroes.size()
                         && armyCanMove( heroLevel, TileCoord{ heroRow, heroCol }, kingdom.heroes[heroPlayer].movement, &shownPath ) )
                        return true;
                    for ( const size_t index : ownHeroes ) {
                        if ( heroPlayed && index == kingdom.activeHero )
                            continue;
                        const H4Map::Hero & hero = map.heroes[index];
                        if ( armyCanMove( hero.level, TileCoord{ hero.row, hero.col }, kingdom.parked[index].movement, nullptr ) )
                            return true;
                    }
                    return false;
                };
                if ( Configuration::instance().isMovementReminderEnabled() && heroCanStillMove() ) {
                    const bool endTurn = Game::confirmEndTurnWithMovementLeft( updateMenuBackground );
                    // The whole screen, not just the map: the dialog reaches onto the panel, and a
                    // strip of it stayed behind (user screenshot, 2026-09-25).
                    drawFrame();
                    drawArmyList( false );
                    drawArmyInfo( false );
                    drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                    redraw();
                    if ( !endTurn )
                        continue;
                }
                const bool evicted = startNewDay( map, kingdom, idle ? std::nullopt : std::optional<std::array<int32_t, 3>>( { heroRow, heroCol, heroLevel } ) );
                easedTerrainMask = !playingArmy && heroPlayer < kingdom.heroes.size() ? kingdom.heroes[heroPlayer].terrainEaseMask() : 0;
                // The caravans that arrive with the new day (an army formed or joined at a gate redraws the map).
                if ( settleCaravans() ) {
                    savedViewCenter = viewCenter;
                    return -6;
                }
                if ( evicted ) {
                    // An army put out of a Sanctuary stands on the map again: the screen is rebuilt
                    // with it drawn, blocking and in the army list.
                    savedViewCenter = viewCenter;
                    return -6;
                }
                // A fresh day's movement: the path on screen turns green again and the horse's count drops.
                buildArrowScene( shownPath );
                sceneChanged = true;
                shownCursor = -2;
                // Deliberately silent: no "end_turn" music (user decision, 2026-09-26; heroes4.exe
                // FUN_004B2930 plays it in the music's place). The terrain music just goes on.
                drawMaterials( true );
                // The hourglass tips over in the button's place, and the day scroll rolls up and
                // comes back with the new date.
                if ( !hourglassFlip.empty() ) {
                    hourglassFrame = 0;
                    hourglassStart = std::chrono::steady_clock::now();
                    endTurnButtonState = 0;
                    drawEndTurnButton( true );
                }
                startDayScrollRoll();
                const int32_t day = kingdom.day;
                std::cout << "End turn: day " << day % 7 + 1 << " of week " << day / 7 % 4 + 1 << ", month " << day / 28 + 1 << std::endl;
                continue;
            }
            // View World's hot key, V (strings.text "view_world.hot_keys").
            if ( !heroWalking && !visitDialog && hourglassFrame < 0 && dayScrollState == 0 && events.isKeyPressed( engine4heroes::Key::KEY_V ) ) {
                openViewWorld();
                hoveredMenuButton = -1;
                pressedMenuButton = -1;
                shownCursor = -2;
                drawFrame();
                drawArmyList( false );
                drawArmyInfo( false );
                drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                redraw();
                continue;
            }

            // Handle panel buttons before map clicks. The level button preserves the
            // camera and hero coordinates while a fresh level view is built.
            bool menuClick = false;
            for ( size_t i = 0; i < menuButtons.size(); ++i ) {
                if ( !menuButtons[i].disabled && events.MouseClickLeft( menuButtons[i].hit ) ) {
                    menuClick = true;
                    // The two scroll menus first: the Game Menu's Kingdom Overview row (game_menu/kingdom_overview)
                    // opens the same window as the panel's Kingdom Overview button, its Marketplace row
                    // (game_menu/marketplace) the panel's Marketplace.
                    const int32_t selection = i < 2 ? showAdventureSubmenu( i == 0, updateMenuBackground ) : -1;
                    const size_t action = i == 1 && selection == 1 ? 6 : i == 1 && selection == 3 ? 5 : i;
                    if ( i == 2 ) {
                        savedViewCenter = viewCenter;
                        return viewLevel == 0 ? 1 : 0;
                    }
                    if ( i == 3 ) {
                        // Cast Spell (heroes4.exe FUN_004AC930): the selected army's caster opens its spell book
                        // (t_spellbook_window, mode 2) and the spell picked in it goes to the adventure cast
                        // dispatch FUN_00508FD0, which spends its cost (FUN_005058B0) once it takes effect. The
                        // engine plays one hero per army: the caster is the played hero. An army without one
                        // has no book.
                        if ( idle || playingArmy || heroPlayer >= kingdom.heroes.size() || kingdom.activeHero >= map.heroes.size() )
                            break;
                        Kingdom::HeroState & caster = kingdom.heroes[heroPlayer];
                        const H4Map::Hero & casterHero = map.heroes[kingdom.activeHero];
                        const int32_t casterLevel = levelOfExperience( std::max( caster.experience, experienceForLevel( casterHero.startLevel ) ) );
                        // The adventure spells FUN_00508FD0 carries out here so far: 0x4C Mana (FUN_00506EE0),
                        // 0x6C Pathfinding (FUN_00508DC0), 0x84 Endurance (FUN_00506190), 0xB5 Town Gate (FUN_005085E0). ❓ Not
                        // yet: the heals (8, 0x38, 0x83, 0x8B; 0x1E, 0x58), the potion-like boosts (0x31, 0x39, 0x46,
                        // 0x67, 0x74, 0x92, 0x99), Mire 0x65, Summon Ship 0x9E and Visions 0xB7.
                        const auto castsHere = []( const int32_t spell ) { return spell == 0x4C || spell == 0x6C || spell == 0x84 || spell == 0xB5; };
                        Game::SpellBookView book;
                        book.spellPoints = caster.currentSpellPoints();
                        book.maxSpellPoints = caster.maxSpellPoints();
                        book.title = []( const std::string & item ) { return interfaceHelp( "spellbook", item ).first; };
                        for ( const int32_t spell : caster.spells ) {
                            const Game::Spells::Info & info = Game::Spells::info( spell );
                            if ( info.level <= 0 )
                                continue;
                            const int32_t percent
                                = Game::Spells::powerPercent( spell, masteryOf( caster.skills, Game::Spells::powerSkill( info.school ) ), masteryOf( caster.skills, 32 ) );
                            const int32_t power = Game::Spells::power( spell, casterLevel, percent );
                            Game::SpellBookSpell entry;
                            entry.spell = spell;
                            entry.cost = info.cost;
                            entry.line = fillText( info.spellBookText, { { "Spell_Name", info.name },
                                                                         { "Spell_name", info.name },
                                                                         { "spell_name", info.name },
                                                                         { "creatures", std::to_string( power ) + ( power == 1 ? " creature" : " creatures" ) },
                                                                         { "power", std::to_string( power ) } } );
                            entry.castable = info.adventure && castsHere( spell ) && info.cost <= book.spellPoints;
                            book.spells.push_back( std::move( entry ) );
                        }
                        Cursor::Get().SetThemes( Cursor::POINTER, true );
                        const int32_t spell = Game::showSpellBook( book );
                        hoveredMenuButton = -1;
                        pressedMenuButton = -1;
                        shownCursor = -2;
                        if ( spell >= 0 ) {
                            const Game::Spells::Info & info = Game::Spells::info( spell );
                            const auto refuse = [&info]( const char * key ) {
                                Game::showInformationMessage( fillText( Game::Town::stringsText( key ), { { "Spell_name", info.name }, { "spell_name", info.name } } ) );
                            };
                            bool cast = false;
                            if ( spell == 0x4C ) {
                                // Mana: the hero gains the spell's power at level 0 and 100% (FUN_00865200(0x4C, 0,
                                // 100): 25) over its current points, with no cap. 🟡 With several heroes in the army
                                // the original lets the player pick one; here it is the caster.
                                caster.spellPointsLeft = caster.currentSpellPoints() + Game::Spells::power( spell, 0, 100 );
                                cast = true;
                            }
                            else if ( spell == 0x6C || spell == 0x84 ) {
                                // Pathfinding: the army crosses every terrain at a plain's cost for the day. Endurance:
                                // each member gains 300 movement (the float at 0x00979E20). Either is cast once a day:
                                // "no_spell_targets" when the army has it already.
                                if ( !caster.dayEffects.insert( spell ).second )
                                    refuse( "no_spell_targets.misc" );
                                else {
                                    if ( spell == 0x84 )
                                        caster.movement += 300;
                                    cast = true;
                                }
                            }
                            else if ( spell == 0xB5 ) {
                                // Town Gate (FUN_005085E0 -> FUN_007E4410): the nearest of the player's towns whose
                                // gate the army can stand at - distance dx² + dy² + 65536 per level apart - takes
                                // the army in (FUN_004F98C0); none: "no_town". The original first skips towns that
                                // fail a test of its own (callback LAB_007E43C0, then "town_blocked_by_enemy" if
                                // only those were left). 🟡 Here: the towns of the level on screen (`visitables`
                                // holds only those), the test is not in, the town is not entered on arrival, and an army aboard a
                                // ship is refused (the engine cannot leave its ship behind this way).
                                std::optional<TileCoord> gate;
                                int64_t nearest = 0;
                                if ( viewLevel == heroLevel ) {
                                    for ( const Visitable & visitable : visitables ) {
                                        if ( visitable.town < 0 || towns[static_cast<size_t>( visitable.town )].owner != heroPlayer )
                                            continue;
                                        for ( const auto & [outside, inside] : visitable.gates ) {
                                            const bool here = outside.row == heroRow && outside.col == heroCol;
                                            if ( !here && occupied.count( outside ) != 0 )
                                                continue;
                                            if ( std::any_of( map.ships.begin(), map.ships.end(), [&]( const H4Map::Ship & ship ) {
                                                     return ship.level == heroLevel && ship.row == outside.row && ship.col == outside.col;
                                                 } ) )
                                                continue;
                                            const int64_t dr = outside.row - heroRow, dc = outside.col - heroCol;
                                            if ( !gate || dr * dr + dc * dc < nearest ) {
                                                gate = outside;
                                                nearest = dr * dr + dc * dc;
                                            }
                                        }
                                    }
                                }
                                if ( !gate || caster.aboard() )
                                    refuse( "no_town.spells" );
                                else {
                                    caster.spellPointsLeft = caster.currentSpellPoints() - info.cost;
                                    std::cout << heroDisplayName( casterHero, map.gameSeed ) << " casts " << info.name << " to " << gate->row << "," << gate->col << std::endl;
                                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_TELEPORT_OUT );
                                    placeHero( kingdom.activeHero, gate->row, gate->col, heroLevel );
                                    heroRow = gate->row;
                                    heroCol = gate->col;
                                    savedViewCenter.reset();
                                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_TELEPORT_IN );
                                    Cursor::Get().SetThemes( Cursor::POINTER, true );
                                    return heroLevel;
                                }
                            }
                            if ( cast ) {
                                caster.spellPointsLeft = caster.currentSpellPoints() - info.cost;
                                std::cout << heroDisplayName( casterHero, map.gameSeed ) << " casts " << info.name << " (spell points " << caster.currentSpellPoints()
                                          << " / " << caster.maxSpellPoints() << ")" << std::endl;
                                easedTerrainMask = caster.terrainEaseMask();
                                // The route on screen is worked out again: its costs and how far today reaches changed.
                                if ( !shownPath.empty() && shownDestination.row >= 0 ) {
                                    const std::vector<TileCoord> path = planPath( shownDestination );
                                    shownPath.assign( path.begin(), path.end() );
                                    if ( shownPath.empty() )
                                        shownDestination = TileCoord{ -1, -1 };
                                }
                                buildArrowScene( shownPath );
                            }
                        }
                        drawFrame();
                        drawArmyList( false );
                        drawArmyInfo( false );
                        drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                        redraw();
                        sceneChanged = true;
                        break;
                    }
                    if ( i == 4 ) {
                        // Move Army (heroes4.exe FUN_004A9D10 -> FUN_004B41E0, the move command): the selected
                        // army sets off along the route shown for it, as a second click on its destination does.
                        // Without a route it does nothing.
                        if ( !idle && viewLevel == heroLevel && !shownPath.empty() && pendingPath.empty() ) {
                            pendingPath = shownPath;
                            shownPath.clear();
                            shownDestination = TileCoord{ -1, -1 };
                            hoverTile = TileCoord{ -1, -1 };
                            hoverPath.clear();
                            buildArrowScene( pendingPath );
                        }
                        break;
                    }
                    if ( action == 5 ) {
                        // Marketplace (heroes4.exe FUN_004BFF30, bound to the panel button and to the Game Menu's
                        // Marketplace row): the town's marketplace dialog at factor 3, titled market_place.misc over
                        // market_place_intro.misc. No Marketplace building is needed - the button is enabled whenever
                        // a human player plays (FUN_004B59A0: player +0x88).
                        if ( heroPlayer >= kingdom.materials.size() )
                            break;
                        Cursor::Get().SetThemes( Cursor::POINTER, true );
                        AudioManager::PlaySound( AudioId::DIALOGUE_MARKETPLACE );
                        Game::showMarketplaceDialog( Game::Town::stringsText( "market_place.misc" ), Game::Town::stringsText( "market_place_intro.misc" ),
                                                     kingdom.materials[heroPlayer], 3 );
                        hoveredMenuButton = -1;
                        pressedMenuButton = -1;
                        shownCursor = -2;
                        drawFrame();
                        drawArmyList( false );
                        drawArmyInfo( false );
                        drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                        drawMaterials( false );
                        redraw();
                        sceneChanged = true;
                        break;
                    }
                    if ( action == 6 ) {
                        // The Kingdom Overview (t_kingdom_overview_window, FUN_00752180): the player's towns as the
                        // town list has them, the day's income and what the kingdom owns. A town picked in it opens.
                        Game::KingdomOverview overview;
                        engine4heroes::Sprite smallMap;
                        if ( !minimapTerrain.empty() && minimapBox.width > 0 && minimapBox.height > 0 )
                            smallMap = scaledSprite( engine4heroes::Sprite( minimapTerrain ),
                                                     std::min( 48.0 / minimapTerrain.width(), 48.0 / minimapTerrain.height() ) );
                        for ( const size_t choice : townSelectionChoices ) {
                            const Town & listed = towns[choice];
                            const H4Map::PlacedObject & object = map.objects[listed.object];
                            Game::KingdomOverviewTown entry;
                            entry.entry = { &object, listed.faction, listed.terrain };
                            if ( !smallMap.empty() ) {
                                const engine4heroes::Point at = tileOnMinimap( listed.row, listed.col );
                                entry.entry.mapMarker = { ( at.x - minimapBox.x ) * smallMap.width() / minimapBox.width,
                                                          ( at.y - minimapBox.y ) * smallMap.height() / minimapBox.height };
                            }
                            for ( size_t s = 0; s < entry.garrison.size(); ++s ) {
                                const auto & [creature, count] = object.townGarrison[s];
                                if ( creature == H4Map::PlacedObject::TOWN_GARRISON_HERO && count >= 0 )
                                    entry.garrison[s] = { true, -1, 0, count, {} };
                                else if ( creature >= 0 && count > 0 )
                                    entry.garrison[s] = { false, creature, count, -1, {} };
                            }
                            entry.gold = Game::Town::goldIncome( object );
                            // FUN_00758DB0: the dwellings built, 0x0C..0x13 in order.
                            for ( const int32_t building : Game::Town::builtDwellings( object ) )
                                if ( const Game::Town::CreatureInfo * creature = Game::Town::buildingCreatureInfo( object, building ) )
                                    entry.forHire.emplace_back( creature->id, Game::Town::available( object, building ) );
                            // DELIBERATE improvement (user request, 2026-10-04): the creature portal's creature in the
                            // sixth ring, as the town panel has it (FUN_008B7620). heroes4.exe's overview leaves the
                            // portal out (only buildings 0x0C..0x13).
                            if ( ( object.townBuilt & Game::Town::bit( Game::Town::CREATURE_PORTAL ) ) != 0 )
                                if ( const Game::Town::CreatureInfo * creature = Game::Town::buildingCreatureInfo( object, Game::Town::CREATURE_PORTAL ) ) {
                                    entry.forHire.resize( std::max<size_t>( entry.forHire.size(), 5 ), { -1, -1 } );
                                    entry.forHire.insert( entry.forHire.begin() + 5, { creature->id, Game::Town::available( object, Game::Town::CREATURE_PORTAL ) } );
                                }
                            overview.towns.push_back( std::move( entry ) );
                        }
                        // The Army List: the panel's list (its heroes, then its armies without one), each with its
                        // slots as they stand - the played army's live, the others' parked, else their map record.
                        if ( !minimapTerrain.empty() && minimapBox.width > 0 && minimapBox.height > 0 )
                            overview.armyMap = scaledSprite( engine4heroes::Sprite( minimapTerrain ),
                                                             std::min( 56.0 / minimapTerrain.width(), 56.0 / minimapTerrain.height() ) );
                        const int active = activeRing();
                        const auto toSlots = []( const std::array<ArmySlotInfo, 7> & from ) {
                            Game::TownArmy slots{};
                            for ( size_t s = 0; s < slots.size(); ++s ) {
                                if ( from[s].hero )
                                    slots[s] = { true, -1, 0, from[s].heroIndex, {} };
                                else if ( !from[s].empty() )
                                    slots[s] = { false, from[s].creature, from[s].count, -1, {} };
                            }
                            return slots;
                        };
                        for ( size_t k = 0; k < listCount; ++k ) {
                            Game::KingdomOverviewArmy entry;
                            const bool played = static_cast<int>( k ) == active;
                            int32_t row = 0, col = 0, level = -1;
                            if ( k < ownHeroes.size() ) {
                                const size_t index = ownHeroes[k];
                                const H4Map::Hero & hero = map.heroes[index];
                                entry.hero = static_cast<int32_t>( index );
                                if ( played )
                                    entry.slots = toSlots( army );
                                else {
                                    Kingdom::HeroState state = index < kingdom.parked.size() ? kingdom.parked[index] : Kingdom::HeroState{};
                                    fillArmy( state, &hero, nullptr );
                                    entry.slots = toSlots( state.army );
                                    for ( Game::TownArmySlot & slot : entry.slots )
                                        if ( slot.hero && slot.heroIndex < 0 )
                                            slot.heroIndex = static_cast<int32_t>( index );
                                }
                                entry.movement = played ? ringMovement() : ( index < kingdom.parked.size() ? kingdom.parked[index].movement : 0 );
                                entry.strength = played ? armyStrength() : parkedStrength( index );
                                row = played ? heroRow : hero.row;
                                col = played ? heroCol : hero.col;
                                level = played ? heroLevel : hero.level;
                            }
                            else {
                                const size_t a = k - ownHeroes.size();
                                const H4Map::ArmyStack & stack = map.armies[ownArmies[a]];
                                if ( played )
                                    entry.slots = toSlots( army );
                                else {
                                    const auto parked = kingdom.parkedArmies.find( ownArmies[a] );
                                    Kingdom::HeroState state = parked != kingdom.parkedArmies.end() ? parked->second : Kingdom::HeroState{};
                                    fillArmy( state, nullptr, &stack );
                                    entry.slots = toSlots( state.army );
                                }
                                std::vector<std::pair<uint16_t, uint16_t>> stacks;
                                for ( const Game::TownArmySlot & slot : entry.slots )
                                    if ( !slot.empty() && !slot.hero )
                                        stacks.emplace_back( static_cast<uint16_t>( slot.creature ), static_cast<uint16_t>( slot.count ) );
                                entry.leaderCreature = stacks.empty() ? AdvActor::leaderCreature( stack.creatures, stack.slots ) : AdvActor::leaderCreature( stacks );
                                const auto parked = kingdom.parkedArmies.find( ownArmies[a] );
                                entry.movement = played ? ringMovement() : parked != kingdom.parkedArmies.end() ? parked->second.movement : dailyLandMovement;
                                entry.strength = played ? armyStrength() : ownArmyStrength[a];
                                row = played ? heroRow : stack.row;
                                col = played ? heroCol : stack.col;
                                level = played ? heroLevel : stack.level;
                            }
                            // Its place on the map of the level shown (the other level's armies have none).
                            if ( !overview.armyMap.empty() && level == viewLevel ) {
                                const engine4heroes::Point at = tileOnMinimap( row, col );
                                entry.mapMarker = { ( at.x - minimapBox.x ) * overview.armyMap.width() / minimapBox.width,
                                                    ( at.y - minimapBox.y ) * overview.armyMap.height() / minimapBox.height };
                            }
                            overview.armies.push_back( std::move( entry ) );
                        }
                        // The Hero List: the panel's heroes, then those in the player's town garrisons, then those
                        // riding along in an army. The panel's texts as the army screen works them out.
                        {
                            std::vector<size_t> listed( ownHeroes.begin(), ownHeroes.end() );
                            const auto add = [&]( const int32_t index ) {
                                if ( index >= 0 && static_cast<size_t>( index ) < map.heroes.size() && map.heroes[static_cast<size_t>( index )].player == heroPlayer
                                     && std::find( listed.begin(), listed.end(), static_cast<size_t>( index ) ) == listed.end() )
                                    listed.push_back( static_cast<size_t>( index ) );
                            };
                            for ( const size_t choice : townSelectionChoices )
                                for ( const auto & [creature, count] : map.objects[towns[choice].object].townGarrison )
                                    if ( creature == H4Map::PlacedObject::TOWN_GARRISON_HERO )
                                        add( count );
                            for ( const Game::KingdomOverviewArmy & entry : overview.armies )
                                for ( const Game::TownArmySlot & slot : entry.slots )
                                    if ( slot.hero )
                                        add( slot.heroIndex );
                            for ( const size_t index : listed ) {
                                const H4Map::Hero & hero = map.heroes[index];
                                const Kingdom::HeroState * state = heroStateOf( static_cast<int32_t>( index ) );
                                Game::KingdomOverviewHero entry;
                                entry.hero = static_cast<int32_t>( index );
                                entry.name = heroDisplayName( hero, map.gameSeed );
                                entry.skills = state != nullptr && state->skillsSet ? state->skills : startingSkills( hero );
                                std::sort( entry.skills.begin(), entry.skills.end() );
                                const int32_t experience = state != nullptr ? std::max( state->experience, experienceForLevel( hero.startLevel ) ) : experienceForLevel( hero.startLevel );
                                const int32_t level = levelOfExperience( experience );
                                entry.damage = std::to_string( 16 + ( 16 * level - 16 ) / 10 ) + "-" + std::to_string( 24 + ( 24 * level - 24 ) / 10 );
                                entry.health = std::to_string( ( 100 * ( ( 100 * level - 100 ) / 10 + 100 ) ) / 100 );
                                Kingdom::HeroState shown = state != nullptr ? *state : Kingdom::HeroState{};
                                shown.skills = entry.skills;
                                entry.spellPoints = std::to_string( shown.currentSpellPoints() );
                                entry.experience = formatMaterial( experience );
                                entry.speed = std::to_string( std::max( 1, 6 + ( state != nullptr ? state->speed : 0 ) ) );
                                // FUN_00758310: movement "left (day's)" in hundreds, only for a hero with an army on the map.
                                if ( hero.level >= 0 && state != nullptr )
                                    entry.movement = std::to_string( state->movement / 100 ) + "\n(" + std::to_string( state->dailyMovement() / 100 ) + ")";
                                // Morale and luck: the hero's slot in its army ("until the next battle" bonuses).
                                if ( state != nullptr )
                                    for ( const ArmySlotInfo & slot : state->army )
                                        if ( slot.hero && ( slot.heroIndex == static_cast<int32_t>( index ) || slot.heroIndex < 0 ) ) {
                                            entry.morale = std::clamp( slot.bonusTotal( 1 ), -10, 10 );
                                            entry.luck = std::clamp( slot.bonusTotal( 0 ), -10, 10 );
                                            break;
                                        }
                                const auto biography = heroTable().biographies.find( heroKeyword( hero, map.gameSeed ) );
                                if ( biography != heroTable().biographies.end() )
                                    entry.biography = biography->second;
                                overview.heroes.push_back( std::move( entry ) );
                            }
                        }
                        std::map<std::pair<int32_t, int32_t>, engine4heroes::Sprite> overviewSkillIcons;
                        overview.skillIcon = [&]( const int32_t skill, const int32_t mastery ) -> const engine4heroes::Sprite * {
                            auto found = overviewSkillIcons.find( { skill, mastery } );
                            if ( found == overviewSkillIcons.end() )
                                found = overviewSkillIcons.emplace( std::make_pair( skill, mastery ), skillIconSprite( skill, mastery, 52 ) ).first;
                            return found->second.empty() ? nullptr : &found->second;
                        };
                        overview.moraleIcon = [&]( const bool morale, const int32_t value ) -> const engine4heroes::Sprite * {
                            const auto found = moraleIcons.find( std::to_string( value ) + ( morale ? " morale" : " luck" ) );
                            return found != moraleIcons.end() ? &found->second : nullptr;
                        };
                        overview.townListMap = std::move( smallMap );
                        overview.earned = dailyIncome( map, heroPlayer );
                        overview.owned = kingdom.materials[heroPlayer < kingdom.materials.size() ? heroPlayer : 0];
                        std::map<int32_t, engine4heroes::Sprite> portraits;
                        overview.heroPortrait = [&]( const int32_t index ) -> const engine4heroes::Sprite * {
                            if ( index < 0 || static_cast<size_t>( index ) >= map.heroes.size() )
                                return nullptr;
                            auto found = portraits.find( index );
                            if ( found == portraits.end() )
                                found = portraits.emplace( index, heroPortrait52( heroKeyword( map.heroes[static_cast<size_t>( index )], map.gameSeed ) ) ).first;
                            return &found->second;
                        };
                        Cursor::Get().SetThemes( Cursor::POINTER, true );
                        const Game::KingdomOverviewChoice choice = Game::showKingdomOverview( overview );
                        const int32_t picked = choice.town;
                        hoveredMenuButton = -1;
                        pressedMenuButton = -1;
                        shownCursor = -2;
                        // An army picked in it (heroes4.exe FUN_0075A8B0 moves the view to it): another one than
                        // the played becomes the played one, as a click on its ring in the panel does; the played
                        // one is selected and the view glides to it. One in a Sanctuary is left where it is.
                        if ( choice.army >= 0 && static_cast<size_t>( choice.army ) < listCount ) {
                            const size_t k = static_cast<size_t>( choice.army );
                            const bool sheltered = k < ownHeroes.size() ? sanctuaryOfHero.count( ownHeroes[k] ) != 0
                                                                        : sanctuaryOfArmy.count( ownArmies[k - ownHeroes.size()] ) != 0;
                            if ( static_cast<int>( k ) != active && !sheltered ) {
                                if ( k < ownHeroes.size() )
                                    kingdom.requestedHero = ownHeroes[k];
                                else
                                    kingdom.requestedArmy = ownArmies[k - ownHeroes.size()];
                                savedViewCenter = viewCenter; // the view glides on from here
                                return -7;
                            }
                            if ( static_cast<int>( k ) == active && viewLevel != heroLevel ) {
                                savedViewCenter = tileTopPixel( heroRow, heroCol );
                                return heroLevel;
                            }
                            if ( static_cast<int>( k ) == active ) {
                                selectedTown = -1;
                                const engine4heroes::Point before = viewCenter;
                                viewCenter = tileTopPixel( heroRow, heroCol );
                                clampView();
                                cameraGlide = { true, static_cast<double>( before.x ), static_cast<double>( before.y ), viewCenter, std::chrono::steady_clock::now() };
                                viewCenter = before;
                            }
                        }
                        // A town picked in it is selected in the panel's list (scrolled into view) and the view
                        // glides to it, as a first click on the list does.
                        if ( picked >= 0 && static_cast<size_t>( picked ) < townSelectionChoices.size() ) {
                            const Town & town = towns[townSelectionChoices[static_cast<size_t>( picked )]];
                            selectedTown = picked;
                            if ( static_cast<size_t>( picked ) < townListOffset )
                                townListOffset = static_cast<size_t>( picked );
                            else if ( townListVisible > 0 && static_cast<size_t>( picked ) >= townListOffset + townListVisible )
                                townListOffset = std::min( townListMaximumOffset, static_cast<size_t>( picked ) + 1 - townListVisible );
                            const engine4heroes::Point before = viewCenter;
                            viewCenter = tileTopPixel( town.row, town.col );
                            clampView();
                            cameraGlide = { true, static_cast<double>( before.x ), static_cast<double>( before.y ), viewCenter, std::chrono::steady_clock::now() };
                            viewCenter = before;
                        }
                        drawFrame();
                        drawArmyList( false );
                        drawArmyInfo( false );
                        drawTownSelections( false );
                        drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                        redraw();
                        break;
                    }
                    if ( i < 2 ) {
                        if ( i == 0 && selection == 0 )
                            return -4; // return to the existing New Scenario dialog
                        if ( i == 0 && selection == 2 )
                            Game::showLoadGameDialog();
                        if ( i == 0 && selection == 3 ) {
                            GameSave::State state;
                            state.turn = static_cast<uint32_t>( kingdom.day ) + 1;
                            state.activePlayer = heroPlayer;
                            state.scenarioId = h4cPath.string();
                            const auto append32 = [&state]( const uint32_t value ) {
                                for ( uint32_t shift = 0; shift < 32; shift += 8 )
                                    state.payload.push_back( static_cast<uint8_t>( value >> shift ) );
                            };
                            // Preserve the playable slice's deterministic world and current hero
                            // location. Later save-schema revisions can append the rest of the game
                            // state without changing the dialog or file-selection behavior.
                            state.payload.insert( state.payload.end(), { 'A', 'D', 'V', '1' } );
                            append32( map.gameSeed );
                            append32( static_cast<uint32_t>( heroRow ) );
                            append32( static_cast<uint32_t>( heroCol ) );
                            append32( static_cast<uint32_t>( viewLevel ) );
                            (void)Game::showSaveGameDialog( state );
                        }
                        if ( i == 0 && selection == 4 && Game::confirmRestartGame( updateMenuBackground ) )
                            return -5;
                        if ( i == 0 && selection == 5 && Game::showGameSettingsDialog( updateMenuBackground ) ) {
                            savedViewCenter = viewCenter;
                            return -6; // rebuild the resolution-dependent adventure UI
                        }
                        if ( i == 0 && selection == 6 && Game::confirmReturnToMainMenu( updateMenuBackground ) )
                            return -2; // unwind to the main menu
                        if ( i == 0 && selection == 7 && Game::confirmQuitFromAdventureMap( updateMenuBackground ) )
                            return -3; // unwind every menu and terminate the application
                        // Scenario Information (FUN_004B8EA0's window, t_scenario_info_window FUN_00817A20): the
                        // map's texts and difficulty, the player difficulty, and every player's flag with
                        // its team, in colour order (the game's player list, +0x640).
                        if ( i == 1 && selection == 0 ) {
                            const Game::ScenarioTexts texts = Game::scenarioTexts( h4cPath.string() );
                            Game::ScenarioInformation information;
                            information.name = texts.name;
                            information.description = texts.description;
                            information.victory = texts.victory;
                            information.loss = texts.loss;
                            information.mapDifficulty = texts.difficulty;
                            information.playerDifficulty = kingdom.playerDifficulty;
                            for ( int32_t color = 0; color < 6; ++color )
                                if ( kingdom.teamOfColor[static_cast<size_t>( color )] >= 0 )
                                    information.players.emplace_back( color, kingdom.teamOfColor[static_cast<size_t>( color )] );
                            Game::showScenarioInformation( information );
                        }
                        // View World.
                        if ( i == 1 && selection == 6 )
                            openViewWorld();
                        // View Caravans (view_caravans.hot_keys): all the player's caravans
                        // (caravan_view.title_global, or no_caravans_global).
                        if ( i == 1 && selection == 9 )
                            Game::showCaravanView( Game::Town::stringsText( "caravan_view.title_global" ), Game::Town::stringsText( "caravan_view.no_caravans_global" ),
                                                   caravanEntries( std::nullopt ) );
                        hoveredMenuButton = -1;
                        pressedMenuButton = -1;
                        // The whole screen: the scroll menu and the dialogs it opens (load, save,
                        // confirmations) reach over the map and the panel.
                        drawFrame();
                        drawArmyList( false );
                        drawArmyInfo( false );
                        drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                        redraw();
                    }
                    break;
                }
            }
            if ( menuClick )
                continue;

            // The scrollbars' arrows show pressed while the button is held on them.
            {
                const auto heldOn = [&]( const engine4heroes::Rect & box ) {
                    if ( box.width <= 0 || !events.isMouseLeftButtonPressed() )
                        return 0;
                    if ( events.isMouseLeftButtonPressedAndHeldInArea( { box.x - 4, box.y, box.width + 8, 50 } ) )
                        return -1;
                    if ( events.isMouseLeftButtonPressedAndHeldInArea( { box.x - 4, box.y + box.height - 56, box.width + 8, 56 } ) )
                        return 1;
                    return 0;
                };
                const int32_t armyHeld = armyListMaximumOffset() > 0 ? heldOn( armyScrollBox ) : 0;
                if ( armyHeld != armyScrollHeld ) {
                    armyScrollHeld = armyHeld;
                    drawArmyList( true );
                }
                const int32_t townHeld = townListMaximumOffset > 0 ? heldOn( townScrollBox ) : 0;
                if ( townHeld != townScrollHeld ) {
                    townScrollHeld = townHeld;
                    drawTownSelections( true );
                }
            }
            // A scrollbar's track: the thumb drags (the offset follows the pointer along the track)
            // and a click beside it moves a page (the rings shown). The arrows are handled below.
            // Track and thumb as drawVerticalScrollbar lays them out.
            const auto scrollTrack = [&]( const engine4heroes::Rect & box, size_t & offset, const size_t maximum, const size_t page, bool & dragging ) {
                if ( box.width <= 0 || maximum == 0 ) {
                    dragging = false;
                    return false;
                }
                const int32_t trackTop = box.y + 50, trackBottom = box.y + box.height - 56;
                const int32_t travel = std::max( 1, trackBottom - trackTop - 27 );
                const int32_t thumbY = trackTop + static_cast<int32_t>( std::min( offset, maximum ) * static_cast<size_t>( travel ) / maximum );
                const engine4heroes::Rect track{ box.x - 4, trackTop, box.width + 8, trackBottom - trackTop };
                const engine4heroes::Rect thumb{ box.x - 4, thumbY, box.width + 8, 27 };
                const engine4heroes::Point pointer = events.getMouseCursorPos();
                size_t next = offset;
                if ( !events.isMouseLeftButtonPressed() ) {
                    // Letting go of the thumb is not a click on the track (it would move a page).
                    if ( dragging )
                        events.MouseClickLeft();
                    dragging = false;
                }
                else if ( !dragging && events.isMouseLeftButtonPressedInArea( thumb ) )
                    dragging = true;
                if ( dragging ) {
                    const int32_t along = std::clamp( pointer.y - trackTop - 13, 0, travel );
                    next = ( static_cast<size_t>( along ) * maximum + static_cast<size_t>( travel ) / 2 ) / static_cast<size_t>( travel );
                }
                else if ( events.MouseClickLeft( track ) ) {
                    next = pointer.y < thumbY ? ( offset > page ? offset - page : 0 ) : std::min( maximum, offset + page );
                }
                if ( next == offset )
                    return false;
                offset = next;
                return true;
            };
            if ( const size_t maximumOffset = armyListMaximumOffset(); maximumOffset > 0 ) {
                const engine4heroes::Rect & column = adventureFrame.heroList;
                int32_t step = 0;
                if ( events.isMouseWheelUpInArea( column ) || events.MouseClickLeft( { armyScrollBox.x, armyScrollBox.y, armyScrollBox.width, 50 } ) )
                    step = -1;
                else if ( events.isMouseWheelDownInArea( column )
                          || events.MouseClickLeft( { armyScrollBox.x, armyScrollBox.y + armyScrollBox.height - 56, armyScrollBox.width, 56 } ) )
                    step = 1;
                size_t next = static_cast<size_t>( std::clamp<int64_t>( static_cast<int64_t>( armyListOffset ) + step, 0, static_cast<int64_t>( maximumOffset ) ) );
                const bool tracked = step == 0 && scrollTrack( armyScrollBox, next, maximumOffset, ringRects().size(), armyThumbDragged );
                if ( ( step != 0 || tracked ) && next != armyListOffset ) {
                    armyListOffset = next;
                    kingdom.armyListOffset = armyListOffset;
                    drawArmyList( true );
                    continue;
                }
            }
            if ( townListMaximumOffset > 0 ) {
                bool townListScrolled = false;
                if ( events.isMouseWheelUpInArea( townListBox ) || events.MouseClickLeft( { townScrollBox.x, townScrollBox.y, townScrollBox.width, 50 } ) )
                    townListScrolled = townSelectionScroll( -1 );
                else if ( events.isMouseWheelDownInArea( townListBox ) || events.MouseClickLeft( { townScrollBox.x, townScrollBox.y + townScrollBox.height - 56, townScrollBox.width, 56 } ) )
                    townListScrolled = townSelectionScroll( 1 );
                else {
                    size_t next = townListOffset;
                    if ( scrollTrack( townScrollBox, next, townListMaximumOffset, townListVisible, townThumbDragged ) )
                        townListScrolled = townSelectionScroll( static_cast<int32_t>( next ) - static_cast<int32_t>( townListOffset ) );
                }
                if ( townListScrolled ) {
                    drawTownSelections( true );
                    continue;
                }
            }

            // The hero walks in the frame tick above; while it is on the move the map ignores new
            // destinations, so a path is finished before another is taken. A walking hero is the
            // selected army again (the engine moves it even while a town is selected).
            if ( heroPhase != HeroPhase::Stand || !pendingPath.empty() ) {
                if ( selectedTown >= 0 ) {
                    selectedTown = -1;
                    drawArmyList( true );
                    drawTownSelections( true );
                }
                continue;
            }

            bool townSelectionClick = false;
            for ( size_t slot = 0; slot < townSelectionHitRects.size(); ++slot ) {
                const size_t choice = townListOffset + slot;
                if ( choice >= townSelectionChoices.size() || !events.MouseClickLeft( townSelectionHitRects[slot] ) )
                    continue;
                const Town & town = towns[townSelectionChoices[choice]];
                townSelectionClick = true;
                // The first click selects the town (the highlight moves to it from the hero's ring)
                // and brings the view to it; a click on the selected town opens its town screen.
                if ( selectedTown != static_cast<int>( choice ) ) {
                    selectedTown = static_cast<int>( choice );
                    // The view glides there (glideCamera) instead of jumping.
                    const engine4heroes::Point before = viewCenter;
                    viewCenter = tileTopPixel( town.row, town.col );
                    clampView();
                    cameraGlide = { true, static_cast<double>( before.x ), static_cast<double>( before.y ), viewCenter, std::chrono::steady_clock::now() };
                    viewCenter = before;
                    drawArmyList( true );
                    drawTownSelections( true );
                    break;
                }
                if ( const std::optional<int32_t> code = showTown( town ) )
                    return *code;
                break;
            }
            if ( townSelectionClick )
                continue;

            // The mini-map is driven entirely by the drag handler above (a press already centres
            // the view), so its click is only consumed here, never acted on again.
            if ( minimapBox.width > 0 && events.MouseClickLeft( minimapBox ) ) {
                dragMoved = false;
                continue;
            }

            // A click on a hero's ring in the army list selects it and brings the view to it; a
            // click on the selected one when the view is already on it opens the army screen
            // (showArmyScreen). Selecting another of the player's heroes makes it the played one:
            // the screen is rebuilt around it (kingdom.requestedHero, -7). The empty rings do
            // nothing.
            {
                const std::vector<engine4heroes::Rect> rings = ringRects();
                const int active = activeRing();
                bool ringClick = false;
                for ( size_t i = 0; i < rings.size(); ++i ) {
                    if ( !events.MouseClickLeft( rings[i] ) )
                        continue;
                    ringClick = true;
                    const size_t k = armyListOffset + i;
                    // An army in a Sanctuary is asked whether it leaves (the "exit" question,
                    // FUN_0080B890); on Okay it comes out where it went in (FUN_0080B630 /
                    // FUN_0080CEA0) and is played. 🟡 In the original the pick selects it inside
                    // and the question comes with its first move; here it comes with the pick,
                    // and Cancel leaves the list as it was.
                    const auto sanctuaryFor = [&]( const std::unordered_map<size_t, size_t> & of, const size_t index ) -> std::optional<size_t> {
                        const auto found = of.find( index );
                        return found != of.end() ? std::optional<size_t>( found->second ) : std::nullopt;
                    };
                    const std::optional<size_t> sanctuary = static_cast<int>( k ) == active ? std::nullopt
                                                            : k < ownHeroes.size()           ? sanctuaryFor( sanctuaryOfHero, ownHeroes[k] )
                                                            : k < listCount                  ? sanctuaryFor( sanctuaryOfArmy, ownArmies[k - ownHeroes.size()] )
                                                                                             : std::nullopt;
                    if ( sanctuary ) {
                        H4Map::PlacedObject & object = map.objects[*sanctuary];
                        const bool leave = Game::confirmLeaveSanctuary( adventureObjectText( object.majorType, "", "exit" ) );
                        drawFrame();
                        drawArmyList( false );
                        drawArmyInfo( false );
                        drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                        redraw();
                        if ( !leave )
                            break;
                        if ( !leaveSanctuary( map, object, idle ? std::nullopt : std::optional<std::array<int32_t, 3>>( { heroRow, heroCol, heroLevel } ) ) ) {
                            // 🟡 The original looks for any free tile around (FUN_004F9EA0); the
                            // engine only uses the one the army came from.
                            std::cout << "The way out of the " << object.majorType << " is blocked" << std::endl;
                            break;
                        }
                        std::cout << "Left the " << object.majorType << " at " << object.row + 1 << "," << object.col + 1 << std::endl;
                    }
                    if ( static_cast<int>( k ) != active && k < ownHeroes.size() ) {
                        kingdom.requestedHero = ownHeroes[k];
                        savedViewCenter = viewCenter; // the view glides on from here
                        return -7;
                    }
                    if ( static_cast<int>( k ) != active && k >= ownHeroes.size() && k < listCount ) {
                        // An army without a hero becomes the played one, as a hero does.
                        kingdom.requestedArmy = ownArmies[k - ownHeroes.size()];
                        savedViewCenter = viewCenter;
                        return -7;
                    }
                    if ( static_cast<int>( k ) == active && viewLevel == heroLevel ) {
                        // The first click brings the view to the army; one on the army the view is
                        // already on opens the army screen (FUN_0053EC10 -> FUN_004B63E0). 🟡 The
                        // original's "already selected" test is the engine's "already centred".
                        // With a town selected, the click selects the army again first.
                        const bool wasSelected = selectedTown < 0;
                        if ( !wasSelected ) {
                            selectedTown = -1;
                            drawArmyList( true );
                            drawTownSelections( true );
                        }
                        // The view glides to the hero (glideCamera), as it does to a town. A glide
                        // already heading there counts as centred.
                        const engine4heroes::Point before = viewCenter;
                        viewCenter = tileTopPixel( heroRow, heroCol );
                        clampView();
                        const engine4heroes::Point target = viewCenter;
                        viewCenter = before;
                        const bool centred = target == before || ( cameraGlide.active && cameraGlide.to == target );
                        if ( wasSelected && centred ) {
                            cameraGlide.active = false;
                            viewCenter = target;
                            showArmyScreen( {} );
                            if ( disbandIfEmpty() ) {
                                savedViewCenter = viewCenter;
                                return -7;
                            }
                            if ( armySplit ) {
                                savedViewCenter = viewCenter;
                                return splitArmy(); // the new army joins the map
                            }
                            if ( playedLeaderChanged() ) {
                                savedViewCenter = viewCenter;
                                return -6;
                            }
                            drawFrame();
                            drawArmyList( false );
                            drawArmyInfo( false );
                            drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                            redraw();
                        }
                        else if ( target != before && !( cameraGlide.active && cameraGlide.to == target ) )
                            cameraGlide = { true, static_cast<double>( before.x ), static_cast<double>( before.y ), target, std::chrono::steady_clock::now() };
                    }
                    else if ( static_cast<int>( k ) == active ) {
                        savedViewCenter = tileTopPixel( heroRow, heroCol );
                        return heroLevel; // the hero is on the other level: show that one
                    }
                }
                if ( ringClick )
                    continue;
                // The army strip (t_creature_array_window). A click on an occupied slot shows it in the
                // info area; pressing one and moving the cursor drags its stack (FUN_006434D0), and
                // the release over another slot drops it there (FUN_00642F80 -> FUN_00646D40):
                //   - on an empty slot the stack moves;
                //   - on a stack of the same creature it joins it;
                //   - on anything else the two change places.
                // With Shift held (the drag's +0xCC flag; the army screen's Split button does the
                // same) and at least two creatures, one creature is dragged instead, and a drop on an
                // empty slot or the same creature opens the split dialog (FUN_006467F0 ->
                // FUN_00872EF0); on anything else it does nothing. The dropped slot is selected.
                // 🟡 FUN_00646380's validity check is not traced: every drop within the army is allowed.
                const std::vector<engine4heroes::Rect> slotRects = armySlotRects();
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                const bool leftDown = SDL_GetMouseFocus() != nullptr && ( SDL_GetMouseState( nullptr, nullptr ) & SDL_BUTTON_MASK( SDL_BUTTON_LEFT ) ) != 0;
                const auto slotAt = [&slotRects]( const engine4heroes::Point & point ) {
                    for ( size_t i = 0; i < slotRects.size() && i < 7; ++i )
                        if ( slotRects[i] & point )
                            return static_cast<int32_t>( i );
                    return -1;
                };
                if ( armyDragFrom < 0 && leftDown && !armyLeftWasDown ) {
                    const int32_t slot = slotAt( mouse );
                    if ( slot >= 0 && !army[static_cast<size_t>( slot )].empty() ) {
                        armyDragFrom = slot;
                        armyDragStart = mouse;
                        armyDragActive = false;
                        const ArmySlotInfo & stack = army[static_cast<size_t>( slot )];
                        armyDragSplit = ( SDL_GetModState() & SDL_KMOD_SHIFT ) != 0 && !stack.hero && stack.count >= 2;
                    }
                }
                armyLeftWasDown = leftDown;
                if ( armyDragFrom >= 0 ) {
                    if ( !armyDragActive && leftDown && ( std::abs( mouse.x - armyDragStart.x ) > 3 || std::abs( mouse.y - armyDragStart.y ) > 3 ) ) {
                        armyDragActive = true;
                        if ( !armyDragSplit ) {
                            liftedArmySlot = armyDragFrom;
                            drawArmyInfo( true );
                        }
                        shownCursor = -2;
                        updateCursor( { 0, 0 } );
                    }
                    if ( !leftDown ) {
                        const int32_t from = armyDragFrom;
                        const bool wasDragged = armyDragActive;
                        armyDragFrom = -1;
                        armyDragActive = false;
                        liftedArmySlot = -1;
                        shownCursor = -2;
                        events.MouseClickLeft(); // the release is the drop, not a map click
                        const int32_t to = slotAt( mouse );
                        if ( !wasDragged ) {
                            if ( to == from )
                                selectedArmySlot = from;
                        }
                        else if ( to >= 0 && to != from ) {
                            dropArmyStack( from, to, armyDragSplit, mouse );
                        }
                        drawArmyInfo( true );
                        drawArmyList( true );
                    }
                    continue;
                }
                if ( ringClick )
                    continue;
            }

            if ( events.MouseClickLeft() ) {
                // A click that ended a drag moved the camera, it did not pick a destination.
                if ( dragMoved ) {
                    dragMoved = false;
                    continue;
                }
                // A click on one of the player's own towns (anywhere but its gate cells, where the
                // played army is sent in as to any object - planPath) selects it, as its ring in the
                // town list does; a double click opens its town screen.
                // 🟡 heroes4.exe's click handling on towns is not traced.
                if ( viewport & events.getMouseCursorPos() ) {
                    const TileCoord clicked = screenToTile( events.getMouseCursorPos() );
                    const auto visited = visitableAt.find( clicked );
                    const bool gateCell = visited != visitableAt.end()
                                          && std::any_of( visitables[visited->second].gates.begin(), visitables[visited->second].gates.end(),
                                                          [&clicked]( const auto & gate ) { return gate.second == clicked; } );
                    const int32_t townIndex = visited != visitableAt.end() && !gateCell ? visitables[visited->second].town : -1;
                    const auto choice = townIndex >= 0 ? std::find( townSelectionChoices.begin(), townSelectionChoices.end(), static_cast<size_t>( townIndex ) )
                                                       : townSelectionChoices.end();
                    if ( choice != townSelectionChoices.end() ) {
                        const int32_t index = static_cast<int32_t>( choice - townSelectionChoices.begin() );
                        const uint32_t now = static_cast<uint32_t>( SDL_GetTicks() );
                        const bool doubleClick = lastTownClick == index && now - lastTownClickMs <= doubleClickMs;
                        lastTownClick = doubleClick ? -1 : index;
                        lastTownClickMs = now;
                        if ( selectedTown != index ) {
                            selectedTown = index;
                            drawArmyList( true );
                            drawTownSelections( true );
                        }
                        if ( doubleClick ) {
                            if ( const std::optional<int32_t> code = showTown( towns[static_cast<size_t>( townIndex )] ) )
                                return *code;
                        }
                        continue;
                    }
                    else
                        lastTownClick = -1;
                }
                if ( viewLevel != heroLevel )
                    continue; // The selected hero is on the other level.
                // Only a click inside the map opening picks a destination: one on the side panel,
                // the frame or a dead spot between its buttons must not send the hero anywhere.
                if ( !( viewport & events.getMouseCursorPos() ) )
                    continue;
                const TileCoord target = screenToTile( events.getMouseCursorPos() );
                // A click on the hero itself opens its army screen. 🟡 Not traced in heroes4.exe's
                // adventure map click handling; it is how the game behaves.
                if ( !idle && target.row == heroRow && target.col == heroCol ) {
                    showArmyScreen( {} );
                    if ( disbandIfEmpty() ) {
                        savedViewCenter = viewCenter;
                        return -7;
                    }
                    if ( armySplit ) {
                        savedViewCenter = viewCenter;
                        return splitArmy(); // the new army joins the map
                    }
                    if ( playedLeaderChanged() ) {
                        savedViewCenter = viewCenter;
                        return -6;
                    }
                    drawFrame();
                    drawArmyList( false );
                    drawArmyInfo( false );
                    drawMenuButtons( hoveredMenuButton, pressedMenuButton );
                    redraw();
                    continue;
                }

                // Two clicks to move, as the original does it: the first picks a destination and
                // lays the arrows along the way to it, the second (the double click, or any later
                // click on that same destination) sends the hero.
                if ( target == shownDestination && !shownPath.empty() ) {
                    pendingPath = shownPath;
                    shownPath.clear();
                    shownDestination = TileCoord{ -1, -1 };
                    hoverTile = TileCoord{ -1, -1 };
                    hoverPath.clear();
                    buildArrowScene( pendingPath );
                    continue;
                }

                if ( target == hoverTile && !hoverPath.empty() ) {
                    shownPath = hoverPath; // already worked out while the cursor sat there
                }
                else {
                    std::vector<TileCoord> path = planPath( target );
                    shownPath.assign( path.begin(), path.end() );
                }
                shownDestination = shownPath.empty() ? TileCoord{ -1, -1 } : target;
                buildArrowScene( shownPath );
                lastAnimationTime = animationClock();
                compose( lastAnimationTime );
            }
        }
        return -1;
    }

    uint32_t newGameSeed()
    {
        // random_device alone may be deterministic on some platforms, so the clock is mixed in.
        std::random_device device;
        const uint64_t ticks = static_cast<uint64_t>( std::chrono::high_resolution_clock::now().time_since_epoch().count() );
        return device() ^ static_cast<uint32_t>( ticks ) ^ static_cast<uint32_t>( ticks >> 32 );
    }

    AdventureMapResult showAdventureMap( const std::filesystem::path & h4cPath, const std::optional<uint32_t> gameSeed, const GameSetup * setup )
    {
        H4Map::StartOptions startOptions;
        if ( setup != nullptr ) {
            startOptions.difficulty = setup->difficulty;
            for ( const PlayerSetup & player : setup->players ) {
                if ( player.color < startOptions.alignment.size() )
                    startOptions.alignment[player.color]
                        = static_cast<int8_t>( player.alignment < 0 ? -1 : H4Map::alignmentOfMaskBit( player.alignment ) );
            }
        }
        const auto isHuman = [setup]( const uint8_t color ) {
            return setup != nullptr
                   && std::any_of( setup->players.begin(), setup->players.end(), [color]( const PlayerSetup & p ) { return p.human && p.color == color; } );
        };

        // The adventure map replaces the global cursor image with movement and edge-scroll
        // cursors. Keep that state local to this screen so every way out (including exceptions)
        // restores the pointer expected by the scenario dialog and main menu.
        const MapResourceReleaser releaseMapResources;
        Cursor::Get().SetThemes( Cursor::POINTER, true );
        const CursorRestorer cursorRestorer( true, Cursor::POINTER );
        const MenuMusicRestorer menuMusic;

        // One pass per game. "Restart Game" (-5) starts a new one on the same map: the map is parsed
        // again with a fresh seed, so the random placeholders roll anew and everything else the
        // game changed is back to the map's start - exactly as picking the scenario again does.
        // (It used to only move the hero back to its start tile over the old, already-rolled
        // world. SKILLS.md 6f.)
        std::optional<uint32_t> seed = gameSeed;
        for ( ;; ) {
            H4Map::MapData map = !seed.has_value() ? H4Map::parseFullMap( h4cPath )
                                 : setup != nullptr ? H4Map::parseFullMap( h4cPath, *seed, startOptions )
                                                    : H4Map::parseFullMap( h4cPath, *seed );
            // Heroes freed from prisons or hired in taverns join map.heroes during the game; the screen
            // holds references into it (startingHero), so it must never reallocate.
            map.heroes.reserve( map.heroes.size() + 512 );
            if ( setup != nullptr ) {
                // This slice plays one hero: the first one of a human player's colour. Moving the human
                // players' heroes to the front (keeping the file order otherwise) makes it that one.
                std::stable_partition( map.heroes.begin(), map.heroes.end(), [&isHuman]( const H4Map::Hero & hero ) { return isHuman( hero.player ); } );
            }
            // Who each hero is, settled now so it does not change as heroes move (resolveHeroKeywords).
            resolveHeroKeywords( map );
            // Towns the map leaves unnamed get one from the game's list (TOWN_SCREEN.md 1a).
            Game::assignTownNames( map );
            // Every town's starting buildings and creatures (TOWN_SCREEN.md 4a).
            Game::Town::initializeTowns( map );
            // The creature dwellings' first week, and guards on the unowned ones (6 players: owners 0-5).
            Game::Town::initializeDwellings( map, 6 );
            Game::Town::refreshExternalDwellingGrowth( map );
            // Logged so a game (and a bug in it) can be replayed with --play-map <map> <seed>.
            std::cout << "Starting " << h4cPath.filename().string() << " with game seed " << map.gameSeed << std::endl;
            initializePatches( map );
            if ( map.heroes.empty() )
                return AdventureMapResult::Closed;
            const H4Map::Hero & startingHero = map.heroes.front();
            int32_t heroRow = startingHero.row;
            int32_t heroCol = startingHero.col;
            int32_t viewLevel = startingHero.level;
            int32_t heroFacing = -1;
            // Each player starts with the materials for its difficulty, human or computer
            // (startingMaterials). A map opened without the setup screen is played at normal, by
            // whoever owns the first hero.
            Kingdom kingdom;
            const int32_t difficulty = std::clamp( setup != nullptr ? setup->difficulty : 1, 0, 4 );
            for ( const H4Map::PlayerInfo & player : map.players ) {
                if ( player.color >= kingdom.materials.size() )
                    continue;
                const bool human = setup != nullptr ? isHuman( player.color ) : player.color == startingHero.player;
                kingdom.materials[player.color] = startingMaterials[human ? 0 : 1][static_cast<size_t>( difficulty )];
                kingdom.teamOfColor[player.color] = static_cast<int32_t>( std::count_if( kingdom.teamOfColor.begin(), kingdom.teamOfColor.end(), []( const int32_t t ) { return t >= 0; } ) );
                if ( setup != nullptr )
                    for ( const PlayerSetup & row : setup->players )
                        if ( row.color == player.color )
                            kingdom.teamOfColor[player.color] = row.team;
            }
            kingdom.playerDifficulty = difficulty;
            // Diagnostic capture "moved:<row>,<col>:<view>": enter the screen with the hero already on
            // that one-based tile - the state this screen is rebuilt in after the settings dialog
            // or a level change once the hero has walked - then capture <view> as usual.
            if ( captureCorner.rfind( "moved:", 0 ) == 0 ) {
                const char * spec = captureCorner.c_str() + 6;
                const char * comma = std::strchr( spec, ',' );
                const char * colon = std::strchr( spec, ':' );
                if ( comma != nullptr && colon != nullptr ) {
                    heroRow = std::atoi( spec );
                    heroCol = std::atoi( comma + 1 );
                    captureCorner = colon + 1;
                }
            }
            // Diagnostic capture "...@playarmy<n>": play the first hero's player's n-th army without a
            // hero, as picking its ring would.
            if ( const size_t at = captureCorner.find( "@playarmy" ); at != std::string::npos ) {
                int32_t wanted = std::atoi( captureCorner.c_str() + at + 9 );
                for ( size_t i = 0; i < map.armies.size(); ++i ) {
                    const H4Map::ArmyStack & stack = map.armies[i];
                    if ( stack.hasHero || stack.player != startingHero.player || stack.creatures.empty() || wanted-- > 0 )
                        continue;
                    kingdom.activeArmy = i;
                    heroRow = stack.row;
                    heroCol = stack.col;
                    viewLevel = stack.level;
                    break;
                }
            }
            // Diagnostic capture "...@idle": no army played (Kingdom::noArmy), as after the player's
            // last army went into a garrison; the first hero stays on the map as one not played.
            if ( captureCorner.find( "@idle" ) != std::string::npos ) {
                kingdom.noArmy = true;
                kingdom.idlePlayer = startingHero.player;
                if ( startingHero.player < kingdom.heroes.size() ) {
                    Kingdom::HeroState nothing;
                    nothing.armyFilled = true;
                    nothing.started = true;
                    nothing.movement = 0;
                    kingdom.heroes[startingHero.player] = nothing;
                }
            }
            std::optional<engine4heroes::Point> viewCenter;
            bool restart = false;
            while ( !restart && viewLevel >= 0 && viewLevel < static_cast<int32_t>( map.levels.size() ) ) {
                const int32_t nextViewLevel = showAdventureMapLevel( map, kingdom, h4cPath, viewLevel, heroRow, heroCol, heroFacing, viewCenter );
                if ( nextViewLevel == -2 )
                    return AdventureMapResult::MainMenu;
                if ( nextViewLevel == -3 )
                    return AdventureMapResult::Quit;
                if ( nextViewLevel == -4 )
                    return AdventureMapResult::NewScenario;
                if ( nextViewLevel == -5 ) {
                    restart = true;
                    continue;
                }
                if ( nextViewLevel == -6 )
                    continue;
                if ( nextViewLevel == -7 ) {
                    // Another of the player's heroes picked in the army list. The one played until
                    // now stays where it walked to: its map hero and its army record move there,
                    // which is where the screen draws and blocks the heroes it does not play. Its
                    // state is parked and the new one's taken out.
                    // An army without a hero (kingdom.requestedArmy) is handed over the same way:
                    // its army record moves to where it stopped and its state waits in parkedArmies.
                    const std::optional<size_t> nextHero = kingdom.requestedHero;
                    const std::optional<size_t> nextArmy = kingdom.requestedArmy;
                    kingdom.requestedHero.reset();
                    kingdom.requestedArmy.reset();
                    const bool armyNow = kingdom.activeArmy.has_value() && *kingdom.activeArmy < map.armies.size();
                    // Only an army on the map can be played (not one in a garrison or a Sanctuary).
                    const bool validHero = nextHero.has_value() && *nextHero < map.heroes.size() && ( armyNow || kingdom.noArmy || *nextHero != kingdom.activeHero )
                                           && map.heroes[*nextHero].level >= 0;
                    const bool validArmy = nextArmy.has_value() && *nextArmy < map.armies.size() && !( armyNow && *nextArmy == *kingdom.activeArmy )
                                           && map.armies[*nextArmy].level >= 0;
                    if ( !validHero && !validArmy )
                        continue;
                    // Park what was played (nothing, when no army was).
                    uint8_t player = 0;
                    if ( kingdom.noArmy ) {
                        kingdom.noArmy = false;
                        player = kingdom.idlePlayer;
                    }
                    else if ( armyNow ) {
                        H4Map::ArmyStack & stack = map.armies[*kingdom.activeArmy];
                        stack.row = heroRow;
                        stack.col = heroCol;
                        player = stack.player;
                        if ( stack.creatures.empty() )
                            kingdom.parkedArmies.erase( *kingdom.activeArmy ); // it left the map: nothing to keep
                        else if ( player < kingdom.heroes.size() )
                            kingdom.parkedArmies[*kingdom.activeArmy] = kingdom.heroes[player];
                        // An army without a hero left aboard stays on the map as its ship, as a hero does.
                        if ( player < kingdom.heroes.size() && kingdom.heroes[player].aboard() && stack.level >= 0 && !stack.creatures.empty() )
                            map.ships.push_back( { heroRow, heroCol, stack.level, player, static_cast<int8_t>( kingdom.heroes[player].ship ), true } );
                    }
                    else {
                        H4Map::Hero & previous = map.heroes[kingdom.activeHero];
                        // A hero that went into a town's garrison stays off the map (level -1).
                        if ( previous.level >= 0 ) {
                            for ( H4Map::ArmyStack & stack : map.armies )
                                if ( stack.hasHero && stack.level == previous.level && stack.row == previous.row && stack.col == previous.col ) {
                                    stack.row = heroRow;
                                    stack.col = heroCol;
                                    break;
                                }
                            previous.row = heroRow;
                            previous.col = heroCol;
                        }
                        player = previous.player;
                        if ( kingdom.parked.size() < map.heroes.size() )
                            kingdom.parked.resize( map.heroes.size() );
                        if ( player < kingdom.heroes.size() )
                            kingdom.parked[kingdom.activeHero] = kingdom.heroes[player];
                        // A hero left aboard stays on the map as its ship (the army record moved with it, and
                        // the object renderer draws an army on a ship as the ship).
                        if ( player < kingdom.heroes.size() && kingdom.heroes[player].aboard() && previous.level >= 0 )
                            map.ships.push_back( { heroRow, heroCol, previous.level, player, static_cast<int8_t>( kingdom.heroes[player].ship ), true } );
                    }
                    // Take out the chosen one.
                    int32_t level = viewLevel;
                    if ( validArmy ) {
                        const H4Map::ArmyStack & stack = map.armies[*nextArmy];
                        if ( stack.player < kingdom.heroes.size() ) {
                            const auto parked = kingdom.parkedArmies.find( *nextArmy );
                            kingdom.heroes[stack.player] = parked != kingdom.parkedArmies.end() ? parked->second : Kingdom::HeroState{};
                            // Picked up aboard: its ship is its own again, off the map.
                            if ( kingdom.heroes[stack.player].aboard() )
                                map.ships.erase( std::remove_if( map.ships.begin(), map.ships.end(),
                                                                 [&stack]( const H4Map::Ship & ship ) {
                                                                     return ship.heroOnBoard && ship.level == stack.level && ship.row == stack.row && ship.col == stack.col;
                                                                 } ),
                                                 map.ships.end() );
                        }
                        kingdom.activeArmy = *nextArmy;
                        heroRow = stack.row;
                        heroCol = stack.col;
                        level = stack.level;
                    }
                    else {
                        const H4Map::Hero & chosen = map.heroes[*nextHero];
                        if ( kingdom.parked.size() < map.heroes.size() )
                            kingdom.parked.resize( map.heroes.size() );
                        if ( chosen.player < kingdom.heroes.size() )
                            kingdom.heroes[chosen.player] = kingdom.parked[*nextHero];
                        // A hero picked up aboard takes its ship off the map again: it is the hero's now.
                        if ( chosen.player < kingdom.heroes.size() && kingdom.heroes[chosen.player].aboard() )
                            map.ships.erase( std::remove_if( map.ships.begin(), map.ships.end(),
                                                             [&chosen]( const H4Map::Ship & ship ) {
                                                                 return ship.heroOnBoard && ship.level == chosen.level && ship.row == chosen.row && ship.col == chosen.col;
                                                             } ),
                                             map.ships.end() );
                        kingdom.activeArmy.reset();
                        kingdom.activeHero = *nextHero;
                        heroRow = chosen.row;
                        heroCol = chosen.col;
                        level = chosen.level;
                    }
                    heroFacing = -1;
                    // On the level shown, the view glides over; on the other, it opens on the army.
                    if ( level == viewLevel )
                        kingdom.glideToHero = true;
                    else
                        viewCenter.reset();
                    viewLevel = level;
                    continue;
                }
                viewLevel = nextViewLevel;
            }
            if ( !restart )
                return AdventureMapResult::Closed;
            seed = newGameSeed();
        }
    }

    engine4heroes::Image expandSurface( const TerrainRaster::Surface & surface )
    {
        engine4heroes::Image image( surface.width, surface.height );
        uint32_t * out = image.image();
        for ( size_t i = 0; i < surface.pixels.size(); ++i )
            out[i] = TerrainRaster::rgb565ToImagePixel( surface.pixels[i] );
        return image;
    }

    engine4heroes::Image renderTerrain16ForTesting( const std::filesystem::path & h4cPath, const int32_t level, const int32_t centerRow, const int32_t centerCol,
                                                    const int32_t width, const int32_t height, std::string & report, const uint32_t timeMs )
    {
        const H4Map::MapData map = H4Map::parseFullMap( h4cPath );
        initializePatches( map );
        if ( level < 0 || level >= static_cast<int32_t>( map.levels.size() ) || width <= 0 || height <= 0 )
            return {};

        // Centre the view on the requested tile's top vertex (one-based TileGrid -> zero-based).
        TerrainRenderer::Camera camera = TerrainRenderer::defaultCamera( map.dimension );
        camera.viewLeft = TerrainRenderer::tileTopX( camera, map.dimension, centerRow - 1, centerCol - 1 ) - width / 2;
        camera.viewTop = TerrainRenderer::tileTopY( camera, map.dimension, centerRow - 1, centerCol - 1 ) - height / 2;

        TerrainRaster::Surface surface;
        surface.resize( width, height );
        const TerrainRenderer::Stats stats = TerrainRenderer::render( surface, map, terrainPatches, level, camera );
        const ObjectRenderer::Stats objectStats = ObjectRenderer::render( surface, map, level, camera, timeMs );
        report = "tiles " + std::to_string( stats.tilesDrawn ) + ", base layers " + std::to_string( stats.layersDrawn ) + ", transitions "
                 + std::to_string( stats.transitionsDrawn ) + " (" + std::to_string( stats.scratchComposites ) + " via scratch), roads " + std::to_string( stats.roadsDrawn ) + ", stone tiles "
                 + std::to_string( stats.stoneTiles ) + ", missing resources " + std::to_string( stats.missingResources ) + ", missing transitions "
                 + std::to_string( stats.missingTransitions ) + ", objects " + std::to_string( objectStats.objectsDrawn ) + " (missing models " + std::to_string( objectStats.missingModels ) + "), animated " + std::to_string( objectStats.animated );
        return expandSurface( surface );
    }

    engine4heroes::Image renderRegionForTesting( const std::filesystem::path & h4cPath, const int32_t centerRow, const int32_t centerCol, const int32_t radius )
    {
        std::string report;
        const int32_t side = radius * 2 + 3;
        return renderTerrain16ForTesting( h4cPath, 0, centerRow, centerCol, side * tileWidth, side * tileHeight, report );
    }

    engine4heroes::Image renderSyntheticTerrainForTesting( const int16_t terrainCode, const int32_t width, const int32_t height )
    {
        if ( width <= 0 || height <= 0 )
            return {};

        // A flat, single-level map where every tile of a width x height rhombus is `terrainCode`,
        // with no boundary records, drawn through the real pipeline.
        H4Map::MapData map;
        map.dimension = static_cast<uint16_t>( std::max( width, height ) );
        map.numLevels = 1;
        map.mapSeed = 0;
        map.levels.emplace_back( map.dimension + 2 );
        map.vertices.emplace_back( 0 ); // no vertices: every corner flat at neutral light
        for ( int32_t row = 1; row <= width; ++row ) {
            for ( int32_t col = 1; col <= height; ++col ) {
                H4Map::Tile & tile = map.levels[0].at( row, col );
                tile.exists = true;
                tile.terrainCode = terrainCode;
            }
        }

        // Patch blocks covering exactly the rhombus (rows 0..width-1, columns 0..height-1).
        std::vector<std::pair<int, int>> spans( static_cast<size_t>( ( width + 3 ) / 4 ), { 0, ( height + 3 ) / 4 } );
        terrainPatches.build( map.mapSeed, spans, 1 );

        TerrainRenderer::Camera camera = TerrainRenderer::defaultCamera( map.dimension );
        camera.viewLeft = TerrainRenderer::tileTopX( camera, map.dimension, width - 1, 0 ) - tileHalfWidth;
        camera.viewTop = TerrainRenderer::tileTopY( camera, map.dimension, 0, 0 );
        TerrainRaster::Surface surface;
        surface.resize( ( width + height ) * tileHalfWidth, ( width + height ) * tileHalfHeight );
        TerrainRenderer::render( surface, map, terrainPatches, 0, camera );
        return expandSurface( surface );
    }
}

namespace Game
{
    void benchTerrainRender( const std::filesystem::path & h4cPath, const TerrainRenderer::Camera & camera, const int32_t width, const int32_t height )
    {
        const H4Map::MapData map = H4Map::parseFullMap( h4cPath );
        initializePatches( map );
        TerrainRaster::Surface surface;
        surface.resize( width, height );
        TerrainRenderer::render( surface, map, terrainPatches, 0, camera ); // load resources first
        constexpr int iterations = 10;
        const auto start = std::chrono::steady_clock::now();
        for ( int i = 0; i < iterations; ++i )
            TerrainRenderer::render( surface, map, terrainPatches, 0, camera );
        const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - start ).count() / iterations;
        std::cout << "terrain pass: " << ms << " ms average over " << iterations << " renders" << std::endl;
    }
}

namespace Game
{
    bool checkTerrainCache( const std::filesystem::path & h4cPath, const int32_t width, const int32_t height )
    {
        const H4Map::MapData map = H4Map::parseFullMap( h4cPath );
        initializePatches( map );
        const TerrainRenderer::Camera origin = TerrainRenderer::defaultCamera( map.dimension );
        TerrainRenderer::ChunkCache cache( map, terrainPatches, 0, origin );

        // A sweep of views across the map at deliberately unaligned offsets.
        int32_t checked = 0, mismatched = 0;
        const int32_t n = map.dimension;
        for ( int32_t i = 0; i < 12; ++i ) {
            const int32_t x = ( n * ( 3 + 7 * i ) ) / 97 % n;
            const int32_t y = ( n * ( 11 + 5 * i ) ) / 89 % n;
            TerrainRenderer::Camera camera = origin;
            camera.viewLeft = TerrainRenderer::tileTopX( origin, n, x, y ) - width / 2 + i * 37 - 200;
            camera.viewTop = TerrainRenderer::tileTopY( origin, n, x, y ) - height / 2 + i * 13 - 100;
            TerrainRaster::Surface full, pieced;
            full.resize( width, height );
            pieced.resize( width, height );
            TerrainRenderer::render( full, map, terrainPatches, 0, camera );
            cache.compose( pieced, camera );
            ++checked;
            if ( full.pixels != pieced.pixels ) {
                ++mismatched;
                size_t diff = 0;
                std::map<int32_t, int32_t> byRowInPiece; // map-space y % 256, bucketed by 16
                size_t pieceWasBlack = 0;
                std::array<size_t, 4> deltaHistogram{};
                for ( size_t p = 0; p < full.pixels.size(); ++p ) {
                    if ( full.pixels[p] == pieced.pixels[p] )
                        continue;
                    ++diff;
                    {
                        const uint16_t a = full.pixels[p], b = pieced.pixels[p];
                        const int32_t dr = std::abs( ( a >> 11 ) - ( b >> 11 ) ) * 8, dg = std::abs( ( ( a >> 5 ) & 63 ) - ( ( b >> 5 ) & 63 ) ) * 4,
                                      db = std::abs( ( a & 31 ) - ( b & 31 ) ) * 8;
                        const int32_t d = std::max( dr, std::max( dg, db ) );
                        ++deltaHistogram[d < 8 ? 0 : d < 24 ? 1 : d < 64 ? 2 : 3];
                    }
                    const int32_t mapY = static_cast<int32_t>( p / static_cast<size_t>( width ) ) + camera.viewTop;
                    ++byRowInPiece[( ( mapY % 256 ) + 256 ) % 256 / 16 * 16];
                    pieceWasBlack += pieced.pixels[p] == 0;
                }
                std::cout << "  rows-in-piece:";
                for ( const auto & [row, count] : byRowInPiece )
                    std::cout << " " << row << ":" << count;
                std::cout << "  (piece pixel black in " << pieceWasBlack << ")  colour delta <8: " << deltaHistogram[0] << ", 8-23: " << deltaHistogram[1] << ", 24-63: " << deltaHistogram[2] << ", 64+: " << deltaHistogram[3] << std::endl;
                std::cout << "view " << i << " at " << camera.viewLeft << "," << camera.viewTop << ": " << diff << " pixels differ" << std::endl;
            }
        }
        std::cout << "views checked " << checked << ", identical " << checked - mismatched << ", pieces cached " << cache.size() << std::endl;

        // Cost of a pan step: view moved by 8 px, pieces mostly cached.
        TerrainRenderer::Camera camera = origin;
        camera.viewLeft = TerrainRenderer::tileTopX( origin, n, n / 2, n / 2 ) - width / 2;
        camera.viewTop = TerrainRenderer::tileTopY( origin, n, n / 2, n / 2 ) - height / 2;
        TerrainRaster::Surface view;
        view.resize( width, height );
        cache.compose( view, camera );
        constexpr int steps = 200;
        int32_t rendered = 0;
        const auto start = std::chrono::steady_clock::now();
        for ( int s = 0; s < steps; ++s ) {
            camera.viewLeft += 8;
            rendered += cache.compose( view, camera );
        }
        const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - start ).count() / steps;
        std::cout << "pan step (8 px): " << ms << " ms average over " << steps << " steps, " << rendered << " new pieces rendered" << std::endl;

        // Animation by changed rectangles only (what the map screen does between camera moves)
        // must end exactly where a full redraw at the final time does.
        const ObjectRenderer::Scene scene = ObjectRenderer::prepare( map, 0 );
        TerrainRaster::Surface patched = view;
        ObjectRenderer::render( patched, scene, camera, 1000 );
        std::vector<TerrainRaster::ClipRect> rects;
        size_t rectCount = 0;
        const auto patchStart = std::chrono::steady_clock::now();
        for ( uint32_t t = 1020; t <= 3000; t += 20 ) {
            rects.clear();
            scene.changedRects( camera, width, height, t - 20, t, rects );
            rectCount += rects.size();
            for ( const TerrainRaster::ClipRect & r : rects ) {
                for ( int32_t y = r.top; y < r.bottom; ++y )
                    std::copy_n( view.pixels.data() + static_cast<size_t>( y ) * width + r.left, r.right - r.left,
                                 patched.pixels.data() + static_cast<size_t>( y ) * width + r.left );
                ObjectRenderer::render( patched, scene, camera, t, r );
            }
        }
        const double patchMs = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - patchStart ).count() / 100;
        TerrainRaster::Surface fresh = view;
        ObjectRenderer::render( fresh, scene, camera, 3000 );
        const bool patchedOk = fresh.pixels == patched.pixels;
        std::cout << "animation by changed rects over 100 ticks: " << ( patchedOk ? "identical" : "DIFFERENT" ) << " to a full redraw, " << rectCount
                  << " rects, " << patchMs << " ms per tick" << std::endl;
        return mismatched == 0 && patchedOk;
    }
}

namespace Game
{
    void setAdventureCapture( const std::string & corner, const std::string & path, const int32_t ticks )
    {
        captureCorner = corner;
        capturePath = path;
        captureTicks = ticks;
    }

    void printFrameInfo( const int32_t width, const int32_t height )
    {
        const AdventureFrame frame = loadAdventureFrame( width, height );
        std::cout << width << "x" << height << ": pieces " << frame.pieces.size() << ", map opening " << frame.viewport.x << "," << frame.viewport.y << " "
                  << frame.viewport.width << "x" << frame.viewport.height << ", visible core " << frame.core.x << "," << frame.core.y << " " << frame.core.width << "x" << frame.core.height << ", panel regions "
                  << frame.regions.size() << std::endl;
        for ( const engine4heroes::Rect & r : frame.regions )
            std::cout << "    region " << r.x << "," << r.y << " " << r.width << "x" << r.height << std::endl;
        // The whole area the pieces leave free, and a coarse map of it: '.' free, '#' covered.
        std::vector<uint8_t> covered( static_cast<size_t>( width ) * static_cast<size_t>( height ), 0 );
        for ( const engine4heroes::Sprite & piece : frame.pieces ) {
            for ( int32_t y = std::max( piece.y(), 0 ); y < std::min( piece.y() + piece.height(), height ); ++y )
                for ( int32_t x = std::max( piece.x(), 0 ); x < std::min( piece.x() + piece.width(), width ); ++x )
                    covered[static_cast<size_t>( y ) * width + x] = 1;
        }
        int32_t left = width, top = height, right = 0, bottom = 0;
        for ( int32_t y = 0; y < height; ++y ) {
            for ( int32_t x = 0; x < width; ++x ) {
                if ( covered[static_cast<size_t>( y ) * width + x] )
                    continue;
                left = std::min( left, x );
                right = std::max( right, x + 1 );
                top = std::min( top, y );
                bottom = std::max( bottom, y + 1 );
            }
        }
        std::cout << "  free area bounds " << left << "," << top << " " << right - left << "x" << bottom - top << std::endl;
        const int32_t stepX = std::max( 1, width / 78 ), stepY = std::max( 1, height / 40 );
        for ( int32_t y = 0; y < height; y += stepY ) {
            std::string row;
            for ( int32_t x = 0; x < width; x += stepX )
                row += covered[static_cast<size_t>( y ) * width + x] ? '#' : '.';
            std::cout << "  " << row << std::endl;
        }
        // The same, by OPAQUE PIXELS instead of piece rectangles: the ornate bands have large
        // transparent regions that the original fills with the map, so this is the real opening.
        std::vector<uint8_t> opaque( static_cast<size_t>( width ) * static_cast<size_t>( height ), 0 );
        for ( const engine4heroes::Sprite & piece : frame.pieces ) {
            for ( int32_t y = std::max( piece.y(), 0 ); y < std::min( piece.y() + piece.height(), height ); ++y ) {
                const uint32_t * pixels = piece.image() + static_cast<size_t>( y - piece.y() ) * static_cast<size_t>( piece.width() );
                for ( int32_t x = std::max( piece.x(), 0 ); x < std::min( piece.x() + piece.width(), width ); ++x ) {
                    if ( ( pixels[x - piece.x()] >> 24 ) != 0 )
                        opaque[static_cast<size_t>( y ) * width + x] = 1;
                }
            }
        }
        int32_t oLeft = width, oTop = height, oRight = 0, oBottom = 0;
        for ( int32_t y = 0; y < height; ++y ) {
            for ( int32_t x = 0; x < width; ++x ) {
                if ( opaque[static_cast<size_t>( y ) * width + x] )
                    continue;
                oLeft = std::min( oLeft, x );
                oRight = std::max( oRight, x + 1 );
                oTop = std::min( oTop, y );
                oBottom = std::max( oBottom, y + 1 );
            }
        }
        std::cout << "  transparent-aware free bounds " << oLeft << "," << oTop << " " << oRight - oLeft << "x" << oBottom - oTop << std::endl;
        for ( int32_t y = 0; y < height; y += stepY ) {
            std::string row;
            for ( int32_t x = 0; x < width; x += stepX )
                row += opaque[static_cast<size_t>( y ) * width + x] ? '#' : '.';
            std::cout << "  " << row << std::endl;
        }
    }
}

namespace Game
{
    bool shotCreaturePreview( const std::string & keyword, const std::string & path )
    {
        int32_t creature = -1;
        for ( int32_t id = 0; id <= 83; ++id )
            if ( AdvActor::creatureKeyword( id ) == keyword )
                creature = id;
        if ( creature < 0 )
            return false;
        CreaturePreview preview;
        preview.build( creature, { 0, 0, 171, 171 } );
        engine4heroes::Image canvas( 171, 171 );
        canvas.fill( 0xFF000000u );
        preview.draw( canvas, true );
        engine4heroes::save( canvas, path );
        return true;
    }

    CreatureBoxPainter creaturePreviewPainter( const int32_t creature )
    {
        return creatureBoxPainter( creature );
    }

    CreatureBoxPainter creaturePreviewPainterOn( const int32_t creature, engine4heroes::Image & target )
    {
        auto preview = std::make_shared<CreaturePreview>();
        return [preview, creature, &target]( const int32_t, const engine4heroes::Rect & area, const bool force ) {
            if ( preview->creature() != creature || preview->box().x != area.x || preview->box().y != area.y )
                preview->build( creature, area );
            return preview->draw( target, force );
        };
    }

    const std::vector<const char *> & creatureAbilityKeywords( const int32_t creature )
    {
        return creatureAbilities( creature );
    }
}

namespace Game
{
    bool checkPath( const H4Map::MapData & map, const int32_t level, const int32_t fromRow, const int32_t fromCol, const int32_t toRow, const int32_t toCol )
    {
        if ( level < 0 || static_cast<size_t>( level ) >= map.levels.size() )
            return false;
        buildBridgeGrid( map, level );
        std::unordered_set<TileCoord, TileCoordHash> occupied;
        std::unordered_set<TileCoord, TileCoordHash> objectBlocked;
        for ( const H4Map::PlacedObject & object : map.objects ) {
            if ( object.level != level || object.majorType == "bridge" )
                continue;
            const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
            if ( model == nullptr )
                continue;
            for ( int32_t dx = 0; dx < model->footprintHeight; ++dx )
                for ( int32_t dy = 0; dy < model->footprintWidth; ++dy )
                    if ( model->blocksCell( dx, dy ) ) {
                        occupied.insert( TileCoord{ object.row + 1 + dx, object.col + 1 + dy } );
                        objectBlocked.insert( TileCoord{ object.row + 1 + dx, object.col + 1 + dy } );
                    }
        }
        for ( const H4Map::ArmyStack & army : map.armies )
            if ( army.level == level )
                occupied.insert( TileCoord{ army.row, army.col } );
        occupied.erase( TileCoord{ fromRow, fromCol } );
        const TileCoord start{ fromRow, fromCol, standingPlane( map, level, fromRow, fromCol ) };
        const std::vector<TileCoord> path = findPath( map, level, start, TileCoord{ toRow, toCol }, occupied, objectBlocked );
        std::cout << "path " << fromRow << "," << fromCol << " (plane " << static_cast<int>( start.plane ) << ") -> " << toRow << "," << toCol << ": "
                  << path.size() << " steps" << std::endl;
        for ( const TileCoord & step : path ) {
            const H4Map::Tile & tile = map.levels[static_cast<size_t>( level )].at( step.row, step.col );
            const BridgeTile * bridge = bridgeTile( level, step.row, step.col );
            std::cout << "  " << step.row << "," << step.col << " plane " << static_cast<int>( step.plane ) << " terrain " << ( tile.terrainCode & 0x1F )
                      << ( isLandTerrain( tile ) ? " land" : " water" );
            if ( bridge != nullptr && bridge->deck != 0 )
                std::cout << " deck" << ( bridge->ramp != 0 ? " ramp" : "" ) << ( bridge->groundBlocked != 0 ? " ground-blocked" : "" ) << " height "
                          << bridge->deckHeight;
            std::cout << std::endl;
        }
        return !path.empty();
    }

    void previewObjectDialogs()
    {
        engine4heroes::drawMainMenuScreen();
        std::vector<TeleportDestination> destinations{ { "Portal 1", { 10, 12 } }, { "Portal 2", { 40, 30 } }, { "Portal 3", { 25, 50 } }, { "Portal 4", { 5, 5 } } };
        engine4heroes::Image map( 58, 58 );
        map.fill( 0xFF3A6B2Au );
        setObjectDialogPreview( "teleporter-dialog-preview.png" );
        showTeleporterDialog( "Portal", "Stepping through the Portal, you feel your body magically drawn to a far off place.", destinations, engine4heroes::Sprite( map ) );
        // Redirect (B10f): the caravan, then the town.
        setObjectDialogPreview( "redirect-caravan-dialog-preview.png" );
        showCaravanView( "Redirect Caravans for Exeter.", "", { { "Pikeman Barracks", "Exeter", 49, 12, 3, false, 0, true }, { "Dragon Cave", "Exeter", 6, 2, 0, false, 0, true },
                                                                 { "Graveyard", "Exeter", 53, 20, 0, true, 0, true } }, true );
        setObjectDialogPreview( "redirect-town-dialog-preview.png" );
        showTeleporterDialog( "Redirect Caravan", "Choose the town the 12 pikemen should go to instead.", { { "Radiant: 2 days", { 30, 20 } }, { "Providence: 5 days", { 8, 44 } } },
                              engine4heroes::Sprite( map ), true );
        const auto offersOf = []( const std::vector<int32_t> & skills, const int32_t size ) {
            std::vector<TeacherOffer> offers;
            for ( const int32_t skill : skills )
                offers.push_back( { skillIconSprite( skill, 0, size ), skillDisplayName( skill, 0 ) } );
            return offers;
        };
        setObjectDialogPreview( "university-dialog-preview.png" );
        showTeacherDialog( "magic_university", "Magic University", adventureObjectText( "school", "magic_university", "Initial" ), offersOf( { 21, 23, 30, 32 }, 82 ), "2000" );
        setObjectDialogPreview( "school-dialog-preview.png" );
        showTeacherDialog( "school_of_magic", "School of Magic", adventureObjectText( "school", "school_of_magic", "Initial" ), offersOf( { 4, 7 }, 52 ), "2000" );
        setObjectDialogPreview( "guild-dialog-preview.png" );
        showTeacherDialog( "war_institute", "Veteran's Guild", adventureObjectText( "school", "war_institute", "Initial" ), {}, "2000" );
        setObjectDialogPreview( "hut-dialog-preview.png" );
        showTeacherDialog( "beastmaster", "Beastmaster's Hut", adventureObjectText( "school", "beastmasters_hut", "Initial" ), offersOf( { 0 }, 82 ), "" );
        std::vector<TeacherOffer> altar{ { skillIconSprite( 1, 2, 82 ), skillDisplayName( 1, 2 ) } };
        setObjectDialogPreview( "altar-dialog-preview.png" );
        showTeacherDialog( "altars", "Altar of Combat", adventureObjectText( "teacher", "trainer", "Initial" ), altar, "" );
        std::array<int32_t, H4Map::MATERIAL_COUNT> owned{ 12500, 20, 15, 4, 6, 3, 9 };
        setObjectDialogPreview( "marketplace-dialog-preview.png" );
        showMarketplaceDialog( "Trading Post", Town::stringsText( "trading_post.misc" ), owned, 2 );
        setObjectDialogPreview( "caravan-hub-dialog-preview.png" );
        showCaravanHub( "order" );
        {
            TownContext caravanContext;
            caravanContext.materials = &owned;
            caravanContext.caravanSources = []() {
                return std::vector<CaravanSource>{ { "Griffin Tower", 52, 5, 2 }, { "Imp Cache", 33, 0, 1 }, { "Hovel", 47, 22, 3 }, { "Thatched Hut", 18, 14, 4 },
                                                   { "Crypt", 63, 8, 6 } };
            };
            setObjectDialogPreview( "caravan-create-dialog-preview.png" );
            showCaravanCreate( "order", "Providence", caravanContext );
            setObjectDialogPreview( "caravan-view-dialog-preview.png" );
            showCaravanView( "View Caravans", "", { { "Griffin Tower", "Providence", 52, 5, 2, false, 0, true }, { "Hovel", "Providence", 47, 22, 0, true, 0, true },
                                                    { "", "Providence", 63, 8, 0, false, 1, false }, { "Crypt", "Providence", 63, 8, 6, false, 0, true } } );
            setObjectDialogPreview( "caravan-view-one-dialog-preview.png" );
            showCaravanView( "View Caravans for Radiant.", "", { { "Squire's Guild", "Radiant", 18, 21, 2, false, 1, true } } );
        }
        setObjectDialogPreview( "town-marketplace-dialog-preview.png" );
        showMarketplaceDialog( Town::stringsText( "market_place.misc" ), Town::stringsText( "market_place_intro.misc" ), owned, 3 );
        {
            KingdomOverview overview;
            const auto idOf = []( const char * keyword ) {
                const Town::CreatureInfo * info = Town::creatureInfo( keyword );
                return info != nullptr ? info->id : -1;
            };
            const std::array<std::pair<const char *, const char *>, 4> sample{ { { "life", "grass" }, { "order", "snow" }, { "death", "dirt" }, { "nature", "swamp" } } };
            for ( size_t i = 0; i < sample.size(); ++i ) {
                KingdomOverviewTown town;
                town.entry.faction = sample[i].first;
                town.entry.terrain = sample[i].second;
                town.gold = i == 0 ? 1000 : 500;
                town.garrison[0] = { false, idOf( "squire" ), 14, -1, {} };
                town.garrison[2] = { false, idOf( "crossbowman" ), 9, -1, {} };
                town.forHire = { { idOf( "squire" ), 10 }, { idOf( "crossbowman" ), 7 }, { idOf( "pikeman" ), 4 } };
                if ( i == 1 )
                    town.forHire = { { idOf( "squire" ), 10 }, { idOf( "crossbowman" ), 7 }, { idOf( "pikeman" ), 4 }, { -1, -1 }, { -1, -1 }, { idOf( "pikeman" ), 3 } };
                overview.towns.push_back( town );
            }
            for ( size_t i = 0; i < 6; ++i ) {
                KingdomOverviewArmy army;
                army.leaderCreature = idOf( i % 2 == 0 ? "squire" : "pikeman" );
                army.slots[0] = { false, army.leaderCreature, 12 + static_cast<int32_t>( i ), -1, {} };
                army.slots[3] = { false, idOf( "crossbowman" ), 5, -1, {} };
                army.movement = 1500 - static_cast<int32_t>( i ) * 250;
                army.strength = 400 * static_cast<int32_t>( i + 1 );
                army.mapMarker = { 10 + static_cast<int32_t>( i ) * 7, 20 };
                overview.armies.push_back( army );
            }
            for ( size_t i = 0; i < 6; ++i ) {
                KingdomOverviewHero hero;
                hero.name = i == 0 ? "Sample Knight" : "Hero " + std::to_string( i + 1 );
                // Tactics with Offense, Combat (toughness) with Melee, Nobility with Estates; then Life.
                hero.skills = { { 0, 2 }, { 1, 1 }, { 3, 0 }, { 4, 3 }, { 9, 1 }, { 10, 0 }, { 12, 2 }, { 18, 0 }, { 21, 1 } };
                hero.damage = "17-26";
                hero.health = "110";
                hero.spellPoints = "20";
                hero.experience = "1,250";
                hero.speed = "6";
                hero.movement = "15\n(15)";
                hero.biography = "A sample biography.";
                overview.heroes.push_back( hero );
            }
            overview.skillIcon = []( const int32_t skill, const int32_t mastery ) -> const engine4heroes::Sprite * {
                static std::map<std::pair<int32_t, int32_t>, engine4heroes::Sprite> icons;
                auto found = icons.find( { skill, mastery } );
                if ( found == icons.end() )
                    found = icons.emplace( std::make_pair( skill, mastery ), skillIconSprite( skill, mastery, 52 ) ).first;
                return &found->second;
            };
            overview.earned = { 32000, 4, 4, 1, 0, 0, 1 };
            overview.owned = owned;
            setObjectDialogPreview( "kingdom-overview-preview.png" );
            showKingdomOverview( overview );
        }
        {
            // The spell book on the adventure map: Mana, Pathfinding, Endurance and Town Gate castable.
            SpellBookView book;
            book.spellPoints = 14;
            book.maxSpellPoints = 20;
            book.title = []( const std::string & item ) { return interfaceHelp( "spellbook", item ).first; };
            for ( const int32_t spell : { 0x4C, 0x6C, 0x84, 0xB5, 0x37 } ) {
                const Spells::Info & info = Spells::info( spell );
                book.spells.push_back( { spell, info.cost, fillText( info.spellBookText, { { "Spell_Name", info.name }, { "Spell_name", info.name }, { "power", "25" } } ),
                                         spell != 0x37 } );
            }
            setObjectDialogPreview( "spell-book-preview.png" );
            showSpellBook( book );
        }
        {
            // Scenario Information: a map's texts, four players on two teams.
            ScenarioInformation information;
            information.name = "A Sample Scenario";
            information.description = "Two kingdoms share a valley. Their old alliance is fraying, and the creatures of the hills grow bolder every week.";
            information.victory = Town::stringsText( "default_victory_condition" );
            information.loss = Town::stringsText( "default_loss_condition" );
            information.mapDifficulty = 2;
            information.playerDifficulty = 1;
            information.players = { { 0, 0 }, { 1, 1 }, { 2, 0 }, { 5, 1 } };
            setObjectDialogPreview( "scenario-information-preview.png" );
            showScenarioInformation( information );
        }
        TownArmy army{};
        army[0] = { true, -1, 0, 0 };
        army[1] = { false, 0, 12, -1 };
        army[2] = { false, 1, 5, -1 };
        const engine4heroes::Sprite face52 = heroPortrait52( "knight_1" ), face82 = heroPortrait52( "knight_1", 82 );
        int32_t gold = 12500;
        setObjectDialogPreview( "blacksmith-dialog-preview.png" );
        showBlacksmithDialog( adventureObjectText( "blacksmith", "", "name" ),
                              { "artifacts.weapons.Axe", "artifacts.weapons.LongSword", "artifacts.armor.Chain Mail", "artifacts.shields.Shield" },
                              { "artifacts.potions.Potion of Luck", "artifacts.potions.Potion of Healing", "artifacts.potions.Holy Water", "artifacts.potions.Vial of Acid",
                                "artifacts.potions.Potion of Mana" },
                              gold, army, [&]( int32_t ) { return &face52; }, [&]( int32_t ) { return &face82; }, {} );
        // The town's shop (Haven's stock, the army at the gate in the second row).
        setObjectDialogPreview( "town-blacksmith-dialog-preview.png" );
        showBlacksmithDialog( "Blacksmith", { "artifacts.armor.Plate Mail", "artifacts.weapons.LongSword" },
                              { "artifacts.potions.Potion of Restoration", "artifacts.potions.Holy Water", "artifacts.potions.Potion of Healing",
                                "artifacts.potions.Potion of Mirth", "artifacts.potions.Potion of Precognition" },
                              gold, army, [&]( int32_t ) { return &face52; }, [&]( int32_t ) { return &face82; }, {}, &army, "life" );
        // The Undead Transformer over two rows.
        {
            TownArmy below = army;
            setObjectDialogPreview( "undead-transformer-dialog-preview.png" );
            showUndeadTransformer( army, true, &below, true, [&]( int32_t ) { return &face52; } );
        }
        // The creature portal's recruit dialog: a Preserve with the portal built and 1000 points.
        {
            H4Map::PlacedObject preserve;
            preserve.name = "castle.preserve";
            preserve.owner = 0;
            preserve.townCustomBuildings = true;
            preserve.townBuilt = Town::bit( Town::FORT ) | Town::bit( Town::CREATURE_PORTAL );
            uint32_t seed = 1;
            Town::initializeTown( preserve, seed );
            preserve.townPortalPoints = 1000;
            Materials plenty{ 50000, 50, 50, 50, 50, 50, 50 };
            setObjectDialogPreview( "creature-portal-dialog-preview.png" );
            recruitFromCreaturePortal( preserve, plenty );
        }
        // The town's Mana Vortex: one row, then with an army at the gate.
        {
            TownArmy heroes{};
            heroes[0] = army[0];
            heroes[3] = army[0];
            int32_t row = -1, slot = -1;
            const auto gain = []( const TownArmySlot & ) { return 15; };
            setObjectDialogPreview( "mana-vortex-dialog-preview.png" );
            showManaVortexDialog( "Mana Vortex", Town::stringsText( "mana_vortex.initial.town" ), heroes, nullptr, [&]( int32_t ) { return &face52; }, gain, row, slot );
            setObjectDialogPreview( "mana-vortex-two-rows-dialog-preview.png" );
            showManaVortexDialog( "Mana Vortex", Town::stringsText( "mana_vortex.initial.town" ), heroes, &heroes, [&]( int32_t ) { return &face52; }, gain, row, slot );
        }
        // The town's University with no hero in town (as the user's heroes4.exe screenshot), then over
        // two rows of heroes with a course the first can learn.
        {
            const TownArmy none{};
            TeacherHeroes rows{ &none, nullptr, [&]( int32_t ) { return &face52; }, -1, -1, []( int32_t ) { return 0; } };
            setObjectDialogPreview( "town-university-dialog-preview.png" );
            showTeacherDialog( "magic_university", "University", "", offersOf( { 15, 18, 20, 27 }, 82 ), "2000",
                               []( int32_t ) { return objectTextFor( "school", "", "university_no_heroes" ); }, &rows );
            TownArmy heroes{};
            heroes[0] = army[0];
            heroes[1] = army[0];
            TeacherHeroes two{ &heroes, &heroes, [&]( int32_t ) { return &face52; }, 0, 0, []( int32_t offer ) { return offer == 0 ? 2000 : 0; } };
            setObjectDialogPreview( "town-university-heroes-dialog-preview.png" );
            showTeacherDialog( "magic_university", "University", "", offersOf( { 15, 18, 20, 27 }, 82 ), "2000",
                               []( int32_t ) { return objectTextFor( "school", "", "university_legal_skill" ); }, &two );
        }
        uint32_t lcg = 12345;
        setObjectDialogPreview( "tavern-dialog-preview.png" );
        runHireHeroDialog( adventureObjectText( "tavern", "", "name" ), hireHeroClasses( -1, {}, 0 ), 2500, lcg );
        setObjectDialogPreview( "tavern-order-dialog-preview.png" );
        runHireHeroDialog( "Tavern", hireHeroClasses( 1, {}, 0 ), 1000, lcg );
        setObjectDialogPreview( "sanctuary-dialog-preview.png" );
        showSanctuaryDialog( adventureObjectText( "sanctuary", "", "name" ), adventureObjectText( "sanctuary", "", "Initial" ), true );
        setObjectDialogPreview( "sea-sanctuary-denied-dialog-preview.png" );
        showSanctuaryDialog( adventureObjectText( "port", "", "name" ), adventureObjectText( "port", "", "Denied" ), false );
    }
}
