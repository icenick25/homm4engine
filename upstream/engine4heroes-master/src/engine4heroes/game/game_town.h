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
#include <functional>
#include <string>
#include <vector>

#include "h4c_map_data.h"

// A town's buildings and what they do, as heroes4.exe's town.cpp has them (TOWN_SCREEN.md 4):
// the t_town_building enum, the per-faction building table, the prerequisites, which building
// replaces which on screen, buying one, and the daily income and creature growth. No drawing here;
// the town screen (game_townscreen) and the adventure map use it.
namespace Game::Town
{
    // t_town_building (TOWN_SCREEN.md 4a). Bit N of a town's masks is building N.
    enum Building : int32_t
    {
        VILLAGE_HALL = 0x00,
        TOWN_HALL = 0x01,
        CITY_HALL = 0x02,
        FORT = 0x03,
        CITADEL = 0x04,
        CASTLE = 0x05,
        SHIPYARD = 0x06,
        CARAVAN = 0x07,
        PRISON = 0x08,
        TAVERN = 0x09,
        BLACKSMITH = 0x0A,
        GRAIL = 0x0B,
        DWELLING_FIRST = 0x0C, // two per level: 0x0C/0x0D level 1 ... 0x12/0x13 level 4
        DWELLING_LAST = 0x13,
        MAGE_GUILD_1 = 0x14,
        MAGE_GUILD_5 = 0x18,
        LIBRARY_1 = 0x19,
        LIBRARY_2 = 0x1A,
        SEMINARY = 0x1B,
        STABLES = 0x1C,
        ABBEY = 0x1D,
        UNIVERSITY = 0x1E,
        TREASURY = 0x1F,
        SKELETON_TRANSFORMER = 0x20,
        NECROMANCY_AMPLIFIER = 0x21,
        ACADEMY = 0x22,
        TRAINING_GROUNDS = 0x23,
        MANA_VORTEX = 0x24,
        CREATURE_PORTAL = 0x25,
        RAINBOW = 0x26,
        GROVE = 0x27,
        BREEDING_PIT = 0x28,
        MAGIC_DAMPENER = 0x29,
        ARENA = 0x2A,
        BUILDING_COUNT = 0x2B
    };

    using Mask = uint64_t;
    using Materials = std::array<int32_t, H4Map::MATERIAL_COUNT>;

    constexpr Mask bit( const int32_t building )
    {
        return Mask{ 1 } << building;
    }

    // heroes4.exe's faction index for this part of the code (t_town_type): 0 life, 1 order,
    // 2 death, 3 chaos, 4 nature, 5 might; -1 for a name that is none of them.
    int32_t factionIndex( const std::string & faction );

    // One row of table.buildings.h4d for a faction (heroes4.exe DAT_00AA1530, TOWN_SCREEN.md 4b).
    struct BuildingInfo
    {
        std::string keyword; // "village hall", matched against the layout's layer names
        std::string name; // as the game shows it ("Holy Cathedral Level 1")
        std::string help;
        Materials cost{};
    };
    // Null when the faction has no such building.
    const BuildingInfo * buildingInfo( int32_t faction, int32_t building );

    // Whether the faction has that building at all (DAT_00ACFBB0). Prison and grail never count:
    // nobody can buy them.
    bool factionHas( int32_t faction, int32_t building );

    // The creature keyword a dwelling (0x0C..0x13) of that faction generates, as
    // table.creatures.h4d spells it; empty for anything else.
    const char * dwellingCreature( int32_t faction, int32_t building );

    // The buildings `building` hides on the town screen, transitively (citadel hides fort, castle
    // citadel; town hall village hall, city hall town hall; mage guild N level N-1).
    Mask hiddenBy( int32_t building );

    // What is drawn: built, minus everything a built building hides.
    Mask visibleBuildings( Mask built );

    // The order heroes4.exe creates a faction's buildings on the town screen (FUN_008A32B0), which
    // is the order they are drawn in: later ones on top.
    const std::vector<int32_t> & drawOrder( int32_t faction );

