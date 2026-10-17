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
#include <utility>
#include <vector>

// K6 (docs/SKILLS_PLAN.md, SKILLS.md 16): Charm and Diplomacy on the adventure map. When an army attacks another
// that it greatly outnumbers, heroes4.exe's FUN_00521780 (called by the army-meets-army handler FUN_00522560 before
// the battle) lets the attacker's Charm win some of the enemy's creatures over for nothing and its Diplomacy bribe
// some for a fee. Only the rules are here; the map applies them and the dialog is Game::showCharmDialog.
namespace Game::Charm
{
    // An army member as the rules see it.
    struct Member
    {
        bool hero{ false };
        int32_t creature{ -1 };
        int32_t count{ 0 };
        // A hero's level, Charm (26) and Diplomacy (20) masteries (-1 none, 0 basic .. 4 grandmaster), whether it is alive
        // (its wounds under its hit points) and its alignment.
        int32_t level{ 1 };
        int32_t charm{ -1 };
        int32_t diplomacy{ -1 };
        // I4: what the hero's worn artifacts add to each value (FUN_007254D0, kind 50: the Necklace of Charm 5, the Statesman's Medal 10).
        int32_t charmBonus{ 0 };
        int32_t diplomacyBonus{ 0 };
        bool alive{ true };
        // The alignment on heroes4.exe's wheel (FUN_0051ECF0): 0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might.
        // A creature's is looked up when this is -1.
        int32_t alignment{ -1 };
    };

    using Stacks = std::vector<std::pair<int32_t, int32_t>>; // (creature id, count)

    struct Offer
    {
        Stacks charmed; // join for nothing (Charm)
        Stacks bribed; // join for the fee (Diplomacy)
        int32_t fee{ 0 }; // gold: half the bribed creatures' cost
        // The masteries of the heroes whose skills made the offer, for the dialog's skill pictures (-1 none).
        int32_t charmMastery{ -1 };
        int32_t diplomacyMastery{ -1 };
        bool empty() const
        {
            return charmed.empty() && bribed.empty();
        }
    };

    // An army's worth (FUN_006411D0): a creature stack's count x experience value, a hero (level + 1) x 100.
    int32_t worth( const std::vector<Member> & army );

    // What the attacker's Charm and Diplomacy win of the defender's creatures (FUN_00521780); empty when the attacker
    // is not worth three times the defender, or nothing is won.
    Offer offer( const std::vector<Member> & attacker, const std::vector<Member> & defender );

    // Takes `taken` out of the defender's (creature, count) stacks, a creature's count from its stacks in slot order
    // (FUN_00522470).
    void remove( Stacks & defender, const Stacks & taken );

    // A creature's alignment on the wheel (table.creatures' Alignment), -1 if unknown.
    int32_t creatureAlignment( int32_t creature );
}
