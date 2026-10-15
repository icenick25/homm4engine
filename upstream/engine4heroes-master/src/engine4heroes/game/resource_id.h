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

// This file exists by 2 reasons:
// - minimize the memory footprint in the code to avoid using const char * copies
// - using std::string to access data requires to avoid std::map or some other containers which don't guarantee the lifetime of objects
//
// TODO: find a better way of accessing game resources.

namespace ImageId
{
    enum : int32_t
    {
        NONE,
        LAYERS_MENU_MAIN_0800,
        LAYERS_MENU_MAIN_1024,
        LAYERS_MENU_MAIN_1280,
        BITMAP_RAW_MENU_MAIN_0800,
        BITMAP_RAW_MENU_MAIN_1024,
        BITMAP_RAW_MENU_MAIN_1280,
        ANIMATION_SAMPLE_CURSOR,

        FONT_PROSE_ANTIQUE_10,
        FONT_PROSE_ANTIQUE_12,
        FONT_PROSE_ANTIQUE_14,
        FONT_PROSE_ANTIQUE_16,
        FONT_PROSE_ANTIQUE_18,
        FONT_PROSE_ANTIQUE_20,
        FONT_PROSE_ANTIQUE_22,
        FONT_PROSE_ANTIQUE_24,
        FONT_PROSE_ANTIQUE_26,
        FONT_PROSE_ANTIQUE_28,
        FONT_PROSE_ANTIQUE_30,
        FONT_PROSE_ANTIQUE_36,
        FONT_SCRIPT_18,
        LAYERS_DIALOG_GENERIC,
        LAYERS_BUTTON_OK,
        LAYERS_BUTTON_CANCEL,
        LAYERS_DIALOG_TITLE,
        LAYERS_DIALOG_TITLE_SCROLL,
        LAYERS_DIALOG_TREASURE_CHEST,
        LAYERS_DIALOG_BOOTY,
        LAYERS_TEXT_BACKGROUND_LARGE,
        LAYERS_BUTTON_SKILL_FRAME,
        LAYERS_DIALOG_OPTIONS,
        LAYERS_BUTTON_CHECKBOX,
        LAYERS_CONTROL_HORIZONTAL_SCROLL,
        LAYERS_OPTIONS_MENU,
        LAYERS_OPTIONS,
        LAYERS_CURL_SCROLL,
        LAYERS_DIALOG_SCROLL_MENU,
        LAYERS_SCROLL_MENU,
        LAYERS_LOAD_GAME,
        LAYERS_LARGE_BUTTON,
        LAYERS_VERTICAL_SCROLL,
        LAYERS_NEW_GAME,
        SCENARIO_DIFFICULTY,
        SCENARIO_VERSION,
        LAYERS_NEW_GAME_DETAILS,
        LAYERS_ICONS_FLAGS,
        // The single-player new-game setup screen (UI.md 2a) and the icons it shows.
        LAYERS_NEW_GAME_OPTIONS,
        LAYERS_BUTTON_ARROWS,
        LAYERS_ICONS_FLAGS_38,
        LAYERS_ICONS_DIFFICULTY_60,
        LAYERS_ICONS_MATERIALS_32,
        LAYERS_ICONS_MATERIALS_64,
        LAYERS_ICONS_STATS_44,

