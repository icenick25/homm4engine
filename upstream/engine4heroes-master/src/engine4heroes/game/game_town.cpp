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

#include "game_town.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <bitset>
#include <limits>
#include <optional>
#include <map>

#include "adv_actor_model.h"
#include "game_assets.h"
#include "game_inventory.h"
#include "game_mainmenu.h"
#include "game_spells.h"
#include "game_townscreen.h"

namespace
{
    using namespace Game::Town;

    std::string lowerCase( std::string text )
    {
        std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return text;
    }

    struct Keyword
    {
        int32_t building;
        const char * keyword;
    };

    // heroes4.exe's keyword table at 0x0097DCF8 (TOWN_SCREEN.md 4a): the twelve every faction
    // shares, then each faction's own, in t_town_type order.
    constexpr std::array<Keyword, 12> commonKeywords{ { { 0x00, "village hall" },
                                                        { 0x01, "town hall" },
                                                        { 0x02, "city hall" },
                                                        { 0x03, "fort" },
                                                        { 0x04, "citadel" },
                                                        { 0x05, "castle" },
                                                        { 0x06, "shipyard" },
                                                        { 0x07, "caravan" },
                                                        { 0x08, "prison" },
                                                        { 0x09, "tavern" },
                                                        { 0x0A, "blacksmith" },
                                                        { 0x0B, "grail" } } };

    const std::vector<Keyword> & factionKeywords( const int32_t faction )
    {
        static const std::array<std::vector<Keyword>, 6> keywords{ {
            // life
            { { 0x0C, "squire guild" },
              { 0x0D, "archery range" },
              { 0x0E, "guardhouse" },
              { 0x0F, "ballista works" },
              { 0x10, "barracks" },
              { 0x11, "monastary" },
              { 0x12, "knight chapter" },
              { 0x13, "altar of light" },
              { 0x19, "nature library" },
              { 0x1A, "order library" },
              { 0x1B, "seminary" },
              { 0x1C, "stables" },
              { 0x1D, "abbey" } },
            // order
            { { 0x0C, "dwarven mines" },
              { 0x0D, "halfling burrow" },
              { 0x0E, "golem factory" },
              { 0x0F, "mage tower" },
              { 0x10, "golden pavilion" },
              { 0x11, "altar of wishes" },
              { 0x12, "dragon factory" },
              { 0x13, "cloud castle" },
              { 0x19, "life library" },
              { 0x1A, "death library" },
              { 0x1E, "university" },
              { 0x1F, "treasury" } },
            // death
            { { 0x0C, "cemetery" },
              { 0x0D, "torture chamber" },
              { 0x0E, "barrow mound" },
              { 0x0F, "kennels" },
              { 0x10, "mansion" },
              { 0x11, "spawn pit" },
              { 0x12, "dragon graveyard" },
              { 0x13, "temple of the damned" },
              { 0x19, "order library" },
              { 0x1A, "chaos library" },
              { 0x20, "skeleton transformer" },
              { 0x21, "necromancy amplifier" } },
            // chaos
            { { 0x0C, "bandit gen" },
              { 0x0D, "orc camp" },
              { 0x0E, "statuary garden" },
              { 0x0F, "labyrinth" },
              { 0x10, "nightmare" },
              { 0x11, "lava tube" },
              { 0x12, "hydra pond" },
              { 0x13, "dragon cave" },
              { 0x19, "death library" },
              { 0x1A, "nature library" },
              { 0x22, "academy" },
              { 0x23, "training grounds" },
              { 0x24, "mana vortex" } },
            // nature
            { { 0x0C, "wolf den" },
              { 0x0D, "fae trees" },
              { 0x0E, "tiger den" },
              { 0x0F, "homestead" },
              { 0x10, "griffin cliffs" },
              { 0x11, "unicorn glade" },
              { 0x12, "funeral pyre" },
              { 0x13, "magic forest" },
              { 0x19, "chaos library" },
              { 0x1A, "life library" },
              { 0x25, "creature portal" },
              { 0x26, "rainbow" },
              { 0x27, "grove" } },
            // might
            { { 0x0C, "berserker" },
              { 0x0D, "centaur stables" },
              { 0x0E, "nomad camp" },
              { 0x0F, "harpy nest" },
              { 0x10, "ogre fort" },
              { 0x11, "cyclops cave" },
              { 0x12, "cliff nest" },
              { 0x13, "behemoth crag" },
              { 0x23, "training grounds" },
              { 0x28, "breeding pit" },
              { 0x29, "magic dampener" },
              { 0x2A, "arena" } },
        } };
        return keywords[static_cast<size_t>( faction )];
    }

    bool validFaction( const int32_t faction )
    {
        return faction >= 0 && faction < 6;
    }

    bool validBuilding( const int32_t building )
    {
        return building >= 0 && building < BUILDING_COUNT;
    }

    // The keyword a faction's building is filed under, or nullptr.
    const char * keywordOf( const int32_t faction, const int32_t building )
    {
        for ( const Keyword & k : commonKeywords )
            if ( k.building == building )
                return k.keyword;
        if ( building >= MAGE_GUILD_1 && building <= MAGE_GUILD_5 && faction != 5 ) {
            static constexpr std::array<const char *, 5> guilds{ "mage guild 1", "mage guild 2", "mage guild 3", "mage guild 4", "mage guild 5" };
            return guilds[static_cast<size_t>( building - MAGE_GUILD_1 )];
        }
        for ( const Keyword & k : factionKeywords( faction ) )
            if ( k.building == building )
                return k.keyword;
        return nullptr;
    }

