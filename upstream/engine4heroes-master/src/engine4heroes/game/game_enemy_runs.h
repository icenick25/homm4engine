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

#include "game_combat.h"

// C17 (docs/COMBAT_PLAN.md, COMBAT.md 29): "The enemy turns to flee at your approach." heroes4.exe's army-meets-army handler
// FUN_00522560, after Charm and Diplomacy, asks a human player who attacks wandering creatures (with Quick Combat off) whether to
// let them run, fight or use quick combat, when the attacker's strength is at least five times theirs. Only the rules are here;
// the dialog is Game::showEnemyRunsDialog and the map applies the answer.
namespace Game
{
    // The army's alignment morale for a member of alignment `a` (heroes4.exe FUN_00640310 - the map's and the battle's morale - and
    // FUN_00486820 - the strength; COMBAT.md 17a): 1, plus {0, -1, -2, -5} by the wheel (FUN_0051ECF0: the same, neighbours, might,
    // across) for every alignment among `alignment` (the members' on the wheel, 0 life .. 5 might, -1 an empty slot), 2 less when
    // `anyUndead` unless `a` is death (2). An army of one alignment has +1.
    int32_t alignmentMorale( const std::array<int32_t, 7> & alignment, bool anyUndead, int32_t a );
}

namespace Game::EnemyRuns
{
    enum class Answer
    {
        FIGHT = 0,
        RUN = 1, // no battle: the creatures leave the map, the attacker loses nothing and gains no experience
        QUICK = 2, // the battle is fought as Quick Combat
    };

    // An army's strength (FUN_00642160): a creature stack's count x experience value with its luck and morale terms, a hero's
    // sqrt(offense x defense) with its morale term. `heroAlignment`: each slot's hero's alignment on heroes4.exe's wheel
    // (0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might; -1 none).
    float strength( const CombatArmy & army, const std::array<int32_t, 7> & heroAlignment );

    // Whether the question is asked for these strengths (FUN_00522560: the defender's x 5.0, the double at 0x0097ACA0, is at most
    // the attacker's).
    bool outmatched( float attacker, float defender );
}
