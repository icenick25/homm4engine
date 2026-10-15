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

#include "resource_id.h"

#include <array>

namespace
{
    struct ResourceInfo final
    {
        int32_t id{ 0 };
        const char * string{ nullptr };
    };

    constexpr std::array<ResourceInfo, ImageId::COUNT> imageNames{ { { ImageId::NONE, "" },
                                                                 { ImageId::LAYERS_MENU_MAIN_0800, "layers.menu.main.0800.h4d" },
                                                                 { ImageId::LAYERS_MENU_MAIN_1024, "layers.menu.main.1024.h4d" },
                                                                 { ImageId::LAYERS_MENU_MAIN_1280, "layers.menu.main.1280.h4d" },
                                                                 { ImageId::BITMAP_RAW_MENU_MAIN_0800, "bitmap_raw.menu.main.0800.h4d" },
                                                                 { ImageId::BITMAP_RAW_MENU_MAIN_1024, "bitmap_raw.menu.main.1024.h4d" },
                                                                 { ImageId::BITMAP_RAW_MENU_MAIN_1280, "bitmap_raw.menu.main.1280.h4d" },
                                                                 { ImageId::ANIMATION_SAMPLE_CURSOR, "animation.sample_cursor.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_10, "font.prose_antique.10.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_12, "font.prose_antique.12.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_14, "font.prose_antique.14.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_16, "font.prose_antique.16.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_18, "font.prose_antique.18.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_20, "font.prose_antique.20.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_22, "font.prose_antique.22.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_24, "font.prose_antique.24.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_26, "font.prose_antique.26.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_28, "font.prose_antique.28.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_30, "font.prose_antique.30.h4d" },
                                                                 { ImageId::FONT_PROSE_ANTIQUE_36, "font.prose_antique.36.h4d" },
                                                                 { ImageId::FONT_SCRIPT_18, "font.script.18.h4d" },
                                                                 { ImageId::LAYERS_DIALOG_GENERIC, "layers.dialog.generic.h4d" },
                                                                { ImageId::LAYERS_BUTTON_OK, "layers.button.ok.h4d" },
                                                                { ImageId::LAYERS_BUTTON_CANCEL, "layers.button.cancel.h4d" },
                                                                { ImageId::LAYERS_DIALOG_TITLE, "layers.text_background.small.h4d" },
                                                                { ImageId::LAYERS_DIALOG_TITLE_SCROLL, "layers.dialog.title.h4d" },
                                                                { ImageId::LAYERS_DIALOG_TREASURE_CHEST, "layers.dialog.treasure_chest.h4d" },
                                                                { ImageId::LAYERS_DIALOG_BOOTY, "layers.dialog.booty.h4d" },
                                                                { ImageId::LAYERS_TEXT_BACKGROUND_LARGE, "layers.text_background.large.h4d" },
                                                                { ImageId::LAYERS_BUTTON_SKILL_FRAME, "layers.button.skill_frame.h4d" },
                                                                { ImageId::LAYERS_DIALOG_OPTIONS, "layers.dialog.options.h4d" },
                                                                 { ImageId::LAYERS_BUTTON_CHECKBOX, "layers.button.checkbox.h4d" },
                                                                 { ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, "layers.control.horizontal_scroll.h4d" },
                                                                 { ImageId::LAYERS_OPTIONS_MENU, "layers.options_menu.h4d" },
                                                                 { ImageId::LAYERS_OPTIONS, "layers.options.h4d" },
                                                                 { ImageId::LAYERS_CURL_SCROLL, "layers.Curl_Scroll.h4d" },
                                                                 { ImageId::LAYERS_DIALOG_SCROLL_MENU, "layers.dialog.scroll_menu.h4d" },
                                                                 { ImageId::LAYERS_SCROLL_MENU, "layers.scroll_menu.h4d" },
                                                                 { ImageId::LAYERS_LOAD_GAME, "layers.dialog.load_game.h4d" },
                                                                 { ImageId::LAYERS_LARGE_BUTTON, "layers.button.large.h4d" },
                                                                 { ImageId::LAYERS_VERTICAL_SCROLL, "layers.control.vertical_scroll.h4d" },
                                                                 { ImageId::LAYERS_NEW_GAME, "layers.dialog.new_game.h4d" },
                                                                 { ImageId::SCENARIO_DIFFICULTY, "layers.icons.difficulty.h4d" },
                                                                 { ImageId::SCENARIO_VERSION, "layers.icons.map_type.h4d" },
                                                                 { ImageId::LAYERS_NEW_GAME_DETAILS, "layers.dialog.new_game_details.h4d" },
                                                                 { ImageId::LAYERS_ICONS_FLAGS, "layers.icons.flags.16.h4d" },
                                                                 { ImageId::LAYERS_NEW_GAME_OPTIONS, "layers.dialog.new_game_options.h4d" },
                                                                 { ImageId::LAYERS_BUTTON_ARROWS, "layers.button.arrows.h4d" },
                                                                 { ImageId::LAYERS_ICONS_FLAGS_38, "layers.icons.flags.38.h4d" },
                                                                 { ImageId::LAYERS_ICONS_DIFFICULTY_60, "layers.icons.difficulty_60.h4d" },
                                                                 { ImageId::LAYERS_ICONS_MATERIALS_32, "layers.icons.materials.32.h4d" },
                                                                 { ImageId::LAYERS_ICONS_MATERIALS_64, "layers.icons.materials.64.h4d" },
                                                                 { ImageId::LAYERS_ICONS_STATS_44, "layers.icons.stats.44.h4d" },
                                                                 { ImageId::TERRAIN_WATER_1, "terrain.water.1.1.h4d" },
                                                                 { ImageId::TERRAIN_WATER_1_ALT, "terrain.water.1.2.h4d" },
                                                                 { ImageId::TERRAIN_WATER_2, "terrain.water.2.1.h4d" },
                                                                 { ImageId::TERRAIN_WATER_2_ALT, "terrain.water.2.2.h4d" },
                                                                 { ImageId::TERRAIN_GRASS_1, "terrain.grass.1.1.h4d" },
                                                                 { ImageId::TERRAIN_GRASS_1_ALT, "terrain.grass.1.2.h4d" },
                                                                 { ImageId::TERRAIN_GRASS_2, "terrain.grass.2.1.h4d" },
                                                                 { ImageId::TERRAIN_GRASS_2_ALT, "terrain.grass.2.2.h4d" },
                                                                 { ImageId::TERRAIN_ROUGH_1, "terrain.rough.1.1.h4d" },
                                                                 { ImageId::TERRAIN_ROUGH_1_ALT, "terrain.rough.1.2.h4d" },
                                                                 { ImageId::TERRAIN_ROUGH_2, "terrain.rough.2.1.h4d" },
                                                                 { ImageId::TERRAIN_ROUGH_2_ALT, "terrain.rough.2.2.h4d" },
                                                                 { ImageId::TERRAIN_SWAMP_1, "terrain.swamp.1.1.h4d" },
                                                                 { ImageId::TERRAIN_SWAMP_1_ALT, "terrain.swamp.1.2.h4d" },
                                                                 { ImageId::TERRAIN_SWAMP_2, "terrain.swamp.2.1.h4d" },
                                                                 { ImageId::TERRAIN_SWAMP_2_ALT, "terrain.swamp.2.2.h4d" },
                                                                 { ImageId::TERRAIN_LAVA_1, "terrain.lava.1.1.h4d" },
                                                                 { ImageId::TERRAIN_LAVA_1_ALT, "terrain.lava.1.2.h4d" },
                                                                 { ImageId::TERRAIN_LAVA_2, "terrain.lava.2.1.h4d" },
                                                                 { ImageId::TERRAIN_LAVA_2_ALT, "terrain.lava.2.2.h4d" },
                                                                 { ImageId::TERRAIN_SNOW_1, "terrain.snow.1.1.h4d" },
                                                                 { ImageId::TERRAIN_SNOW_1_ALT, "terrain.snow.1.2.h4d" },
                                                                 { ImageId::TERRAIN_SNOW_2, "terrain.snow.2.1.h4d" },
                                                                 { ImageId::TERRAIN_SNOW_2_ALT, "terrain.snow.2.2.h4d" },
                                                                 { ImageId::TERRAIN_SAND_1, "terrain.sand.1.1.h4d" },
                                                                 { ImageId::TERRAIN_SAND_1_ALT, "terrain.sand.1.2.h4d" },
                                                                 { ImageId::TERRAIN_SAND_2, "terrain.sand.2.1.h4d" },
                                                                 { ImageId::TERRAIN_SAND_2_ALT, "terrain.sand.2.2.h4d" },
                                                                 { ImageId::TERRAIN_DIRT_1, "terrain.dirt.1.1.h4d" },
                                                                 { ImageId::TERRAIN_DIRT_1_ALT, "terrain.dirt.1.2.h4d" },
                                                                 { ImageId::TERRAIN_DIRT_2, "terrain.dirt.2.1.h4d" },
                                                                 { ImageId::TERRAIN_DIRT_2_ALT, "terrain.dirt.2.2.h4d" },
                                                                 { ImageId::TERRAIN_SUBTERRANEAN_1, "terrain.subterranean.1.1.h4d" },
                                                                 { ImageId::TERRAIN_SUBTERRANEAN_1_ALT, "terrain.subterranean.1.2.h4d" },
                                                                 { ImageId::TERRAIN_SUBTERRANEAN_2, "terrain.subterranean.2.1.h4d" },
                                                                 { ImageId::TERRAIN_SUBTERRANEAN_2_ALT, "terrain.subterranean.2.2.h4d" },
                                                                 { ImageId::TERRAIN_RIVER_WATER, "terrain.river.water.1.h4d" },
                                                                 { ImageId::TERRAIN_RIVER_LAVA, "terrain.river.lava.1.h4d" },
                                                                 { ImageId::TERRAIN_RIVER_ICE, "terrain.river.ice.1.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_ALL, "terrain.magic.all.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_CHAOS_1, "terrain.magic.chaos.1.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_CHAOS_2, "terrain.magic.chaos.2.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_DEATH_1, "terrain.magic.death.1.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_DEATH_2, "terrain.magic.death.2.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_LIFE, "terrain.magic.life.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_NATURE_1, "terrain.magic.nature.1.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_NATURE_2, "terrain.magic.nature.2.h4d" },
                                                                 { ImageId::TERRAIN_MAGIC_ORDER, "terrain.magic.order.h4d" },
                                                                 { ImageId::TERRAIN_RIVER_WATER_ALT, "terrain.river.water.2.h4d" },
                                                                 { ImageId::TERRAIN_RIVER_LAVA_ALT, "terrain.river.lava.2.h4d" },
                                                                 { ImageId::TERRAIN_RIVER_ICE_ALT, "terrain.river.ice.2.h4d" },
                                                                 { ImageId::TERRAIN_FIELD_OF_GLORY_1, "terrain.special.personal_combat.1.h4d" },
                                                                 { ImageId::TERRAIN_FIELD_OF_GLORY_2, "terrain.special.personal_combat.2.h4d" } } };

    // getImageString()/getAudioString() index these tables POSITIONALLY - imageNames[id] -
    // so every row's position in the table must equal its own id. Nothing enforced that, and
    // the three TERRAIN_RIVER_*_ALT rows were once placed next to the other river entries
    // while the enum declares them last. That silently shifted every row from
    // TERRAIN_MAGIC_ALL onwards by three, so each magic terrain loaded a river's artwork
    // (scorched earth rendered as lava-vs-ice, magic plains as flat water) and each river
    // _ALT loaded a magic atlas, whose differing frame count left transparent holes. The id
    // field existed all along but was never checked; this turns that whole class of mistake
    // into a compile error. See section 27 of
    // open-engine/local/h4-modding-reference/ADVENTURE_MAP.md.
    template <size_t N>
    constexpr bool isIndexedById( const std::array<ResourceInfo, N> & table )
    {
        for ( size_t i = 0; i < N; ++i ) {
            if ( table[i].id != static_cast<int32_t>( i ) ) {
                return false;
            }
        }
        return true;
    }

    constexpr std::array<ResourceInfo, AudioId::COUNT> audioNames{ {
        { AudioId::NONE, "" },
        { AudioId::MAIN_MENU, "sound.main_menu.h4d" },
        { AudioId::MISCELLANEOUS_BUTTON, "sound.miscellaneous.button.h4d" },
        { AudioId::TERRAIN_WATER, "sound.terrain.water.h4d" },
        { AudioId::TERRAIN_GRASS, "sound.terrain.grass.h4d" },
        { AudioId::TERRAIN_ROUGH, "sound.terrain.rough.h4d" },
        { AudioId::TERRAIN_SWAMP, "sound.terrain.swamp.h4d" },
        { AudioId::TERRAIN_VOLCANIC, "sound.terrain.volcanic.h4d" },
        { AudioId::TERRAIN_SNOW, "sound.terrain.snow.h4d" },
        { AudioId::TERRAIN_SAND, "sound.terrain.sand.h4d" },
        { AudioId::TERRAIN_DIRT, "sound.terrain.dirt.h4d" },
        { AudioId::TERRAIN_SUBTERRANEAN, "sound.terrain.subterranean.h4d" },
        { AudioId::MISCELLANEOUS_PICK_UP_01, "sound.miscellaneous.pick_up.01.h4d" },
        { AudioId::MISCELLANEOUS_PICK_UP_02, "sound.miscellaneous.pick_up.02.h4d" },
        { AudioId::MISCELLANEOUS_PICK_UP_03, "sound.miscellaneous.pick_up.03.h4d" },
        { AudioId::MISCELLANEOUS_PICK_UP_04, "sound.miscellaneous.pick_up.04.h4d" },
        { AudioId::MISCELLANEOUS_PICK_UP_05, "sound.miscellaneous.pick_up.05.h4d" },
        { AudioId::MISCELLANEOUS_PICK_UP_06, "sound.miscellaneous.pick_up.06.h4d" },
        { AudioId::DIALOGUE_TREASURE, "sound.dialogue.treasure.h4d" },
        { AudioId::DIALOGUE_TREASURE_CHEST, "sound.dialogue.treasure_chest.h4d" },
        { AudioId::DIALOGUE_SIGN, "sound.dialogue.sign.h4d" },
        { AudioId::MISCELLANEOUS_FLAG_MINE, "sound.miscellaneous.flag_mine.h4d" },
        { AudioId::END_TURN, "sound.end_turn.h4d" },
        { AudioId::DIALOGUE_POWER_UP, "sound.dialogue.power_up.h4d" },
        { AudioId::DIALOGUE_EXPERIENCE, "sound.dialogue.experience.h4d" },
        { AudioId::TOWN_LIFE, "sound.town.life.h4d" },
        { AudioId::TOWN_ORDER, "sound.town.order.h4d" },
        { AudioId::TOWN_DEATH, "sound.town.death.h4d" },
        { AudioId::TOWN_CHAOS, "sound.town.chaos.h4d" },
        { AudioId::TOWN_NATURE, "sound.town.nature.h4d" },
        { AudioId::TOWN_MIGHT, "sound.town.might.h4d" },
        { AudioId::MISCELLANEOUS_TOWN_BUILD, "sound.miscellaneous.town_build.h4d" },
        { AudioId::DIALOGUE_RECRUIT, "sound.dialogue.recruit.h4d" },
        { AudioId::DIALOGUE_ABANDONED_MINE, "sound.dialogue.abandoned_mine.h4d" },
        { AudioId::DIALOGUE_ARTIFACT, "sound.dialogue.artifact.h4d" },
        { AudioId::DIALOGUE_CREATURE_BANK, "sound.dialogue.creature_bank.h4d" },
        { AudioId::DIALOGUE_KINGDOM_OVERVIEW, "sound.dialogue.kingdom_overview.h4d" },
        { AudioId::DIALOGUE_LEVEL_UP, "sound.dialogue.level_up.h4d" },
        { AudioId::DIALOGUE_LUCK, "sound.dialogue.luck.h4d" },
        { AudioId::DIALOGUE_MAGI, "sound.dialogue.magi.h4d" },
        { AudioId::DIALOGUE_MANA, "sound.dialogue.mana.h4d" },
        { AudioId::DIALOGUE_MARKETPLACE, "sound.dialogue.marketplace.h4d" },
        { AudioId::DIALOGUE_MILITARY, "sound.dialogue.military.h4d" },
        { AudioId::DIALOGUE_MORALE, "sound.dialogue.morale.h4d" },
        { AudioId::DIALOGUE_NEW_CLASS, "sound.dialogue.new_class.h4d" },
        { AudioId::DIALOGUE_NEW_MONTH, "sound.dialogue.new_month.h4d" },
        { AudioId::DIALOGUE_PORTAL, "sound.dialogue.portal.h4d" },
        { AudioId::DIALOGUE_PUZZLE, "sound.dialogue.puzzle.h4d" },
        { AudioId::DIALOGUE_QUEST, "sound.dialogue.quest.h4d" },
        { AudioId::DIALOGUE_SANCTUARY, "sound.dialogue.sanctuary.h4d" },
        { AudioId::DIALOGUE_SHIPYARD, "sound.dialogue.shipyard.h4d" },
        { AudioId::DIALOGUE_SHRINE, "sound.dialogue.shrine.h4d" },
        { AudioId::DIALOGUE_STABLES, "sound.dialogue.stables.h4d" },
        { AudioId::DIALOGUE_TAVERN, "sound.dialogue.tavern.h4d" },
        { AudioId::DIALOGUE_THIEVES_GUILD, "sound.dialogue.thieves_guild.h4d" },
        { AudioId::DIALOGUE_TOWER, "sound.dialogue.tower.h4d" },
        { AudioId::DIALOGUE_UNIVERSITY, "sound.dialogue.university.h4d" },
        { AudioId::DIALOGUE_VIEW_WORLD, "sound.dialogue.view_world.h4d" },
        { AudioId::MISCELLANEOUS_DIG, "sound.miscellaneous.dig.h4d" },
        { AudioId::MISCELLANEOUS_TELEPORT_IN, "sound.miscellaneous.teleport_in.h4d" },
        { AudioId::MISCELLANEOUS_TELEPORT_OUT, "sound.miscellaneous.teleport_out.h4d" },
        { AudioId::COMBAT_START, "sound.combat.start.h4d" },
        { AudioId::COMBAT_WIN, "sound.combat.win.h4d" },
        { AudioId::COMBAT_LOSE, "sound.combat.lose.h4d" },
        { AudioId::COMBAT_MUSIC_1, "sound.combat.music.1.h4d" },
        { AudioId::COMBAT_MUSIC_2, "sound.combat.music.2.h4d" },
        { AudioId::COMBAT_MUSIC_3, "sound.combat.music.3.h4d" },
        { AudioId::COMBAT_MUSIC_4, "sound.combat.music.4.h4d" },
        { AudioId::COMBAT_MUSIC_5, "sound.combat.music.5.h4d" },
        { AudioId::COMBAT_MUSIC_6, "sound.combat.music.6.h4d" },
    } };
    static_assert( isIndexedById( imageNames ), "imageNames must be ordered by ImageId - see isIndexedById" );
    static_assert( isIndexedById( audioNames ), "audioNames must be ordered by AudioId - see isIndexedById" );
}

namespace Assets
{
    const char * getImageString( const int32_t id )
    {
        if ( id >= ImageId::COUNT || id <= ImageId::NONE ) {
            return "";
        }

        return imageNames[id].string;
    }

    const char * getAudioString( const int32_t id )
    {
        if ( id >= AudioId::COUNT || id <= AudioId::NONE ) {
            return "";
        }

        return audioNames[id].string;
    }
}
