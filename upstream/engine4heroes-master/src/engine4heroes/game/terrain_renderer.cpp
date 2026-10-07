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

#include "terrain_renderer.h"

#include <algorithm>

#include "h4c_map_data.h"
#include "terrain_assets.h"
#include "terrain_patches.h"

namespace
{
    // heroes4.exe's scratch tiles are statics, created zero-filled and never cleared, so pixels a
    // composite leaves transparent show whatever the previous composite left (ADVENTURE_MAP.md 42). The
    // game's result there therefore depends on its redraw history; we start every render() from
    // the zero-filled state the game has at start-up, so a view (or cached piece) always looks the
    // same.
    TerrainRaster::Scratch transitionScratch; // FUN_0078A400 path 2
    TerrainRaster::Scratch roadScratch; // DAT_00AD3E40
    TerrainRaster::Scratch roadTemp; // DAT_00AD3F60

    struct TileContext
    {
        TerrainRaster::Surface & surface;
        const TerrainRaster::ClipRect & clip;
        const TerrainPatches::Grid & patches;
        int32_t level;
        int32_t x;
        int32_t y;
        int32_t posX;
        int32_t posY;
        const TerrainRaster::Corners & corners;
        TerrainRenderer::Stats & stats;
    };

    // FUN_0078AD80: the frame of `type`'s art that patch block `block` contributes to tile (x, y).
    bool resolveLayer( const TileContext & t, const TerrainPatches::Block & block, const int32_t type, const int32_t variant,
                       const TerrainAssets::TerrainResource *& resource, TerrainRaster::Frame & frame )
    {
        const int32_t pick = type >= 0 && type < 19 && variant >= 0 && variant < 2 ? static_cast<int32_t>( block.picks[type][variant] ) : 0;
        resource = TerrainAssets::terrainResource( type, variant, pick );
        if ( resource == nullptr ) {
            ++t.stats.missingResources;
            return false;
        }
        frame = resource->frame( TerrainPatches::Grid::frame( block, t.x, t.y, type ) );
        return frame.data != nullptr;
    }

    // The block a fixed-offset terrain (types 12-14) draws from: FUN_004F5030(pos, 4).
    const TerrainPatches::Block * fixedBlock( const TileContext & t )
    {
        const int32_t index = t.patches.index( t.x / 4, t.y / 4, t.level );
        return index < 0 ? nullptr : &t.patches.blocks()[static_cast<size_t>( index )];
    }

    // FUN_0078A0B0 step 1: the tile's own terrain, once per patch layer (or once for fixed types).
    void drawBase( const TileContext & t, const int32_t type, const int32_t variant )
    {
        const auto draw = [&t, type, variant]( const TerrainPatches::Block & block ) {
            const TerrainAssets::TerrainResource * resource = nullptr;
            TerrainRaster::Frame frame;
            if ( !resolveLayer( t, block, type, variant, resource, frame ) )
                return;
            TerrainRaster::drawTile( t.surface, t.clip, frame, resource->palette.data(), t.posX, t.posY, t.corners, TerrainRaster::Mask::None, nullptr );
            ++t.stats.layersDrawn;
        };

        if ( TerrainAssets::isFixedTerrain( type ) ) {
            if ( const TerrainPatches::Block * block = fixedBlock( t ) )
                draw( *block );
            return;
        }
        for ( const int index : t.patches.layers( t.x, t.y, t.level ) )
            draw( t.patches.blocks()[static_cast<size_t>( index )] );
    }

