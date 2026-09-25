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
#include <string>
#include <vector>

#include "image.h"

namespace H4Map
{
    struct MapData;
}

// The town screen (TOWN_SCREEN.md). Stage 2 (2026-09-24, user request): the panel's named pieces
// with working button states, the town's name, and every menu the original has - the town menu
// scroll, hot keys, and each building dialog as a shell (its art, buttons that react, closing) -
// with no game logic behind them yet. No buildings are drawn yet.
namespace Game
{
    // The six factions, spelled the way every "layers.town.*" resource spells them.
    inline constexpr std::array<const char *, 6> townFactions{ "life", "order", "might", "nature", "chaos", "death" };

    // Every terrain a town backdrop exists for ("layers.town.<faction>.<terrain>.h4d"): the eight
    // heroes4.exe loads for each faction (FUN_008AB0D0, TOWN_SCREEN.md 5b). The archive also holds a
    // chaos "volcano" backdrop, which the game never loads, so it is left out.
    inline constexpr std::array<const char *, 8> allTownTerrains{ "grass", "dirt", "rough", "sand", "snow", "subterranean", "swamp", "volcanic" };

    // The backdrop a town standing on that adventure-map terrain type (0..18, ADVENTURE_MAP.md 43w)
    // shows, as FUN_008AB0D0 fills its table: the eight land terrains their own; water and the water
    // river sand, the lava river volcanic, the ice river snow, the magic terrains grass - except
    // cursed ground and scorched earth, which show volcanic (a deliberate improvement on the
    // original, which gives them grass; see the .cpp).
    const char * townBackdropTerrain( int32_t terrainType );

    // The terrains that faction actually has a backdrop for, in the order above.
    std::vector<std::string> townTerrains( const std::string & faction );

    // The name to show for a faction: the town's own name in the game.
    const char * townName( const std::string & faction );

    // The faction ("life", "order", ...) of a town object, from its resource name
    // ("castle.haven.fort" -> "life"); empty for outposts and unresolved random towns.
    std::string townFaction( const std::string & objectName );

    // Gives every town the map leaves unnamed a name from the game's list for its faction
    // ("table.random_names.h4d", 23 per faction), as heroes4.exe FUN_004D9EF0 does: a name is not
    // handed out twice until the faction's list is used up. Towns with a name of their own keep it.
    // The draws come from the game's LCG started from the map's game seed, so a game keeps its
    // names every time the map is opened (TOWN_SCREEN.md 1a).
    void assignTownNames( H4Map::MapData & map );

    // Opens the town screen for that faction and returns when the player leaves it (the panel's
    // OK button or Escape). `terrain` picks the backdrop ("grass", "dirt", "snow", ... - see
    // townBackdropTerrain; an unknown name falls back to grass) and `name` is the town's own name
    // from the map, shown on the title scroll (the faction's town name when empty).
    void showTownScreen( const std::string & faction, const std::string & terrain = "grass", const std::string & name = {} );

    // Paints the town screen's art onto any surface, which is what showTownScreen draws with. Kept
    // separate so the "--shot-town" diagnostic can render it headlessly, without a window.
    void renderTownScreen( engine4heroes::Image & output, const std::string & faction, const std::string & terrain, const std::string & name = {} );

    // The town's dialogs by action, in the town menu's order. `renderTownDialog` paints one over
    // whatever `output` holds, as the town screen opens it (for the "--shot-town-dialog"
    // diagnostic); false if the action is unknown or its art is missing.
    std::vector<std::string> townDialogActions();
    bool renderTownDialog( engine4heroes::Image & output, const std::string & faction, const std::string & action );
}
