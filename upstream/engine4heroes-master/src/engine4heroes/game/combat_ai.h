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
#include <tuple>
#include <vector>

#include "combat_armies.h"
#include "combat_battlefield.h"
#include "combat_melee.h"
#include "combat_obstacles.h"
#include "combat_sim.h"

// The computer's battle turn (COMBAT_PLAN.md C13b, AI.md 3): heroes4.exe's combat_ai.cpp scores a candidate action of each kind -
// melee or walking towards every enemy, a shot at every enemy, the spells, the siege moves - as a double plus up to 15 % jitter, and
// the stack performs the biggest sum (FUN_005E0F00); nothing found, it waits once and then defends.
namespace CombatAi
{
    // The game's player difficulty (game +0x64C, FUN_0057BA40: 0 easy .. 4 impossible) - the battle AI looks at it (AI.md 3g, 3i).
    void setDifficulty( int32_t difficulty );
    int32_t difficulty();

    // S8 (COMBAT.md 28j): a spell the acting stack may cast now, as the battle screen works it out - what it does to each stack it touches in hit points
    // (damage, a blessing's or curse's worth, a heal), +1 when that is good for the caster's side (an enemy hurt or cursed, a friend helped), -1 when
    // bad (a friend in the blast); `flat` hit points priced at the caster's own worth (a summoned stack). `kind`, `target` and the point say how to cast it.
    struct SpellCandidate
    {
        int32_t spell{ -1 };
        int32_t kind{ 0 }; // 0 at the stack `target`, 1 at the point (x16, y16), 2 at once
        int32_t target{ -1 };
        int32_t x16{ -1 };
        int32_t y16{ -1 };
        std::vector<std::tuple<size_t, int32_t, int32_t>> effects;
        double flat{ 0 };
    };

    struct Decision
    {
        enum class Kind
        {
            DEFEND,
            WAIT,
            SHOOT, // at `target` (an area shot aims at its centre)
            MELEE, // strike `target` from `place`, reached this turn
            MOVE, // walk this turn's part of the way to (row, col)
            CAST // S8: the spell candidate `spell` (an index into the list given to choose)
        };
        Kind kind{ Kind::DEFEND };
        int32_t target{ -1 };
        CombatMelee::Place place;
        int32_t row{ -1 };
        int32_t col{ -1 };
        double score{ 0 }; // the kept candidate's score + jitter
        int32_t spell{ -1 };
        std::string why; // for the log
    };

    // FUN_005E0F00 then the chosen action's perform (FUN_005E46B0 for melee): what `acting` does now. `random` is the battle's
    // (FUN_00603690 - the jitter's draws count like the original's).
    Decision choose( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, size_t acting,
                     Battlefield::BattleRandom & random, const std::vector<SpellCandidate> * spells = nullptr );

    // FUN_0050BF30 -> FUN_0050C050 (AI.md 3n): heroes4.exe plays the battle out from where it stands with its quick-combat simulator
    // (CombatSim::predict, COMBAT.md 31). Per figure: the round it first loses creatures (+0x938; 100 never), the round it dies (+0x940;
    // the rounds played + 1 when it lives) and the creatures it loses (+0x1C). Rounds count from 1, the current one.
    using Prediction = CombatSim::Prediction;
    std::vector<Prediction> predict( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles );

    // FUN_005E2060's test (AI.md 3n): whether the side of `acting` should give up now - its enemy at least twice as strong
    // (FUN_005EFCB0 summed), one of its stacks losing creatures this round or the next, and either all of them dead within the
    // round or none of the enemy's hurt. `computerPlayer`: a computer player's side - never on the easiest difficulty and only
    // every other time (a draw) on the second. A neutral side never gives up (the caller checks).
    bool givesUp( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, size_t acting,
                  Battlefield::BattleRandom & random, bool computerPlayer );
}