    // FUN_0078A400: one saved transition code, through whichever of the game's three paths applies.
    void drawTransition( const TileContext & t, const H4Map::Boundary & boundary )
    {
        // Section 30c: the boundary record is the serialized transition code - `variation` is the
        // saved (random) category, `direction` the shape descriptor.
        const TerrainAssets::TransitionSet * set = TerrainAssets::transitionCategory( boundary.variation );
        if ( set == nullptr || boundary.direction >= set->entries.size() ) {
            ++t.stats.missingTransitions;
            return;
        }
        const TerrainAssets::TransitionEntry & entry = set->entries[boundary.direction];
        const int32_t type = boundary.code & 0xFF;
        const int32_t variant = ( boundary.code >> 8 ) & 1;
        const TerrainRaster::Mask mask = entry.kind == 1 ? TerrainRaster::Mask::Stencil : TerrainRaster::Mask::Alpha;
        const std::vector<int> & layers = t.patches.layers( t.x, t.y, t.level );

        // Path 1: the neighbour is a fixed-offset terrain - one masked draw.
        if ( TerrainAssets::isFixedTerrain( type ) ) {
            const TerrainPatches::Block * block = fixedBlock( t );
            const TerrainAssets::TerrainResource * resource = nullptr;
            TerrainRaster::Frame frame;
            if ( block != nullptr && resolveLayer( t, *block, type, variant, resource, frame ) ) {
                TerrainRaster::drawTile( t.surface, t.clip, frame, resource->palette.data(), t.posX, t.posY, t.corners, mask, entry.blob.data() );
                ++t.stats.transitionsDrawn;
            }
            return;
        }

        // Path 2: an alpha mask over a tile built from several patch layers - composite the
        // neighbour's layers unlit into the scratch tile first, then blend that once.
        if ( entry.kind == 4 && layers.size() > 1 ) {
            TerrainRaster::Scratch & scratch = transitionScratch;
            const int32_t columnFrom = std::max( t.clip.left - t.posX, 0 );
            const int32_t columnTo = std::min( t.clip.right - t.posX, 64 );
            for ( const int index : layers ) {
                const TerrainAssets::TerrainResource * resource = nullptr;
                TerrainRaster::Frame frame;
                if ( resolveLayer( t, t.patches.blocks()[static_cast<size_t>( index )], type, variant, resource, frame ) )
                    TerrainRaster::copyToScratch( scratch, frame, resource->palette.data(), columnFrom, columnTo );
            }
            TerrainRaster::drawScratchAlpha( t.surface, t.clip, scratch, t.posX, t.posY, t.corners, entry.blob.data() );
            ++t.stats.transitionsDrawn;
            ++t.stats.scratchComposites;
            return;
        }

        // Path 3: each of this tile's patch layers, in the neighbour's art, through the mask.
        for ( const int index : layers ) {
            const TerrainAssets::TerrainResource * resource = nullptr;
            TerrainRaster::Frame frame;
            if ( resolveLayer( t, t.patches.blocks()[static_cast<size_t>( index )], type, variant, resource, frame ) )
                TerrainRaster::drawTile( t.surface, t.clip, frame, resource->palette.data(), t.posX, t.posY, t.corners, mask, entry.blob.data() );
        }
        ++t.stats.transitionsDrawn;
    }

    // FUN_0078AED0: road type `roadType`'s art for patch block `block` at this tile. Roads always
    // use the block's own offsets and its road pick (record +0x00, Block::roads).
    bool resolveRoad( const TileContext & t, const TerrainPatches::Block & block, const int32_t roadType, const TerrainAssets::TerrainResource *& resource,
                      TerrainRaster::Frame & frame )
    {
        if ( roadType < 1 || roadType > 3 )
            return false;
        resource = TerrainAssets::roadResource( roadType, static_cast<int32_t>( block.roads[static_cast<size_t>( roadType - 1 )] ) );
        if ( resource == nullptr ) {
            ++t.stats.missingResources;
            return false;
        }
        frame = resource->frame( TerrainPatches::Grid::frame( block, t.x, t.y, 0 ) );
        return frame.data != nullptr;
    }

    // A road boundary record -> its transition entry: category `unk2` (10..14), descriptor `unk1`.
    const TerrainAssets::TransitionEntry * roadEntry( const TileContext & t, const H4Map::RoadBoundary & road )
    {
        const TerrainAssets::TransitionSet * set = TerrainAssets::transitionCategory( road.unk2 );
        const size_t index = road.unk1 & 0x1FF;
        if ( set == nullptr || index >= set->entries.size() ) {
            ++t.stats.missingTransitions;
            return nullptr;
        }
        return &set->entries[index];
    }