        // Adventure-map ground terrain. Each base family has 2 semantic variants (see
        // open-engine/local/h4-modding-reference/all-terrain-assets/README.md for which
        // terrainCode maps to which variant, and h4c_map_data.h's terrain-to-ImageId lookup).
        // Each of those, in turn, has its own resource file naming "terrain.<family>.<variant>.1.h4d";
        // every family also ships a second, otherwise-identical-purpose "...2.h4d" resource (16
        // distinct tile-art frames' worth of extra genuine variety, not just noise permutations of
        // the same base) that earlier code left entirely unused - the _ALT entries below wire
        // those in as extra frame-variety sources alongside the primary ones.
        TERRAIN_WATER_1,
        TERRAIN_WATER_1_ALT,
        TERRAIN_WATER_2,
        TERRAIN_WATER_2_ALT,
        TERRAIN_GRASS_1,
        TERRAIN_GRASS_1_ALT,
        TERRAIN_GRASS_2,
        TERRAIN_GRASS_2_ALT,
        TERRAIN_ROUGH_1,
        TERRAIN_ROUGH_1_ALT,
        TERRAIN_ROUGH_2,
        TERRAIN_ROUGH_2_ALT,
        TERRAIN_SWAMP_1,
        TERRAIN_SWAMP_1_ALT,
        TERRAIN_SWAMP_2,
        TERRAIN_SWAMP_2_ALT,
        TERRAIN_LAVA_1,
        TERRAIN_LAVA_1_ALT,
        TERRAIN_LAVA_2,
        TERRAIN_LAVA_2_ALT,
        TERRAIN_SNOW_1,
        TERRAIN_SNOW_1_ALT,
        TERRAIN_SNOW_2,
        TERRAIN_SNOW_2_ALT,
        TERRAIN_SAND_1,
        TERRAIN_SAND_1_ALT,
        TERRAIN_SAND_2,
        TERRAIN_SAND_2_ALT,
        TERRAIN_DIRT_1,
        TERRAIN_DIRT_1_ALT,
        TERRAIN_DIRT_2,
        TERRAIN_DIRT_2_ALT,
        TERRAIN_SUBTERRANEAN_1,
        TERRAIN_SUBTERRANEAN_1_ALT,
        TERRAIN_SUBTERRANEAN_2,
        TERRAIN_SUBTERRANEAN_2_ALT,
        TERRAIN_RIVER_WATER,
        TERRAIN_RIVER_LAVA,
        TERRAIN_RIVER_ICE,
        // The 6 "magic" special terrains - lower confidence exact terrainCode mapping, see the
        // README above.
        TERRAIN_MAGIC_ALL,
        TERRAIN_MAGIC_CHAOS_1,
        TERRAIN_MAGIC_CHAOS_2,
        TERRAIN_MAGIC_DEATH_1,
        TERRAIN_MAGIC_DEATH_2,
        TERRAIN_MAGIC_LIFE,
        TERRAIN_MAGIC_NATURE_1,
        TERRAIN_MAGIC_NATURE_2,
        TERRAIN_MAGIC_ORDER,

        TERRAIN_RIVER_WATER_ALT,
        TERRAIN_RIVER_LAVA_ALT,
        TERRAIN_RIVER_ICE_ALT,
        // Field of Glory (terrain code 18): the game's terrain-name table maps it to
        // "special.personal_combat" (two slots), see ADVENTURE_MAP.md 41.
        TERRAIN_FIELD_OF_GLORY_1,
        TERRAIN_FIELD_OF_GLORY_2,

        // WARNING!!!
        // Put all entries above this line.
        COUNT
    };
}

