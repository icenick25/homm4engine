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
#include <set>
#include <string>
#include <vector>

#include "game_inventory.h"

// I3 (docs/INVENTORY_PLAN.md, ARTIFACTS.md 5): heroes4.exe's artifact effects - the table FUN_00659450 (default_artifacts.cpp) builds
// at 0x00AB7518, 217 artifacts, read by emulating it - and the visitors that sum them over a hero's worn slots
// (get_artifact_damage_modifier.cpp, check_artifact_influence.cpp).
namespace Game::ArtifactEffects
{
    // An effect's kind: the template number of t_artifact_prop::t_effect<base, N> (its vtable +0x0C; ARTIFACTS.md 5a has them all).
    enum Type : int32_t
    {
        MAP_MOVEMENT = 0, // percent, t_combat's bytes: +0x10 land, +0x11 sea
        ALIGNED_BONUS = 1,
        SCROLL_SPELL = 4,
        COMBAT_MOVEMENT = 5, // x 300 a hex
        CREATURE_DISCOUNT = 6,
        CREATURE_GROWTH = 7,
        OFFENSE_PERCENT = 8, // the troops' attack, percent
        WEAPON_DAMAGE = 9, // t_damage_bonus_base: base, melee / ranged, per level, element, divisor
        DEFENSE = 10, // t_combat: hundredths of the multiplier for a hero, percent for troops; melee / ranged
        OFFENSE_AGAINST_ALIGNMENT = 11,
        FRAGMENT = 13,
        FIRST_ATTACKS_IMMUNE = 15,
        HIT_POINTS_PERCENT = 16,
        SPELL_IMMUNITY = 17,
        INCOME = 18,
        PARCHMENT_SPELL = 20,
        LUCK = 22,
        MAGIC_RESISTANCE = 23,
        SPELL_POINTS = 25,
        SPELL_POINTS_DAILY = 26,
        MORALE = 27,
        NO_RETREAT = 36,
        SCOUTING = 38,
        SEA_OFFENSE_DEFENSE = 39,
        NO_BOARDING_PENALTY = 40,
        SPEED = 42,
        PERMANENT_SPELL = 43,
        TOME_SPELLS = 44,
        SPELL_POWER = 45,
        SPELL_CHARGES = 46,
        SPELL_COST = 47,
        SPELL_ON_STRIKE = 49,
        SKILL = 50,
        TERRAIN = 54,
        ATTACK = 55, // t_combat: hundredths of the multiplier; melee / ranged
        ABILITY = 56,
        GRAIL = 57,
        CAST_ONCE_IN_COMBAT = 58,
        COMBINED = 59
    };

    // Whom it is for (+8; FUN_005CFF30, the battle's filter).
    enum Target : int32_t
    {
        SELF = 0,
        ENEMY_CREATURES = 1,
        ENEMY_HEROES = 2,
        FRIENDLY_CREATURES = 3,
        FRIENDLY_HEROES = 4,
        EVERYONE = 5
    };

    // An effect: its kind and its dwords from +8 on (the target, the value, then the kind's own; spell sets' pointers are 0, their
    // spells in `spells`, ARTIFACTS.md 5f).
    struct Effect
    {
        int32_t type{ 0 };
        std::vector<int32_t> fields;
        std::vector<int32_t> spells; // its spell set (t_spell_set, +0x14): a tome's spells, the spells a cost or power change, immunities

        int32_t target() const
        {
            return fields.empty() ? SELF : fields[0];
        }
        int32_t value() const
        {
            return fields.size() > 1 ? fields[1] : 0;
        }
        // t_combat's +0x10 / +0x11 bytes.
        bool melee() const
        {
            return fields.size() > 2 && ( fields[2] & 0xFF ) != 0;
        }
        bool ranged() const
        {
            return fields.size() > 2 && ( fields[2] & 0xFF00 ) != 0;
        }
    };

    // An artifact's effects ("artifacts.<kind>.<Name>"); empty for one the table does not have.
    const std::vector<Effect> & of( const std::string & artifact );

    // The sums over the 14 worn slots (FUN_00731C20; never the backpack; the sets' combined effects are not counted - 🟡 I9's
    // relics). FUN_007255A0: the kind's values for `target` or EVERYONE.
    int32_t sum( const Game::Inventory::Equipment & worn, int32_t type, int32_t target = SELF );
    // FUN_007250C0: the attack (55) of the melee or ranged byte, any target - hundredths of the multiplier.
    int32_t attack( const Game::Inventory::Equipment & worn, bool ranged );
    // FUN_00725180 (SELF, hundredths) / FUN_007251F0 (FRIENDLY_CREATURES, percent): the defense (10) of that byte.
    int32_t defense( const Game::Inventory::Equipment & worn, int32_t target, bool ranged );
    // FUN_00725B90: magic resistance (23, SELF or EVERYONE), each r += (100 - r) x v / 100.
    int32_t magicResistance( const Game::Inventory::Equipment & worn );
    // FUN_00725760: the weapon damage (9, SELF) of the melee or ranged byte - base + per x level / divisor, all elements together.
    int32_t weaponDamage( const Game::Inventory::Equipment & worn, int32_t level, bool ranged );

