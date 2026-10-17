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

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "combat_siege.h"
#include "h4c_map_data.h"
#include "image.h"
#include "terrain_patches.h"
#include "terrain_raster.h"

// The battlefield's ground (COMBAT.md 8, COMBAT_PLAN.md C2): heroes4.exe builds it as a small terrain
// map of its own - t_battlefield_terrain_map, 51 rows of 64x32 diamonds clipped to a 1180x1024
// rectangle - fills it from the adventure terrain around the battle (FUN_0062BF60), gives it hills
// (FUN_0062CE80) and sometimes a river, works out its borders with the map editor's transition
// calculator (FUN_00585C80) and draws it with the adventure map's tile renderer (FUN_005895A0). The
// 800 and 1024 screens show it shrunk by an exact area average (FUN_00587180 / FUN_00587290).
namespace Battlefield
{
    // FUN_00585AE0: the field in pixels, whatever the screen.
    constexpr int32_t fieldWidth = 1180;
    constexpr int32_t fieldHeight = 1024;

    // FUN_0074DCF0: the rows of an isometric grid of n rows of (4h x 2h) diamonds clipped to a
    // width x height rectangle, each as its [first, last) column. With n = 0 the row count is the
    // one that covers the rectangle (the ground: 51 rows of 64x32); the combat grid passes its own
    // (102 rows of 32x16, COMBAT.md 9a).
    std::vector<std::pair<int32_t, int32_t>> gridRows( int32_t width, int32_t height, int32_t h, int32_t n = 0 );

    // FUN_00603690: the battle's random numbers. Each draw is the output of the CRT generator
    // (x * 0x343FD + 0x269EC3) at a stream position fixed by (row, column, purpose) and by how often
    // that key was drawn before, so the field does not depend on the order things are generated in.
    // Every purpose the field and its obstacles use is 30 or more, which fixes the modulus at 200.
    class BattleRandom
    {
    public:
        // `objects`: below purpose 30 the modulus is the battlefield's object counter less one (+0x438 - 1; the
        // stacks' ids, COMBAT.md 12c).
        explicit BattleRandom( const uint32_t seed, const uint32_t objects = 200 )
            : _seed( seed )
            , _objects( std::max<uint32_t>( objects, 1 ) )
        {}

        // A new object on the field (a summoned stack): the counter +0x438 goes up, and the modulus with it.
        void addObject()
        {
            ++_objects;
        }

        int32_t operator()( const int32_t row, const int32_t column, const int32_t purpose )
        {
            const uint32_t modulus = purpose >= 30 ? 200 : _objects;
            const uint32_t r = static_cast<uint32_t>( row ) % modulus;
            const uint32_t c = static_cast<uint32_t>( column ) % modulus;
            const uint32_t count = ++_draws[{ c, purpose, r }];
            const uint32_t position = ( ( static_cast<uint32_t>( purpose ) + count * 44 ) * modulus + c ) * modulus + r;
            return static_cast<int32_t>( ( skip( _seed, static_cast<uint64_t>( position ) + 1 ) >> 16 ) & 0x7FFF );
        }

    private:
        static uint32_t skip( const uint32_t state, uint64_t steps )
        {
            uint32_t mul = 0x343FD, add = 0x269EC3, totalMul = 1, totalAdd = 0;
            for ( ; steps != 0; steps >>= 1 ) {
                if ( steps & 1 ) {
                    totalMul *= mul;
                    totalAdd = totalAdd * mul + add;
                }
                add = add * mul + add;
                mul *= mul;
            }
            return totalMul * state + totalAdd;
        }

        uint32_t _seed;
        uint32_t _objects;
        std::map<std::tuple<uint32_t, int32_t, uint32_t>, uint32_t> _draws;
    };

    // Where the battle is fought: an adventure map level and a zero-based game tile (TileGrid's
    // row - 1, column - 1).
    struct Site
    {
        const H4Map::MapData * map{ nullptr };
        int32_t level{ 0 };
        int32_t x{ 0 };
        int32_t y{ 0 };
        // K9 (SKILLS.md 14): a ship battle's preset fields (FUN_0062AF00): battlefield_preset_map resources, applied and drawn in
        // order. When any is given the ground is not generated: flat water under the presets' painted decks.
        std::vector<std::string> presets;
        // C16a (COMBAT.md 30): a battle against a town (battle +0xC4 set) - FUN_0062BF60 then runs no river across the field - and
        // the town's castle: its faction (CombatSiege::factionIndex) and level (1 fort, 2 citadel, 3 castle; 0 no walls).
        bool town{ false };
        int32_t castleFaction{ -1 };
        int32_t castleLevel{ 0 };
        // C16f: the defender on a bridge's deck - the presets are the bridge's; no river, no hills; over water the field is water.
        bool bridge{ false };
    };

    struct Field
    {
        // One level of `rows` x `rows` tiles in the adventure map's conventions (TileGrid one-based,
        // VertexGrid zero-based), each tile's terrainCode = family | variant << 8 and its boundary
        // records computed.
        H4Map::MapData map;
        TerrainPatches::Grid patches;

        // FUN_005617C0 (t_battlefield +0x50): the first vertex's height - 30 - by which the view is
        // drawn higher (FUN_00587620), so the raised ground fills the 1180x1024 rectangle.
        int32_t viewRaise{ 0 };

        // What the generation decided, for the log and the checks.
        bool river{ false };
        // K9: a ship battle (battle +0x36C) - the presets' images ("backdrop", 1180x1024 field pixels) and their combat-grid
        // mask merged in order (FUN_00562C80): per grid cell, row by row and column by column, 0 untouched, 1 on the battle area,
        // 2 off it, 0xFF blocked.
        bool sea{ false };
        std::vector<engine4heroes::Sprite> backdrops;
        std::vector<uint8_t> presetCells;
        // C16f: a bridge battle - FUN_00562C80 with the flag: untouched cells (mask 0) blocked, the deck (mask 1) off the battle area.
        bool bridge{ false };
        // C16a: a siege's castle (empty in any other battle) - its pieces stand on the field before the obstacles.
        CombatSiege::Castle castle;
        int32_t shiftX{ 0 }; // FUN_0062CC00's offset towards a terrain border, in 1/80 tile
        int32_t shiftY{ 0 };
        std::array<int32_t, 19> cells{}; // cells per terrain family
    };

    Field generate( const Site & site, uint32_t seed );

    // The whole field, 1180x1024, in the game's 16-bit colour.
    TerrainRaster::Surface render( const Field & field );

    // FUN_00587180 / FUN_00587290: `destination` (already sized) as the area average of `source`.
    void downscale( const TerrainRaster::Surface & source, TerrainRaster::Surface & destination );
}
