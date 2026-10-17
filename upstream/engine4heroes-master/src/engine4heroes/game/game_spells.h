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

// heroes4.exe's spells (t_spell, table.spells.h4d): ids 0-187 are spells, the map editor's H4Spell order
// - the order the heroes' known-spell bits, the shrines' and towns' 24-byte masks and the guilds' lists
// use - then the potions. Read once from the table; nothing is drawn here.
namespace Game::Spells
{
    // The spells proper (heroes4.exe loops to 0xBC); the potions follow.
    constexpr int32_t COUNT = 188;

    struct Info
    {
        std::string name; // the table's Name (column 1; the editor's name until matched): what the guild shows
        std::string keyword; // table.spells.h4d's Keyword
        std::string shortName; // Short Name: what the guild's slots show
        std::string helpText; // Help Text: a spell's page
        std::string flavorText; // Flavor Text: under the help text when it fits
        std::string guildHeroText; // Mage Guild Hero Text ("%hero_name knows %spell_name.")
        std::string spellBookText; // Spell Book Hero Text (column 36): the line under a spell in the spell book
        int32_t level{ 0 }; // 1-5; 0 for none (creature abilities, potions)
        int32_t cost{ 0 }; // spell points
        int32_t school{ -1 }; // 0 life, 1 order, 2 death, 3 chaos, 4 nature
        // Power (columns 6-8, record +0x28 / +0x2C / +0x30): Base, Increase, Per Level (FUN_00865200).
        int32_t powerBase{ 0 };
        int32_t powerIncrease{ 0 };
        int32_t powerPerLevel{ 0 };
        std::string summonedCreature; // column 9: a creature keyword
        // The spell book's categories (FUN_00864C30 flags): Adventure (column 10, 0x1), Blessing (11, 0x200), Combat
        // (12, 0x800), Curse (13, 0x1000).
        bool adventure{ false };
        bool blessing{ false };
        bool combat{ false };
        bool curse{ false };
        bool damage{ false }; // column 14 (flag 0x2000): Sorcery adds to its power
        bool summoning{ false }; // column 15 (flag 0x4000000): its power buys creatures
        // C10c, what FUN_005B3330 tests (COMBAT.md 18f): columns 17 Elementals, 20 Mechanical, 21 Undead (the spell takes hold on
        // them), 24 Cold (flag 0x400), 25 Fear (0x4000), 26 Fire (0x8000), 29 Mind, 30 Resisted (0x800000), 31 Resisted if Enemy
        // (0x1000000).
        // S4 (COMBAT.md 28d): columns 18 Enemies (flag 4) and 19 Friends (flag 8) - who it can be cast on (FUN_005B3F80, inside FUN_005B3330 when there is a caster).
        bool enemies{ false };
        bool friends{ false };
        bool affectsElementals{ false };
        bool affectsMechanical{ false };
        bool affectsUndead{ false };
        bool cannotBeDispelled{ false }; // column 23 (flag 0x400000)
        bool cold{ false };
        bool fear{ false };
        bool fire{ false };
        bool mind{ false };
        bool resisted{ false };
        bool resistedIfEnemy{ false };
        bool lineOfSight{ false }; // column 28 (flag 0x80000): the caster must see its target (FUN_005707F0)
        bool teachable{ false }; // column 32 (flag 0x10000000): guilds and shrines teach it
        bool highPriority{ false }; // column 37 (flag 0x40000): a guild offers one of these first
        // D6c (COMBAT.md 31g): the AI columns - 38 Type (record +0x80, by the keyword list 0x00995190: 0 blessing, 1 curse, 2 damage,
        // 3 hand_of_death, 4 healing, 5 resurrection, 6 sacrifice, 7 summoning; -1 empty or another word), 39 Defense (flag 0x40),
        // 40 Magic (0x80), 41 Mass Effect (0x100000), 42 Offense (0x100), 43 Value (+0x84).
        int32_t aiType{ -1 };
        bool aiDefense{ false };
        bool aiMagic{ false };
        bool aiMass{ false };
        bool aiOffense{ false };
        int32_t aiValue{ 0 };
    };

    // A spell's row; an empty Info (level 0, school -1) for an id the table does not have.
    const Info & info( int32_t spell );

    // A spell's power for a caster (FUN_00865200): `percent` the caster's power percentage, `level` its
    // level. Base * percent / 100 without an increase, else (Base * Per Level + Increase * level) *
    // percent / (Per Level * 100).
    int32_t power( int32_t spell, int32_t level, int32_t percent );

    // The power percentage of a hero (FUN_0072DB90) from its skills' masteries (-1 none, 0 Basic ..
    // 4 Grandmaster): 100 + 20 per mastery of the school's power skill (Spirit, Mind, Demonology,
    // Pyromancy, Meditation) + for a damage spell 20 per mastery of Sorcery + `ownerBonus`, the owner's
    // grailBonus for the spell's school (FUN_00410040). 🟡 Not here: the artifacts' bonus (FUN_00725430).
    int32_t powerPercent( int32_t spell, int32_t schoolPowerMastery, int32_t sorceryMastery, int32_t ownerBonus = 0 );

    // The skill whose mastery raises a school's power (0x00989014): 22, 25, 28, 31, 34.
    int32_t powerSkill( int32_t school );

    // K8 (SKILLS.md 15): what a player's Grail building adds to its casters' power in percent for a school
    // (FUN_00410040: 0x009708EC[school] when t_player vtable +4 FUN_007E1A30(school) finds one of its towns of
    // that type with the grail built) - 50 for Life, Order, Death and Chaos, 25 for Nature. 0 for other ids.
    int32_t grailBonus( int32_t school );

    // K8: whether a hero may cast a spell it knows (t_hero +8 vtable +0x6C, FUN_0072DC10): its level at most the
    // mastery of the school's magic skill (4 + school; -1 none) + 1 - Basic Life Magic casts level 1 Life spells ..
    // Grandmaster level 5. The spell book and the guild's hero list show only these.
    bool masteryAllows( int32_t spell, int32_t schoolMagicMastery );

    // The icon layers of a school's spells, named by spell name: size 52 or 180 (82 for order only).
    std::string iconResource( int32_t school, int32_t size );

    // Whether a 24-byte spell mask (bit i = spell id i, LSB first) holds `spell`. An empty mask, or one
    // too short to reach the spell, is `whenMissing`.
    bool inMask( const std::vector<uint8_t> & mask, int32_t spell, bool whenMissing );
}
