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
#include <unordered_map>

#include "terrain_raster.h"

namespace H4Map
{
    struct MapData;
}

namespace TerrainPatches
{
    class Grid;
}

// Draws a map level's terrain the way heroes4.exe's adventure-map renderer does (FUN_007899C0 and
// the per-tile FUN_0078A0B0 / compositor FUN_0078A400): tiles in painter's order, each one drawn
// completely - base patch layers, then its transitions - before the next.
namespace TerrainRenderer
{
    // Map pixel space: tile (x, y) (zero-based game coordinates) has its TOP vertex at
    //     ((y - x) * 64 + originX) / 2,  ((x - rowCount + y) * 32 + originY) / 2
    // (FUN_004061F0, C division truncating toward zero). The surface shows map pixel space starting
    // at (viewLeft, viewTop).
    struct Camera
    {
        int32_t viewLeft{ 0 };
        int32_t viewTop{ 0 };
        int32_t originX{ 0 };
        int32_t originY{ 0 };
    };

    // Origin values that keep every map pixel coordinate positive. The game's own origin values
    // (map geometry +0x0C/+0x10) are not known yet; they only matter to the rounding of the
    // divisions above when odd.
    Camera defaultCamera( int32_t mapSize );

    int32_t tileTopX( const Camera & camera, int32_t mapSize, int32_t x, int32_t y );
    int32_t tileTopY( const Camera & camera, int32_t mapSize, int32_t x, int32_t y );

    struct Stats
    {
        int32_t tilesDrawn{ 0 };
        int32_t layersDrawn{ 0 };
        int32_t transitionsDrawn{ 0 };
        int32_t scratchComposites{ 0 };
        int32_t roadsDrawn{ 0 };
        int32_t stoneTiles{ 0 }; // filled solid black (FUN_0058A4D0)
        int32_t missingResources{ 0 };
        int32_t missingTransitions{ 0 };
    };

    // What stone tiles show (heroes4.exe: solid black, FUN_0078A0B0): null for black, or a pattern tiled at
    // the map position - the shroud's starfield behind the map (user decision, 2026-10-07). The pattern
    // must outlive the renders.
    void setStoneBackground( const TerrainRaster::Surface * pattern );

    // Renders `level` into the whole surface (it is the view). The surface is not cleared first.
    Stats render( TerrainRaster::Surface & surface, const H4Map::MapData & map, const TerrainPatches::Grid & patches, int32_t level, const Camera & camera );

    // Terrain never changes, so it is rendered once in fixed 256x256 pieces of map pixel space and
    // reused: moving the camera only copies pieces. Pieces are rendered with the normal renderer
    // clipped to their rectangle, so the result is identical to a full render (checked by
    // --check-terrain-cache).
    class ChunkCache
    {
    public:
        static constexpr int32_t chunkSize = 256;

        ChunkCache( const H4Map::MapData & map, const TerrainPatches::Grid & patches, int32_t level, const Camera & origin );

        // Fills the whole surface with the view at camera.viewLeft / viewTop (camera origin must
        // match the one given at construction). Returns the number of pieces rendered this call.
        int32_t compose( TerrainRaster::Surface & surface, const Camera & camera );

        size_t size() const
        {
            return _chunks.size();
        }

    private:
        const TerrainRaster::Surface & chunk( int32_t cx, int32_t cy, int32_t & rendered );

        const H4Map::MapData & _map;
        const TerrainPatches::Grid & _patches;
        int32_t _level;
        Camera _origin;
        std::unordered_map<int64_t, TerrainRaster::Surface> _chunks;
    };
}
