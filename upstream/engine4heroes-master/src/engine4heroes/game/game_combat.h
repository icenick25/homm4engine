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
#include <utility>
#include <vector>

namespace H4Map
{
    struct MapData;
}

// The tactical battle screen (COMBAT.md, docs/COMBAT_PLAN.md). C1 (2026-10-12): the screen opens
// from the adventure map with its frame, buttons, start sound and music, and is left again without a
// result. C2: the battlefield's ground (combat_battlefield.h); C3 its obstacles (combat_obstacles.h); C4 the
// armies standing on it (combat_armies.h); C5 turns and moving (combat_turns.h); C6 melee and C7 shooting
// (combat_melee.h); C8 the creature panel, its action messages, Wait / Defend and the panel's help (game_combat.cpp).
// The other rules come in the later items.
namespace Game
{
    // One side of a battle as the map hands it over.
    struct CombatArmy
    {
        std::string name; // for the log: "the hero's army", "Creature bank guards", ...
        uint8_t player{ 6 }; // H4Player colour id, 6 = neutral
        bool hero{ false }; // a hero leads it
        std::vector<std::pair<int32_t, int32_t>> creatures; // (creature id, count), slot order

        // The seven army slots as they go into battle (C4): a creature stack or a hero, each with its
        // combat figure (a "combat_actor.*" resource).
        struct Stack
        {
            int32_t creature{ -1 };
            int32_t count{ 0 };
            bool hero{ false };
            std::string figure;
            bool ranged{ false }; // a shooter (or a hero): the computer's arrangement puts it behind
            int32_t speed{ 0 }; // table.creatures Speed; a hero 6 + its bonus (COMBAT.md 11a)
            int32_t movement{ 0 }; // movement points: Move x 100, a hero 2400 (11c)
            bool flying{ false };
            // C8b: a hero's level and its Charm / Diplomacy mastery (-1 none, 0 basic .. 4 grandmaster), for the surrender
            // cost (COMBAT.md 15a).
            int32_t level{ 0 };
            int32_t charm{ -1 };
            int32_t diplomacy{ -1 };
            // C9: its morale and luck as it comes to the battle (COMBAT.md 17a) - the slot's "until the next battle" bonuses
            // (t_creature_stack +0x14 / +0x10) - and whether morale does not touch it (undead, mechanical).
            int32_t morale{ 0 };
            int32_t luck{ 0 };
            bool moraleImmune{ false };
            bool empty() const
            {
                return !hero && count <= 0;
            }
        };
        std::array<Stack, 7> slots{};
        int32_t formation{ 0 }; // the army screen's: 0 loose, 1 tight, 2 square (COMBAT.md 10a)
        bool computer{ false }; // neutral or a computer player's: heroes4.exe arranges it first (10b)
        // C8b: what Retreat and Surrender need (COMBAT.md 15a) - the player's gold and the town its army would go to (empty:
        // none).
        int32_t gold{ 0 };
        std::string retreatTown;
    };

    struct CombatSetup
    {
        CombatArmy attacker;
        CombatArmy defender;
        // The adventure-map terrain type (0..18, ADVENTURE_MAP.md 43w) the battle is fought on, for
        // the log. -1 when not known.
        int32_t terrain{ -1 };
        // Where the battle is fought - the battlefield takes its ground from the map around this tile
        // (C2). `row` / `col` as TileGrid takes them (one-based); no map gives a plain grass field.
        const H4Map::MapData * map{ nullptr };
        int32_t level{ 0 };
        int32_t row{ 0 };
        int32_t col{ 0 };
    };

    enum class CombatOutcome
    {
        // The screen was left without a result (C1: Retreat or Surrender close it; nothing changes).
        LEFT,
        // C8b: the played side retreated or surrendered (its costs come with C12).
        RETREATED,
        SURRENDERED,
    };

    // Opens the battle screen over everything and runs it until it is left.
    CombatOutcome showCombatScreen( const CombatSetup & setup );
}
