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

#include "game_inventory.h"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <map>
#include <utility>

#include "game_mainmenu.h"
#include "h4c_map_data.h"

namespace
{
    std::string looseKey( const std::string & text )
    {
        std::string key;
        for ( const unsigned char c : text )
            if ( std::isalnum( c ) )
                key += static_cast<char>( std::tolower( c ) );
        return key;
    }
}

namespace Game::Inventory
{
    int32_t slotType( const std::string & artifact )
    {
        // The Slot column's words, as heroes4.exe's name table (0x0097C520) reads them.
        static const std::array<std::pair<const char *, int32_t>, 13> names{ { { "bow", BOW },
                                                                                { "feet", FEET },
                                                                                { "head", HEAD },
                                                                                { "neck", NECK },
                                                                                { "lefthand", LEFT_HAND },
                                                                                { "shoulders", SHOULDERS },
                                                                                { "torso", TORSO },
                                                                                { "righthand", RIGHT_HAND },
                                                                                { "bothhands", TYPE_BOTH_HANDS },
                                                                                { "backpack", TYPE_BACKPACK },
                                                                                { "potion", TYPE_POTION },
                                                                                { "miscellaneous", TYPE_MISCELLANEOUS },
                                                                                { "ring", TYPE_RING } } };
        const std::string key = looseKey( Game::artifactSlotName( artifact ) );
        for ( const auto & [name, type] : names )
            if ( key == name )
                return type;
        // No row: the map's own folders still tell a potion.
        return looseKey( artifact ).find( "potions" ) != std::string::npos ? TYPE_POTION : TYPE_INVALID;
    }

    bool isPotion( const std::string & artifact )
    {
        return slotType( artifact ) == TYPE_POTION;
    }

    const char * slotMarker( const int32_t slot )
    {
        static constexpr std::array<const char *, SLOT_COUNT> markers{ "Bow",    "Feet",   "Head", "Left Ring",  "Misc_1",    "Misc_2", "Misc_3",
                                                                       "Misc_4", "Neck",   "Right Ring", "Left Hand", "shoulders", "torso",  "Right Hand" };
        return slot >= 0 && slot < SLOT_COUNT ? markers[static_cast<size_t>( slot )] : "";
    }

    const char * slotHelpItem( const int32_t slot )
    {
        // table.interface army_screen: the doll's items (UI.md, the army screen's help).
        static constexpr std::array<const char *, SLOT_COUNT> items{ "bow",  "feet", "head",       "ring", "miscellaneous", "miscellaneous", "miscellaneous",
                                                                     "miscellaneous", "neck", "ring", "left_hand", "shoulders", "torso", "right_hand" };
        return slot >= 0 && slot < SLOT_COUNT ? items[static_cast<size_t>( slot )] : "";
    }

    bool fits( const std::string & artifact, const int32_t slot )
    {
        if ( artifact.empty() || slot < 0 || slot >= SLOT_COUNT )
            return false;
        const int32_t type = slotType( artifact );
        if ( type < TYPE_INVALID )
            return type == slot;
        switch ( type ) {
        case TYPE_BOTH_HANDS:
            return slot == RIGHT_HAND;
        case TYPE_MISCELLANEOUS:
            return slot >= MISC_1 && slot <= MISC_4;
        case TYPE_RING:
            return slot == LEFT_RING || slot == RIGHT_RING;
        case TYPE_BACKPACK:
        case TYPE_POTION:
            return false;
        default:
            // FUN_00537B00's switch lets the invalid type (14) through.
            return true;
        }
    }

    bool equip( Equipment & equipment, const int32_t slot, const std::string & artifact )
    {
        if ( slot < 0 || slot >= SLOT_COUNT || !equipment[static_cast<size_t>( slot )].empty() )
            return false;
        if ( slot == LEFT_HAND && !equipment[RIGHT_HAND].empty() && slotType( equipment[RIGHT_HAND] ) == TYPE_BOTH_HANDS )
            return false;
        equipment[static_cast<size_t>( slot )] = artifact;
        return true;
    }