    // FUN_0078A780: the tile's road, and neighbouring roads bleeding onto it (section 38).
    void drawRoads( const TileContext & t, const H4Map::Tile & tile )
    {
        const int32_t own = tile.roadCode & 3;
        const std::vector<int> & layers = t.patches.layers( t.x, t.y, t.level );
        const auto forEachLayer = [&t, &layers]( const int32_t roadType, const auto & fn ) {
            for ( const int index : layers ) {
                const TerrainAssets::TerrainResource * resource = nullptr;
                TerrainRaster::Frame frame;
                if ( resolveRoad( t, t.patches.blocks()[static_cast<size_t>( index )], roadType, resource, frame ) )
                    fn( *resource, frame );
            }
        };

        if ( own == 0 ) {
            // No road here: each neighbouring road's art, per patch layer, through its mask.
            for ( const H4Map::RoadBoundary & road : tile.roadBoundaries ) {
                const TerrainAssets::TransitionEntry * entry = roadEntry( t, road );
                if ( entry == nullptr )
                    continue;
                const TerrainRaster::Mask mask = entry->kind == 1 ? TerrainRaster::Mask::Stencil : TerrainRaster::Mask::Alpha;
                forEachLayer( road.code & 3, [&]( const TerrainAssets::TerrainResource & resource, const TerrainRaster::Frame & frame ) {
                    TerrainRaster::drawTile( t.surface, t.clip, frame, resource.palette.data(), t.posX, t.posY, t.corners, mask, entry->blob.data() );
                } );
                ++t.stats.roadsDrawn;
            }
            return;
        }

        if ( tile.roadBoundaries.empty() ) {
            // A road with nothing bordering it: the full road art, unmasked, per patch layer.
            forEachLayer( own, [&t]( const TerrainAssets::TerrainResource & resource, const TerrainRaster::Frame & frame ) {
                TerrainRaster::drawTile( t.surface, t.clip, frame, resource.palette.data(), t.posX, t.posY, t.corners, TerrainRaster::Mask::None, nullptr );
            } );
            ++t.stats.roadsDrawn;
            return;
        }

        // A road with borders: composite in source space, then draw once through coverage bits.
        // roadScratch / roadTemp: the game's DAT_00AD3E40 / DAT_00AD3F60 statics (see below).
        static std::array<uint32_t, 64> coverage = []() {
            std::array<uint32_t, 64> all{};
            all.fill( 0xFFFFFFFFu );
            return all;
        }();
        const int32_t columnFrom = std::max( t.clip.left - t.posX, 0 );
        const int32_t columnTo = std::min( t.clip.right - t.posX, 64 );
        for ( int32_t c = columnFrom; c < columnTo; ++c )
            coverage[static_cast<size_t>( c )] = 0xFFFFFFFFu;

        forEachLayer( own, [&]( const TerrainAssets::TerrainResource & resource, const TerrainRaster::Frame & frame ) {
            TerrainRaster::copyToScratch( roadScratch, frame, resource.palette.data(), columnFrom, columnTo );
        } );

        for ( const H4Map::RoadBoundary & road : tile.roadBoundaries ) {
            const TerrainAssets::TransitionEntry * entry = roadEntry( t, road );
            if ( entry == nullptr )
                continue;
            const int32_t type = road.code & 3;
            if ( type == 0 ) {
                // Bordering "no road": carve the road's own coverage.
                for ( int32_t c = columnFrom; c < columnTo; ++c )
                    coverage[static_cast<size_t>( c )] &= ~TerrainRaster::maskWord( entry->kind, entry->blob.data(), c );
            }
            else if ( entry->kind == 4 && layers.size() > 1 ) {
                forEachLayer( type, [&]( const TerrainAssets::TerrainResource & resource, const TerrainRaster::Frame & frame ) {
                    TerrainRaster::copyToScratch( roadTemp, frame, resource.palette.data(), columnFrom, columnTo );
                } );
                TerrainRaster::blendScratch( roadTemp, roadScratch, columnFrom, columnTo, entry->kind, entry->blob.data() );
            }
            else {
                forEachLayer( type, [&]( const TerrainAssets::TerrainResource & resource, const TerrainRaster::Frame & frame ) {
                    TerrainRaster::copyToScratchMasked( roadScratch, frame, resource.palette.data(), columnFrom, columnTo, entry->kind, entry->blob.data() );
                } );
            }
        }
        TerrainRaster::drawScratchCoverage( t.surface, t.clip, roadScratch, t.posX, t.posY, t.corners, coverage );
        ++t.stats.roadsDrawn;
    }

}