    // A town's state, as t_town keeps it. Lives on the map object (H4Map::PlacedObject::town*).
    struct State
    {
        int32_t faction{ -1 };
        Mask built{ 0 };
        Mask allowed{ 0 };
        bool builtToday{ false };
    };
    State stateOf( const H4Map::PlacedObject & town );

    // The prerequisites of `building` are met with these buildings built (the requirement trees,
    // FUN_00894090's test): a building without prerequisites is always met.
    bool requirementsMet( int32_t faction, Mask built, int32_t building );

    // Whether the prerequisites of `building` can still be met (heroes4.exe's requirement trees,
    // vtable slot +0x10): each building they need is built, or allowed by the map (`allowed`) with
    // its own prerequisites still possible; each one they rule out is not built.
    bool canStillBuild( int32_t faction, Mask built, Mask allowed, int32_t building, int32_t depth = 0 );

    // The prerequisites not yet built, as the detail dialog words them ("Requires: Fort, Tavern";
    // "All requirements for this building have been met." when there are none left).
    std::string missingRequirementsText( int32_t faction, Mask built, int32_t building );

    // A building's state in the buy dialog (FUN_005A6670), the higher the better.
    enum class BuildState : int32_t
    {
        None = 0,
        Built = 1, // gold bar
        NotAllowed = 2, // gray bar and cross: the map bans it
        Requirements = 3, // red bar and cross: prerequisites missing, or built one today
        CannotAfford = 4, // red bar and cross
        NotOwner = 5, // red bar
        CanBuild = 6 // green bar
    };
    BuildState buildState( const State & town, int32_t building, const Materials & owned, bool viewerOwnsTown );

    // The buy dialog's cells: a 5 x 4 grid (cell = row * 4 + column), each showing the best of the
    // buildings listed for it (heroes4.exe 0x0097E210 and 0x0097E440).
    constexpr int32_t BUY_CELLS = 20;
    std::vector<std::pair<int32_t, int32_t>> buyDialogCells( int32_t faction ); // (building, cell)

    // Buys `building` (FUN_008941E0): pays the cost from `owned`, marks it built and built today,
    // and gives a new dwelling its first creatures. The caller checks buildState first.
    void buy( H4Map::PlacedObject & town, int32_t building, Materials & owned );

    // The town's tier from its buildings (FUN_008A3170): 3 castle, 2 citadel, 1 fort, 0 village.
    int32_t tier( Mask built );

    // Sets the town's adventure-map model (the object's name) to its tier: "castle.<faction>.<tier>",
    // with " R" kept for a mirrored town (FUN_0089AE70 / FUN_0059FF80). True when it changed.
    bool refreshModel( H4Map::PlacedObject & town );

    // Marks a building built without paying for it (FUN_00894270).
    void markBuilt( H4Map::PlacedObject & town, int32_t building );

    // The starting buildings (FUN_0089A870), for every town of the map; once per game, right after
    // the map is parsed and its random towns are resolved.
    void initializeTowns( H4Map::MapData & map );

    // The mage guild (TOWN_SCREEN.md "The mage guild's spells"). Every town's list is rolled once, in
    // map order, as heroes4.exe's FUN_0089B010 does when it sets a town up: for each level 1-5, its own
    // school's spells and each neighbour school's (3/3/2/2/1 and 2/2/2/1/1) - the map's must-have
    // spells first, then one high-priority spell, then random ones among those the fewest towns have.
    // initializeTowns calls it; a town already rolled keeps its list.
    void rollGuildSpells( H4Map::MapData & map );

    // The guild level: the highest mage guild built, 1-5; 0 without one.
    int32_t guildLevel( const H4Map::PlacedObject & town );

    // The school a town's library adds (`which` 0: library 1, 1: library 2), heroes4.exe's table at
    // 0x00995CD4 - the alignment's two neighbours; -1 for Might.
    int32_t librarySchool( int32_t faction, int32_t which );

    // A spell the guild shows (FUN_0089B780: its level <= the guild level, its school the town's or a
    // built library's) and which group of the book's slots it takes: 0 the town's school, 1 the first
    // library's, 2 the second's.
    struct GuildSpell
    {
        int32_t spell{ -1 };
        int32_t level{ 0 };
        int32_t school{ -1 };
        int32_t group{ 0 };
    };
    std::vector<GuildSpell> guildSpells( const H4Map::PlacedObject & town );