namespace AudioId
{
    enum : int32_t
    {
        NONE,
        MAIN_MENU,
        MISCELLANEOUS_BUTTON,
        // The adventure map's terrain music, in heroes4.exe's order (FUN_007A46A0): the base
        // terrain types 0-8.
        TERRAIN_WATER,
        TERRAIN_GRASS,
        TERRAIN_ROUGH,
        TERRAIN_SWAMP,
        TERRAIN_VOLCANIC,
        TERRAIN_SNOW,
        TERRAIN_SAND,
        TERRAIN_DIRT,
        TERRAIN_SUBTERRANEAN,
        // Picking up a material pile: heroes4.exe FUN_007914D0 plays one of the six at random
        // (SKILLS.md "Pile amounts").
        MISCELLANEOUS_PICK_UP_01,
        MISCELLANEOUS_PICK_UP_02,
        MISCELLANEOUS_PICK_UP_03,
        MISCELLANEOUS_PICK_UP_04,
        MISCELLANEOUS_PICK_UP_05,
        MISCELLANEOUS_PICK_UP_06,
        // The message dialogs' sounds: FUN_005022A0's 0x1B and 0x1C, played by a campfire, the
        // treasure objects and a treasure chest's choice.
        DIALOGUE_TREASURE,
        DIALOGUE_TREASURE_CHEST,
        // FUN_005022A0's 0x14 (a sign or ocean bottle), FUN_005020A0's 2 (a mine is claimed,
        // ADVENTURE_MAP.md 44), and the End Turn sting (FUN_004B2930 plays it as music).
        DIALOGUE_SIGN,
        MISCELLANEOUS_FLAG_MINE,
        END_TURN,
        // FUN_005022A0's 0x0F (a magic gem) and 0x03 (a Tree of Knowledge), ADVENTURE_MAP.md 45.
        DIALOGUE_POWER_UP,
        DIALOGUE_EXPERIENCE,
        // The town screen's music, one track per faction in Game::Town::factionIndex order ("sound.town.<faction>").
        TOWN_LIFE,
        TOWN_ORDER,
        TOWN_DEATH,
        TOWN_CHAOS,
        TOWN_NATURE,
        TOWN_MIGHT,
        // A building bought in a town.
        MISCELLANEOUS_TOWN_BUILD,
        // Visiting a creature dwelling (🟡 taken for FUN_005022A0's 0x12, which FUN_0043CF10 plays).
        DIALOGUE_RECRUIT,
        // The rest of FUN_005022A0's dialog table (ADVENTURE_MAP.md 43z table A) and FUN_005020A0's
        // miscellaneous sounds, for the other objects' visits (ADVENTURE_MAP.md 52..).
        DIALOGUE_ABANDONED_MINE,
        DIALOGUE_ARTIFACT,
        DIALOGUE_CREATURE_BANK,
        DIALOGUE_KINGDOM_OVERVIEW,
        DIALOGUE_LEVEL_UP,
        DIALOGUE_LUCK,
        DIALOGUE_MAGI,
        DIALOGUE_MANA,
        DIALOGUE_MARKETPLACE,
        DIALOGUE_MILITARY,
        DIALOGUE_MORALE,
        DIALOGUE_NEW_CLASS,
        DIALOGUE_NEW_MONTH,
        DIALOGUE_PORTAL,
        DIALOGUE_PUZZLE,
        DIALOGUE_QUEST,
        DIALOGUE_SANCTUARY,
        DIALOGUE_SHIPYARD,
        DIALOGUE_SHRINE,
        DIALOGUE_STABLES,
        DIALOGUE_TAVERN,
        DIALOGUE_THIEVES_GUILD,
        DIALOGUE_TOWER,
        DIALOGUE_UNIVERSITY,
        DIALOGUE_VIEW_WORLD,
        MISCELLANEOUS_DIG,
        MISCELLANEOUS_TELEPORT_IN,
        MISCELLANEOUS_TELEPORT_OUT,
        // A battle begins (FUN_005020A0's 0x20; COMBAT.md 7), and its music: heroes4.exe picks one of
        // the six at random (FUN_0062B6A0).
        COMBAT_START,
        // The results dialog's music (FUN_006AC080: combat.win / combat.lose, C12).
        COMBAT_WIN,
        COMBAT_LOSE,
        COMBAT_MUSIC_1,
        COMBAT_MUSIC_2,
        COMBAT_MUSIC_3,
        COMBAT_MUSIC_4,
        COMBAT_MUSIC_5,
        COMBAT_MUSIC_6,

        // WARNING!!!
        // Put all entries above this line.
        COUNT
    };
}

namespace ImageId
{
    // Returns the "_ALT" second-sub-variant terrain ImageId paired with a given primary terrain
    // ImageId (e.g. TERRAIN_GRASS_1 -> TERRAIN_GRASS_1_ALT), or NONE if id isn't one of the
    // primary terrain entries that has such a pairing (they're laid out as consecutive
    // primary/ALT pairs from TERRAIN_WATER_1 through TERRAIN_SUBTERRANEAN_2_ALT above).
    //
    // magic_chaos_1/magic_chaos_2 are treated the same way by explicit decision: terrainCode 16
    // only ever resolves to TERRAIN_MAGIC_CHAOS_1 (see H4Map::terrainImageId), so without this,
    // magic_chaos_2 is never drawn by anything - this pairs them exactly like a base-terrain
    // primary/ALT pair (resolvePatchImageId's per-patch hash) even though the file format calls
    // them "_1"/"_2" rather than "_ALT". Unlike the base terrains, they aren't adjacent in the
    // enum (TERRAIN_MAGIC_DEATH_1 sits between them), so this is a dedicated case rather than a
    // range check.
    inline int32_t getAltTerrainImageId( const int32_t id )
    {
        if ( id == TERRAIN_MAGIC_CHAOS_1 )
            return TERRAIN_MAGIC_CHAOS_2;
        if ( id < TERRAIN_WATER_1 || id > TERRAIN_SUBTERRANEAN_2_ALT )
            return NONE;
        const int32_t offset = id - TERRAIN_WATER_1;
        return ( offset % 2 == 0 ) ? id + 1 : NONE;
    }
}

namespace Assets
{
    const char * getImageString( const int32_t id );

    const char * getAudioString( const int32_t id );
}