    // table.buildings.h4d (TOWN_SCREEN.md 4b): tab-separated rows [keyword, name, 7 costs, help], a
    // block per faction headed by a row with an empty keyword and the faction in column 2, in
    // t_town_type order. heroes4.exe FUN_0059FBE0 files each row under the faction's building with
    // that keyword.
    const std::array<std::array<BuildingInfo, BUILDING_COUNT>, 6> & buildingTable()
    {
        static const std::array<std::array<BuildingInfo, BUILDING_COUNT>, 6> table = []() {
            std::array<std::array<BuildingInfo, BUILDING_COUNT>, 6> result{};
            const std::vector<uint8_t> data = Assets::getRawResource( "table.buildings.h4d" );
            size_t at = 4;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            const uint32_t rows = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
            int32_t faction = -1;
            for ( uint32_t row = 0; row < rows && at < data.size(); ++row ) {
                const int columns = u16();
                std::vector<std::string> cells;
                for ( int column = 0; column < columns; ++column ) {
                    const int length = u16();
                    if ( at + static_cast<size_t>( length ) > data.size() )
                        break;
                    cells.emplace_back( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                    at += static_cast<size_t>( length );
                }
                if ( row == 0 || cells.size() < 2 )
                    continue; // the column headings, blank separators
                if ( cells[0].empty() ) {
                    if ( !cells[1].empty() )
                        ++faction; // "Life Town", "Order", ...
                    continue;
                }
                if ( !validFaction( faction ) )
                    continue;
                const std::string keyword = lowerCase( cells[0] );
                for ( int32_t building = 0; building < BUILDING_COUNT; ++building ) {
                    const char * own = keywordOf( faction, building );
                    if ( own == nullptr || keyword != own )
                        continue;
                    BuildingInfo & info = result[static_cast<size_t>( faction )][static_cast<size_t>( building )];
                    info.keyword = keyword;
                    info.name = cells[1];
                    while ( !info.name.empty() && info.name.back() == ' ' )
                        info.name.pop_back(); // "Halfling Burrow "
                    for ( size_t m = 0; m < info.cost.size(); ++m )
                        info.cost[m] = cells.size() > 2 + m ? std::atoi( cells[2 + m].c_str() ) : 0;
                    info.help = cells.size() > 9 ? cells[9] : std::string{};
                    break;
                }
            }
            return result;
        }();
        return table;
    }

    // The prerequisites (TOWN_SCREEN.md 4c), read out of heroes4.exe's requirement trees by
    // emulating FUN_008934B0. Every tree is an AND of terms; a term is "x built", "x not built"
    // (the partner dwelling of the same level) or "x or y built". Written as "<building>:<terms>"
    // with hex ids, terms comma-separated: "3" built, "!F" not built, "C|D" either.
    struct Term
    {
        int32_t a{ -1 };
        int32_t b{ -1 }; // with a: a or b
        bool negate{ false };
    };
    using Tree = std::vector<Term>;

    constexpr const char * commonRequirements = "1:0;2:1;3:0;4:3;5:4;6:3;7:3;9:0;A:0;C:3;D:3;14:0;15:14;16:15;17:16;18:17;19:14;1A:14";
    constexpr std::array<const char *, 6> factionRequirements{
        // life
        "E:3,9,C|D,!F;F:3,D,!E;10:3,A,E|F,!11;11:3,1D,E|F,!10;12:3,1C,A,10|11,!13;13:3,1B,10|11,!12;1B:1D;1C:0;1D:3",
        // order
        "E:3,14,C|D,!F;F:3,14,C|D,!E;10:3,1F,E|F,!11;11:3,19,E|F,!10;12:3,A,1E,10|11,!13;13:5,10|11,!12;1E:3;1F:1,3",
        // death
        "E:3,20,C|D,!F;F:3,D,!E;10:3,9,E|F,!11;11:3,14,E|F,!10;12:3,21,10|11,!13;13:3,1A,10|11,!12;20:C;21:3,14",
        // chaos
        "E:3,14,C|D,!F;F:3,23,C|D,!E;10:3,7,E|F,!11;11:3,A,E|F,!10;12:3,1A,10|11,!13;13:3,19,10|11,!12;22:3;23:3;24:15",
        // nature
        "E:3,27,C|D,!F;F:3,A,C|D,!E;10:3,4,E|F,!11;11:3,26,E|F,!10;12:3,25,10|11,!13;13:3,19,10|11,!12;25:14,10|11;26:0;27:0",
        // might
        "E:3,7,C|D,!F;F:3,4,C|D,!E;10:3,9,E|F,!11;11:3,23,E|F,!10;12:5,10|11,!13;13:3,2A,A,10|11,!12;23:0;28:10|11;29:3;2A:3",
    };

    void parseRequirements( const char * text, std::array<std::optional<Tree>, BUILDING_COUNT> & trees )
    {
        const std::string spec( text );
        size_t at = 0;
        while ( at < spec.size() ) {
            const size_t end = std::min( spec.find( ';', at ), spec.size() );
            const std::string entry = spec.substr( at, end - at );
            at = end + 1;
            const size_t colon = entry.find( ':' );
            if ( colon == std::string::npos )
                continue;
            const int32_t building = static_cast<int32_t>( std::stol( entry.substr( 0, colon ), nullptr, 16 ) );
            Tree tree;
            size_t t = colon + 1;
            while ( t < entry.size() ) {
                const size_t termEnd = std::min( entry.find( ',', t ), entry.size() );
                std::string term = entry.substr( t, termEnd - t );
                t = termEnd + 1;
                Term parsed;
                if ( !term.empty() && term[0] == '!' ) {
                    parsed.negate = true;
                    term = term.substr( 1 );
                }
                const size_t bar = term.find( '|' );
                parsed.a = static_cast<int32_t>( std::stol( term.substr( 0, bar ), nullptr, 16 ) );
                if ( bar != std::string::npos )
                    parsed.b = static_cast<int32_t>( std::stol( term.substr( bar + 1 ), nullptr, 16 ) );
                tree.push_back( parsed );
            }
            if ( validBuilding( building ) )
                trees[static_cast<size_t>( building )] = std::move( tree );
        }
    }

    // DAT_00ACFBE0[faction][building]: no entry means no prerequisites (village hall has an empty
    // tree, "nothing").
    const std::array<std::optional<Tree>, BUILDING_COUNT> & requirementTrees( const int32_t faction )
    {
        static const std::array<std::array<std::optional<Tree>, BUILDING_COUNT>, 6> trees = []() {
            std::array<std::array<std::optional<Tree>, BUILDING_COUNT>, 6> result{};
            for ( size_t f = 0; f < result.size(); ++f ) {
                parseRequirements( commonRequirements, result[f] );
                parseRequirements( factionRequirements[f], result[f] );
            }
            return result;
        }();
        return trees[static_cast<size_t>( faction )];
    }

    bool termMet( const Term & term, const Mask built )
    {
        const bool a = ( built & bit( term.a ) ) != 0;
        if ( term.negate )
            return !a;
        return a || ( term.b >= 0 && ( built & bit( term.b ) ) != 0 );
    }

    // H4Map object owner: 0..5 a player, 6 neutral.
    bool owned( const H4Map::PlacedObject & town )
    {
        return town.owner < 6;
    }

    // Creature growth per week from table.creatures.h4d's Weekly Growth, by lower-cased keyword.
    int32_t weeklyGrowth( const std::string & creature )
    {
        const CreatureInfo * info = creatureInfo( creature );
        return info != nullptr ? info->growth : 0;
    }

    // K5: the adventure map's governor lookup (Game::Town::setGovernorLookup).
    std::function<Game::Town::Governor( const H4Map::PlacedObject & )> & governorLookup()
    {
        static std::function<Game::Town::Governor( const H4Map::PlacedObject & )> lookup;
        return lookup;
    }

    // A dwelling's weekly growth in 1/700ths of a creature (FUN_00898310): the creature's Weekly
    // Growth, + the governor's Nobility bonus (FUN_00416240, K5), +50% with the breeding pens.
    // ❓ Not yet: the Might grail (+100% here, +25% in its owner's other Strongholds) - no grails in play yet.
    int32_t weeklyGrowthUnits( const H4Map::PlacedObject & town, const int32_t faction, const int32_t building )
    {
        const char * creature = dwellingCreature( faction, building );
        if ( creature == nullptr || *creature == '\0' )
            return 0;
        int32_t percent = governorLookup() ? governorLookup()( town ).percent : 0;
        if ( ( town.townBuilt & bit( BREEDING_PIT ) ) != 0 )
            percent += 50;
        return ( 100 + percent ) * weeklyGrowth( creature ) * 700 / 100;
    }

    std::string joinNames( const std::vector<std::string> & names, const char * last )
    {
        std::string text;
        for ( size_t i = 0; i < names.size(); ++i ) {
            if ( i > 0 )
                text += i + 1 == names.size() ? last : ", ";
            text += names[i];
        }
        return text;
    }
}

namespace Game::Town
{
    int32_t factionIndex( const std::string & faction )
    {
        static constexpr std::array<const char *, 6> order{ "life", "order", "death", "chaos", "nature", "might" };
        for ( size_t i = 0; i < order.size(); ++i )
            if ( faction == order[i] )
                return static_cast<int32_t>( i );
        return -1;
    }

    const BuildingInfo * buildingInfo( const int32_t faction, const int32_t building )
    {
        if ( !validFaction( faction ) || !validBuilding( building ) )
            return nullptr;
        const BuildingInfo & info = buildingTable()[static_cast<size_t>( faction )][static_cast<size_t>( building )];
        return info.keyword.empty() ? nullptr : &info;
    }

    bool factionHas( const int32_t faction, const int32_t building )
    {
        // DAT_00ACFBB0, from the emulated FUN_008934B0 (TOWN_SCREEN.md 4c).
        static constexpr std::array<Mask, 6> has{ 0x000000003FFFF6FFull, 0x00000000C7FFF6FFull, 0x0000000307FFF6FFull,
                                                  0x0000001C07FFF6FFull, 0x000000E007FFF6FFull, 0x00000708000FF6FFull };
        return validFaction( faction ) && validBuilding( building ) && ( has[static_cast<size_t>( faction )] & bit( building ) ) != 0;
    }

    const char * dwellingCreature( const int32_t faction, const int32_t building )
    {
        static constexpr std::array<std::array<const char *, 8>, 6> creatures{ {
            { "squire", "crossbowman", "pikeman", "ballista", "crusader", "monk", "champion", "archangel" },
            { "dwarf", "halfling", "gold golem", "mage", "naga", "genie", "dragon golem", "titan" },
            { "skeleton", "imp", "ghost", "cerberus", "vampire", "venom spawn", "bone dragon", "archdevil" },
            { "bandit", "orc", "medusa", "minotaur", "nightmare", "efreet", "hydra", "black dragon" },
            { "wolf", "sprite", "white tiger", "elf", "griffin", "unicorn", "phoenix", "faerie dragon" },
            { "berserker", "centaur", "nomad", "harpy", "ogre mage", "cyclops", "thunderbird", "behemoth" },
        } };
        if ( !validFaction( faction ) || building < DWELLING_FIRST || building > DWELLING_LAST )
            return "";
        return creatures[static_cast<size_t>( faction )][static_cast<size_t>( building - DWELLING_FIRST )];
    }

    Mask hiddenBy( const int32_t building )
    {
        // The pairs at 0x00A85D08, closed transitively as FUN_008A31F0 does.
        static const std::array<Mask, BUILDING_COUNT> hidden = []() {
            std::array<Mask, BUILDING_COUNT> result{};
            static constexpr std::array<std::pair<int32_t, int32_t>, 8> pairs{
                { { CITADEL, FORT }, { CASTLE, CITADEL }, { TOWN_HALL, VILLAGE_HALL }, { CITY_HALL, TOWN_HALL },
                  { 0x15, 0x14 }, { 0x16, 0x15 }, { 0x17, 0x16 }, { 0x18, 0x17 } } };
            for ( const auto & [upper, lower] : pairs )
                result[static_cast<size_t>( upper )] |= bit( lower ) | result[static_cast<size_t>( lower )];
            return result;
        }();
        return validBuilding( building ) ? hidden[static_cast<size_t>( building )] : 0;
    }

    Mask visibleBuildings( const Mask built )
    {
        Mask visible = built;
        for ( int32_t b = 0; b < BUILDING_COUNT; ++b )
            if ( ( built & bit( b ) ) != 0 )
                visible &= ~hiddenBy( b );
        return visible;
    }

