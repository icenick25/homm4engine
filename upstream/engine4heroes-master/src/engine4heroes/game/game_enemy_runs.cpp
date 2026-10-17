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

#include "game_enemy_runs.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "adv_actor_model.h"
#include "combat_melee.h"
#include "game_charm.h"
#include "game_mainmenu.h"
#include "game_town.h"

namespace
{
    // FUN_0051ECF0: 0 the same, 1 neighbours on the wheel, 2 when either is might, 3 across the wheel.
    int32_t relation( const int32_t a, const int32_t b )
    {
        if ( a == b )
            return 0;
        if ( a == 5 || b == 5 )
            return 2;
        const int32_t step = ( ( a - b ) + 5 ) % 5;
        return step == 1 || step == 4 ? 1 : 3;
    }

    bool undead( const int32_t creature )
    {
        for ( const char * ability : Game::creatureAbilityKeywords( creature ) )
            if ( std::string( ability ) == "undead" )
                return true;
        return false;
    }

    // FUN_00519230 (luck) and FUN_00519280 (morale): 0 for 0, else the value clamped to [-10, 10] x 0.1 x 0.25 / x 0.1 x 0.07.
    float luckTerm( const int32_t luck )
    {
        return luck == 0 ? 0.0f : static_cast<float>( std::clamp( luck, -10, 10 ) ) * 0.1f * 0.25f;
    }

    float moraleTerm( const int32_t morale )
    {
        return morale == 0 ? 0.0f : static_cast<float>( std::clamp( morale, -10, 10 ) ) * 0.1f * 0.07f;
    }
}

namespace Game
{
    int32_t alignmentMorale( const std::array<int32_t, 7> & alignment, const bool anyUndead, const int32_t a )
    {
        static constexpr std::array<int32_t, 4> byRelation{ 0, -1, -2, -5 }; // 0x00A643F8 (0x00A4FEE0 for the strength)
        if ( a < 0 || a > 5 )
            return 0;
        std::array<bool, 6> present{};
        for ( const int32_t b : alignment )
            if ( b >= 0 && b < 6 )
                present[static_cast<size_t>( b )] = true;
        int32_t value = 1;
        for ( int32_t b = 0; b < 6; ++b )
            if ( present[static_cast<size_t>( b )] )
                value += byRelation[static_cast<size_t>( relation( a, b ) )];
        if ( anyUndead && a != 2 )
            value -= 2;
        return value;
    }
}

namespace Game::EnemyRuns
{
    float strength( const CombatArmy & army, const std::array<int32_t, 7> & heroAlignment )
    {
        // Each slot's alignment on the wheel (a hero's given, a creature's from table.creatures), -1 for an empty one.
        std::array<int32_t, 7> alignment{ -1, -1, -1, -1, -1, -1, -1 };
        bool anyUndead = false;
        for ( size_t i = 0; i < 7; ++i ) {
            const CombatArmy::Stack & stack = army.slots[i];
            if ( stack.empty() )
                continue;
            alignment[i] = stack.hero ? heroAlignment[i] : Charm::creatureAlignment( stack.creature );
            if ( !stack.hero && undead( stack.creature ) )
                anyUndead = true;
        }
        // The army's alignment morale (FUN_00486820, the same rule as FUN_00640310).
        const auto alignmentMorale = [&]( const int32_t a ) { return Game::alignmentMorale( alignment, anyUndead, a ); };

        // FUN_00642160: the slots' vtable +0xC summed (the +0x58 multiplier is never on: FUN_0040F470 returns 0 for every stack).
        float total = 0.0f;
        for ( size_t i = 0; i < 7; ++i ) {
            const CombatArmy::Stack & stack = army.slots[i];
            if ( stack.empty() )
                continue;
            if ( !stack.hero ) {
                // FUN_00652450: count x experience value (FUN_0063D920) x the luck term when the stack's luck (+0x10) is not 0 and the
                // morale term (its morale +0x14 with the alignment morale) when its morale is not 0.
                const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( stack.creature );
                const int32_t each = info != nullptr && info->experience > 0 ? info->experience : AdvActor::creatureStrength( stack.creature );
                float multiplier = 1.0f;
                if ( stack.luck != 0 )
                    multiplier = luckTerm( stack.luck ) + 1.0f;
                if ( stack.morale != 0 )
                    multiplier = moraleTerm( alignmentMorale( alignment[i] ) + stack.morale ) + multiplier;
                total += static_cast<float>( stack.count * each ) * 1.0f * multiplier;
                continue;
            }
            // FUN_007308E0: a hero is sqrt(offense x defense) (FUN_00730940; 0 when it is dead) x (1 + the morale term), the
            // morale term always taken.
            CombatArmies::Figure figure;
            figure.stack = stack;
            CombatMelee::Numbers numbers;
            if ( !CombatMelee::numbers( figure, numbers ) || stack.wounds >= numbers.hitPoints )
                continue;
            // Offense (FUN_007309D0): the larger of ftol((damage low + high) x attack x count) ranged and melee (FUN_00651450), and
            // 2 x hero +0xA0 (🟡 not identified, 0 here). A hero's count is 1 (FUN_00467ED0).
            const float damage = static_cast<float>( numbers.damageLow + numbers.damageHigh );
            const double rangedAttack = numbers.rangedAttack > 0 ? numbers.rangedAttack : numbers.attack;
            const int32_t offense = std::max( static_cast<int32_t>( damage * static_cast<float>( rangedAttack ) ), static_cast<int32_t>( damage * static_cast<float>( numbers.attack ) ) );
            // Defense (FUN_00730970): the average of ftol(defense multiplier x defense x count x hit points) ranged and melee
            // (FUN_00651520) - the engine has one defense multiplier for both.
            const int32_t guard = static_cast<int32_t>( static_cast<float>( numbers.defenseMultiplier ) * static_cast<float>( numbers.defense ) * static_cast<float>( numbers.hitPoints ) );
            const int32_t defense = ( guard + guard ) / 2;
            const float value = static_cast<float>( std::sqrt( static_cast<double>( offense ) * static_cast<double>( defense ) ) ) * 1.0f;
            total += value * ( moraleTerm( alignmentMorale( alignment[i] ) + stack.morale ) + 1.0f );
        }
        return total;
    }

    bool outmatched( const float attacker, const float defender )
    {
        return static_cast<double>( defender ) * 5.0 <= static_cast<double>( attacker );
    }
}
