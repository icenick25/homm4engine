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
#include <filesystem>
#include <optional>
#include <iosfwd>
#include <string>
#include <vector>

#include "terrain_renderer.h"

namespace engine4heroes
{
    class Sprite;
    class Image;
}

// The terrain + hero movement slice's adventure-map screen: parses the selected scenario's full
// map data (h4c_map_data.h), renders the visible terrain tiles around the hero, and lets the
// player click a reachable tile to walk there (BFS pathfinding, no movement-point budget yet).
//
// Explicitly out of scope for this slice (see the approved plan): fog of war (the whole map
// renders visible), placed-object rendering (mines/dwellings/etc. are invisible, though they still
// block movement via the occupied-tile passability rule), and any real gameplay (turns, combat,
// towns). Throws (propagates from H4Map::parseFullMap) if the map uses a format feature this
// engine doesn't parse yet - the caller should catch and show a message dialog, matching the
// pattern already used for the other "not yet supported" stubs in game_mainmenu.cpp.
namespace Game
{
    enum class AdventureMapResult
    {
        Closed,
        NewScenario,
        MainMenu,
        Quit
    };

    // One row of the new-game setup screen (UI.md 2a): a player of the map and who plays it.
    struct PlayerSetup
    {
        uint8_t color{}; // the map's H4Player colour id this row plays, 0 red .. 5 teal
        bool human{ false };
        int8_t alignment{ -1 }; // PlayerInfo::alignmentMask bit, -1 = "Random Alignment"
        int32_t team{}; // 0-based team of this colour; starts as the map's, can be changed
        std::string name;
    };

    // Everything the setup screen decides before a scenario starts.
    struct GameSetup
    {
        std::vector<PlayerSetup> players;
        int32_t difficulty{ 1 }; // 0 Novice .. 4 Champion
        bool mobileGuards{ false }; // "Mobile Guards" (pressed) vs "Stationary Guards"
    };

    // Starts a game on that map. `gameSeed` decides every random placeholder and army facing
    // (H4Map::MapData::gameSeed): a new game passes newGameSeed(), a reproduction a logged seed,
    // and nothing means the map's own seed - the fixed world the diagnostics capture. `setup` is
    // the setup screen's choices; without one the first placed hero is the one played.
    AdventureMapResult showAdventureMap( const std::filesystem::path & h4cPath, std::optional<uint32_t> gameSeed = std::nullopt,
                                         const GameSetup * setup = nullptr );
    // SAVE_PLAN S1: whether a save's payload is a whole game of this engine ("GAM1"), and playing one from where it was saved (its map
    // parsed again from its file and seed, the saved state put over it).
    bool isWholeGameSave( const std::vector<uint8_t> & payload );
    AdventureMapResult resumeAdventureMap( const std::vector<uint8_t> & payload );

    // A fresh seed for a new game: different on every call.
    uint32_t newGameSeed();
    void dumpTerrainPatchesForTesting( const std::filesystem::path & h4cPath, std::ostream & out );

    // Diagnostic hook (engine4heroes.cpp's --dump-region-blend flag): renders level 0 around a
    // one-based center tile, a (2*radius+3) tiles wide view, through the same 16-bit terrain
    // pipeline as showAdventureMap().
    engine4heroes::Image renderRegionForTesting( const std::filesystem::path & h4cPath, int32_t centerRow, int32_t centerCol, int32_t radius );

    // Diagnostic hook (engine4heroes.cpp's --dump-synthetic-terrain flag): a flat width x height
    // rhombus of one .h4c terrainCode with no borders, through the same 16-bit terrain pipeline -
    // for inspecting a terrain's seeded patch layout at a size a real map may not offer.
    engine4heroes::Image renderSyntheticTerrainForTesting( int16_t terrainCode, int32_t width, int32_t height );

    // Renders a widthxheight view of one map level through the pixel-exact 16-bit terrain
    // pipeline (TerrainRenderer / TerrainRaster), centred on the top vertex of one-based tile
    // (centerRow, centerCol), expanded to 32-bit for saving. `report` receives draw statistics.
    // Diagnostic: the decorative frame layout picked for a window size, and the map opening in it.
    void printFrameInfo( int32_t width, int32_t height );

    // Diagnostic (--check-path): the land path between two TileGrid tiles of a level, as the
    // adventure screen plans it (objects and armies block, bridges carry), printed a step per line
    // with its plane (0 ground, 1 bridge deck) and terrain. False without a path.
    bool checkPath( const H4Map::MapData & map, int32_t level, int32_t fromRow, int32_t fromCol, int32_t toRow, int32_t toCol );

    // Saves the portal destination picker and the skill teachers' dialogs with sample content as
    // <name>-dialog-preview.png (--preview-object-dialogs).
    void previewObjectDialogs();

    // Diagnostic: makes the next showAdventureMap() scroll straight into one corner of the map,
    // save the whole screen to `path` and return instead of entering its event loop. `corner` is
    // "topleft", "topright", "bottomleft" or "bottomright". This is how the map edge, the map
    // frame and the objects standing on the boundary rows are checked without driving the window.
    void setAdventureCapture( const std::string & corner, const std::string & path, int32_t ticks );

    // Diagnostic: terrain composed from cached pieces must equal a full render; also times panning.
    bool checkTerrainCache( const std::filesystem::path & h4cPath, int32_t width, int32_t height );

    // Diagnostic: average time of a full terrain render of one view.
    void benchTerrainRender( const std::filesystem::path & h4cPath, const TerrainRenderer::Camera & camera, int32_t width, int32_t height );

    engine4heroes::Image renderTerrain16ForTesting( const std::filesystem::path & h4cPath, int32_t level, int32_t centerRow, int32_t centerCol, int32_t width,
                                                    int32_t height, std::string & report, uint32_t timeMs = 0 );

    // A creature's alignment as table.creatures writes it
    // ("Order"), for the battle's stack dialog (COMBAT.md 16).
    std::string creatureAlignmentName( int32_t creatureId );

    // A skill's name at a mastery from table.skills ("Advanced Diplomacy"; skill ids as SKILLS.md 1), for the battle's texts.
    std::string skillName( int32_t skill, int32_t mastery );
}