    const std::vector<int32_t> & drawOrder( const int32_t faction )
    {
        // FUN_008A32B0's lists at 0x00996488.
        static const std::array<std::vector<int32_t>, 6> orders{ {
            { 0x0, 0x1, 0x2, 0xB, 0x3, 0x4, 0x5, 0x7, 0x8, 0xE, 0xF, 0x10, 0x11, 0x12, 0x13, 0xA, 0x1C, 0x1D, 0x1B, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0xC, 0xD, 0x6, 0x9 },
            { 0x3, 0x4, 0x5, 0x0, 0x1, 0x2, 0xB, 0x8, 0x7, 0x12, 0x13, 0x10, 0x11, 0xE, 0xF, 0x1F, 0xA, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x9, 0x1E, 0xC, 0xD, 0x6 },
            { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x7, 0x8, 0xB, 0xE, 0xF, 0x10, 0x11, 0x12, 0x13, 0xA, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0xC, 0xD, 0x20, 0x21, 0x9, 0x6 },
            { 0xB, 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0xE, 0xF, 0x10, 0x11, 0x12, 0x13, 0x7, 0x8, 0xD, 0x23, 0xA, 0x1A, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x22, 0xC, 0x9, 0x6, 0x24 },
            { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0xA, 0xB, 0x26, 0x11, 0x10, 0x13, 0x12, 0xF, 0xE, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x27, 0xC, 0xD, 0x9, 0x25 },
            { 0xB, 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x12, 0x13, 0x10, 0x11, 0xE, 0xF, 0x28, 0x23, 0x2A, 0xC, 0xD, 0xA, 0x29, 0x9 },
        } };
        static const std::vector<int32_t> none;
        return validFaction( faction ) ? orders[static_cast<size_t>( faction )] : none;
    }

    State stateOf( const H4Map::PlacedObject & town )
    {
        State state;
        state.faction = factionIndex( Game::townFaction( town.name ) );
        state.built = town.townBuilt;
        state.allowed = town.townAllowed;
        state.builtToday = town.townBuiltToday;
        return state;
    }

    bool requirementsMet( const int32_t faction, const Mask built, const int32_t building )
    {
        if ( !validFaction( faction ) || !validBuilding( building ) )
            return false;
        const std::optional<Tree> & tree = requirementTrees( faction )[static_cast<size_t>( building )];
        if ( !tree )
            return true;
        return std::all_of( tree->begin(), tree->end(), [built]( const Term & term ) { return termMet( term, built ); } );
    }

    std::string missingRequirementsText( const int32_t faction, const Mask built, const int32_t building )
    {
        if ( !validFaction( faction ) || !validBuilding( building ) )
            return {};
        const std::optional<Tree> & tree = requirementTrees( faction )[static_cast<size_t>( building )];
        if ( !tree )
            return "All requirements for this building have been met.";
        const auto nameOf = [faction]( const int32_t b ) {
            const BuildingInfo * info = buildingInfo( faction, b );
            return info != nullptr ? info->name : std::string( "?" );
        };
        // The game's own words (strings.text): requires.town_build "Requires:", or.town_build "or",
        // prevent_building.town_build "Building the %this_building prevents the construction of the
        // %other_building.", all_requirements_met.town_build. 🟡 How FUN_00893390's visitor joins
        // several terms (commas here) is not traced.
        std::vector<std::string> needed;
        std::string blocked;
        for ( const Term & term : *tree ) {
            if ( termMet( term, built ) )
                continue;
            if ( term.negate )
                blocked += ( blocked.empty() ? "" : " " ) + std::string( "Building the " ) + nameOf( term.a ) + " prevents the construction of the " + nameOf( building ) + ".";
            else if ( term.b >= 0 )
                needed.push_back( nameOf( term.a ) + " or " + nameOf( term.b ) );
            else
                needed.push_back( nameOf( term.a ) );
        }
        if ( needed.empty() && blocked.empty() )
            return "All requirements for this building have been met.";
        std::string text;
        if ( !needed.empty() )
            text = "Requires: " + joinNames( needed, ", " );
        if ( !blocked.empty() )
            text += ( text.empty() ? "" : "\n" ) + blocked;
        return text;
    }

    bool canStillBuild( const int32_t faction, const Mask built, const Mask allowed, const int32_t building, const int32_t depth )
    {
        if ( !validFaction( faction ) || !validBuilding( building ) || depth > BUILDING_COUNT )
            return false;
        // t_requires_building, slot +0x10 (FUN_00892250): built, or allowed and its own tree can.
        const auto buildingCan = [&]( const int32_t b ) {
            if ( ( built & bit( b ) ) != 0 )
                return true;
            if ( ( allowed & bit( b ) ) == 0 )
                return false;
            return canStillBuild( faction, built, allowed, b, depth + 1 );
        };
        const std::optional<Tree> & tree = requirementTrees( faction )[static_cast<size_t>( building )];
        if ( !tree )
            return true;
        // t_and (FUN_00893010): every term; t_or (FUN_00892AD0): either side; t_not (FUN_00893350):
        // the other building is not built.
        return std::all_of( tree->begin(), tree->end(), [&]( const Term & term ) {
            if ( term.negate )
                return ( built & bit( term.a ) ) == 0;
            return buildingCan( term.a ) || ( term.b >= 0 && buildingCan( term.b ) );
        } );
    }

    BuildState buildState( const State & town, const int32_t building, const Materials & owned, const bool viewerOwnsTown )
    {
        if ( !factionHas( town.faction, building ) )
            return BuildState::None;
        if ( ( town.built & bit( building ) ) != 0 )
            return BuildState::Built;
        // FUN_00894B10( b, deep ): allowed by the map, and its prerequisites can still be met - a
        // citadel whose fort the map bans, or a dwelling whose partner is built, is greyed out too.
        if ( ( town.allowed & bit( building ) ) == 0 || !canStillBuild( town.faction, town.built, town.allowed, building ) )
            return BuildState::NotAllowed;
        if ( !viewerOwnsTown )
            return BuildState::NotOwner;
        if ( !requirementsMet( town.faction, town.built, building ) )
            return BuildState::Requirements;
        const BuildingInfo * info = buildingInfo( town.faction, building );
        if ( info != nullptr )
            for ( size_t m = 0; m < owned.size(); ++m )
                if ( owned[m] < info->cost[m] )
                    return BuildState::CannotAfford;
        if ( town.builtToday )
            return BuildState::Requirements;
        return BuildState::CanBuild;
    }

    std::vector<std::pair<int32_t, int32_t>> buyDialogCells( const int32_t faction )
    {
        std::vector<std::pair<int32_t, int32_t>> cells{ { 0x0, 0 },  { 0x1, 0 },  { 0x2, 0 },  { 0x3, 1 },   { 0x4, 1 },   { 0x5, 1 },
                                                         { 0x9, 2 },  { 0xA, 3 },  { 0xC, 4 },  { 0xD, 8 },   { 0xE, 5 },   { 0xF, 9 },
                                                         { 0x10, 6 }, { 0x11, 10 }, { 0x12, 7 }, { 0x13, 11 }, { 0x7, 16 }, { 0x6, 17 } };
        static const std::array<std::vector<std::pair<int32_t, int32_t>>, 6> own{ {
            { { 0x14, 12 }, { 0x15, 12 }, { 0x16, 12 }, { 0x17, 12 }, { 0x18, 12 }, { 0x19, 13 }, { 0x1A, 14 }, { 0x1C, 15 }, { 0x1D, 18 }, { 0x1B, 19 } },
            { { 0x14, 12 }, { 0x15, 12 }, { 0x16, 12 }, { 0x17, 12 }, { 0x18, 12 }, { 0x19, 13 }, { 0x1A, 14 }, { 0x1F, 18 }, { 0x1E, 19 } },
            { { 0x14, 12 }, { 0x15, 12 }, { 0x16, 12 }, { 0x17, 12 }, { 0x18, 12 }, { 0x19, 13 }, { 0x1A, 14 }, { 0x21, 15 }, { 0x20, 18 } },
            { { 0x14, 12 }, { 0x15, 12 }, { 0x16, 12 }, { 0x17, 12 }, { 0x18, 12 }, { 0x19, 13 }, { 0x1A, 14 }, { 0x24, 15 }, { 0x22, 18 }, { 0x23, 19 } },
            { { 0x14, 12 }, { 0x15, 12 }, { 0x16, 12 }, { 0x17, 12 }, { 0x18, 12 }, { 0x19, 13 }, { 0x1A, 14 }, { 0x25, 15 }, { 0x26, 18 }, { 0x27, 19 } },
            { { 0x28, 15 }, { 0x29, 14 }, { 0x2A, 13 }, { 0x23, 12 } },
        } };
        if ( validFaction( faction ) )
            cells.insert( cells.end(), own[static_cast<size_t>( faction )].begin(), own[static_cast<size_t>( faction )].end() );
        return cells;
    }

    int32_t tier( const Mask built )
    {
        // FUN_008A3170.
        if ( ( built & bit( CASTLE ) ) != 0 )
            return 3;
        if ( ( built & bit( CITADEL ) ) != 0 )
            return 2;
        return ( built & bit( FORT ) ) != 0 ? 1 : 0;
    }