namespace TerrainRenderer
{
    namespace
    {
        const TerrainRaster::Surface * stoneBackground = nullptr;
    }

    void setStoneBackground( const TerrainRaster::Surface * pattern )
    {
        stoneBackground = pattern;
    }

    Camera defaultCamera( const int32_t mapSize )
    {
        // Even values, so the halving in the tile transform never rounds; the vertical origin
        // leaves room for the highest possible terrain (255 px) above the top tile row.
        Camera camera;
        camera.originX = mapSize * 64;
        camera.originY = mapSize * 32 + 1024;
        return camera;
    }

    int32_t tileTopX( const Camera & camera, const int32_t /*mapSize*/, const int32_t x, const int32_t y )
    {
        return ( ( y - x ) * 64 + camera.originX ) / 2;
    }

    int32_t tileTopY( const Camera & camera, const int32_t mapSize, const int32_t x, const int32_t y )
    {
        return ( ( x - mapSize + y ) * 32 + camera.originY ) / 2;
    }

    Stats render( TerrainRaster::Surface & surface, const H4Map::MapData & map, const TerrainPatches::Grid & patches, const int32_t level, const Camera & camera )
    {
        Stats stats;
        transitionScratch = {};
        roadScratch = {};
        roadTemp = {};
        if ( level < 0 || level >= static_cast<int32_t>( map.levels.size() ) || surface.pixels.empty() )
            return stats;

        const H4Map::TileGrid & tiles = map.levels[static_cast<size_t>( level )];
        const H4Map::VertexGrid * vertices = level < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( level )] : nullptr;
        const int32_t n = map.dimension;
        const TerrainRaster::ClipRect clip{ 0, 0, surface.width, surface.height };

        // Painter's order, as FUN_007899C0 walks it: screen rows of constant x+y top to bottom,
        // each left to right (x-1, y+1 per step).
        for ( int32_t diagonal = 0; diagonal <= 2 * n; ++diagonal ) {
            for ( int32_t y = std::max( 0, diagonal - ( n - 1 ) ); y <= std::min( diagonal, n - 1 ); ++y ) {
                const int32_t x = diagonal - y;
                const H4Map::Tile & tile = tiles.at( x + 1, y + 1 ); // TileGrid is one-based
                if ( !tile.exists )
                    continue;

                const int32_t posX = tileTopX( camera, n, x, y ) - camera.viewLeft - 32;
                const int32_t posY = tileTopY( camera, n, x, y ) - camera.viewTop;
                // Heights only ever raise a corner, by at most 255 px.
                if ( posX >= surface.width || posX + 64 <= 0 || posY + 32 <= 0 || posY - 255 >= surface.height )
                    continue;

                TerrainRaster::Corners corners;
                const std::array<std::pair<int32_t, int32_t>, 4> at{ { { x + 1, y }, { x, y }, { x, y + 1 }, { x + 1, y + 1 } } };
                for ( size_t i = 0; i < 4; ++i ) {
                    corners.height[i] = vertices != nullptr ? vertices->height( at[i].first, at[i].second ) : 0;
                    corners.light[i] = vertices != nullptr ? vertices->light( at[i].first, at[i].second ) : 0x8000;
                }

                // FUN_0078A0B0: a stone tile is a solid black diamond and nothing else.
                if ( H4Map::isStoneTile( tile ) ) {
                    if ( stoneBackground != nullptr && !stoneBackground->pixels.empty() )
                        TerrainRaster::fillTile( surface, clip, posX, posY, corners, *stoneBackground, camera.viewLeft, camera.viewTop );
                    else
                        TerrainRaster::fillTile( surface, clip, posX, posY, corners, 0 );
                    ++stats.stoneTiles;
                    continue;
                }

                const TileContext context{ surface, clip, patches, level, x, y, posX, posY, corners, stats };
                // A tile with its own road and no road borders is entirely covered by that road, so
                // the game skips its terrain and terrain transitions and draws only the road.
                const bool roadOnly = ( tile.roadCode & 3 ) != 0 && tile.roadBoundaries.empty();
                if ( !roadOnly ) {
                    drawBase( context, tile.terrainCode & 0xFF, ( tile.terrainCode >> 8 ) & 1 );
                    for ( const H4Map::Boundary & boundary : tile.boundaries )
                        drawTransition( context, boundary );
                }
                drawRoads( context, tile );
                ++stats.tilesDrawn;
            }
        }
        return stats;
    }
}