    // FUN_005CFFD0 / FUN_005D02D0: what a hero's worn artifacts give one stack in battle, by the filter (FUN_005CFF30) - the stack a
    // friend or not, a hero or a creature. At sea (the battlefield +0x36C) kind 39 adds to offense and defense.
    struct Influence
    {
        int32_t movement{ 0 }; // 5, x 300 a hex
        int32_t offense{ 0 }; // 8 (+ 39 at sea), percent
        int32_t defense{ 0 }; // 10 (+ 39 at sea), percent
        int32_t luck{ 0 };
        int32_t morale{ 0 };
        int32_t resistance{ 0 }; // 23, percent
        int32_t speed{ 0 };
    };
    Influence influence( const Game::Inventory::Equipment & worn, bool friendly, bool hero, bool atSea );

    // I4 (ARTIFACTS.md 6): the effects on the map.
    // FUN_00725A40: the movement percent (kind 0) of the land (+0x10) or sea (+0x11) byte - Boots of Speed 50, the Compass 50 at sea.
    int32_t movementPercent( const Game::Inventory::Equipment & worn, bool sea );
    // FUN_007259A0: a worn artifact crosses this terrain type at a plain's cost (kind 54, its value the terrain: 2 rough, 3 swamp,
    // 4 lava, 5 snow, 6 sand, 9 / 11 ..). A bit per terrain type, as the lodges' mask.
    uint32_t easedTerrainMask( const Game::Inventory::Equipment & worn );
    // FUN_00725690: what the worn artifacts produce a day (kind 18, the seven materials from +0x10, gold first).
    std::array<int32_t, 7> income( const Game::Inventory::Equipment & worn );
    // FUN_007266D0: the best creature discount percent (kind 6, the largest - Purse of Pennypinching 10).
    int32_t creatureDiscount( const Game::Inventory::Equipment & worn );
    // FUN_007254D0: the bonus to a skill (kind 50, +0x10 the skill; the value in the skill's own unit, FUN_00732140 says how it adds).
    int32_t skillBonus( const Game::Inventory::Equipment & worn, int32_t skill );
    // FUN_00725D10 (on equipping, FUN_0072A330 / FUN_0072A4F0): the spells the worn artifacts let the hero cast - a tome's (kind 44, into
    // t_hero +0x5C8: only as far as the school's magic skill allows) and a scroll's (kind 4, +0x6D8: whatever the skill).
    std::set<int32_t> tomeSpells( const Game::Inventory::Equipment & worn );
    std::set<int32_t> scrollSpells( const Game::Inventory::Equipment & worn );
    // I5, FUN_00725300: a spell's cost for the hero - the table's cost x the product of (100 + the percent) of every kind 47 for
    // SELF or EVERYONE holding the spell / 100, + their flat values, at least 1.
    int32_t spellCost( const Game::Inventory::Equipment & worn, int32_t spell, int32_t baseCost, int32_t target = SELF );
    // I5, FUN_00725430: the spell power percent the worn artifacts add for this spell (kind 45, SELF or EVERYONE, holding it).
    int32_t spellPower( const Game::Inventory::Equipment & worn, int32_t spell );
    // FUN_00726870: whether a worn artifact gives the hero this ability (kind 56, SELF, +0x10 the ability).
    bool givesAbility( const Game::Inventory::Equipment & worn, int32_t ability );
    // I5, FUN_007267A0 (any effect of the kind worn): kind 36 (Shackles of War: no retreat or surrender), 40 (no boarding penalty).
    bool hasKind( const Game::Inventory::Equipment & worn, int32_t type );

    // ARTIFACTS.md 8b: what a hero's worn artifacts (and a whole set's bonus) put on stacks in battle.
    struct Grants
    {
        std::set<int32_t> abilities; // kind 56: heroes4.exe's ability numbers (abilityId)
        std::vector<std::pair<int32_t, int32_t>> spells; // kind 43 (power 0) and kind 58 (its power): (spell, power), lasting the battle
        std::set<int32_t> immunities; // kind 17's spells
        int32_t firstLossesBlocked{ 0 }; // kind 15 (the Robe of the Guardian): the stack's first N losses are cancelled (t_stack +0xA6C)
        int32_t movement{ 0 }; // kind 5, x 300 a hex (the hero's own; others' are Influence::movement)
        int32_t spellCostPercent{ 0 }; // kind 47 for creature casters (the Magic Amplifier -33)
    };
    // The hero's own stack (t_artifact_attribute_visitor 0x0097F160, FUN_005D09D0 at its placing, and FUN_0062DF10's cast-once visitor
    // 0x009843F4): target 0 or 5.
    Grants ownGrants( const Game::Inventory::Equipment & worn );
    // Another stack, by FUN_005CFF30's filter (the influence visitor 0x0097F11C, FUN_005D0100 / FUN_005D0300 / FUN_005D0500 / FUN_005D0530).
    Grants influenceGrants( const Game::Inventory::Equipment & worn, bool friendly, bool hero );
    // The spells a hero's worn artifacts cast on whom it strikes (kind 49, t_spell_attack_visitor 0x0097F1A4 / FUN_005D0A50 from
    // FUN_00553440): the melee (+0x14) or ranged (+0x15) byte.
    std::vector<int32_t> strikeSpells( const Game::Inventory::Equipment & worn, bool ranged );
    // heroes4.exe's ability number for a keyword (the (number, keyword) table at 0x00A63C80), -1 for none.
    int32_t abilityId( const std::string & keyword );
}