    // Every creature dwelling on the map (heroes4.exe t_creature_dwelling ctor FUN_0043C1F0 / FUN_0043C700):
    // one week of its creature's growth ready (14 x growth, in 1/14ths); an unowned one (`players`: the
    // number of players, owners from it up are nobody) of creature level 2-4 guarded by its own creature,
    // (value + exp / 2) / exp of them for a value of 166 / 750 / 2000 (table 0x00A4CC24 by level; level 1:
    // none) and exp the creature's experience value. Once per game, after initializeTowns.
    void initializeDwellings( H4Map::MapData & map, size_t players );
    // One day for an owned dwelling (FUN_0043CDB0): `growth` fourteenths more - half its creature's weekly
    // growth a week. 🟡 An unowned one grows its guards instead (FUN_00640220), not done yet.
    void dwellingNewDay( H4Map::PlacedObject & dwelling );
    // Every creature bank's guards (heroes4.exe t_creature_bank, placed by FUN_00649710; ADVENTURE_MAP.md 62):
    // the table.creature_banks row of its minor type - each stack's initial count - grown by a random 0-35
    // days (one draw of the game's LCG % 36; the engine's from the game seed and the object). Once per game.
    void initializeCreatureBanks( H4Map::MapData & map );
    // One day for a creature bank (FUN_00649880 -> FUN_0064AE30): a looted bank's wait counts down, else each stack grows by its
    // "Per Day" in 256ths of a creature x the difficulty factor (FUN_007F4520, H4Map::difficultyFactor; C17b: and the bank's value and
    // treasure with it).
    void creatureBankNewDay( H4Map::PlacedObject & bank, int32_t difficulty );
    // C17b (FUN_00649240): a bank whose guards were beaten - guards and treasure gone, 28 days before it grows again.
    void lootCreatureBank( H4Map::PlacedObject & bank );
    // The same for one town object; `lcg` is the random sequence the one-dwelling pick draws from.
    void initializeTown( H4Map::PlacedObject & town, uint32_t & lcg );

    // One day for a town's owner (the start-of-turn and daily ticks, FUN_00899D50 / FUN_00899960):
    // the built-today flag clears, and the gold income (500 / 750 / 1000, +3000 with the grail) is
    // paid into `owned`. The dwellings grow by a seventh of their weekly growth and the creature portal
    // by 100 points.
    void newDay( H4Map::PlacedObject & town, Materials * owned, int32_t * goldFraction = nullptr );

    // A town's gold a day (FUN_0089A2B0): 1000 with the city hall, 750 with the town hall, 500
    // otherwise, 3000 more with the grail. The treasury's interest is not part of it.
    int32_t goldIncome( const H4Map::PlacedObject & town );

    // Creatures a dwelling has ready (population / 700; FUN_008943A0) - or the creature portal (its
    // points / the creature's experience value, FUN_00899930).
    int32_t available( const H4Map::PlacedObject & town, int32_t building );

    // A dwelling's weekly growth in whole creatures, as the castle window shows it (FUN_00898310 / 700,
    // at least 1; TOWN_SCREEN.md 4g).
    int32_t dwellingWeeklyGrowth( const H4Map::PlacedObject & town, int32_t building );

    // K5 (SKILLS.md 12): a town's governor (FUN_00416260) - its hero (MapData::heroes index, -1 none), the hero's Nobility mastery
    // (-1 without the skill), the bonus to the town's growth in percent (FUN_00416240), the hero's name and its Nobility as the
    // mastery's skill name ("Advanced Nobility"). The adventure map keeps
    // which heroes belong to which town and installs the lookup; without one no town has a governor.
    struct Governor
    {
        int32_t hero{ -1 };
        int32_t mastery{ -1 };
        int32_t percent{ 0 };
        std::string name;
        std::string skill;
    };
    void setGovernorLookup( std::function<Governor( const H4Map::PlacedObject & town )> lookup );
    Governor governorOf( const H4Map::PlacedObject & town );