namespace TerrainRenderer
{
    namespace
    {
        int32_t floorDiv( const int32_t value, const int32_t divisor )
        {
            return value >= 0 ? value / divisor : -( ( -value + divisor - 1 ) / divisor );
        }

        int64_t chunkKey( const int32_t cx, const int32_t cy )
        {
            return ( static_cast<int64_t>( cx ) << 32 ) ^ static_cast<uint32_t>( cy );
        }

        // ~80 MB of 16-bit pieces; beyond that, pieces far from the view are dropped.
        constexpr size_t maxChunks = 600;
    }

    ChunkCache::ChunkCache( const H4Map::MapData & map, const TerrainPatches::Grid & patches, const int32_t level, const Camera & origin )
        : _map( map )
        , _patches( patches )
        , _level( level )
        , _origin( origin )
    {}

    const TerrainRaster::Surface & ChunkCache::chunk( const int32_t cx, const int32_t cy, int32_t & rendered )
    {
        const int64_t key = chunkKey( cx, cy );
        const auto found = _chunks.find( key );
        if ( found != _chunks.end() )
            return found->second;

        TerrainRaster::Surface & surface = _chunks[key];
        surface.resize( chunkSize, chunkSize ); // zero-filled: black outside the map, like a full render
        Camera camera = _origin;
        camera.viewLeft = cx * chunkSize;
        camera.viewTop = cy * chunkSize;
        render( surface, _map, _patches, _level, camera );
        ++rendered;
        return surface;
    }

    int32_t ChunkCache::compose( TerrainRaster::Surface & surface, const Camera & camera )
    {
        int32_t rendered = 0;
        const int32_t cx0 = floorDiv( camera.viewLeft, chunkSize );
        const int32_t cy0 = floorDiv( camera.viewTop, chunkSize );
        const int32_t cx1 = floorDiv( camera.viewLeft + surface.width - 1, chunkSize );
        const int32_t cy1 = floorDiv( camera.viewTop + surface.height - 1, chunkSize );

        if ( _chunks.size() > maxChunks ) {
            for ( auto it = _chunks.begin(); it != _chunks.end(); ) {
                const int32_t cx = static_cast<int32_t>( it->first >> 32 );
                const int32_t cy = static_cast<int32_t>( static_cast<uint32_t>( it->first ) );
                if ( cx < cx0 - 2 || cx > cx1 + 2 || cy < cy0 - 2 || cy > cy1 + 2 )
                    it = _chunks.erase( it );
                else
                    ++it;
            }
        }

        for ( int32_t cy = cy0; cy <= cy1; ++cy ) {
            for ( int32_t cx = cx0; cx <= cx1; ++cx ) {
                const TerrainRaster::Surface & piece = chunk( cx, cy, rendered );
                // Overlap of this piece with the view, in view coordinates.
                const int32_t left = std::max( 0, cx * chunkSize - camera.viewLeft );
                const int32_t top = std::max( 0, cy * chunkSize - camera.viewTop );
                const int32_t right = std::min( surface.width, ( cx + 1 ) * chunkSize - camera.viewLeft );
                const int32_t bottom = std::min( surface.height, ( cy + 1 ) * chunkSize - camera.viewTop );
                const int32_t srcX = left + camera.viewLeft - cx * chunkSize;
                for ( int32_t y = top; y < bottom; ++y ) {
                    const int32_t srcY = y + camera.viewTop - cy * chunkSize;
                    std::copy_n( piece.pixels.data() + static_cast<size_t>( srcY ) * chunkSize + srcX, right - left,
                                 surface.pixels.data() + static_cast<size_t>( y ) * surface.width + left );
                }
            }
        }
        return rendered;
    }
}
