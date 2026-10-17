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

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

#include "terrain_raster.h"
#include "terrain_renderer.h"

namespace H4Map
{
    struct MapData;
}

namespace AdvObject
{
    struct Model;
}

// Draws placed (non-army) adventure-map objects over the terrain, rock walls included
// ("internal.Walls.*", ADVENTURE_MAP.md 39e-39g). An object is anchored at the top
// vertex of its (row, col) tile - the top cell of its footprint, which extends footprintHeight
// tiles along x (down-left) and footprintWidth along y (down-right) - raised by that vertex's
// height. Passes: background objects, then every shadow, then every object, in painter's order
// of the ANCHOR cell (diagonals x + y, then y), not of the footprint's bottom cell.
// Random placeholders (resolved by game logic at start) and editor-only markers are not drawn.
// Animation frames follow the game's clock (ADVENTURE_MAP.md 40a).
namespace ObjectRenderer
{
    struct Stats
    {
        int32_t objectsDrawn{ 0 };
        int32_t missingModels{ 0 };
        int32_t skipped{ 0 }; // random placeholders and editor-only markers
        int32_t animated{ 0 }; // drawn objects with more than one animation frame
    };

    // One drawable object of a level, resolved once: its model, anchor and animation phase.
    struct Entry
    {
        const AdvObject::Model * model{ nullptr };
        int32_t x{ 0 }; // zero-based game coordinates of the anchor (top) cell
        int32_t y{ 0 };
        int32_t height{ 0 }; // anchor vertex height, px
        uint32_t phase{ 0 }; // animation time offset
        // Extra surface offset applied to the anchor, for an actor standing between tiles: a
        // walking hero is anchored on the tile it is leaving and slid towards the next one.
        int32_t pixelX{ 0 };
        int32_t pixelY{ 0 };
        // Which animation frame to draw, instead of the one the clock picks. -1 (the default)
        // leaves the clock in charge; anything else is used as-is, which is how a one-shot
        // sequence (a hero's prewalk/postwalk) and motion-locked walking are driven.
        int32_t frame{ -1 };
        // Added to the anchor diagonal (x + y) in the column sort (ADVENTURE_MAP.md 43m): a hero
        // stepping to a tile further forward sorts with that tile while it slides.
        int32_t depthBoost{ 0 };
        // An army (hero or creature stack, its ring included): where an object in front covers it,
        // it shows through at 8/15 opacity, as heroes4.exe's see-through pass draws it
        // (FUN_0077FD10, ADVENTURE_MAP.md 43u).
        bool seeThrough{ false };
        // Standing on a bridge's deck: the shadow is drawn with the object's own slices, on the
        // planks, instead of in the shadow pass under every standing object - there the bridge
        // covered it except between its piers, where it showed on the water below.
        bool onDeck{ false };
        // The owner's flag (adv_actor_model.h flagModel), drawn with the object at the model's
        // (flagX, flagY) - ADVENTURE_MAP.md 44. Null for an unowned or flagless object.
        const AdvObject::Model * flag{ nullptr };
        uint32_t flagPhase{ 0 };
    };

    // Every drawable object of one level, in painter's order. Independent of the camera, so it is
    // built once per map level.
    struct Scene
    {
        std::vector<Entry> entries;
        int32_t mapSize{ 0 };
        int32_t missingModels{ 0 };
        int32_t skipped{ 0 };

        // Whether any animated object shows a different frame at `toMs` than at `fromMs` - the test
        // the adventure-map idle handler (FUN_00782350, every 20 ms) makes before redrawing.
        bool framesChanged( uint32_t fromMs, uint32_t toMs ) const;

        // Screen rectangles (model bounds) of the objects on a surface of the given size whose frame
        // differs between the two times - what the game invalidates per tick (FUN_00782350).
        void changedRects( const TerrainRenderer::Camera & camera, int32_t width, int32_t height, uint32_t fromMs, uint32_t toMs,
                           std::vector<TerrainRaster::ClipRect> & rects ) const;
    };

    Scene prepare( const H4Map::MapData & map, int32_t level );

    // Painter's order of the anchor cell (diagonals x + y, then y), stable - what prepare() and
    // addArmies() leave a scene in. Used again when entries (path arrows) are merged in later.
    void sortEntries( std::vector<Entry> & entries );

    // Adds the level's armies - wandering monsters and hero escorts - to a prepared scene as
    // ordinary entries, using the actor art of the stack's first creature (adv_actor_model.h).
    // Stacks whose creature has no art in the archive are counted in `missingModels`.
    // `shown`, when given, decides per army (its TileGrid row, col and player) whether the viewer sees it -
    // the shroud hides armies out of sight (ADVENTURE_MAP.md 60); a ship with an army on board counts as
    // that army, an empty one always shows.
    using ArmyFilter = std::function<bool( int32_t row, int32_t col, uint8_t player )>;
    void addArmies( Scene & scene, const H4Map::MapData & map, int32_t level, int32_t skipRow = -1, int32_t skipCol = -1, const ArmyFilter & shown = {} );

    // The facing each of map.armies stands in when placed: SE or SW, from one step of the game's
    // LCG per army (heroes4.exe FUN_005243A0, ADVENTURE_MAP.md 43q).
    std::vector<int32_t> placementFacings( const H4Map::MapData & map );

    // G4 (docs/GUARD_PLAN.md): armies turned since placement - a guard back on its post faces the nearer of SE / SW (FUN_00547230,
    // ADVENTURE_MAP.md 43q) - by map.armies index; addArmies uses these over the placement roll. The adventure screen keeps it in step
    // with Kingdom::armyFacings (saved).
    std::map<uint32_t, int32_t> & armyFacings();

    // `timeMs` is the animation clock (the game uses timeGetTime()): every object shows frame
    // (uint32)((phase + timeMs) * speed) / 1000 % frameCount. Objects outside the surface are culled.
    Stats render( TerrainRaster::Surface & surface, const Scene & scene, const TerrainRenderer::Camera & camera, uint32_t timeMs = 0 );

    // The same, drawing only inside `clip` (only objects overlapping it are considered).
    Stats render( TerrainRaster::Surface & surface, const Scene & scene, const TerrainRenderer::Camera & camera, uint32_t timeMs,
                  const TerrainRaster::ClipRect & clip );

    // The same, with `extra` entries (the moving hero) sorted in among the scene's own.
    Stats render( TerrainRaster::Surface & surface, const Scene & scene, const TerrainRenderer::Camera & camera, uint32_t timeMs,
                  const TerrainRaster::ClipRect & clip, const std::vector<Entry> & extra );

    // Convenience: prepare + render.
    Stats render( TerrainRaster::Surface & surface, const H4Map::MapData & map, int32_t level, const TerrainRenderer::Camera & camera, uint32_t timeMs = 0 );

    // The animation phase of map.objects[objectIndex]. The game draws rand() % one cycle when the
    // object is created (not reproducible); this is a fixed per-object value in the same range.
    uint32_t timeOffset( size_t objectIndex, const AdvObject::Model & model );
}