    bool autoEquip( Equipment & equipment, const std::string & artifact )
    {
        const int32_t type = slotType( artifact );
        if ( type < TYPE_INVALID )
            return equip( equipment, type, artifact );
        if ( type == TYPE_BOTH_HANDS ) {
            if ( !equipment[LEFT_HAND].empty() || !equipment[RIGHT_HAND].empty() )
                return false;
            equipment[RIGHT_HAND] = artifact;
            return true;
        }
        if ( type == TYPE_MISCELLANEOUS ) {
            for ( int32_t slot = MISC_1; slot <= MISC_4; ++slot )
                if ( equip( equipment, slot, artifact ) )
                    return true;
            return false;
        }
        if ( type == TYPE_RING ) {
            // The right ring when free, else the left (FUN_0072A4F0 tests +0x3F0, slot 9, then FUN_0072A330 slot 3).
            if ( equip( equipment, RIGHT_RING, artifact ) )
                return true;
            return equip( equipment, LEFT_RING, artifact );
        }
        return false;
    }

    void give( Equipment & equipment, std::vector<std::string> & backpack, const std::string & artifact, const bool wear )
    {
        if ( artifact.empty() )
            return;
        if ( wear && autoEquip( equipment, artifact ) )
            return;
        // FUN_00652850 inserts at the backpack's front: the newest shows first (ARTIFACTS.md 4b / 4g).
        backpack.insert( backpack.begin(), artifact );
    }

    std::string takeOut( Equipment & equipment, const int32_t slot )
    {
        if ( slot < 0 || slot >= SLOT_COUNT )
            return {};
        return std::exchange( equipment[static_cast<size_t>( slot )], std::string() );
    }

    DropResult dropOnSlot( Equipment & equipment, std::vector<std::string> & backpack, const int32_t slot, const std::string & artifact )
    {
        DropResult result;
        if ( !fits( artifact, slot ) )
            return result;
        result.lifted = takeOut( equipment, slot );
        // The left hand under a staff: the staff comes off with the drop (it becomes the dragged one).
        if ( result.lifted.empty() && slot == LEFT_HAND && slotType( equipment[RIGHT_HAND] ) == TYPE_BOTH_HANDS )
            result.lifted = takeOut( equipment, RIGHT_HAND );
        // A staff needs both hands: what the right hand held is lifted, the left hand's goes to the backpack.
        if ( slotType( artifact ) == TYPE_BOTH_HANDS ) {
            std::string left = takeOut( equipment, LEFT_HAND );
            if ( !left.empty() ) {
                if ( result.lifted.empty() )
                    result.lifted = std::move( left );
                else
                    backpack.insert( backpack.begin(), std::move( left ) );
            }
        }
        result.equipped = equip( equipment, slot, artifact );
        // Refused, the hero receives it (FUN_005370F0 -> vtable +0x04, FUN_0072A6F0 with wear): another slot, else the backpack.
        if ( !result.equipped )
            give( equipment, backpack, artifact, true );
        return result;
    }

    bool carries( const Equipment & equipment, const std::vector<std::string> & backpack, const std::string & key )
    {
        const std::string wanted = looseKey( key );
        const auto matches = [&wanted]( const std::string & name ) { return !name.empty() && looseKey( name ).find( wanted ) != std::string::npos; };
        return std::any_of( equipment.begin(), equipment.end(), matches ) || std::any_of( backpack.begin(), backpack.end(), matches );
    }
}

namespace Game::Inventory
{
    std::string artifactForCode( const int32_t code, const int32_t spell )
    {
        static const std::map<std::string, std::string> byKeyword = []() {
            std::map<std::string, std::string> result;
            for ( const std::string & name : H4Map::artifactNames() )
                result.emplace( Game::artifactKeyword( name ), name );
            return result;
        }();
        const char * keyword = H4Map::artifactKeywordForCode( code );
        const auto found = keyword != nullptr ? byKeyword.find( keyword ) : byKeyword.end();
        if ( found == byKeyword.end() )
            return {};
        // Parchments (124) and scrolls (166) carry their spell (H4ArtifactSet's extra u16).
        return ( code == 124 || code == 166 ) && spell >= 0 && spell != 0xFFFF ? Game::spellArtifact( found->second, spell ) : found->second;
    }

    void startWith( const H4Map::Hero & hero, Equipment & equipment, std::vector<std::string> & backpack, bool & given )
    {
        if ( given )
            return;
        given = true;
        for ( int32_t slot = 0; slot < SLOT_COUNT; ++slot ) {
            const auto & [code, spell] = hero.equippedArtifacts[static_cast<size_t>( slot )];
            if ( code == 0xFFFF )
                continue;
            const std::string artifact = artifactForCode( code, spell );
            if ( artifact.empty() )
                continue;
            if ( !( fits( artifact, slot ) && equip( equipment, slot, artifact ) ) ) {
                std::cout << "I1: " << hero.name << "'s " << artifact << " does not fit the map's slot " << slot << std::endl;
                give( equipment, backpack, artifact, true );
            }
        }
        for ( const auto & [code, spell] : hero.backpackArtifacts ) {
            const std::string artifact = artifactForCode( code, spell );
            if ( !artifact.empty() )
                backpack.push_back( artifact );
        }
    }
}

