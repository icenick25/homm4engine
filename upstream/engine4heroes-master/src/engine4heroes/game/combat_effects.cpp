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

#include "combat_effects.h"

#include <algorithm>
#include <array>

#include "combat_melee.h"
#include "combat_turns.h"
#include "game_spells.h"

namespace
{
    using CombatArmies::Figure;

    // FUN_005F0220's durations: Confusion, Stun, Wasp Swarm 1; Blind, Cowardice 3; Quickness, Terror, Frozen 2; Sanctuary 6;
    // Charm 1; Hypnotize 3; any other spell lasts the battle (0).
    int32_t duration( const int32_t spell )
    {
        switch ( spell ) {
        case 0x15: // Confusion
        case 0x9A: // Stun
        case 0xAE: // Wasp Swarm
        case 0x8A: // Charm
            return 1;
        case 0x0B: // Blind
        case 0x16: // Cowardice
        case 0x3E: // Hypnotize
            return 3;
        case 0x7A: // Quickness
        case 0xB4: // Terror
        case 0xBA: // Frozen
            return 2;
        case 0x89: // Sanctuary
            return 6;
        default:
            return 0;
        }
    }
}

namespace
{
    // FUN_005F3FC0: while Charm or Hypnotize is on the stack, its side is the other one.
    void syncSide( Figure & figure )
    {
        const bool charmed = figure.hasEffect( CombatEffects::CHARM ) || figure.hasEffect( CombatEffects::HYPNOTIZE );
        if ( charmed != figure.sideFlipped ) {
            figure.side ^= 1;
            figure.sideFlipped = charmed;
        }
    }
}

namespace CombatEffects
{
    void bind( CombatArmies::Armies & armies, const size_t binder, const size_t target )
    {
        Figure & mantis = armies.figures[binder];
        if ( mantis.binding == static_cast<int32_t>( target ) )
            return;
        release( armies, binder );
        Figure & bound = armies.figures[target];
        if ( !bound.hasEffect( BIND ) )
            add( bound, BIND, false );
        bound.boundBy = static_cast<int32_t>( binder );
        mantis.binding = static_cast<int32_t>( target );
    }

    void release( CombatArmies::Armies & armies, const size_t binder )
    {
        Figure & mantis = armies.figures[binder];
        if ( mantis.binding < 0 )
            return;
        Figure & bound = armies.figures[static_cast<size_t>( mantis.binding )];
        if ( bound.boundBy == static_cast<int32_t>( binder ) ) {
            remove( bound, BIND );
            bound.boundBy = -1;
        }
        mantis.binding = -1;
    }

    void add( Figure & figure, const int32_t spell, const bool acting, const int32_t power )
    {
        // C10f, FUN_005F0220 case 0x8A / 0x3E: Charm or Hypnotize on a stack that has either removes both instead.
        if ( ( spell == CHARM || spell == HYPNOTIZE ) && ( figure.hasEffect( CHARM ) || figure.hasEffect( HYPNOTIZE ) ) ) {
            remove( figure, CHARM );
            remove( figure, HYPNOTIZE );
            return;
        }
        // C10e, FUN_005F0220's cases: Cancellation removes the dispellable blessings (flags 0x4000200 and not 0x400000 - Blessing
        // or Summoning, not "Cannot be dispelled") and is not kept; the opposites remove each other and the new one is kept.
        if ( spell == CANCELLATION ) {
            figure.effects.erase( std::remove_if( figure.effects.begin(), figure.effects.end(),
                                                  []( const Figure::SpellEffect & effect ) {
                                                      const Game::Spells::Info & info = Game::Spells::info( effect.spell );
                                                      return ( info.blessing || info.summoning ) && !info.cannotBeDispelled;
                                                  } ),
                                  figure.effects.end() );
            return;
        }
        static const std::array<std::pair<int32_t, std::array<int32_t, 2>>, 13> opposites{ { { BERSERK, { SONG_OF_PEACE, -1 } },
                                                                                             { SONG_OF_PEACE, { BERSERK, -1 } },
                                                                                             { BLESS, { CURSE, -1 } },
                                                                                             { CURSE, { BLESS, -1 } },
                                                                                             { DESPAIR, { MIRTH, -1 } },
                                                                                             { SORROW, { MIRTH, -1 } },
                                                                                             { FORTUNE, { MISFORTUNE, -1 } },
                                                                                             { MISFORTUNE, { FORTUNE, -1 } },
                                                                                             { MORALE, { SORROW, -1 } },
                                                                                             { MIRTH, { SORROW, -1 } },
                                                                                             { HASTE, { FATIGUE, SLOW } },
                                                                                             { SPEED, { FATIGUE, SLOW } },
                                                                                             { FATIGUE, { HASTE, SPEED } } } };
        for ( const auto & [from, gone] : opposites )
            if ( from == spell )
                for ( const int32_t other : gone )
                    if ( other >= 0 )
                        remove( figure, other );
        if ( spell == SLOW ) {
            remove( figure, HASTE );
            remove( figure, SPEED );
        }
        int32_t turns = duration( spell );
        if ( turns > 0 && acting )
            ++turns;
        for ( Figure::SpellEffect & effect : figure.effects )
            if ( effect.spell == spell ) {
                effect.turns = turns;
                effect.power = power;
                return;
            }
        figure.effects.push_back( { spell, turns, power } );
        syncSide( figure );
    }