    bool refreshModel( H4Map::PlacedObject & town )
    {
        // FUN_0059FF80's table at 0x00A5B5D8: "castle.<faction>.<tier>" and its mirrored " R" twin,
        // in the faction order life, order, death, chaos, nature, might.
        static constexpr std::array<const char *, 6> factionKeys{ "haven", "academy", "necropolis", "asylum", "preserve", "stronghold" };
        static constexpr std::array<const char *, 4> tierKeys{ "village", "fort", "citadel", "castle" };
        const int32_t faction = factionIndex( Game::townFaction( town.name ) );
        if ( !validFaction( faction ) )
            return false;
        std::string lower = town.name;
        std::transform( lower.begin(), lower.end(), lower.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        // FUN_00875CC0: the object is mirrored - its model name ends in " R".
        const bool mirrored = lower.size() >= 2 && lower.compare( lower.size() - 2, 2, " r" ) == 0;
        const std::string name = std::string( "castle." ) + factionKeys[static_cast<size_t>( faction )] + "." + tierKeys[static_cast<size_t>( tier( town.townBuilt ) )]
                                 + ( mirrored ? " R" : "" );
        // FUN_0089AE70 swaps the model only when the name differs (case aside).
        std::string newLower = name;
        std::transform( newLower.begin(), newLower.end(), newLower.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        if ( newLower == lower )
            return false;
        town.name = name;
        return true;
    }

    void markBuilt( H4Map::PlacedObject & town, const int32_t building )
    {
        if ( !validBuilding( building ) )
            return;
        town.townBuilt |= bit( building );
        // FUN_00894270 calls the town's vtable +0xA0 (FUN_0089AE50 -> FUN_0089AE70): the adventure
        // model follows the tier.
        refreshModel( town );
        // FUN_00894270: a new dwelling starts with half of (its weekly growth + 1) creatures.
        if ( building >= DWELLING_FIRST && building <= DWELLING_LAST ) {
            const int32_t faction = factionIndex( Game::townFaction( town.name ) );
            const char * creature = dwellingCreature( faction, building );
            if ( creature != nullptr && *creature != '\0' )
                town.townPopulation[static_cast<size_t>( building - DWELLING_FIRST )] = ( weeklyGrowth( creature ) + 1 ) * 700 / 2;
        }
        // FUN_00894270: the creature portal starts with 350 points and the waspwort (0x42).
        if ( building == CREATURE_PORTAL ) {
            town.townPortalPoints = 350;
            town.townPortalCreature = 66;
        }
    }

    void buy( H4Map::PlacedObject & town, const int32_t building, Materials & owned )
    {
        const int32_t faction = factionIndex( Game::townFaction( town.name ) );
        if ( const BuildingInfo * info = buildingInfo( faction, building ) )
            for ( size_t m = 0; m < owned.size(); ++m )
                owned[m] -= info->cost[m];
        town.townBuiltToday = true;
        markBuilt( town, building );
    }

    void initializeTowns( H4Map::MapData & map )
    {
        uint32_t lcg = map.gameSeed ^ 0x746F776Eu; // "town": a sequence of its own
        for ( H4Map::PlacedObject & town : map.objects )
            initializeTown( town, lcg );
        rollGuildSpells( map );
    }

    int32_t librarySchool( const int32_t faction, const int32_t which )
    {
        // 0x00995D38: (library 1, library 2) by alignment; 6 = none.
        static constexpr std::array<std::array<int32_t, 2>, 5> schools{ { { 4, 1 }, { 0, 2 }, { 1, 3 }, { 2, 4 }, { 3, 0 } } };
        if ( faction < 0 || faction >= static_cast<int32_t>( schools.size() ) || which < 0 || which > 1 )
            return -1;
        return schools[static_cast<size_t>( faction )][static_cast<size_t>( which )];
    }

    void rollGuildSpells( H4Map::MapData & map )
    {
        using Set = std::bitset<Spells::COUNT>;
        // How many towns' lists hold each spell (game +0x6C4): a town's random picks go to the least held.
        std::array<int32_t, Spells::COUNT> held{};
        for ( const H4Map::PlacedObject & town : map.objects )
            if ( town.townGuildRolled )
                for ( const int32_t spell : town.townGuildSpells )
                    if ( spell >= 0 && spell < Spells::COUNT )
                        ++held[static_cast<size_t>( spell )];
        // 🟡 The game LCG's own state is not modelled: a sequence of the game seed's.
        uint32_t lcg = map.gameSeed ^ 0x6775696Cu; // "guil"
        // 0x009951CC: spells a level, [level] for the town's own school, [level + 5] for a neighbour's.
        static constexpr std::array<int32_t, 11> perLevel{ 0, 3, 3, 2, 2, 1, 2, 2, 2, 1, 1 };
        for ( H4Map::PlacedObject & town : map.objects ) {
            if ( !town.townReady || town.townGuildRolled )
                continue;
            town.townGuildRolled = true;
            town.townGuildSpells.clear();
            const int32_t faction = factionIndex( Game::townFaction( town.name ) );
            if ( !validFaction( faction ) || faction == 5 )
                continue; // Might has no guild
            Set chosen;
            const auto add = [&]( const int32_t spell ) {
                town.townGuildSpells.push_back( spell );
                chosen.set( static_cast<size_t>( spell ) );
                ++held[static_cast<size_t>( spell )];
            };
            // FUN_0089B490 / FUN_004E5E20: a uniform pick (rand() % count) among `candidates`, first
            // narrowed to those the fewest towns hold when `leastHeld`.
            const auto pick = [&]( Set candidates, const bool leastHeld ) {
                if ( leastHeld ) {
                    int32_t fewest = std::numeric_limits<int32_t>::max();
                    for ( int32_t i = 0; i < Spells::COUNT; ++i )
                        if ( candidates.test( static_cast<size_t>( i ) ) )
                            fewest = std::min( fewest, held[static_cast<size_t>( i )] );
                    for ( int32_t i = 0; i < Spells::COUNT; ++i )
                        if ( candidates.test( static_cast<size_t>( i ) ) && held[static_cast<size_t>( i )] > fewest )
                            candidates.reset( static_cast<size_t>( i ) );
                }
                lcg = lcg * 0x343FDu + 0x269EC3u;
                size_t index = ( ( lcg >> 16 ) & 0x7FFFu ) % candidates.count();
                for ( int32_t i = 0; i < Spells::COUNT; ++i )
                    if ( candidates.test( static_cast<size_t>( i ) ) && index-- == 0 ) {
                        add( i );
                        return;
                    }
            };
            for ( int32_t level = 1; level <= 5; ++level ) {
                for ( int32_t school = 0; school < 5; ++school ) {
                    const int32_t relation = faction == school ? 0 : ( ( faction - school + 5 ) % 5 == 1 || ( faction - school + 5 ) % 5 == 4 ) ? 1 : 3;
                    if ( relation > 1 )
                        continue;
                    int32_t count = perLevel[static_cast<size_t>( level + relation * 5 )];
                    const auto ofThis = [&]( const int32_t spell ) {
                        const Spells::Info & info = Spells::info( spell );
                        return info.school == school && info.level == level;
                    };
                    // The map's must-have spells, in id order.
                    for ( int32_t spell = 0; spell < Spells::COUNT && count > 0; ++spell )
                        if ( Spells::inMask( town.townSpellsMust, spell, false ) && ofThis( spell ) ) {
                            add( spell );
                            --count;
                        }
                    Set teachable, offered;
                    for ( int32_t spell = 0; spell < Spells::COUNT; ++spell ) {
                        if ( !ofThis( spell ) || !Spells::info( spell ).teachable )
                            continue;
                        teachable.set( static_cast<size_t>( spell ) );
                        if ( Spells::inMask( town.townSpellsMay, spell, true ) && Spells::inMask( map.allowedSpells, spell, true ) )
                            offered.set( static_cast<size_t>( spell ) );
                    }
                    // One high-priority spell, unless one is in already.
                    if ( count > 0 ) {
                        Set priority;
                        for ( int32_t spell = 0; spell < Spells::COUNT; ++spell )
                            if ( offered.test( static_cast<size_t>( spell ) ) && Spells::info( spell ).highPriority )
                                priority.set( static_cast<size_t>( spell ) );
                        if ( ( priority & chosen ).none() && priority.any() ) {
                            pick( priority, false );
                            --count;
                        }
                    }
                    // The rest: what the map allows, then what the town may have, then any teachable one.
                    Set mayHave;
                    for ( int32_t spell = 0; spell < Spells::COUNT; ++spell )
                        if ( teachable.test( static_cast<size_t>( spell ) ) && Spells::inMask( town.townSpellsMay, spell, true ) )
                            mayHave.set( static_cast<size_t>( spell ) );
                    for ( const Set & pool : { offered, mayHave, teachable } )
                        while ( count > 0 && ( pool & ~chosen ).any() ) {
                            pick( pool & ~chosen, true );
                            --count;
                        }
                }
            }
        }
    }

    int32_t guildLevel( const H4Map::PlacedObject & town )
    {
        for ( int32_t building = MAGE_GUILD_5; building >= MAGE_GUILD_1; --building )
            if ( ( town.townBuilt & bit( building ) ) != 0 )
                return building - MAGE_GUILD_1 + 1;
        return 0;
    }

    std::vector<GuildSpell> guildSpells( const H4Map::PlacedObject & town )
    {
        // FUN_0089B780. 🟡 Not here: an Order town's guild counting as level 5 when its +0x9C object
        // says so (the Order grail, likely - not traced).
        std::vector<GuildSpell> shown;
        const int32_t level = guildLevel( town );
        const int32_t faction = factionIndex( Game::townFaction( town.name ) );
        if ( level == 0 || !validFaction( faction ) || faction == 5 )
            return shown;
        const bool firstLibrary = ( town.townBuilt & bit( LIBRARY_1 ) ) != 0;
        const bool secondLibrary = ( town.townBuilt & bit( LIBRARY_2 ) ) != 0;
        for ( const int32_t spell : town.townGuildSpells ) {
            const Spells::Info & info = Spells::info( spell );
            if ( info.level < 1 || info.level > level )
                continue;
            if ( info.school == faction )
                shown.push_back( { spell, info.level, info.school, 0 } );
            else if ( firstLibrary && info.school == librarySchool( faction, 0 ) )
                shown.push_back( { spell, info.level, info.school, 1 } );
            else if ( secondLibrary && info.school == librarySchool( faction, 1 ) )
                shown.push_back( { spell, info.level, info.school, 2 } );
        }
        return shown;
    }

    void initializeDwellings( H4Map::MapData & map, const size_t players )
    {
        static constexpr std::array<int32_t, 5> guardValue{ 0, 0, 166, 750, 2000 }; // 0x00A4CC24, by creature level
        for ( H4Map::PlacedObject & dwelling : map.objects ) {
            if ( dwelling.majorType != "creature_dwelling" || dwelling.dwellingPopulation >= 0 )
                continue;
            const int32_t id = H4Map::dwellingCreature( dwelling );
            const CreatureInfo * creature = creatureInfoById( id );
            if ( creature == nullptr )
                continue;
            dwelling.dwellingPopulation = creature->growth * 14;
            const int32_t level = AdvActor::creatureLevel( id );
            const int32_t experience = AdvActor::creatureStrength( id );
            if ( dwelling.owner < players || level < 0 || level >= static_cast<int32_t>( guardValue.size() ) || experience <= 0 || !dwelling.guards.empty() )
                continue;
            const int32_t count = ( guardValue[static_cast<size_t>( level )] + experience / 2 ) / experience;
            // Made by the dwelling's constructor, then x the difficulty by the game start's setup pass (t_adv_dwelling +0x74,
            // FUN_0043ECD0 -> t_creature +0xC8; AI.md 4a).
            if ( count > 0 )
                dwelling.guards.emplace_back( static_cast<uint16_t>( id ), H4Map::scaledStackCount( static_cast<uint16_t>( count ), map.start.difficulty ) );
        }
    }

    namespace
    {
        // table.creature_banks.h4d (FUN_006480C0, rows of 0xB4 bytes at 0x00AAFCD8): two heading rows, then per bank its keyword and up
        // to three (initial count, per day, creature keyword) stacks, then its treasure: the Initial percentages (gold .. gems, artifacts,
        // columns 10-17), the Added ones (18-25) and the Artifact Maximums (Parchments, Scrolls, Potions, Items, Treasures, Minor, Major,
        // Total; 26-33). C17b (ADVENTURE_MAP.md 62a).
        struct BankRow
        {
            struct Stack
            {
                int32_t creature{ -1 };
                int32_t initial{ 0 };
                double perDay{ 0.0 };
            };
            std::vector<Stack> stacks;
            std::array<int32_t, 8> initialPercent{};
            std::array<int32_t, 8> addedPercent{};
            // The fifteen artifact kinds' maximums (row +0x74 ..), in the kinds' order below, and the total (+0xB0).
            std::array<int32_t, 15> maximum{};
            int32_t maximumTotal{ 0 };
            // +0x70: the initial guards' experience value x 3 (0x00984DE0), rounded.
            int32_t initialValue{ 0 };
        };
        // FUN_00649F20's kinds (values at 0x00984DE8): 0 parchment 1, 1 parchment 2, 2 potion, 3 item, 4 scroll 1, 5 parchment 3, 6 scroll 2,
        // 7 parchment 4, 8 scroll 3, 9 treasure, 10 parchment 5, 11 scroll 4, 12 minor, 13 scroll 5, 14 major.
        constexpr std::array<int32_t, 15> bankKindValue{ 250, 450, 500, 500, 500, 800, 900, 1500, 1600, 2000, 2500, 3000, 4000, 5000, 8000 };
        constexpr std::array<int32_t, 6> bankParchmentKind{ -1, 0, 1, 5, 7, 10 };
        constexpr std::array<int32_t, 6> bankScrollKind{ -1, 4, 6, 8, 11, 13 };
        // The material prices the treasure is counted in (0x0098C3A0): gold 1, wood and ore 125, the rest 250.
        constexpr std::array<int32_t, H4Map::MATERIAL_COUNT> bankMaterialPrice{ 1, 125, 125, 250, 250, 250, 250 };

        const std::map<std::string, BankRow> & creatureBankTable()
        {
            static const std::map<std::string, BankRow> table = []() {
                std::map<std::string, BankRow> result;
                const std::vector<uint8_t> data = Assets::getRawResource( "table.creature_banks.h4d" );
                size_t at = 4;
                const auto u16 = [&data, &at]() {
                    if ( at + 2 > data.size() )
                        return 0;
                    const int value = data[at] | ( data[at + 1] << 8 );
                    at += 2;
                    return value;
                };
                const uint32_t count = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
                for ( uint32_t row = 0; row < count && at < data.size(); ++row ) {
                    const int columns = u16();
                    std::vector<std::string> cells;
                    for ( int column = 0; column < columns; ++column ) {
                        const int length = u16();
                        if ( at + static_cast<size_t>( length ) > data.size() )
                            break;
                        cells.emplace_back( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                        at += static_cast<size_t>( length );
                    }
                    if ( row < 2 || cells.size() < 4 || cells[0].empty() )
                        continue;
                    BankRow bank;
                    double value = 0;
                    for ( size_t first = 1; first + 2 < cells.size() && first <= 7; first += 3 ) {
                        const CreatureInfo * creature = creatureInfo( lowerCase( cells[first + 2] ) );
                        if ( creature == nullptr || creature->id < 0 )
                            continue;
                        bank.stacks.push_back( { creature->id, std::atoi( cells[first].c_str() ), std::atof( cells[first + 1].c_str() ) } );
                        value += static_cast<double>( creature->experience ) * bank.stacks.back().initial;
                    }
                    bank.initialValue = static_cast<int32_t>( value * 3.0 + 0.5 );
                    const auto cell = [&cells]( const size_t column ) { return column < cells.size() ? std::atoi( cells[column].c_str() ) : 0; };
                    for ( size_t i = 0; i < 8; ++i ) {
                        bank.initialPercent[i] = cell( 10 + i );
                        bank.addedPercent[i] = cell( 18 + i );
                    }
                    for ( size_t level = 1; level <= 5; ++level ) {
                        bank.maximum[static_cast<size_t>( bankParchmentKind[level] )] = cell( 26 );
                        bank.maximum[static_cast<size_t>( bankScrollKind[level] )] = cell( 27 );
                    }
                    bank.maximum[2] = cell( 28 );
                    bank.maximum[3] = cell( 29 );
                    bank.maximum[9] = cell( 30 );
                    bank.maximum[12] = cell( 31 );
                    bank.maximum[14] = cell( 32 );
                    bank.maximumTotal = cell( 33 );
                    result[lowerCase( cells[0] )] = std::move( bank );
                }
                return result;
            }();
            return table;
        }

        // heroes4.exe's generator step (DAT_00AC16F8's), from a bank's own state: the treasure's rolls (the original draws from the global one).
        struct BankRandom
        {
            uint32_t state{};
            int32_t below( const int32_t count )
            {
                state = state * 0x343FDu + 0x269EC3u;
                return count > 0 ? static_cast<int32_t>( ( state >> 16 ) & 0x7FFFu ) % count : 0;
            }
        };

        // FUN_00649E00: an artifact's kind - a parchment or scroll by its spell's level, a potion (when the bank gives potions), else by level.
        int32_t bankArtifactKind( const std::string & artifact, const bool potions )
        {
            const int32_t spell = Game::artifactSpell( artifact );
            if ( spell >= 0 ) {
                const size_t level = static_cast<size_t>( std::clamp( Game::Spells::info( spell ).level, 1, 5 ) );
                return artifact.find( "Parchment" ) != std::string::npos ? bankParchmentKind[level] : bankScrollKind[level];
            }
            if ( potions && Game::Inventory::isPotion( artifact ) )
                return 2;
            switch ( H4Map::artifactLevel( artifact ) ) {
            case 0:
                return 3;
            case 1:
                return 9;
            case 2:
                return 12;
            default:
                return 14;
            }
        }

        // FUN_004DA1C0: a random spell of that level that guilds teach (the original first avoids the spells already given out).
        int32_t bankSpell( const int32_t level, BankRandom & random )
        {
            std::vector<int32_t> spells;
            for ( int32_t spell = 0; spell < Game::Spells::COUNT; ++spell )
                if ( Game::Spells::info( spell ).level == level && Game::Spells::info( spell ).teachable )
                    spells.push_back( spell );
            return spells.empty() ? -1 : spells[static_cast<size_t>( random.below( static_cast<int32_t>( spells.size() ) ) )];
        }

        // FUN_00649F20: the artifact kinds bought with `value`, within the bank's maximums - every kind not at its maximum an equal share,
        // from the dearest down, until nothing more fits; then the total maximum: the cheapest dropped, and while value is left the dearest
        // affordable kind added, stopping once that is no better than the one dropped. Returns the value spent; FUN_0064A140 makes the
        // artifacts (the bank's old ones kept where their kind still has room).
        int32_t bankArtifacts( H4Map::PlacedObject & bank, const BankRow & row, const int32_t value, BankRandom & random )
        {
            std::array<int32_t, 15> counts{};
            int32_t remaining = value;
            int32_t total = 0;
            bool changed = false;
            do {
                int32_t share = 0;
                for ( size_t kind = 0; kind < 15; ++kind )
                    if ( counts[kind] < row.maximum[kind] )
                        share += bankKindValue[kind];
                changed = false;
                total = 0;
                int32_t spent = 0;
                for ( size_t k = 15; k-- > 0; ) {
                    if ( counts[k] < row.maximum[k] ) {
                        const int32_t n = std::min( row.maximum[k] - counts[k], share > 0 ? remaining / share : 0 );
                        if ( n > 0 ) {
                            counts[k] += n;
                            remaining -= bankKindValue[k] * n;
                            changed = true;
                        }
                        share -= bankKindValue[k];
                    }
                    total += counts[k];
                    spent += bankKindValue[k] * counts[k];
                }
                remaining = value - spent;
            } while ( changed && remaining > 0 );
            int32_t dropped = -1;
            while ( true ) {
                if ( total > row.maximumTotal || ( total == row.maximumTotal && remaining >= 1 ) ) {
                    size_t kind = 0;
                    while ( kind < 15 && counts[kind] <= 0 )
                        ++kind;
                    if ( kind == 15 )
                        break;
                    const int32_t n = std::min( counts[kind], std::max( 1, total - row.maximumTotal ) );
                    total -= n;
                    counts[kind] -= n;
                    remaining += bankKindValue[kind] * n;
                    dropped = static_cast<int32_t>( kind );
                    if ( total >= row.maximumTotal )
                        continue;
                }
                else if ( remaining < 1 )
                    break;
                int32_t kind = 14;
                while ( kind >= 0
                        && ( remaining < bankKindValue[static_cast<size_t>( kind )] || counts[static_cast<size_t>( kind )] >= row.maximum[static_cast<size_t>( kind )] ) )
                    --kind;
                if ( kind < 0 )
                    break;
                ++total;
                remaining -= bankKindValue[static_cast<size_t>( kind )];
                ++counts[static_cast<size_t>( kind )];
                if ( kind <= dropped )
                    break;
            }
            // FUN_0064A140: keep the old artifacts while their kind has room, then make the rest.
            std::array<int32_t, 15> have{};
            std::vector<std::string> kept;
            for ( const std::string & artifact : bank.contentArtifacts ) {
                const size_t kind = static_cast<size_t>( bankArtifactKind( artifact, row.maximum[2] > 0 ) );
                if ( have[kind] < counts[kind] ) {
                    ++have[kind];
                    kept.push_back( artifact );
                }
            }
            bank.contentArtifacts = std::move( kept );
            for ( size_t kind = 0; kind < 15; ++kind )
                for ( ; have[kind] < counts[kind]; ++have[kind] ) {
                    std::string artifact;
                    const auto parchment = std::find( bankParchmentKind.begin(), bankParchmentKind.end(), static_cast<int32_t>( kind ) );
                    const auto scroll = std::find( bankScrollKind.begin(), bankScrollKind.end(), static_cast<int32_t>( kind ) );
                    if ( parchment != bankParchmentKind.end() || scroll != bankScrollKind.end() ) {
                        const bool isParchment = parchment != bankParchmentKind.end();
                        const int32_t level = static_cast<int32_t>( isParchment ? parchment - bankParchmentKind.begin() : scroll - bankScrollKind.begin() );
                        const int32_t spell = bankSpell( level, random );
                        if ( spell >= 0 )
                            artifact = Game::spellArtifact( isParchment ? "artifacts.tomes-books-manuals.Parchment" : "artifacts.tomes-books-manuals.Scroll", spell );
                    }
                    else {
                        random.state = random.state * 0x343FDu + 0x269EC3u;
                        artifact = H4Map::randomArtifact( random.state, kind == 3 ? 0 : kind == 9 ? 1 : kind == 12 ? 2 : 3, kind == 2 );
                    }
                    if ( !artifact.empty() )
                        bank.contentArtifacts.push_back( std::move( artifact ) );
                }
            return value - remaining;
        }

        // FUN_0064AF80: the treasure from the guards' value - the part up to the initial value shared by the Initial percentages, the rest by
        // the Added ones; artifacts first (when the bank has an artifact total), then the materials from gems down to gold at their prices,
        // the gold in whole 250s.
        void bankTreasure( H4Map::PlacedObject & bank, const BankRow & row )
        {
            BankRandom random{ static_cast<uint32_t>( bank.row ) * 69621u + static_cast<uint32_t>( bank.col ) * 17u + static_cast<uint32_t>( bank.bankValue ) * 31u };
            int32_t initial = row.initialValue;
            int32_t added = bank.bankValue - initial;
            int32_t initialSum = 0;
            int32_t addedSum = 0;
            for ( size_t i = 0; i < H4Map::MATERIAL_COUNT; ++i ) {
                initialSum += row.initialPercent[i];
                addedSum += row.addedPercent[i];
            }
            if ( row.maximumTotal > 0 ) {
                const int32_t artifactsInitial = row.initialPercent[7];
                const int32_t artifactsAdded = row.addedPercent[7];
                int32_t value = 0;
                if ( addedSum + artifactsAdded != 0 )
                    value += artifactsAdded * added / ( addedSum + artifactsAdded );
                if ( artifactsInitial + initialSum != 0 )
                    value += artifactsInitial * initial / ( artifactsInitial + initialSum );
                const int32_t spent = bankArtifacts( bank, row, value, random );
                const int32_t fromInitial = initial + added != 0 ? spent * initial / ( initial + added ) : 0;
                initial -= fromInitial;
                added += fromInitial - spent;
            }
            // 🟡 heroes4.exe leaves a material it does not reach (the value used up) as it was; the engine clears them first.
            bank.contents = {};
            for ( size_t i = H4Map::MATERIAL_COUNT; i-- > 0; ) {
                if ( initial + added < 1 )
                    break;
                int32_t worth = 0;
                if ( initialSum > 0 )
                    worth = row.initialPercent[i] * initial / initialSum;
                if ( addedSum > 0 )
                    worth += row.addedPercent[i] * added / addedSum;
                const int32_t amount = worth / bankMaterialPrice[i];
                bank.contents[i] = amount;
                const int32_t spent = bankMaterialPrice[i] * amount;
                const int32_t fromInitial = spent * initial / ( initial + added );
                initial -= fromInitial;
                added += fromInitial - spent;
                initialSum -= row.initialPercent[i];
                addedSum -= row.addedPercent[i];
            }
            bank.contents[H4Map::MATERIAL_GOLD] = bank.contents[H4Map::MATERIAL_GOLD] / 250 * 250;
        }

        // FUN_0064AE30: `days` of growth for each stack, in 256ths; whole creatures join the stack and add 3 x their experience value to the
        // bank's value (0x00984DE0), and the treasure is worked out again. The step is (Per Day x days) x the difficulty factor added
        // to the 256ths and cut towards zero (FILD / FMULP / FIADD / __ftol at 0x0064AECE; AI.md 4a).
        void growBank( H4Map::PlacedObject & bank, const int32_t days, const int32_t difficulty )
        {
            const auto row = creatureBankTable().find( lowerCase( bank.minorType ) );
            if ( row == creatureBankTable().end() )
                return;
            bool grew = false;
            for ( size_t i = 0; i < bank.bankStacks.size() && i < row->second.stacks.size(); ++i ) {
                H4Map::PlacedObject::BankStack & stack = bank.bankStacks[i];
                const int32_t step = static_cast<int32_t>( row->second.stacks[i].perDay * 256.0 * days );
                stack.growth = static_cast<int32_t>( H4Map::difficultyFactor( difficulty ) * step + stack.growth );
                const int32_t joined = stack.growth >> 8;
                if ( joined <= 0 )
                    continue;
                stack.count += joined;
                stack.growth &= 0xFF;
                if ( const CreatureInfo * creature = creatureInfoById( stack.creature ) )
                    bank.bankValue = static_cast<int32_t>( joined * creature->experience * 3.0 + bank.bankValue );
                grew = true;
            }
            if ( grew )
                bankTreasure( bank, row->second );
        }
    }

    void initializeCreatureBanks( H4Map::MapData & map )
    {
        for ( size_t i = 0; i < map.objects.size(); ++i ) {
            H4Map::PlacedObject & bank = map.objects[i];
            if ( bank.majorType != "creature_bank" || bank.bankReady )
                continue;
            bank.bankReady = true;
            const auto row = creatureBankTable().find( lowerCase( bank.minorType ) );
            if ( row == creatureBankTable().end() ) {
                std::cout << "Creature bank " << bank.name << " (" << bank.minorType << "): not in table.creature_banks" << std::endl;
                continue;
            }
            for ( const BankRow::Stack & stack : row->second.stacks )
                bank.bankStacks.push_back( { stack.creature, stack.initial, 0 } );
            // FUN_00649710: the initial value and its treasure, then the days of growth.
            bank.bankValue = row->second.initialValue;
            bankTreasure( bank, row->second );
            // 🟡 heroes4.exe draws the days from its global LCG; the engine from the game seed and the object.
            uint32_t lcg = map.gameSeed ^ ( static_cast<uint32_t>( i ) * 0x9E3779B9u ) ^ 0x62616E6Bu; // "bank"
            lcg = lcg * 0x343FDu + 0x269EC3u;
            growBank( bank, static_cast<int32_t>( ( lcg >> 16 ) & 0x7FFFu ) % 36, map.start.difficulty );
            if ( std::getenv( "H4_TEST_BANK" ) != nullptr ) {
                std::cout << "Creature bank " << bank.name << " at " << bank.row + 1 << "," << bank.col + 1 << ": value " << bank.bankValue << ", treasure";
                for ( const int32_t amount : bank.contents )
                    std::cout << " " << amount;
                for ( const std::string & artifact : bank.contentArtifacts )
                    std::cout << ", " << artifact;
                std::cout << std::endl;
            }
        }
    }

    void creatureBankNewDay( H4Map::PlacedObject & bank, const int32_t difficulty )
    {
        // FUN_00649880: a looted bank waits its days first, then grows again.
        if ( bank.bankWait > 0 ) {
            --bank.bankWait;
            return;
        }
        growBank( bank, 1, difficulty );
    }

    void lootCreatureBank( H4Map::PlacedObject & bank )
    {
        // FUN_00649240 after the payout: the guards gone (their growth kept), the treasure gone, 28 days of waiting; the value stays.
        for ( H4Map::PlacedObject::BankStack & stack : bank.bankStacks )
            stack.count = 0;
        bank.contents = {};
        bank.contentArtifacts.clear();
        bank.bankWait = 28;
    }

    void dwellingNewDay( H4Map::PlacedObject & dwelling )
    {
        // FUN_0043CDB0: an owned dwelling adds `growth` fourteenths every day - half a week's growth a week.
        if ( const CreatureInfo * creature = creatureInfoById( H4Map::dwellingCreature( dwelling ) ) )
            dwelling.dwellingPopulation = std::max( 0, dwelling.dwellingPopulation ) + creature->growth;
    }

    void initializeTown( H4Map::PlacedObject & town, uint32_t & lcg )
    {
        {
            if ( town.townReady )
                return;
            const int32_t faction = factionIndex( Game::townFaction( town.name ) );
            if ( !validFaction( faction ) )
                return;
            town.townReady = true;
            // FUN_0089A870 (TOWN_SCREEN.md 4a): without custom buildings, a town without a fort
            // gets one of its two level-1 dwellings at random; with the fort both, plus mage guild
            // 1 when owned and not Might; an owned town the tavern. Village hall and prison always.
            if ( !town.townCustomBuildings ) {
                if ( ( town.townBuilt & bit( FORT ) ) == 0 ) {
                    lcg = lcg * 0x343FDu + 0x269EC3u;
                    town.townBuilt |= bit( DWELLING_FIRST + static_cast<int32_t>( ( lcg >> 16 ) & 1u ) );
                }
                else {
                    town.townBuilt |= bit( 0x0C ) | bit( 0x0D );
                    if ( owned( town ) && faction != 5 )
                        town.townBuilt |= bit( MAGE_GUILD_1 );
                }
                if ( owned( town ) )
                    town.townBuilt |= bit( TAVERN );
            }
            town.townBuilt |= bit( VILLAGE_HALL ) | bit( PRISON );
            // Masked with what the faction has (FUN_008A99D0); the prison stays (it is built, only
            // never bought).
            Mask has = bit( PRISON ) | bit( GRAIL );
            for ( int32_t b = 0; b < BUILDING_COUNT; ++b )
                if ( factionHas( faction, b ) )
                    has |= bit( b );
            town.townBuilt &= has;
            town.townAllowed &= has;
            // The map's custom garrison (H4CastleInfo) fills the slots in order. ❓ A garrisoned hero
            // (garrisonHero) is not placed yet.
            for ( size_t i = 0; i < town.guards.size() && i < town.townGarrison.size(); ++i )
                town.townGarrison[i] = { static_cast<int32_t>( town.guards[i].first ), static_cast<int32_t>( town.guards[i].second ) };
            // The starting buildings go through FUN_00894270, which sets the model for the tier the
            // town starts with (a map's "castle" object without a castle built shows its real tier).
            // 🟡 For a town with custom buildings (set straight from the map) the refresh at
            // placement is not traced; the engine refreshes it the same way.
            refreshModel( town );
            // Every dwelling standing at the start has a full week's growth ready.
            for ( int32_t b = DWELLING_FIRST; b <= DWELLING_LAST; ++b )
                town.townPopulation[static_cast<size_t>( b - DWELLING_FIRST )] = ( town.townBuilt & bit( b ) ) != 0 ? weeklyGrowthUnits( town, faction, b ) : 0;
            // FUN_0089A870: a creature portal standing at the start has a week's 700 points (and the
            // waspwort). One built in play starts with 350 (markBuilt, FUN_00894270).
            if ( ( town.townBuilt & bit( CREATURE_PORTAL ) ) != 0 ) {
                town.townPortalPoints = 700;
                town.townPortalCreature = 66;
            }
        }
    }

    void newDay( H4Map::PlacedObject & town, Materials * owned, int32_t * goldFraction )
    {
        const int32_t faction = factionIndex( Game::townFaction( town.name ) );
        if ( !validFaction( faction ) || !town.townReady )
            return;
        town.townBuiltToday = false;
        if ( town.townTavernDays > 0 )
            --town.townTavernDays;
        if ( town.townVortexDays > 0 )
            --town.townVortexDays;
        // FUN_00899D50: the creature portal gains 100 points a day. 🟡 Not here: a neutral town's portal
        // re-rolling its creature every 10 days (FUN_00899A50).
        if ( ( town.townBuilt & bit( CREATURE_PORTAL ) ) != 0 )
            town.townPortalPoints += 100;
        // FUN_00899960: each built dwelling adds a seventh of its weekly growth every day.
        for ( int32_t b = DWELLING_FIRST; b <= DWELLING_LAST; ++b )
            if ( ( town.townBuilt & bit( b ) ) != 0 )
                town.townPopulation[static_cast<size_t>( b - DWELLING_FIRST )] += weeklyGrowthUnits( town, faction, b ) / 7;
        // FUN_00899D50: 1000 with the city hall, 750 with the town hall, 500 otherwise; the grail
        // 3000 more. ❓ Not yet: a neutral town filling its garrison from its dwellings.
        if ( owned == nullptr )
            return;
        // The treasury (FUN_00899960, then FUN_00899D50 -> FUN_007E3E70): each day the town works out
        // its payout in 1/256ths of a gold, (gold x 256 + the owner's fraction) x (1.1^(1/7) - 1) -
        // 10% a week, compounded daily (0x0088D410: pow(0.1 + 1, 1/7) - 1) - rounded; the owner gets
        // it after the day's income, its fraction collecting in the owner's 1/256ths.
        if ( ( town.townBuilt & bit( TREASURY ) ) != 0 ) {
            static const double rate = std::pow( 1.1, 1.0 / 7.0 ) - 1.0;
            const double base = static_cast<double>( ( *owned )[H4Map::MATERIAL_GOLD] ) * 256.0 + ( goldFraction != nullptr ? *goldFraction : 0 );
            town.townTreasuryPayout = static_cast<int32_t>( std::floor( base * rate + 0.5 ) );
        }
        ( *owned )[H4Map::MATERIAL_GOLD] += goldIncome( town );
        if ( ( town.townBuilt & bit( TREASURY ) ) != 0 ) {
            int32_t fraction = ( goldFraction != nullptr ? *goldFraction : 0 ) + town.townTreasuryPayout;
            ( *owned )[H4Map::MATERIAL_GOLD] += fraction >> 8;
            fraction &= 0xFF;
            if ( goldFraction != nullptr )
                *goldFraction = fraction;
        }
    }

    int32_t goldIncome( const H4Map::PlacedObject & town )
    {
        int32_t gold = ( town.townBuilt & bit( CITY_HALL ) ) != 0 ? 1000 : ( town.townBuilt & bit( TOWN_HALL ) ) != 0 ? 750 : 500;
        if ( ( town.townBuilt & bit( GRAIL ) ) != 0 )
            gold += 3000;
        return gold;
    }

    int32_t available( const H4Map::PlacedObject & town, const int32_t building )
    {
        // The creature portal (FUN_00899930): its points / the creature's experience value.
        if ( building == CREATURE_PORTAL ) {
            const CreatureInfo * creature = creatureInfoById( town.townPortalCreature );
            return creature != nullptr && creature->experience > 0 ? town.townPortalPoints / creature->experience : 0;
        }
        if ( building < DWELLING_FIRST || building > DWELLING_LAST )
            return 0;
        return town.townPopulation[static_cast<size_t>( building - DWELLING_FIRST )] / 700;
    }
}

namespace Game::Town
{
    const std::string & stringsText( const std::string & key )
    {
        // Rows of (key, text, ...) after the u32 row count, each a u16 cell count and u16-length cells.
        static const std::map<std::string, std::string> rows = []() {
            std::map<std::string, std::string> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "strings.text.h4d" );
            size_t at = 4;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            const uint32_t count = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
            for ( uint32_t row = 0; row < count && at < data.size(); ++row ) {
                const int columns = u16();
                std::vector<std::string> cells;
                for ( int column = 0; column < columns; ++column ) {
                    const int length = u16();
                    if ( at + static_cast<size_t>( length ) > data.size() )
                        break;
                    cells.emplace_back( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                    at += static_cast<size_t>( length );
                }
                if ( cells.size() >= 2 && !cells[0].empty() && result.count( cells[0] ) == 0 )
                    result[cells[0]] = cells[1];
            }
            return result;
        }();
        static const std::string none;
        const auto found = rows.find( key );
        return found != rows.end() ? found->second : none;
    }

    const CreatureInfo * creatureInfo( const std::string & keyword )
    {
        // table.creatures.h4d: [keyword, name, name with article, plural, plural with article, level,
        // alignment, hit points, damage low, high, attack, defense, move, speed, shots, spell points,
        // spell power, weekly growth, gold .. gems, experience, help texts].
        static const std::map<std::string, CreatureInfo> creatures = []() {
            std::map<std::string, int32_t> ids;
            for ( int32_t id = 0; id < 128; ++id ) {
                const std::string name = lowerCase( AdvActor::creatureKeyword( id ) );
                if ( !name.empty() && ids.count( name ) == 0 )
                    ids[name] = id;
            }
            std::map<std::string, CreatureInfo> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.creatures.h4d" );
            size_t at = 4;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            const uint32_t rows = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
            for ( uint32_t row = 0; row < rows && at < data.size(); ++row ) {
                const int columns = u16();
                std::vector<std::string> cells;
                for ( int column = 0; column < columns; ++column ) {
                    const int length = u16();
                    if ( at + static_cast<size_t>( length ) > data.size() )
                        break;
                    cells.emplace_back( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                    at += static_cast<size_t>( length );
                }
                if ( row < 2 || cells.size() < 25 || cells[0].empty() || cells[1].empty() )
                    continue;
                const auto number = [&cells]( const size_t i ) { return i < cells.size() ? std::atoi( cells[i].c_str() ) : 0; };
                CreatureInfo info;
                info.keyword = lowerCase( cells[0] );
                const auto id = ids.find( info.keyword );
                info.id = id != ids.end() ? id->second : -1;
                info.name = cells[1];
                info.plural = cells[3];
                info.level = number( 5 );
                info.hitPoints = number( 7 );
                info.damageLow = number( 8 );
                info.damageHigh = number( 9 );
                info.attack = number( 10 );
                info.defense = number( 11 );
                info.move = number( 12 );
                info.speed = number( 13 );
                info.shots = number( 14 );
                info.spellPoints = number( 15 ); // C10d: Spell Points (traits +0x68, the stack's vtable +0x60)
                info.spellPower = number( 16 ); // S7: Spell Power (traits +0x6C, FUN_0063DD90)
                info.growth = number( 17 );
                for ( size_t m = 0; m < info.cost.size(); ++m )
                    info.cost[m] = number( 18 + m );
                if ( cells.size() > 27 )
                    info.longHelp = cells[27];
                info.experience = number( 25 );
                result[info.keyword] = std::move( info );
            }
            return result;
        }();
        const auto found = creatures.find( lowerCase( keyword ) );
        return found != creatures.end() ? &found->second : nullptr;
    }

    const CreatureInfo * creatureInfoById( const int32_t id )
    {
        return id >= 0 ? creatureInfo( AdvActor::creatureKeyword( id ) ) : nullptr;
    }

    const CreatureInfo * summonedCreature( const int32_t spell )
    {
        const Spells::Info & info = Spells::info( spell );
        return info.summoning && !info.summonedCreature.empty() ? creatureInfo( info.summonedCreature ) : nullptr;
    }

    int32_t summonCount( const int32_t spell, const int32_t power )
    {
        const CreatureInfo * creature = summonedCreature( spell );
        return creature == nullptr ? 0 : creature->experience > 0 ? std::max( 1, power / creature->experience ) : std::max( 1, power );
    }

    std::string summonedCreaturesText( const int32_t spell, const int32_t power )
    {
        const CreatureInfo * creature = summonedCreature( spell );
        const int32_t count = summonCount( spell, power );
        if ( creature == nullptr )
            return std::to_string( power ) + ( power == 1 ? " creature" : " creatures" );
        return std::to_string( count ) + " " + ( count == 1 ? creature->name : creature->plural );
    }

    const CreatureInfo * dwellingCreatureInfo( const int32_t faction, const int32_t building )
    {
        const char * keyword = dwellingCreature( faction, building );
        return keyword != nullptr && *keyword != '\0' ? creatureInfo( keyword ) : nullptr;
    }

    void setGovernorLookup( std::function<Governor( const H4Map::PlacedObject & town )> lookup )
    {
        governorLookup() = std::move( lookup );
    }

    Governor governorOf( const H4Map::PlacedObject & town )
    {
        return governorLookup() ? governorLookup()( town ) : Governor{};
    }

    int32_t dwellingWeeklyGrowth( const H4Map::PlacedObject & town, const int32_t building )
    {
        if ( building == CREATURE_PORTAL )
            return std::max( 1, portalWeeklyGrowthUnits( town ) / 700 );
        return std::max( 1, weeklyGrowthUnits( town, factionIndex( Game::townFaction( town.name ) ), building ) / 700 );
    }

    int32_t portalWeeklyGrowthUnits( const H4Map::PlacedObject & town )
    {
        // FUN_00898310 for building 0x25: 490000 / the creature's experience value - a week's 700
        // points, in 1/700ths of a creature.
        const CreatureInfo * creature = creatureInfoById( town.townPortalCreature );
        return creature != nullptr && creature->experience > 0 ? 490000 / creature->experience : 0;
    }

    const std::array<int32_t, 8> & portalCreatures()
    {
        // The table at 0x0097E078 (FUN_0059F950): leprechaun, satyr, air, earth, fire and water
        // elementals, waspwort, mantis.
        static const std::array<int32_t, 8> creatures{ 34, 51, 0, 18, 22, 62, 66, 36 };
        return creatures;
    }

    const CreatureInfo * buildingCreatureInfo( const H4Map::PlacedObject & town, const int32_t building )
    {
        if ( building == CREATURE_PORTAL )
            return creatureInfoById( town.townPortalCreature );
        return dwellingCreatureInfo( factionIndex( Game::townFaction( town.name ) ), building );
    }

    std::vector<int32_t> builtDwellings( const H4Map::PlacedObject & town )
    {
        std::vector<int32_t> dwellings;
        for ( int32_t b = DWELLING_FIRST; b <= DWELLING_LAST; ++b )
            if ( ( town.townBuilt & bit( b ) ) != 0 )
                dwellings.push_back( b );
        return dwellings;
    }

    bool garrisonHasRoom( const H4Map::PlacedObject & town, const int32_t creatureId )
    {
        return std::any_of( town.townGarrison.begin(), town.townGarrison.end(),
                            [creatureId]( const std::pair<int32_t, int32_t> & slot ) { return slot.first == -1 || slot.first == creatureId; } );
    }

    Materials unitCost( const CreatureInfo & creature, const int32_t discount )
    {
        Materials cost = creature.cost;
        cost[H4Map::MATERIAL_GOLD] = ( ( 100 - discount ) * cost[H4Map::MATERIAL_GOLD] + 50 ) / 100;
        return cost;
    }

    int32_t maxRecruit( const H4Map::PlacedObject & town, const int32_t building, const Materials & owned, const int32_t discount )
    {
        const CreatureInfo * creature = buildingCreatureInfo( town, building );
        if ( creature == nullptr || creature->id < 0 || !garrisonHasRoom( town, creature->id ) )
            return 0;
        int32_t most = available( town, building );
        const Materials cost = unitCost( *creature, discount );
        for ( size_t m = 0; m < cost.size(); ++m )
            if ( cost[m] > 0 )
                most = std::min( most, owned[m] / cost[m] );
        return std::max( most, 0 );
    }

    int32_t recruit( H4Map::PlacedObject & town, const int32_t building, int32_t count, Materials & owned, const int32_t discount )
    {
        const CreatureInfo * creature = buildingCreatureInfo( town, building );
        count = std::min( count, maxRecruit( town, building, owned, discount ) );
        if ( creature == nullptr || count <= 0 )
            return 0;
        const Materials cost = unitCost( *creature, discount );
        for ( size_t m = 0; m < cost.size(); ++m )
            owned[m] -= cost[m] * count;
        // The stack joins the slot already holding that creature, else the first empty one.
        // 🟡 FUN_0063FAA0's slot choice is not traced.
        auto slot = std::find_if( town.townGarrison.begin(), town.townGarrison.end(),
                                  [creature]( const std::pair<int32_t, int32_t> & s ) { return s.first == creature->id; } );
        if ( slot == town.townGarrison.end() )
            slot = std::find_if( town.townGarrison.begin(), town.townGarrison.end(), []( const std::pair<int32_t, int32_t> & s ) { return s.first == -1; } );
        slot->first = creature->id;
        slot->second += count;
        // A dwelling loses them from its population; the creature portal spends their experience
        // value in points (FUN_008946A0).
        if ( building == CREATURE_PORTAL )
            town.townPortalPoints -= count * creature->experience;
        else
            town.townPopulation[static_cast<size_t>( building - DWELLING_FIRST )] -= count * 700;
        return count;
    }
}
