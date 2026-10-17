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

#include "adv_actor_model.h"
#include "combat_melee.h"
#include "combat_turns.h"
#include "game_artifact_effects.h"
#include "game_spells.h"
#include "game_town.h"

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
        // S5 (COMBAT.md 28i), FUN_005F0220 case 0x1B: Dispel removes every effect that can be dispelled (not flag 0x400000) and is not kept;
        // case 3: Anti-Magic does the same and is kept (then nothing may be cast on the stack, canAffect).
        if ( spell == DISPEL || spell == ANTI_MAGIC ) {
            figure.effects.erase( std::remove_if( figure.effects.begin(), figure.effects.end(),
                                                  []( const Figure::SpellEffect & effect ) { return !Game::Spells::info( effect.spell ).cannotBeDispelled; } ),
                                  figure.effects.end() );
            syncSide( figure );
            if ( spell == DISPEL )
                return;
        }
        // Case 0x4C: Mana gives the stack its power in spell points and is not kept.
        if ( spell == MANA ) {
            ( figure.stack.hero ? figure.stack.spellPoints : figure.spellPoints ) += power; // 🟡 not capped (+0x38 raised as is)
            return;
        }
        // Case 0x87: Necromancy Ward ends the raising spells' effects on the stack - Animate Dead, Death Call and the three Raise spells.
        if ( spell == NECROMANCY_WARD )
            for ( const int32_t raised : { 2, 0x18, 0x7C, 0x7D, 0x7E } )
                remove( figure, raised );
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
        // FUN_005B37D0 (S4c: Sanctuary and Anti-Magic as well).
        if ( CombatMelee::hasAbility( target, "magic_immunity" ) || target.hasEffect( SANCTUARY ) || target.hasEffect( ANTI_MAGIC ) )
            return false;
        // ARTIFACTS.md 8b: the spells its heroes' artifacts make it immune to (kind 17: Mind Shield, the Badge of Courage, the Helm of Vision ..).
        if ( target.stack.immunities.count( spell ) != 0 )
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
        // S4 (COMBAT.md 28d): Holy Word and Holy Shout only on a Death or undead creature; Unholy Song and Prayer only on Life; Plague on all but Death.
        if ( spell == HOLY_WORD || spell == HOLY_SHOUT )
            return !target.stack.hero && ( alignment( target ) == 2 || CombatMelee::hasAbility( target, "undead" ) );
        if ( spell == UNHOLY_SONG || spell == PRAYER )
            return alignment( target ) == 0;
        if ( spell == PLAGUE )
            return alignment( target ) != 2;
        // S4c, FUN_005B4A00 case 0x44: Life Drain only on Life and Nature (and not on its caster).
        if ( spell == LIFE_DRAIN )
            return alignment( target ) == 0 || alignment( target ) == 4;
        return true;
    }

    int32_t alignment( const Figure & figure )
    {
        if ( figure.stack.hero )
            return -1;
        // AdvActor::creatureAlignment's order (0 life, 1 order, 2 might, 3 nature, 4 chaos, 5 death) to the spells' schools.
        static constexpr std::array<int32_t, 6> school{ 0, 1, 5, 4, 3, 2 };
        const int32_t value = AdvActor::creatureAlignment( figure.stack.creature );
        return value >= 0 && value < 6 ? school[static_cast<size_t>( value )] : -1;
    }

    double attackFactor( const Figure & figure, const bool ranged )
    {
        // FUN_005EE170, in its order (the artifacts and heroes: C11 / C16); K9: sea_bonus at sea x 1.5 (0x00975EAC).
        double factor = figure.seaBonus ? 1.5 : 1.0;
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
        // FUN_005F1ED0 (defending x 1.25, insubstantial and skeletal are CombatMelee::factor's); K9: sea_bonus at sea x 1.5.
        double factor = figure.seaBonus ? 1.5 : 1.0;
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
        // FUN_005EDA70: the Speed Potion's + 3 (speed only, not movement), then Haste / Speed's own + 3 - the two add up.
        if ( figure.hasEffect( SPEED_POTION ) )
            value += 3;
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

    int32_t hitPoints( const Figure & figure, const int32_t base )
    {
        int32_t value = base;
        for ( const int32_t spell : { GIANT_STRENGTH, HEALTH_BOOST, PRAYER } )
            if ( figure.hasEffect( spell ) )
                value += ( value + 2 ) >> 2;
        if ( figure.hasEffect( DRAGON_STRENGTH ) )
            value *= 2;
        return value;
    }

    int32_t damage( const Figure & figure, const int32_t base, const bool high )
    {
        int32_t value = figure.hasEffect( DRAGON_STRENGTH ) ? base * 2 : base;
        for ( const int32_t spell : { STRENGTH, GIANT_STRENGTH } )
            if ( figure.hasEffect( spell ) )
                value += high ? ( value + 3 ) / 4 : value / 4;
        return value;
    }

    int32_t guardianAngelPower( const Figure & figure )
    {
        return Game::Spells::power( GUARDIAN_ANGEL, figure.stack.hero ? std::max( figure.stack.level, 1 ) : 0, 100 );
    }

    int32_t guardianAngel( Figure & figure, const int32_t killed )
    {
        for ( auto at = figure.effects.begin(); at != figure.effects.end(); ++at ) {
            if ( at->spell != GUARDIAN_ANGEL )
                continue;
            const int32_t room = std::max( 0, figure.startCount - figure.lostForGood - figure.stack.count );
            const int32_t back = std::max( 0, std::min( { killed, at->power, room } ) );
            figure.stack.count += back;
            at->power -= back;
            if ( at->power <= 0 )
                figure.effects.erase( at );
            return back;
        }
        return 0;
    }

    bool cowardBlocks( const Figure & attacker, const Figure & target )
    {
        return attacker.hasEffect( COWARDICE ) && CombatMelee::totalHitPoints( attacker ) <= CombatMelee::totalHitPoints( target );
    }

    bool attackBlocked( const Figure & attacker, const Figure & target )
    {
        return cowardBlocks( attacker, target ) || target.hasEffect( SANCTUARY );
    }

    bool takesHold( const Figure & caster, const Figure & target, const int32_t spell, Battlefield::BattleRandom & random, bool * resisted )
    {
        if ( resisted != nullptr )
            *resisted = false;
        if ( !canAffect( target, spell ) )
            return false;
        const Game::Spells::Info & info = Game::Spells::info( spell );
        const int32_t roll = random( target.id, caster.id, 1 ) % 100;
        if ( !info.resisted && !( info.resistedIfEnemy && caster.side != target.side ) )
            return true;
        if ( CombatMelee::hasAbility( caster, "ignore_magic_resistance" ) )
            return true;
        if ( roll < 100 - magicResistance( target, spell ) )
            return true;
        if ( resisted != nullptr )
            *resisted = true;
        return false;
    }

    int32_t magicResistance( const Figure & figure, const int32_t spell )
    {
        // FUN_0040CAC0: spell_vulnerability resists nothing.
        if ( CombatMelee::hasAbility( figure, "spell_vulnerability" ) )
            return 0;
        // FUN_0063E700: the creature's base. K2 (SKILLS.md 9): a hero's is FUN_00733850 (the same slot of its vtable) - by its Magic
        // Resistance mastery from the table at 0x00989264: none 0, then 30, 50, 70, 80, 100 (🟡 its artifacts' share, FUN_00725B90, not in).
        int32_t base = 0;
        if ( figure.stack.hero ) {
            static constexpr std::array<int32_t, 6> byMastery{ 0, 30, 50, 70, 80, 100 };
            base = byMastery[static_cast<size_t>( std::clamp( figure.stack.resistance, -1, 4 ) + 1 )];
            // I3, FUN_00733850 -> FUN_00725B90: the worn artifacts' resistance takes its share of the rest.
            base += Game::ArtifactEffects::magicResistance( figure.stack.equipped ) * ( 100 - base ) / 100;
        }
        else if ( CombatMelee::hasAbility( figure, "magic_immunity" ) )
            base = 100;
        else if ( figure.stack.creature == 27 ) // gold golem
            base = 75;
        else if ( figure.stack.creature == 17 || figure.stack.creature == 18 || figure.stack.creature == 67 || figure.stack.creature == 73 )
            base = 50; // dwarf, earth elemental, goblin knight, mega dragon
        // I3 (ARTIFACTS.md 5d): the side's best hero's artifacts for this stack (Cape of Protection ..; 🟡 how it meets the stack's own is
        // not traced - taken as the hero's own, a share of the rest).
        base = std::min( 100, base + figure.stack.resistancePercent * ( 100 - base ) / 100 );
        int32_t open = 100 - base;
        if ( figure.hasEffect( 0x4B ) ) // Magic Resistance
            open -= open >> 1;
        // The ward of the spell's school (FUN_00864DA0): life_protection, Order Ward (0x79), death_protection, chaos_protection,
        // Nature Ward (0x78). S4: the Life / Death / Chaos Ward spells (0x77 / 0x76 / 0x75) count as those abilities (🟡 inferred from
        // FUN_005B4A00 refusing them on a stack with the ability; the abilities' getter was not traced).
        const int32_t school = spell >= 0 ? Game::Spells::info( spell ).school : -1;
        const bool warded = ( school == 0 && ( CombatMelee::hasAbility( figure, "life_protection" ) || figure.hasEffect( 0x77 ) ) ) || ( school == 1 && figure.hasEffect( 0x79 ) )
                            || ( school == 2 && ( CombatMelee::hasAbility( figure, "death_protection" ) || figure.hasEffect( DEATH_WARD ) ) )
                            || ( school == 3 && ( CombatMelee::hasAbility( figure, "chaos_protection" ) || figure.hasEffect( CHAOS_WARD ) ) ) || ( school == 4 && figure.hasEffect( 0x78 ) );
        if ( warded )
            open -= open >> 1;
        return open > 0 ? 100 - open : 100;
    }

    int32_t spellDamage( const Figure & target, const Figure * caster, const int32_t damage, const int32_t spell )
    {
        int32_t resistance = 0;
        if ( caster == nullptr || !CombatMelee::hasAbility( *caster, "ignore_magic_resistance" ) ) {
            resistance = magicResistance( target, caster != nullptr && CombatMelee::hasAbility( *caster, "ignore_wards" ) ? -1 : spell );
            if ( resistance > 99 )
                return 0;
        }
        int32_t result = ( ( 100 - resistance ) * damage + 99 ) / 100;
        if ( target.hasEffect( 0x22 ) )
            result += result >> 2;
        return result;
    }

    void prepare( Figure & figure )
    {
        figure.blockChance = CombatMelee::hasAbility( figure, "block" ) ? 30 : 0;
        figure.spellPoints = 0;
        if ( figure.stack.hero )
            return; // 🟡 a hero's spell points (C11)
        if ( const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( figure.stack.creature ) )
            figure.spellPoints = creature->spellPoints;
        // FUN_005EB4A0 -> FUN_005F0220(0x97): stone_skin is the Stone Skin spell on the stack for the whole battle.
        if ( CombatMelee::hasAbility( figure, "stone_skin" ) && !figure.hasEffect( STONE_SKIN ) )
            figure.effects.push_back( { STONE_SKIN, 0, 1 } );
    }

    void rollBlock( Figure & figure, Battlefield::BattleRandom & random )
    {
        figure.blocked = false;
        if ( figure.hasEffect( FROZEN ) || figure.hasEffect( STUN ) || figure.blockChance <= 0 )
            return;
        figure.blocked = random( figure.id, 0, 0x11 ) % 100 < figure.blockChance;
    }
}