    void remove( Figure & figure, const int32_t spell )
    {
        figure.effects.erase( std::remove_if( figure.effects.begin(), figure.effects.end(), [spell]( const Figure::SpellEffect & effect ) { return effect.spell == spell; } ),
                              figure.effects.end() );
        syncSide( figure );
    }

    void countDown( Figure & figure )
    {
        for ( Figure::SpellEffect & effect : figure.effects )
            if ( effect.turns > 0 )
                --effect.turns;
        // Those that reached 0 now go; the battle-long ones (0 from the start) stay.
        figure.effects.erase( std::remove_if( figure.effects.begin(), figure.effects.end(),
                                              []( const Figure::SpellEffect & effect ) { return effect.turns == 0 && duration( effect.spell ) > 0; } ),
                              figure.effects.end() );
        syncSide( figure );
    }

    bool canAct( const Figure & figure )
    {
        return CombatTurns::alive( figure ) && !figure.hasEffect( BLIND ) && !figure.hasEffect( FROZEN ) && !figure.hasEffect( STUN );
    }

    int32_t lostTurn( const Figure & figure )
    {
        for ( const int32_t spell : { BLIND, STUN, TERROR, CONFUSION, WASP_SWARM } )
            if ( figure.hasEffect( spell ) )
                return spell;
        return -1;
    }

    bool skipsTurn( const Figure & figure )
    {
        return lostTurn( figure ) >= 0 || figure.hasEffect( FROZEN );
    }

    bool canAffect( const Figure & target, const int32_t spell )
    {
        const Game::Spells::Info & info = Game::Spells::info( spell );
        // FUN_005B3330: spell_vulnerability overrides everything.
        if ( CombatMelee::hasAbility( target, "spell_vulnerability" ) )
            return true;
        // FUN_005B37D0.
        if ( CombatMelee::hasAbility( target, "magic_immunity" ) )
            return false;
        if ( info.fire && CombatMelee::hasAbility( target, "fire_resistance" ) )
            return false;
        if ( info.cold && CombatMelee::hasAbility( target, "cold_resistance" ) )
            return false;
        if ( info.fear && CombatMelee::hasAbility( target, "berserk" ) )
            return false;
        // FUN_005B3CA0.
        if ( !info.affectsMechanical && CombatMelee::hasAbility( target, "mechanical" ) )
            return false;
        if ( !info.affectsUndead && CombatMelee::hasAbility( target, "undead" ) )
            return false;
        if ( !info.affectsElementals && CombatMelee::hasAbility( target, "elemental" ) )
            return false;
        // FUN_005B4A00.
        if ( spell == BLIND && CombatMelee::hasAbility( target, "blind" ) )
            return false;
        if ( spell == FROZEN && !target.stack.hero && ( target.stack.creature == 22 || target.stack.creature == 48 ) )
            return false;
        return true;
    }

