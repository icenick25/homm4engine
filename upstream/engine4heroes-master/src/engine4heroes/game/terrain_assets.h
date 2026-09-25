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

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "terrain_raster.h"

// Terrain data in the exact form heroes4.exe's rasteriser consumes it, as opposed to the decoded
// 32-bit sprites Assets::getImage() produces (whose terrain decoder does not understand the
// column RLE - see ADVENTURE_MAP.md section 32c).
namespace TerrainAssets
{
    struct TerrainResource
    {
        struct FrameData
        {
            std::vector<uint8_t> data;
            std::array<uint32_t, 64> columnOffsets{};
        };

        std::array<FrameData, 100> frames;
        std::array<uint16_t, 256> palette{}; // RGB565, converted by truncation like the game

        TerrainRaster::Frame frame( int32_t index ) const;
    };

    // Type is the terrain family 0..18 (terrainCode & 0xFF), variant its second-art flag, pick the
    // resource slot the patch generator chose. Returns ImageId::NONE if there is no such resource.
    int32_t terrainImageId( int32_t type, int32_t variant, int32_t pick );

    // nullptr if the resource is missing or malformed. Cached.
    const TerrainResource * terrainResource( int32_t type, int32_t variant, int32_t pick );

    // Road art for road type 1 = gravel ("stone road"), 2 = dirt, 3 = cobblestone, and resource slot
    // `pick` 0/1: terrain.road.<name>.<pick+1>.h4d. nullptr if unknown or missing. Cached.
    const TerrainResource * roadResource( int32_t roadType, int32_t pick );

    // Frees every terrain and road resource loaded so far; every pointer the two functions above
    // returned dangles afterwards. Only for when the adventure map is left (Game::showAdventureMap).
    void clearCache();

    // DAT_0097D224[type] == 0: drawn as one layer with block (x>>2, y>>2) and offsets forced to
    // (1, 1) instead of through the overlapping patch layers. True only for types 12, 13, 14.
    bool isFixedTerrain( int32_t type );

    struct TransitionEntry
    {
        uint32_t code{ 0 };
        uint8_t kind{ 0 }; // 1 = 1-bit stencil (160-byte blob), 4 = 4-bit alpha (544-byte blob)
        std::vector<uint8_t> blob;
    };

    struct TransitionSet
    {
        std::string name;
        std::vector<TransitionEntry> entries;
    };

    // The transition set for a category index 0..19 - the value saved in a boundary record's
    // `variation` field - through the game's weighted name table (0x00A86E88). nullptr if unknown.
    const TransitionSet * transitionCategory( int32_t categoryIndex );

    // Parses transition.transitions.h4d in the game's format (FUN_008C4E70): per entry u32 code,
    // u8 kind, then 160 or 544 bytes depending on kind. Exposed for diagnostics.
    std::vector<TransitionSet> parseTransitions( const std::vector<uint8_t> & data, std::string & error );

    // Parses a terrain.*.h4d resource. Exposed for diagnostics.
    bool parseTerrainResource( const std::vector<uint8_t> & data, TerrainResource & resource, std::string & error );
}
