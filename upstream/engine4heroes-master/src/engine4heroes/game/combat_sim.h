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
#include <vector>

#include "combat_armies.h"
#include "game_combat.h"

// Quick Combat (COMBAT.md 31, DIFFICULTY_PLAN.md D6): heroes4.exe does not fight the battle - FUN_008462F0 sets up a simulation on
// a line (each stack at its slot's row, walking its Move cells a turn towards the nearest enemy, shooting, striking, answering) and
// FUN_00848660 runs it in rounds by speed until one side is left.
namespace CombatSim
{
    struct Result
    {
        // The two armies' stacks as the simulation left them (side, slot, stack, startCount, the count left, wounds), for the results
        // window and the report.
        CombatArmies::Armies armies;
        // 0 the attacker won, 1 the defender, -1 nobody is left.
        int32_t winner{ -1 };
        int32_t rounds{ 0 };
    };

    // Runs the battle of `setup`. `seed` stands in for the game's global draw (the sides' 0.85 .. 1.15 jitter); `difficulty`
    // (0 easy .. 4 impossible) gives a neutral side's 1.0 .. 1.5 against a player (FUN_00848B00, AI.md 4a). D6b: no spells yet (D6c).
    Result run( const Game::CombatSetup & setup, uint32_t seed, int32_t difficulty );

    // The battle AI's look ahead (FUN_0050BF30 -> FUN_0050C050, AI.md 3n): the same simulation started from a battle under way - every living
    // figure as it stands (count, wounds, shots, effects; `armies.sides` give the owners, heroes and the fort) - and, per figure of
    // `armies.figures`, the round it first loses creatures (+0x938; 100 when it never does), the round it dies (+0x940; the last round + 1
    // when it lives) and the creatures it loses. Rounds count from 1, the current one. Nothing is printed.
    struct Prediction
    {
        int32_t firstLoss{ 100 };
        int32_t death{ 0 };
        int32_t losses{ 0 };
    };
    std::vector<Prediction> predict( const CombatArmies::Armies & armies, uint32_t seed, int32_t difficulty );
}