    // A creature's row of table.creatures.h4d, found by keyword (case-insensitive); null if none.
    struct CreatureInfo
    {
        int32_t id{ -1 }; // the engine's creature id (AdvActor::creatureKeyword), -1 if it has none
        std::string keyword;
        std::string name;
        std::string plural;
        int32_t level{ 0 };
        int32_t hitPoints{ 0 };
        int32_t damageLow{ 0 };
        int32_t damageHigh{ 0 };
        int32_t attack{ 0 };
        int32_t defense{ 0 };
        int32_t move{ 0 };
        int32_t speed{ 0 };
        int32_t shots{ 0 };
        int32_t spellPoints{ 0 }; // Spell Points (column 15)
        int32_t spellPower{ 0 }; // S7: Spell Power (column 16) - a creature caster's power in percent per creature (FUN_0063DD90)
        int32_t growth{ 0 }; // Weekly Growth
        Materials cost{};
        // Long Help Text (column 27, heroes4.exe's creature record +0xA4): a stack's right-click help.
        std::string longHelp;
        // Experience (column 25, record +0x74): the creature's experience value.
        int32_t experience{ 0 };
    };
    const CreatureInfo * creatureInfo( const std::string & keyword );

    // A row of strings.text.h4d by its key ("description_knight"); empty when there is none.
    const std::string & stringsText( const std::string & key );
    const CreatureInfo * creatureInfoById( int32_t id );

    // A summoning spell's creature (table.spells Summoned Creature) and how many a power brings (FUN_00865200 for a spell with the Summoning
    // flag: the power / the creature's experience value, at least 1); null / 0 for any other spell.
    const CreatureInfo * summonedCreature( int32_t spell );
    int32_t summonCount( int32_t spell, int32_t power );
    // Its "%creatures" (FUN_00739CB0 -> FUN_00656890): the count and the creature's name or plural ("12 waspworts").
    std::string summonedCreaturesText( int32_t spell, int32_t power );

    // The creature a dwelling generates, as its table row; null for anything else.
    const CreatureInfo * dwellingCreatureInfo( int32_t faction, int32_t building );
    // The same for a town's building: a dwelling's creature, or the creature portal's current one.
    const CreatureInfo * buildingCreatureInfo( const H4Map::PlacedObject & town, int32_t building );
    // The creatures the creature portal can summon (heroes4.exe's table at 0x0097E078), in its
    // dialog's ring order.
    const std::array<int32_t, 8> & portalCreatures();
    // The creature portal's weekly growth in 1/700ths of a creature (FUN_00898310: 490000 / the
    // creature's experience value).
    int32_t portalWeeklyGrowthUnits( const H4Map::PlacedObject & town );

    // The dwellings built, in building order (level 1 pair, then levels 2-4) - what the town panel's
    // six dwelling rings show.
    std::vector<int32_t> builtDwellings( const H4Map::PlacedObject & town );

    // A town's garrison is H4Map::PlacedObject::townGarrison: seven (creature id, count) slots, id
    // -1 when empty. A slot can take a creature when it is empty or holds that creature
    // (FUN_0063FC50).
    bool garrisonHasRoom( const H4Map::PlacedObject & town, int32_t creatureId );

    // How many of a dwelling's creatures can be hired now: what it has ready, as many as every
    // material pays for (FUN_00894500), 0 when the garrison has no room. `discount` is the percentage
    // off the gold price (the best hero's, FUN_00641CC0; ❓ no heroes give one yet).
    int32_t maxRecruit( const H4Map::PlacedObject & town, int32_t building, const Materials & owned, int32_t discount = 0 );

    // The cost of one creature from a dwelling: its table cost with the gold discounted,
    // ((100 - discount) * gold + 50) / 100 (FUN_008B50D0).
    Materials unitCost( const CreatureInfo & creature, int32_t discount = 0 );

    // Hires up to `count` of a dwelling's creatures into the garrison (FUN_00894470): clamps to
    // maxRecruit, pays, adds them to the slot holding that creature or the first empty one, takes
    // them off the dwelling. Returns how many were hired.
    int32_t recruit( H4Map::PlacedObject & town, int32_t building, int32_t count, Materials & owned, int32_t discount = 0 );
}
