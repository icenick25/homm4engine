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

#include "combat_armies.h"
#include "combat_battlefield.h"
#include "combat_melee.h"
#include "combat_obstacles.h"

// The computer's battle turn (COMBAT_PLAN.md C13b, AI.md 3): heroes4.exe's combat_ai.cpp scores a candidate action of each kind -
// melee or walking towards every enemy, a shot at every enemy, the spells, the siege moves - as a double plus up to 15 % jitter, and
// the stack performs the biggest sum (FUN_005E0F00); nothing found, it waits once and then defends.
namespace CombatAi
{
    // The game's player difficulty (game +0x64C, FUN_0057BA40: 0 easy .. 4 impossible) - the battle AI looks at it (AI.md 3g, 3i).
    void setDifficulty( int32_t difficulty );
    int32_t difficulty();

    struct Decision
    {
        enum class Kind
        {
            DEFEND,
            WAIT,
            SHOOT, // at `target` (an area shot aims at its centre)
            MELEE, // strike `target` from `place`, reached this turn
            MOVE // walk this turn's part of the way to (row, col)
        };
        Kind kind{ Kind::DEFEND };
        int32_t target{ -1 };
        CombatMelee::Place place;
        int32_t row{ -1 };
        int32_t col{ -1 };
        double score{ 0 }; // the kept candidate's score + jitter
        std::string why; // for the log
    };

    // FUN_005E0F00 then the chosen action's perform (FUN_005E46B0 for melee): what `acting` does now. `random` is the battle's
    // (FUN_00603690 - the jitter's draws count like the original's).
    Decision choose( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, size_t acting,
                     Battlefield::BattleRandom & random );

    // 🟡 A stand-in for FUN_0050C050 (heroes4.exe plays the battle out with its quick-combat simulator FUN_00846850 /
    // FUN_00848660, AI.md 3n): rounds of every stack striking or shooting, from the battle as it stands. Per figure: the round it
    // first loses creatures (+0x938; 100 never), the round it dies (+0x940; the rounds played + 1 when it lives) and the
    // creatures it loses (+0x1C). Round 0 is the current one.
    struct Prediction
    {
        int32_t firstLoss{ 100 };
        int32_t death{ 0 };
        int32_t losses{ 0 };
    };
    std::vector<Prediction> predict( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles );

    // FUN_005E2060's test (AI.md 3n): whether the side of `acting` should give up now - its enemy at least twice as strong
    // (FUN_005EFCB0 summed), one of its stacks losing creatures this round or the next, and either all of them dead within the
    // round or none of the enemy's hurt. `computerPlayer`: a computer player's side - never on the easiest difficulty and only
    // every other time (a draw) on the second. A neutral side never gives up (the caller checks).
    bool givesUp( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, size_t acting,
                  Battlefield::BattleRandom & random, bool computerPlayer );
}