    double attackFactor( const Figure & figure, const bool ranged )
    {
        // FUN_005EE170, in its order (sea_bonus, the artifacts and heroes: C11 / C16).
        double factor = 1.0;
        if ( figure.hasEffect( ranged ? PRECISION : BLOODLUST ) )
            factor *= 1.25;
        for ( const auto & [spell, by] : { std::pair<int32_t, double>{ PRAYER, 1.25 }, { BIND, 0.5 }, { AGING, 0.75 }, { WEAKNESS, 0.75 }, { UNHOLY_SONG, 0.8 },
                                           { CHOKING_GAS, 0.85 } } )
            if ( figure.hasEffect( spell ) )
                factor *= by;
        return factor;
    }

    double defenseFactor( const Figure & figure, const bool ranged )
    {
        // FUN_005F1ED0 (defending x 1.25, insubstantial and skeletal are CombatMelee::factor's).
        double factor = 1.0;
        if ( ranged && figure.hasEffect( BLUR ) )
            factor *= 1.5;
        for ( const auto & [spell, by] : { std::pair<int32_t, double>{ DEFENDER, 1.5 }, { SPIRITUAL_ARMOR, 1.25 }, { STONE_SKIN, 1.25 }, { ACID, 0.8 }, { AGING, 0.8 },
                                           { UNHOLY_SONG, 0.8 }, { DISRUPTING_RAY, 0.8 }, { CHOKING_GAS, 0.85 } } )
            if ( figure.hasEffect( spell ) )
                factor *= by;
        return factor;
    }

    int32_t speed( const Figure & figure )
    {
        int32_t value = figure.stack.speed;
        if ( figure.hasEffect( HASTE ) || figure.hasEffect( SPEED ) )
            value += 3;
        if ( figure.hasEffect( AGING ) )
            value >>= 1;
        if ( figure.hasEffect( FATIGUE ) || figure.hasEffect( SLOW ) || figure.hasEffect( BIND_FLYER ) )
            value >>= 1;
        return value;
    }

    int32_t movement( const Figure & figure )
    {
        // C10f: a stack under Bind cannot move (it still strikes and shoots).
        if ( figure.hasEffect( BIND ) )
            return 0;
        int32_t value = figure.stack.movement;
        if ( figure.hasEffect( HASTE ) || figure.hasEffect( SPEED ) )
            value += 900;
        if ( figure.hasEffect( AGING ) )
            value >>= 1;
        if ( figure.hasEffect( FATIGUE ) || figure.hasEffect( SLOW ) || figure.hasEffect( BIND_FLYER ) )
            value >>= 1;
        return std::max( value, 0 );
    }

    int32_t luck( const Figure & figure, bool & fixed )
    {
        fixed = figure.hasEffect( FORTUNE ) || figure.hasEffect( MISFORTUNE );
        return figure.hasEffect( FORTUNE ) ? 10 : figure.hasEffect( MISFORTUNE ) ? -10 : 0;
    }

    int32_t morale( const Figure & figure, bool & fixed )
    {
        fixed = figure.hasEffect( SORROW ) || figure.hasEffect( MIRTH );
        if ( fixed )
            return figure.hasEffect( SORROW ) ? -10 : 10;
        // Morale +5, Despair -10 add to the stack's own.
        return ( figure.hasEffect( MORALE ) ? 5 : 0 ) - ( figure.hasEffect( DESPAIR ) ? 10 : 0 );
    }

    bool cowardBlocks( const Figure & attacker, const Figure & target )
    {
        return attacker.hasEffect( COWARDICE ) && CombatMelee::totalHitPoints( attacker ) <= CombatMelee::totalHitPoints( target );
    }

    bool takesHold(const Figure & caster, const Figure & target, const int32_t spell, Battlefield::BattleRandom & random )
    {
        if ( !canAffect( target, spell ) )
            return false;
        const Game::Spells::Info & info = Game::Spells::info( spell );
        const int32_t roll = random( target.id, caster.id, 1 ) % 100;
        if ( !info.resisted && !( info.resistedIfEnemy && caster.side != target.side ) )
            return true;
        if ( CombatMelee::hasAbility( caster, "ignore_magic_resistance" ) )
            return true;
        const int32_t resistance = 0; // 🟡 FUN_005F2330 / FUN_0040CAC0: the base (+0x14) not traced
        return roll < 100 - resistance;
    }
}
