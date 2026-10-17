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
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "game_inventory.h"

namespace H4Map
{
    struct MapData;
}

namespace engine4heroes
{
    class Sprite;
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
            int32_t alignment{ -1 }; // a hero's on the wheel (0 life .. 5 might; a creature's is its table.creatures one)
            int32_t artifactLuck{ 0 }; // L2: a hero's worn artifacts' luck and morale (effects 0x16 / 0x1B; COMBAT.md 17a)
            int32_t artifactMorale{ 0 };
            // I3: a hero's worn artifacts (Game::Inventory::Slot order), for their terms in battle (Game::ArtifactEffects, ARTIFACTS.md 5c / 5d).
            Game::Inventory::Equipment equipped{};
            // L3: a hero's backpack potions (the artifact and its spell, COMBAT.md 17a "Potions"), listed in its spell book and drunk by
            // casting the spell (no spell points; FUN_00612290 takes the potion out), and the ones drunk in this battle.
            std::vector<std::pair<std::string, int32_t>> potions;
            std::vector<std::string> potionsDrunk;
            // I6 (ARTIFACTS.md 7): a hero's worn wands and casting staffs - each worn kind 46 (t_spell_charges_base): its spell, the points
            // left (+0x14; full at the start, the battle's end refills them, FUN_00573580), at most the spell's cost x the charges rounded
            // up to the regain (FUN_00549D20), the regain a round (+0x18, FUN_005ED400). Cast from the spell book's items at the spell's
            // cost against the points (FUN_00612290), no spell points.
            struct Charges
            {
                std::string artifact;
                int32_t spell{ -1 };
                int32_t points{ 0 };
                int32_t maximum{ 0 };
                int32_t regain{ 0 };
            };
            std::vector<Charges> charges;
            // ARTIFACTS.md 8b, set as the battle starts from every hero's worn artifacts (its own and the influences, Game::ArtifactEffects
            // ::ownGrants / influenceGrants): the abilities they give (heroes4.exe numbers; t_stack +0xA70), the spells it is immune to, the
            // losses still to be cancelled (+0xA6C, the Robe of the Guardian) and its casts' cost percent (the Magic Amplifier).
            std::set<int32_t> artifactAbilities;
            std::set<int32_t> immunities;
            int32_t lossesBlocked{ 0 };
            int32_t spellCostPercent{ 0 };
            // The power of each spell its worn artifacts cast on whom it strikes (kind 49), the hero's own for the spell.
            std::map<int32_t, int32_t> strikePowers;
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
            // C11a (COMBAT.md 19): a hero fights as a stack of one - its level, the map's damage and defense bonuses (+0x18 / +0x20)
            // and the masteries of Melee (12), Archery (13) and Combat (1, "toughness") that set its numbers (-1 none).
            int32_t damageBonus{ 0 };
            int32_t defenseBonus{ 0 };
            int32_t melee{ -1 };
            int32_t archery{ -1 };
            int32_t toughness{ -1 };
            // K2 (SKILLS.md 9): its Magic Resistance (14) mastery - the hero's resistance to hostile spells (FUN_00733850).
            int32_t resistance{ -1 };
            // C11a: its spell points now and at most (vtable +0x60 / +0x3c, FUN_00729F90 / FUN_00729FF0) - the label's mana bar.
            // C11b (COMBAT.md 20): the masteries of Tactics (0), Offense (9), Defense (10) and Leadership (11) that make a hero's army's
            // bonuses (-1 none), and what its army gets: Offense / Defense percents on the attack and the defense multiplier (the speed,
            // movement, morale and luck bonuses are added to the stack's own when the battle starts).
            // C11c: a hero's name, class, 52 / 82 px portraits and the icons of its first five skills, for the panel and the dialog.
            std::string heroName;
            bool female{ false }; // C17e: for %his in forced_surrender.combat
            std::string heroClass;
            std::shared_ptr<const engine4heroes::Sprite> portrait52;
            std::shared_ptr<const engine4heroes::Sprite> portrait82;
            std::vector<std::shared_ptr<const engine4heroes::Sprite>> skillIcons;
            int32_t tactics{ -1 };
            int32_t offense{ -1 };
            int32_t defense{ -1 };
            int32_t leadership{ -1 };
            // K9 (SKILLS.md 14): its Seamanship (16) mastery - at sea it stands in for Tactics, Offense and Defense when higher.
            int32_t seamanship{ -1 };
            int32_t attackPercent{ 0 };
            int32_t defensePercent{ 0 };
            int32_t resistancePercent{ 0 }; // I3: the magic resistance its side's best hero's artifacts give it (ARTIFACTS.md 5d)
            int32_t spellPoints{ 0 };
            int32_t maxSpellPoints{ 0 };
            // S1: the combat spells the hero knows with their power for it (FUN_00865200), for the spell book and the casting.
            std::vector<std::pair<int32_t, int32_t>> spells;
            // C9: its morale and luck as it comes to the battle (COMBAT.md 17a) - the slot's "until the next battle" bonuses
            // (t_creature_stack +0x14 / +0x10) - and whether morale does not touch it (undead, mechanical).
            int32_t morale{ 0 };
            int32_t luck{ 0 };
            bool moraleImmune{ false };
            // A1: the top creature's wounds (a hero's own) it brings from the map (t_creature_stack +0xA8), carried back in CombatReport::wounds.
            int32_t wounds{ 0 };
            // A2: the spell effects it brings from the map (the boosts, until this battle), put on when the battle starts.
            std::vector<int32_t> effects;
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
        // C16e (COMBAT.md 30k), FUN_007E6740: why Retreat / Surrender are refused (the battle record's +0x74 / +0x7C) - 0 a town to go to,
        // 3 the town's defender (retreat) / against neutrals (surrender), 4 the way blocked, 5 every way held by the enemy, 6 the only towns
        // too close, 7 no town.
        int32_t retreatStatus{ 0 };
        int32_t surrenderStatus{ 0 };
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
        // K9 (SKILLS.md 14): a ship battle (battle +0x36C) - either army aboard a ship: the ship decks as the field, Seamanship in the
        // heroes' bonuses, sea_bonus creatures stronger, obstacles scored as on water.
        bool atSea{ false };
        // C17 (COMBAT.md 29d): this battle is fought as Quick Combat whatever the setting says - "Use Quick Combat" when the enemy
        // turns to flee (FUN_0080A080's third argument).
        bool quick{ false };
        // K9: each side's ship alignment (Ship::alignment, -1 not aboard), which picks the ship decks (battlefield_preset_map).
        int32_t attackerShip{ -1 };
        int32_t defenderShip{ -1 };
        // C16a (COMBAT.md 30): a battle against a town (battle +0xC4) - the defender is its garrison - and the town's castle:
        // its faction (CombatSiege::factionIndex) and level (0 no walls, 1 fort, 2 citadel, 3 castle; battlefield +0x60).
        bool town{ false };
        int32_t castleFaction{ -1 };
        int32_t castleLevel{ 0 };
        // C16f (COMBAT.md 30l): the defender stands on a bridge's deck (the battle point's plane, battle +0x20): the bridge field and
        // formation 5 for both sides.
        bool bridge{ false };
    };

    enum class CombatOutcome
    {
        // The screen was left without a result (C1: Retreat or Surrender close it; nothing changes).
        LEFT,
        // C8b: the played side retreated or surrendered (its costs come with C12).
        RETREATED,
        SURRENDERED,
        // C12a: the battle was fought out - the played side (the attacker) won, lost, or everyone died.
        WON,
        LOST,
        BOTH_DIED,
        // C17e (COMBAT.md 32): the computer's side (a hero's army) gave up - it retreated, or surrendered and paid (`CombatReport::goldPaid`);
        // the played side has won.
        ENEMY_RETREATED,
        ENEMY_SURRENDERED,
    };

    // What a battle left, per side and army slot (C12a, for the map in C12b): the creatures lost and the ones left.
    struct CombatReport
    {
        CombatOutcome outcome{ CombatOutcome::LEFT };
        std::array<std::array<int32_t, 7>, 2> lost{};
        std::array<std::array<int32_t, 7>, 2> left{};
        std::array<std::array<int32_t, 7>, 2> wounds{}; // A1: the wounds the survivors carry on
        std::array<std::array<std::vector<std::string>, 7>, 2> potionsDrunk{}; // L3: the potions each hero drank, to leave its backpack
        std::array<std::array<int32_t, 7>, 2> angelOnMember{}; // COMBAT.md 17a: Guardian Angel on the member - 1 put on (an Immortality cast), -1 lost (it raised the dead stack)
        // C12c: what a surrender cost (gold) and the town the retreating or surrendering army goes to.
        int32_t goldPaid{ 0 };
        std::string town;
        // The creature of each slot as the battle arranged them (the computer's side splits its stacks over slots) and -1 for a hero or an empty one.
        std::array<std::array<int32_t, 7>, 2> creature{ { { -1, -1, -1, -1, -1, -1, -1 }, { -1, -1, -1, -1, -1, -1, -1 } } };
    };

    // Opens the battle screen over everything and runs it until it is left.
    CombatOutcome showCombatScreen( const CombatSetup & setup, CombatReport * report = nullptr );

    // M10: the game's end (heroes4.exe t_win_lose_window, FUN_004C5D00 -> FUN_004A3450): bink.win_game or bink.lose_game over a
    // black screen, centred (its offsets 0x70 / 0x54 at 1024, 0xF0 / 0xD4 at 1280); a click or a key ends it.
    void playGameOverVideo( bool won );
}