namespace Game::Inventory
{
    const std::vector<std::pair<std::string, std::vector<std::string>>> & recipes()
    {
        // In the order of heroes4.exe's never-random list (0x0097C608), each whole before its parts; the Legion as its
        // pieces' t_fragment effect and help texts say.
        static const std::vector<std::pair<std::string, std::vector<std::string>>> list{
            { "holy_crown", { "crown", "ruby", "sapphire" } },
            { "vampiric_amulet", { "chain", "setting", "left_onyx", "right_onyx", "dark_ruby" } },
            { "book_of_enchantment", { "chapter_one", "chapter_two", "chapter_three", "chapter_four", "binding" } },
            { "rod_of_chaos", { "rams_horn", "crown_of_dragon_teeth", "infant_dragon_wings", "vial_of_sulfur", "fire_snake" } },
            { "orb_of_summoning", { "sandalwood_key", "ebony_key", "ivory_key", "mahogany_key" } },
            { "shield_of_resistance", { "blank_shield", "left_elephant_tusk", "right_elephant_tusk", "rhino_horn", "rising_sun" } },
            { "statue_of_legion", { "arms_of_legion", "head_of_legion", "legs_of_legion", "torso_of_legion" } } };
        return list;
    }

    std::vector<std::string> combine( Equipment & equipment, std::vector<std::string> & backpack )
    {
        static const std::map<std::string, std::string> byKeyword = []() {
            std::map<std::string, std::string> result;
            for ( const std::string & name : H4Map::artifactNames() )
                result.emplace( Game::artifactKeyword( name ), name );
            return result;
        }();
        const auto keywordOf = []( const std::string & artifact ) { return artifact.empty() ? std::string() : Game::artifactKeyword( artifact ); };
        std::vector<std::string> formed;
        for ( bool again = true; again; ) {
            again = false;
            for ( const auto & [whole, parts] : recipes() ) {
                const auto wholeName = byKeyword.find( whole );
                if ( wholeName == byKeyword.end() )
                    continue;
                // Every part somewhere: the backpack first (worn pieces stay worn while a carried copy will do).
                const bool all = std::all_of( parts.begin(), parts.end(), [&]( const std::string & part ) {
                    return std::any_of( backpack.begin(), backpack.end(), [&]( const std::string & a ) { return keywordOf( a ) == part; } )
                           || std::any_of( equipment.begin(), equipment.end(), [&]( const std::string & a ) { return keywordOf( a ) == part; } );
                } );
                if ( !all )
                    continue;
                for ( const std::string & part : parts ) {
                    const auto carried = std::find_if( backpack.begin(), backpack.end(), [&]( const std::string & a ) { return keywordOf( a ) == part; } );
                    if ( carried != backpack.end() ) {
                        backpack.erase( carried );
                        continue;
                    }
                    const auto worn = std::find_if( equipment.begin(), equipment.end(), [&]( const std::string & a ) { return keywordOf( a ) == part; } );
                    if ( worn != equipment.end() )
                        worn->clear();
                }
                give( equipment, backpack, wholeName->second, true );
                formed.push_back( wholeName->second );
                again = true;
            }
        }
        return formed;
    }
}

namespace Game::Inventory
{
    void announce( const std::vector<std::string> & formed )
    {
        for ( const std::string & artifact : formed )
            Game::showAdventureMessage( Game::artifactDisplayName( artifact ), "The pieces fit together into " + Game::artifactDisplayName( artifact, true ) + ".", {},
                                        { artifact } );
    }

    std::vector<std::string> combineAndAnnounce( Equipment & equipment, std::vector<std::string> & backpack, const bool quiet )
    {
        std::vector<std::string> formed = combine( equipment, backpack );
        for ( const std::string & artifact : formed )
            std::cout << "I9: the pieces form " << Game::artifactKeyword( artifact ) << std::endl;
        if ( !quiet )
            announce( formed );
        return formed;
    }
}
