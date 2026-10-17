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
#include <string>
#include <vector>

#include "combat_battlefield.h"
#include "terrain_raster.h"

namespace AdvObject
{
    struct Model;
    struct CombatHeader;
}

// The battlefield's obstacles (COMBAT.md 9, COMBAT_PLAN.md C3). heroes4.exe's
// combat_obstacle_placer.cpp (FUN_0060A680) spreads them over the combat grid - 102 rows of 32x16
// diamonds, each ground cell split 2x2 - from its catalog of obstacle headers
// (combat_header_table_cache), weighted by table.combat_obstacles for the ground under them and for
// the obstacles already near. It keeps the armies' ground and three corridors between them free
// and finally clears a way for a large creature into any pocket the obstacles closed off.
namespace CombatObstacles
{
    constexpr int32_t gridRowCount = 102; // FUN_00560150: twice the ground's 51 rows
    constexpr int32_t gridHalfHeight = 16; // the cells are 32x16 diamonds

    struct Obstacle
    {
        std::string resource; // "combat_object.obstacles.trees.green.01.h4d"
        int32_t row{ 0 }; // the footprint's first cell on the combat grid
        int32_t col{ 0 };
        int32_t width{ 1 }; // footprint rows, and the object's size on the grid
        int32_t height{ 1 }; // footprint columns
        int32_t type{ 37 };
        bool blocking{ false };
        bool flat{ false };
        // C16a: a castle piece (COMBAT.md 30) stands at a position in 1/16 cell (x16 rows, y16 columns, not on a cell's corner) and
        // takes the whole width x height rectangle of cells it reaches into, not a disk; -1 for the placer's obstacles.
        int32_t x16{ -1 };
        int32_t y16{ -1 };
    };

    struct Placement
    {
        std::vector<Obstacle> obstacles; // in the order they were placed, the cleared ones left out
        int32_t placed{ 0 };
        int32_t clearedForPassage{ 0 }; // removed by the passability pass
        int32_t passages{ 0 };
    };

    // FUN_0060A680 with the battle's seed: a normal battle, a ship battle (K9) or a siege (C16a: the field's castle pieces come
    // first and stay, in `obstacles` before the placed ones).
    Placement place( const Battlefield::Field & field, uint32_t seed );

    // Draws them on the field's 1180x1024 surface (Battlefield::render), each standing on the ground at
    // its footprint's centre. Returns how many models could not be loaded.
    int32_t draw( TerrainRaster::Surface & surface, const Battlefield::Field & field, const std::vector<Obstacle> & obstacles );

    // The combat grid (COMBAT.md 9a), for the armies too: each row's [first, last) columns, whether a cell
    // exists, whether FUN_00562E90 blocks it (each row's first and last cell, the band r + c < 55), and
    // the footprint of a given size - an s x s mask, row-major, of the cells inside the disk.
    const std::vector<std::pair<int32_t, int32_t>> & gridRows();
    bool insideGrid( int32_t row, int32_t col );
    bool edgeCell( int32_t row, int32_t col );
    std::vector<uint8_t> footprint( int32_t size );

    // FUN_005632E0: the ground's height at a point given in 1/16 cells.
    int32_t heightAt( const Battlefield::Field & field, int32_t x, int32_t y );

    // Something standing on the field: a model whose origin is the top corner of its anchor cell, sorted
    // by its footprint centre's depth.
    struct Sprite
    {
        const AdvObject::Model * model{ nullptr };
        int32_t x{ 0 }; // the anchor cell's top corner on the 1180x1024 surface, raised by the ground
        int32_t y{ 0 };
        int32_t depth{ 0 };
        bool flat{ false }; // drawn on the ground under every other sprite and shadow
        int32_t frame{ -1 }; // the animation frame, or -1 for the model's clock
        uint32_t phase{ 0 }; // the clock's offset
        int32_t alpha{ 15 }; // 0..15: 8 for what stands in front of a targeted stack (FUN_00576660)
        int32_t owner{ -1 }; // a figure's sprite: its index in the armies
    };

    // The combat cells an obstacle stands on: a castle piece's rectangle [x16 >> 4, (x16 + width * 16 + 15) >> 4) x the same for
    // y16 and height (FUN_00562620's span, 🟡 taken for its blocking too), any other obstacle the disk of its width at (row, col)
    // (FUN_00563A50). Cells off the grid are left out.
    std::vector<std::pair<int32_t, int32_t>> cellsOf( const Obstacle & obstacle );

    // FUN_00606AA0: a combat object header's obstacle type - its type, or the one its type name names.
    int32_t obstacleType( const AdvObject::CombatHeader & header );

    // A model with a footprint of `size` anchored at combat cell (row, col), standing on the ground.
    Sprite standing( const Battlefield::Field & field, const AdvObject::Model * model, int32_t row, int32_t col, int32_t size );
    // The same at a position in 1/16 cell (a figure between cells).
    Sprite standingAt( const Battlefield::Field & field, const AdvObject::Model * model, int32_t x16, int32_t y16, int32_t size );
    // The same for a width x height footprint (a castle piece).
    Sprite standingAt( const Battlefield::Field & field, const AdvObject::Model * model, int32_t x16, int32_t y16, int32_t width, int32_t height );

    // A combat_object model (cached), e.g. "combat_object.active_shadow.3.h4d"; nullptr when missing.
    const AdvObject::Model * objectModel( const std::string & resource );

    // The obstacles as sprites; `missing` counts the models that could not be loaded.
    std::vector<Sprite> sprites( const Battlefield::Field & field, const std::vector<Obstacle> & obstacles, int32_t & missing );

    // Flat sprites, then every shadow, then the rest back to front.
    void drawSprites( TerrainRaster::Surface & surface, std::vector<Sprite> sprites, uint32_t timeMs );

    // The surface rectangle a sprite covers at `timeMs` (its frame and base frame); false when it shows nothing.
    bool bounds( const Sprite & sprite, uint32_t timeMs, int32_t & left, int32_t & top, int32_t & right, int32_t & bottom );
}
