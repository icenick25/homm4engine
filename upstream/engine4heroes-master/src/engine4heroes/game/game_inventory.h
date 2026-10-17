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
#include <vector>

namespace H4Map
{
    struct Hero;
}

// I1 (docs/INVENTORY_PLAN.md, ARTIFACTS.md 4): a hero's equipment. heroes4.exe's t_hero keeps 14 artifact slots at +0xAC
// (0x5C bytes each, the artifact's code at +8, -1 for none) and its backpack as a t_stack_with_backpack; the slot an
// artifact takes is its table.artifacts "Slot" column (FUN_00550AC0 -> definition +0x24). Only the rules are here;
// the army screen draws and drags (game_adventuremap.cpp).
namespace Game::Inventory
{
    // The slots in heroes4.exe's order (the name table at 0x0097C520: bow, feet, head, left ring, misc_1..4, neck,
    // right ring, left hand, shoulders, torso, right hand).
    enum Slot : int32_t
    {
        BOW = 0,
        FEET,
        HEAD,
        LEFT_RING,
        MISC_1,
        MISC_2,
        MISC_3,
        MISC_4,
        NECK,
        RIGHT_RING,
        LEFT_HAND,
        SHOULDERS,
        TORSO,
        RIGHT_HAND,
        SLOT_COUNT
    };

    // An artifact's slot type: 0-13 the one slot above, then the kinds that are not one slot.
    enum Type : int32_t
    {
        TYPE_INVALID = 14,
        TYPE_BOTH_HANDS = 15, // the staffs: the right hand, with the left hand empty
        TYPE_BACKPACK = 16, // fragments and the grail: never worn
        TYPE_POTION = 17, // never worn
        TYPE_MISCELLANEOUS = 18, // misc_1 .. misc_4
        TYPE_RING = 19 // either ring
    };

    // "" for an empty slot.
    using Equipment = std::array<std::string, SLOT_COUNT>;

    int32_t slotType( const std::string & artifact );
    bool isPotion( const std::string & artifact );

    // The doll layer's marker for a slot ("Head", "Left Ring", "Misc_1" ..) and its table.interface army_screen help item.
    const char * slotMarker( int32_t slot );
    const char * slotHelpItem( int32_t slot );

    // Whether `artifact` may be dropped on `slot` (FUN_00537B00 - the slot's highlight while it is dragged, and the
    // drop's test). An occupied slot takes it too: the drop swaps (dropOnSlot).
    bool fits( const std::string & artifact, int32_t slot );

    // Putting `artifact` into the empty `slot` (FUN_0072A330): refused while the slot holds something, and the left hand
    // while a both-hands artifact is in the right.
    bool equip( Equipment & equipment, int32_t slot, const std::string & artifact );

    // Into the first slot it may take (FUN_0072A4F0): its own slot, a both-hands one into the right hand with both
    // hands free, a miscellaneous one into misc_1..4, a ring into the right ring, else the left. False if none is free.
    bool autoEquip( Equipment & equipment, const std::string & artifact );

    // A hero receiving an artifact (FUN_0072A6F0): worn if `wear` and a slot is free, else into the backpack's front (FUN_00652850).
    void give( Equipment & equipment, std::vector<std::string> & backpack, const std::string & artifact, bool wear );

    // An artifact dragged onto a doll slot (the army screen's drop, FUN_005370F0, after fits()). What was in the slot
    // comes back as the dragged artifact (`lifted`, empty when the slot was empty); a both-hands artifact also sends
    // what the left hand held to the backpack, and so does a drop on the left hand a both-hands artifact blocked.
    struct DropResult
    {
        std::string lifted;
        bool equipped{ false };
    };
    DropResult dropOnSlot( Equipment & equipment, std::vector<std::string> & backpack, int32_t slot, const std::string & artifact );

    // Taking the artifact out of a slot (FUN_00479180): it is returned and the slot left empty.
    std::string takeOut( Equipment & equipment, int32_t slot );

    // An artifact named by its heroes4.exe number (as map files and scripts give it), as "artifacts.<kind>.<Name>", a
    // parchment or scroll with its spell (Game::spellArtifact); empty when unknown.
    std::string artifactForCode( int32_t code, int32_t spell = -1 );

    // A map hero's editor artifacts (H4Map::Hero::equippedArtifacts / backpackArtifacts) given to it at game start: the
    // worn ones into their slots (one that does not fit its slot is worn elsewhere or carried), the rest carried.
    // Once: `given` is set, and a hero already given them gets nothing.
    void startWith( const H4Map::Hero & hero, Equipment & equipment, std::vector<std::string> & backpack, bool & given );

    // I9 (deliberate addition, 2026-10-17 - the user asked for it): parts joining into a whole artifact. heroes4.exe has no
    // code that joins them (ARTIFACTS.md 4f): the four Legion pieces carry an unread t_fragment effect (Statue of Legion, 4
    // pieces) and the Gathering Storm parts nothing, though the exe lists each divine artifact with its parts (0x0097C608).
    // When one hero holds every part of a recipe - worn or carried - the parts go and the whole is given to it as a find is
    // (worn when its slot is free, else carried). Returns the artifacts formed, as "artifacts.<kind>.<Name>" names.
    std::vector<std::string> combine( Equipment & equipment, std::vector<std::string> & backpack );
    // Its message for each artifact formed (no original text: "The pieces fit together into ..." with the artifact).
    void announce( const std::vector<std::string> & formed );
    // combine() for a hero, then its messages unless `quiet`; the artifacts formed.
    std::vector<std::string> combineAndAnnounce( Equipment & equipment, std::vector<std::string> & backpack, bool quiet = false );
    // The recipes: the whole's keyword and its parts' keywords (table.artifacts).
    const std::vector<std::pair<std::string, std::vector<std::string>>> & recipes();

    // Whether the hero wears or carries an artifact whose name contains `key` (loosely: letters and digits, any case).
    bool carries( const Equipment & equipment, const std::vector<std::string> & backpack, const std::string & key );
}
