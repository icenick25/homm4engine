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

#include "combat_sim.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "combat_effects.h"
#include "game_artifact_effects.h"
#include "combat_melee.h"
#include "game_spells.h"
#include "game_town.h"

namespace
{
    using CombatArmies::Figure;

    // A simulated stack (FUN_00845410): the army member's own numbers, its place on the line and the turn's marks.
    struct Unit
    {
        Figure figure; // side, slot, stack (count), wounds, shots - for the shared ability and number functions
        double position{ 0 }; // +0x950, the row
        double offense{ 1 }; // +0x948, the side's best Offense term
        double defense{ 1 }; // +0x928, the side's best Defense term
        double ratio{ 1 }; // +0x930, the side's jitter or the difficulty's ratio
        int32_t movement{ 0 }; // +0x18, Move x 100
        int32_t speed{ 0 }; // +0x54
        bool acted{ false }; // +0x18 of the simulated stack
        bool retaliated{ false }; // +0x19
        int32_t firstLoss{ -1 }; // +0x938
        int32_t died{ -1 }; // +0x940
        // D6c (COMBAT.md 31g): the spells' terms - +0x960 its spells' strength and +0x958 its guard against spells, both 1.0 until a
        // Magic blessing or curse changes them - its spell points (+0x40, member vtable +0x60) and the spells already on it (one take
        // each, the slots at +0x3C + spell x 12).
        double spellStrength{ 1 };
        double spellGuard{ 1 };
        int32_t spellPoints{ 0 };
        std::vector<int32_t> applied;

        int32_t count() const
        {
            return figure.stack.count;
        }
        bool alive() const
        {
            return figure.stack.count > 0;
        }
        bool has( const char * ability ) const
        {
            return CombatMelee::hasAbility( figure, ability );
        }
        bool shooter() const
        {
            return figure.shots > 0 && has( "ranged" );
        }
    };

    int32_t cell( const double position )
    {
        return static_cast<int32_t>( position ); // __ftol
    }

    int32_t gapOf( const Unit & a, const Unit & b )
    {
        return std::abs( cell( b.position ) - cell( a.position ) );
    }

    // FUN_00650DC0(gap, 0): what a shot's damage is divided by (COMBAT.md 18c) - no obstacles on the line here.
    int32_t rangePenalty( const Unit & shooter, const int32_t gap )
    {
        if ( shooter.has( "long_range" ) )
            return 1;
        if ( shooter.has( "short_range" ) )
            return gap < 20 ? 1 : gap < 40 ? 2 : 4;
        return gap > 39 ? 2 : 1;
    }

    // FUN_00650E30 with the army members' own numbers (t_creature FUN_0063D680 / FUN_0063D790 / FUN_0063D7B0, a hero's from its
    // skills): no battle effects and no Offense / Defense percents - the simulation has its own terms for those.
    double factor( const Unit & attacker, const Unit & target, const bool ranged )
    {
        CombatMelee::Numbers a, t;
        if ( !CombatMelee::numbers( attacker.figure, a ) || !CombatMelee::numbers( target.figure, t ) )
            return 1;
        double attack = a.attack;
        if ( ranged && a.rangedAttack > 0 )
            attack = a.rangedAttack;
        else if ( !ranged && !attacker.figure.stack.hero && attacker.has( "ranged" ) && !attacker.has( "normal_melee" ) )
            attack *= 0.5; // 0x00970A90
        const double y = ranged ? a.rangedMultiplier : a.meleeMultiplier;
        double z = ranged && t.rangedDefenseMultiplier > 0 ? t.rangedDefenseMultiplier : t.defenseMultiplier; // I3
        if ( target.has( "insubstantial" ) )
            z *= 2;
        if ( ranged && target.has( "skeletal" ) )
            z *= 2;
        double defense = t.defense;
        if ( y <= defense )
            attack *= y;
        else
            defense = std::min( defense, 1.0 );
        if ( defense <= 0 )
            return 20;
        return std::clamp( attack / ( z * defense ), 0.05, 20.0 );
    }

    // FUN_00845D90: the attacker's blow on the target, worked out from both as they are now.
    int32_t blow( const Unit & attacker, const Unit & target )
    {
        CombatMelee::Numbers n;
        if ( !CombatMelee::numbers( attacker.figure, n ) )
            return 1;
        const int32_t gap = gapOf( attacker, target );
        const bool ranged = gap > 0;
        const double base = static_cast<double>( n.damageLow + n.damageHigh ) * attacker.count() * attacker.offense * attacker.ratio;
        const double divisor = ranged ? rangePenalty( attacker, gap ) * attacker.defense : attacker.defense;
        const double damage = std::max( 1.0, factor( attacker, target, ranged ) * ( base * 0.5 / divisor ) );
        if ( std::getenv( "H4_SIM_TRACE" ) != nullptr )
            std::cout << "  blow " << ( attacker.figure.side == 0 ? "A" : "D" ) << attacker.figure.slot << ( attacker.figure.stack.hero ? " hero" : "" ) << " x" << attacker.count() << " dmg "
                      << n.damageLow << "-" << n.damageHigh << " att " << n.attack << " factor " << factor( attacker, target, ranged ) << " base " << base << " div " << divisor << std::endl;
        return static_cast<int32_t>( damage );
    }

    // FUN_00845B60: the damage lands - whole creatures die, the rest stays as the top one's wounds.
    void take( Unit & target, const int32_t damage, const int32_t round )
    {
        if ( !target.alive() )
            return;
        if ( std::getenv( "H4_SIM_TRACE" ) != nullptr )
            std::cout << "  sim round " << round << ": " << damage << " damage on " << ( target.figure.side == 0 ? "A" : "D" ) << target.figure.slot << " (" << target.count()
                      << " at " << target.position << ")" << std::endl;
        CombatMelee::Numbers n;
        const int32_t hitPoints = CombatMelee::numbers( target.figure, n ) ? std::max( n.hitPoints, 1 ) : 1;
        target.figure.wounds += damage;
        const int32_t killed = target.figure.wounds / hitPoints;
        target.figure.wounds %= hitPoints;
        target.figure.stack.count -= killed;
        if ( killed > 0 && target.firstLoss < 0 )
            target.firstLoss = round;
        if ( target.figure.stack.count < 1 ) {
            target.figure.stack.count = 0;
            target.figure.wounds = 0;
            target.died = round;
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------
    // D6c (COMBAT.md 31g): the spells. The spell table's AI columns say what a spell is to the simulation (Spells::Info::aiType ..).

    CombatMelee::Numbers numbersOf( const Unit & unit )
    {
        CombatMelee::Numbers n;
        CombatMelee::numbers( unit.figure, n );
        n.hitPoints = std::max( n.hitPoints, 1 );
        return n;
    }

    // FUN_00847A70: the hit points the stack has left (count x hit points - the top one's wounds).
    int32_t hitPointsLeft( const Unit & unit )
    {
        return std::max( 0, numbersOf( unit ).hitPoints * unit.count() - unit.figure.wounds );
    }

    // The hit points it has lost since the battle began (FUN_0040CC20: the army's count).
    int32_t hitPointsLost( const Unit & unit )
    {
        return numbersOf( unit ).hitPoints * unit.figure.startCount - hitPointsLeft( unit );
    }

    // FUN_00845EB0: healing that brings creatures back, up to the count the stack began with.
    void revive( Unit & unit, const int32_t amount )
    {
        const int32_t hitPoints = numbersOf( unit ).hitPoints;
        unit.figure.wounds -= amount;
        if ( unit.figure.wounds >= 0 )
            return;
        const int32_t back = ( ( hitPoints - unit.figure.wounds ) - 1 ) / hitPoints;
        unit.figure.stack.count += back;
        if ( unit.figure.stack.count > unit.figure.startCount ) {
            unit.figure.stack.count = unit.figure.startCount;
            unit.figure.wounds = 0;
            return;
        }
        unit.figure.wounds += back * hitPoints;
    }

    // A spell's cost for the caster: a hero's through its worn artifacts (FUN_00725300, ARTIFACTS.md 6a), a creature's the table's.
    int32_t costOf( const Unit & caster, const int32_t spell )
    {
        const int32_t table = Game::Spells::info( spell ).cost;
        return caster.figure.stack.hero ? Game::ArtifactEffects::spellCost( caster.figure.stack.equipped, spell, table ) : table;
    }

    // The caster's power with a spell it knows (FUN_0040CCD0); -1 when it does not know it.
    int32_t powerOf( const Unit & caster, const int32_t spell )
    {
        for ( const auto & [known, power] : caster.figure.stack.spells )
            if ( known == spell )
                return power;
        return -1;
    }

    // FUN_005B5F00: whether the caster may aim the spell at the stack - the table's Enemies / Friends columns and what can take hold
    // on it (CombatEffects::canAffect). 🟡 The engine's own test, not the original's.
    bool canTarget( const Unit & caster, const int32_t spell, const Unit & target )
    {
        if ( !target.alive() )
            return false;
        const Game::Spells::Info & info = Game::Spells::info( spell );
        const bool friendly = caster.figure.side == target.figure.side;
        if ( ( friendly && !info.friends ) || ( !friendly && !info.enemies ) )
            return false;
        return CombatEffects::canAffect( target.figure, spell );
    }

    // FUN_00846E90: a damage spell's worth on a stack - (100 - its magic resistance) x power x the caster's spell strength / (its guard x
    // 100), at most the hit points it has left.
    int32_t spellDamage( const Unit & caster, const int32_t spell, const Unit & target, const int32_t power )
    {
        const int32_t resistance = CombatEffects::magicResistance( target.figure, spell );
        const int32_t damage = static_cast<int32_t>( ( 100 - resistance ) * power * caster.spellStrength / ( target.spellGuard * 100.0 ) );
        return std::min( damage, hitPointsLeft( target ) );
    }

    struct Simulation
    {
        std::vector<Unit> units;
        std::array<bool, 2> hasCaster{}; // +0x2C / +0x2D: a stack of the side with 10 spell points or more
        std::array<double, 2> offense{ 1.0, 1.0 }; // +0x118: the side's best Offense term
        std::array<double, 2> defense{ 1.0, 1.0 }; // +0x108
        int32_t round{ 1 };
    };

    // FUN_00848090: what casting the spell on the stack is worth.
    int32_t spellWorth( const Simulation & sim, const Unit & caster, const int32_t spell, const Unit & target )
    {
        const Game::Spells::Info & info = Game::Spells::info( spell );
        const int32_t power = std::max( 0, powerOf( caster, spell ) );
        const bool enemyHasCaster = sim.hasCaster[target.figure.side == 0 ? 1 : 0];
        const auto gated = [&]( const int32_t worth ) {
            int32_t total = 0;
            if ( info.aiOffense && ( !info.aiMagic || target.spellPoints >= 10 ) )
                total = worth;
            if ( info.aiDefense && ( !info.aiMagic || enemyHasCaster ) )
                total += worth;
            if ( !info.aiMagic )
                total = static_cast<int32_t>( caster.spellStrength * total );
            return total;
        };
        switch ( info.aiType ) {
        case 0: // blessing: its hit points x Value x 0.005 (0x0097A928)
            return gated( static_cast<int32_t>( hitPointsLeft( target ) * info.aiValue * 0.005 ) );
        case 1: { // curse: half the hit points the Value's percent would take away
            const int32_t percent = info.aiMagic ? info.aiValue : static_cast<int32_t>( info.aiValue / target.spellGuard );
            const int32_t hitPoints = hitPointsLeft( target );
            return gated( ( hitPoints + ( -hitPoints * 100 ) / ( percent + 100 ) ) / 2 );
        }
        case 2:
            return spellDamage( caster, spell, target, power );
        case 3: { // hand of death: power creatures' hit points
            const int32_t resistance = CombatEffects::magicResistance( target.figure, spell );
            const int32_t damage = static_cast<int32_t>( ( 100 - resistance ) * power * numbersOf( target ).hitPoints * caster.spellStrength / ( target.spellGuard * 100.0 ) );
            return std::min( damage, hitPointsLeft( target ) );
        }
        case 4: // healing: the top creature's wounds
            return std::min( static_cast<int32_t>( power * caster.spellStrength ), target.figure.wounds );
        case 5: // resurrection: the hit points lost
            return std::min( static_cast<int32_t>( power * caster.spellStrength ), hitPointsLost( target ) );
        default:
            return 0;
        }
    }

    // A spell's choice of target and its worth (FUN_00847E10, FUN_008477C0, FUN_00847A90, FUN_00847F00 and the summoning's).
    struct Choice
    {
        int32_t spell{ -1 };
        int32_t worth{ -1 };
        int32_t target{ -1 }; // units index
        int32_t second{ -1 }; // sacrifice: the stack given up
    };

    Choice chooseSpell( const Simulation & sim, const size_t casterIndex )
    {
        const Unit & caster = sim.units[casterIndex];
        Choice best;
        if ( caster.spellPoints < 1 )
            return best;
        for ( const auto & [spell, power] : caster.figure.stack.spells ) {
            const Game::Spells::Info & info = Game::Spells::info( spell );
            // 🟡 The member's vtable +0 (may it cast the spell) taken as: it knows it and has the points.
            if ( info.aiType < 0 || costOf( caster, spell ) > caster.spellPoints )
                continue;
            Choice choice;
            choice.spell = spell;
            choice.worth = -1;
            if ( info.aiMass ) {
                // FUN_00847F00: the worth and the hit points of each side's stacks it can reach; a blessing must do more for its own side
                // (for its size) than for the other, a curse the reverse.
                std::array<int64_t, 2> worth{}, hitPoints{};
                for ( const Unit & unit : sim.units )
                    if ( canTarget( caster, spell, unit ) ) {
                        const size_t side = static_cast<size_t>( unit.figure.side );
                        hitPoints[side] += hitPointsLeft( unit );
                        worth[side] += spellWorth( sim, caster, spell, unit );
                    }
                const size_t own = static_cast<size_t>( caster.figure.side ), other = 1 - own;
                if ( info.aiType == 0 ) {
                    if ( worth[own] >= worth[other] && hitPoints[other] * worth[own] > hitPoints[own] * worth[other] )
                        choice.worth = static_cast<int32_t>( worth[own] - worth[other] );
                }
                else if ( worth[other] > worth[own] && hitPoints[own] * worth[other] > hitPoints[other] * worth[own] )
                    choice.worth = static_cast<int32_t>( worth[other] - worth[own] );
            }
            else if ( info.aiType == 2 ) {
                // FUN_008477C0: Value enemies in turn (all but the last in list order, then the best of the rest), each worth its damage.
                int32_t left = info.aiValue, total = 0;
                size_t i = 0;
                for ( ; i < sim.units.size() && left > 1; ++i ) {
                    const Unit & unit = sim.units[i];
                    if ( unit.figure.side == caster.figure.side || !canTarget( caster, spell, unit ) )
                        continue;
                    total += spellDamage( caster, spell, unit, power );
                    choice.target = static_cast<int32_t>( i );
                    --left;
                }
                int32_t last = 0;
                for ( ; i < sim.units.size(); ++i ) {
                    const Unit & unit = sim.units[i];
                    if ( unit.figure.side == caster.figure.side || !canTarget( caster, spell, unit ) )
                        continue;
                    const int32_t damage = spellDamage( caster, spell, unit, power );
                    if ( damage > last ) {
                        last = damage;
                        choice.target = static_cast<int32_t>( i );
                    }
                }
                choice.worth = total + last;
            }
            else if ( info.aiType == 6 ) {
                // FUN_00847A90: the own stack that has lost the most (spell 0xC2's test), and another own stack of the army (not summoned,
                // spell 0x88's test) with fewer hit points than that - given up, it brings back twice its hit points.
                int32_t lost = 0;
                for ( size_t i = 0; i < sim.units.size(); ++i ) {
                    const Unit & unit = sim.units[i];
                    if ( unit.figure.side != caster.figure.side || !unit.alive() || unit.has( "undead" ) || unit.has( "mechanical" ) || unit.has( "elemental" ) )
                        continue; // 🟡 spell 0xC2's test taken as a living creature
                    const int32_t value = hitPointsLost( unit );
                    if ( choice.second < 0 || value > lost ) {
                        choice.second = static_cast<int32_t>( i );
                        lost = value;
                    }
                }
                if ( choice.second >= 0 && lost > 0 ) {
                    int32_t gain = lost;
                    for ( size_t i = 0; i < sim.units.size(); ++i ) {
                        const Unit & unit = sim.units[i];
                        if ( static_cast<int32_t>( i ) == choice.second || unit.figure.side != caster.figure.side || unit.figure.slot < 0 || !unit.alive()
                             || !CombatEffects::canAffect( unit.figure, 0x88 ) )
                            continue;
                        const int32_t given = hitPointsLeft( unit );
                        if ( given >= lost )
                            continue;
                        const int32_t worth = std::min( given * 2, lost ) - given;
                        if ( choice.target < 0 || worth > gain ) {
                            choice.target = static_cast<int32_t>( i );
                            gain = worth;
                        }
                    }
                    if ( choice.target >= 0 && gain > 0 )
                        choice.worth = gain;
                }
            }
            else if ( info.aiType == 7 ) {
                // The summoning: the creatures power x spell strength buys, worth their hit points (creature 0x31 when the spell names none).
                int32_t count = static_cast<int32_t>( power * caster.spellStrength );
                const Game::Town::CreatureInfo * creature = Game::Town::creatureInfo( info.summonedCreature );
                if ( creature == nullptr ) {
                    creature = Game::Town::creatureInfoById( 0x31 );
                    count = creature != nullptr ? count / std::max( creature->hitPoints, 1 ) : 0;
                }
                choice.worth = creature != nullptr && count >= 1 ? creature->hitPoints * count : 0;
            }
            else {
                // FUN_00847E10: the best single stack - a blessing on its own side, a curse or hand of death on the other, healing and
                // resurrection on either (the table's Friends / Enemies decide).
                for ( size_t i = 0; i < sim.units.size(); ++i ) {
                    const Unit & unit = sim.units[i];
                    if ( !canTarget( caster, spell, unit ) )
                        continue;
                    const bool friendly = unit.figure.side == caster.figure.side;
                    if ( ( info.aiType == 0 && !friendly ) || ( ( info.aiType == 1 || info.aiType == 3 ) && friendly ) )
                        continue;
                    const int32_t worth = spellWorth( sim, caster, spell, unit );
                    if ( choice.target < 0 || worth > choice.worth ) {
                        choice.target = static_cast<int32_t>( i );
                        choice.worth = worth;
                    }
                }
            }
            if ( choice.worth > 0 && ( best.spell < 0 || choice.worth > best.worth ) )
                best = choice;
        }
        return best;
    }

    // FUN_00846000 (through FUN_00845F40): the spell lands on the stack - once.
    void putOn( Unit & unit, const int32_t spell, const int32_t value )
    {
        if ( std::find( unit.applied.begin(), unit.applied.end(), spell ) != unit.applied.end() )
            return;
        unit.applied.push_back( spell );
        const Game::Spells::Info & info = Game::Spells::info( spell );
        if ( info.aiType == 0 || info.aiType == 1 ) {
            double percent = info.aiValue; // x (value + 100) / 100 with the value 0 the cast passes
            if ( !info.aiMagic && info.aiType == 1 )
                percent = ( 100 - CombatEffects::magicResistance( unit.figure, spell ) ) * percent / ( unit.spellGuard * 100.0 );
            const int32_t scale = static_cast<int32_t>( percent + 100 );
            double & attackTerm = info.aiMagic ? unit.spellStrength : unit.offense;
            double & guardTerm = info.aiMagic ? unit.spellGuard : unit.defense;
            if ( info.aiType == 0 ) {
                if ( info.aiOffense )
                    attackTerm = scale * attackTerm * 0.01;
                if ( info.aiDefense )
                    guardTerm = scale * guardTerm * 0.01;
            }
            else if ( scale != 0 ) {
                if ( info.aiOffense )
                    attackTerm = attackTerm * 100.0 / scale;
                if ( info.aiDefense )
                    guardTerm = guardTerm * 100.0 / scale;
            }
        }
        else if ( info.aiType == 4 )
            unit.figure.wounds = std::max( 0, unit.figure.wounds - value );
        else if ( info.aiType == 5 )
            revive( unit, value );
    }

    // FUN_00846F30: the caster casts the chosen spell.
    void cast( Simulation & sim, const size_t casterIndex, const Choice & choice )
    {
        const Game::Spells::Info & info = Game::Spells::info( choice.spell );
        const int32_t power = std::max( 0, powerOf( sim.units[casterIndex], choice.spell ) );
        sim.units[casterIndex].spellPoints -= costOf( sim.units[casterIndex], choice.spell );
        const Unit caster = sim.units[casterIndex];
        // The value FUN_00845F40 passes on: power x spell strength for healing and resurrection, nothing for blessings and curses.
        const int32_t value = info.aiType == 0 || info.aiType == 1 ? 0 : static_cast<int32_t>( power * caster.spellStrength );
        if ( std::getenv( "H4_SIM_TRACE" ) != nullptr )
            std::cout << "  sim round " << sim.round << ": " << ( caster.figure.side == 0 ? "A" : "D" ) << caster.figure.slot << " casts " << info.name << " (worth " << choice.worth
                      << ")" << std::endl;
        if ( info.aiMass ) {
            for ( Unit & unit : sim.units )
                if ( canTarget( caster, choice.spell, unit ) )
                    putOn( unit, choice.spell, value );
            return;
        }
        switch ( info.aiType ) {
        case 2: { // FUN_00846CF0: the target, then Value - 1 more enemies in list order
            Unit & target = sim.units[static_cast<size_t>( choice.target )];
            take( target, spellDamage( caster, choice.spell, target, power ), sim.round );
            int32_t more = info.aiValue - 1;
            for ( size_t i = 0; i < sim.units.size() && more > 0; ++i ) {
                Unit & unit = sim.units[i];
                if ( static_cast<int32_t>( i ) == choice.target || unit.figure.side == caster.figure.side || !canTarget( caster, choice.spell, unit ) )
                    continue;
                take( unit, spellDamage( caster, choice.spell, unit, power ), sim.round );
                --more;
            }
            return;
        }
        case 3: {
            Unit & target = sim.units[static_cast<size_t>( choice.target )];
            take( target, spellWorth( sim, caster, choice.spell, target ), sim.round );
            return;
        }
        case 6: { // the stack given up dies; the other gets twice its hit points back
            Unit & given = sim.units[static_cast<size_t>( choice.target )];
            const int32_t hitPoints = hitPointsLeft( given );
            take( given, hitPoints, sim.round );
            revive( sim.units[static_cast<size_t>( choice.second )], hitPoints * 2 );
            return;
        }
        case 7: { // FUN_00847200: a new stack of the caster's side where the caster stands, waiting for the next round
            const Game::Town::CreatureInfo * creature = Game::Town::creatureInfo( info.summonedCreature );
            int32_t count = power;
            if ( creature == nullptr ) {
                creature = Game::Town::creatureInfoById( 0x31 );
                count = creature != nullptr ? power / std::max( creature->hitPoints, 1 ) : 0;
            }
            if ( creature == nullptr || count < 1 )
                return;
            Unit summoned;
            summoned.figure.side = caster.figure.side;
            summoned.figure.slot = -1;
            summoned.figure.stack.creature = creature->id;
            summoned.figure.stack.count = count;
            summoned.figure.startCount = count;
            summoned.figure.stack.ranged = creature->shots > 0;
            summoned.figure.shots = creature->shots;
            summoned.movement = creature->move * 100;
            summoned.speed = creature->speed;
            summoned.position = cell( caster.position );
            summoned.ratio = caster.ratio;
            summoned.offense = sim.offense[static_cast<size_t>( caster.figure.side )];
            summoned.defense = sim.defense[static_cast<size_t>( caster.figure.side )];
            summoned.acted = true;
            sim.units.push_back( summoned );
            return;
        }
        default:
            if ( choice.target >= 0 )
                putOn( sim.units[static_cast<size_t>( choice.target )], choice.spell, value );
        }
    }

    // FUN_00845C00: an exchange - the target answers unless it already did this round, then the attacker's extra strikes.
    void exchange( Unit & attacker, Unit & target, bool attackerFirst, bool targetFirst, int32_t strikes, const int32_t round )
    {
        if ( attackerFirst && targetFirst )
            attackerFirst = targetFirst = false;
        bool answers = false;
        if ( !target.retaliated ) {
            if ( gapOf( attacker, target ) == 0 )
                answers = !attacker.has( "no_retaliation" ) && ( !attacker.has( "long_weapon" ) || target.has( "long_weapon" ) );
            else
                answers = target.shooter();
        }
        if ( answers ) {
            if ( !attackerFirst && !targetFirst ) {
                // Both blows from the stacks as they were, then both applied.
                const int32_t back = blow( target, attacker );
                const int32_t hit = blow( attacker, target );
                take( target, hit, round );
                take( attacker, back, round );
            }
            else if ( targetFirst ) {
                take( attacker, blow( target, attacker ), round );
                if ( attacker.alive() )
                    take( target, blow( attacker, target ), round );
            }
            else {
                take( target, blow( attacker, target ), round );
                if ( target.alive() )
                    take( attacker, blow( target, attacker ), round );
            }
            if ( !target.has( "unlimited_retaliation" ) )
                target.retaliated = true;
        }
        else
            take( target, blow( attacker, target ), round );
        while ( --strikes > 0 && attacker.alive() && target.alive() )
            take( target, blow( attacker, target ), round );
    }

    // FUN_00847410: one stack's turn. False when it has no enemy left (the battle is over).
    bool act( Simulation & sim, const size_t actorIndex )
    {
        std::vector<Unit> & units = sim.units;
        const int32_t round = sim.round;
        Unit & actor = units[actorIndex];
        const int32_t at = cell( actor.position );
        Unit * target = nullptr;
        int32_t best = 0;
        for ( Unit & enemy : units ) {
            if ( enemy.figure.side == actor.figure.side || !enemy.alive() )
                continue;
            const int32_t gap = std::abs( cell( enemy.position ) - at );
            bool take = target == nullptr || gap < best;
            if ( !take && gap == best && !target->retaliated ) {
                if ( cell( target->position ) != at )
                    take = target->shooter();
                else if ( !actor.has( "no_retaliation" ) )
                    take = !actor.has( "long_weapon" ) || target->has( "long_weapon" );
            }
            if ( take ) {
                target = &enemy;
                best = gap;
            }
        }
        if ( target == nullptr )
            return false;
        actor.acted = true;
        // D6c: a spell worth more than the strike against the target (FUN_00847C40 / FUN_00846F30) - the turn is the cast.
        if ( const Choice choice = chooseSpell( sim, actorIndex ); choice.spell >= 0 && choice.worth > blow( actor, *target ) ) {
            cast( sim, actorIndex, choice );
            return true;
        }
        int32_t gap = best;
        if ( gap != 0 ) {
            bool shoot = actor.shooter();
            if ( shoot && target->shooter() && rangePenalty( *target, gap ) < rangePenalty( actor, gap ) )
                shoot = false; // the target outshoots it: walk instead
            if ( shoot ) {
                const int32_t shots = std::min( actor.has( "shoots_twice" ) ? 2 : 1, actor.figure.shots );
                exchange( actor, *target, actor.has( "ranged_first_strike" ), target->has( "ranged_first_strike" ), shots, round );
                actor.figure.shots -= shots;
                return true;
            }
            const int32_t step = std::min( actor.movement / 100, gap );
            actor.position = cell( target->position ) > at ? at + step : at - step;
            gap = gapOf( actor, *target );
            if ( gap != 0 )
                return true;
        }
        const bool attackerFirst = actor.has( "first_strike" ) && !target->has( "first_strike_immunity" );
        const bool targetFirst = target->has( "first_strike" ) && !actor.has( "first_strike_immunity" );
        exchange( actor, *target, attackerFirst, targetFirst, actor.has( "strikes_twice" ) ? 2 : 1, round );
        return true;
    }
}

namespace CombatSim
{
    // `live`: the battle AI's look ahead (predict) - the units are its living figures as they stand, `sources` gets each unit's index in
    // live->figures and `outcome` (when set) each unit's first-loss and death rounds; `quiet`: no log line.
    Result simulate( const Game::CombatSetup & setup, const uint32_t seed, const int32_t difficulty, const CombatArmies::Armies * live, bool quiet,
                     std::vector<CombatSim::Prediction> * outcome )
    {
        Simulation sim;
        std::vector<Unit> & units = sim.units;
        uint32_t lcg = seed;
        const auto draw = [&lcg]() {
            lcg = lcg * 0x343FDu + 0x269EC3u;
            return ( lcg >> 16 ) & 0x7FFFu;
        };
        // FUN_008462F0: each side's jitter (draw % 31 + 85) x 0.01, then its stacks (FUN_00846640): every slot with a living member,
        // at the row of its slot in formation 0 (DAT_00AAE8B8) - attacker 76 / 85, defender 33 / 24.
        std::array<double, 2> jitter{};
        const std::array<const Game::CombatArmy *, 2> armies{ &setup.attacker, &setup.defender };
        std::vector<size_t> sources;
        for ( size_t side = 0; side < 2; ++side ) {
            jitter[side] = ( draw() % 31 + 85 ) * 0.01;
            // AI.md 3n: from a battle under way, its living figures, each on the line at its own row of the combat grid (the rows the start
            // places them on are grid rows too; 🟡 FUN_00846850's own placing is not traced).
            if ( live != nullptr ) {
                for ( size_t i = 0; i < live->figures.size(); ++i ) {
                    const Figure & figure = live->figures[i];
                    if ( figure.side != static_cast<int32_t>( side ) || figure.stack.count <= 0 )
                        continue;
                    Unit unit;
                    unit.figure = figure;
                    unit.figure.startCount = figure.stack.count;
                    const Game::Town::CreatureInfo * creature = figure.stack.hero ? nullptr : Game::Town::creatureInfoById( figure.stack.creature );
                    unit.movement = creature != nullptr ? creature->move * 100 : figure.stack.movement;
                    unit.speed = creature != nullptr ? creature->speed : figure.stack.speed;
                    unit.position = figure.row;
                    unit.ratio = jitter[side];
                    unit.spellPoints = figure.stack.hero ? figure.stack.spellPoints : figure.spellPoints;
                    if ( unit.spellPoints >= 10 )
                        sim.hasCaster[side] = true;
                    units.push_back( unit );
                    sources.push_back( i );
                }
                continue;
            }
            for ( size_t slot = 0; slot < armies[side]->slots.size() && slot < 7; ++slot ) {
                const Game::CombatArmy::Stack & stack = armies[side]->slots[slot];
                if ( stack.count <= 0 )
                    continue;
                Unit unit;
                unit.figure.side = static_cast<int32_t>( side );
                unit.figure.slot = static_cast<int32_t>( slot );
                unit.figure.stack = stack;
                unit.figure.startCount = stack.count;
                // ARTIFACTS.md 8b: a hero's own abilities include its worn artifacts' (t_hero vtable +0x68, FUN_00730DC0 -> FUN_00726870); the
                // simulation has no battle effects, so the influences, lasting spells and the rest do not come in.
                if ( stack.hero )
                    unit.figure.stack.artifactAbilities = Game::ArtifactEffects::ownGrants( stack.equipped ).abilities;
                if ( stack.hero )
                    unit.figure.shots = stack.archery >= 0 ? ( stack.archery > 3 ? 24 : 12 ) : 0; // FUN_0072A2F0
                else if ( const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( stack.creature ) )
                    unit.figure.shots = stack.ranged ? creature->shots : 0;
                // t_creature +0x18 (FUN_0063DA80): Move x 100; +0x54: Speed. A hero's own (the setup's, before Tactics).
                const Game::Town::CreatureInfo * creature = stack.hero ? nullptr : Game::Town::creatureInfoById( stack.creature );
                unit.movement = creature != nullptr ? creature->move * 100 : stack.movement;
                unit.speed = creature != nullptr ? creature->speed : stack.speed;
                unit.position = side == 0 ? ( slot % 2 == 0 ? 76 : 85 ) : ( slot % 2 == 0 ? 33 : 24 );
                unit.ratio = jitter[side];
                unit.spellPoints = stack.spellPoints;
                if ( unit.spellPoints >= 10 )
                    sim.hasCaster[side] = true;
                units.push_back( unit );
            }
        }
        // FUN_00848B00 (AI.md 4a): no computer player on either side and one side without an owner - the player's side 1.0, the
        // neutral one 1.0 / 1.3 / 1.37 / 1.44 / 1.5 by the difficulty, instead of the jitter. 🟡 The engine's played side is a human;
        // a defender with an owner is taken to be a computer player.
        const bool neutralDefender = setup.defender.player >= 6, neutralAttacker = setup.attacker.player >= 6;
        const Game::CombatArmy & owned = neutralDefender ? setup.attacker : setup.defender;
        if ( neutralDefender != neutralAttacker && !owned.computer ) {
            // The floats 0x3F800000, 0x3FA66666, 0x3FAF5C29, 0x3FB851EC, 0x3FC00000 (FUN_00848B00 takes them as doubles).
            static constexpr std::array<double, 5> neutralRatio{ 1.0f, 1.3f, 1.37f, 1.44f, 1.5f };
            for ( Unit & unit : units )
                unit.ratio = ( unit.figure.side == 1 ) == neutralDefender ? neutralRatio[static_cast<size_t>( std::clamp( difficulty, 0, 4 ) )] : 1.0;
        }
        // FUN_008484B0: each side's best Offense (vtable +0xA0) and Defense (+0x98) terms, 1 + percent / 100 (at sea the better of each
        // and Seamanship); the defender's both x the fort's 1.0 / 1.25 / 1.5 / 2.0 (0x00994100).
        std::array<double, 2> & offense = sim.offense;
        std::array<double, 2> & defense = sim.defense;
        static constexpr std::array<int32_t, 6> percent{ 0, 10, 20, 30, 40, 50 }; // 0x00988F74 / 0x00988F8C
        for ( const Unit & unit : units ) {
            if ( !unit.figure.stack.hero )
                continue;
            const Game::CombatArmy::Stack & hero = unit.figure.stack;
            const auto sea = [&]( const int32_t mastery ) { return setup.atSea ? std::max( mastery, hero.seamanship ) : mastery; };
            const auto term = [&]( const int32_t mastery ) { return 1.0 + percent[static_cast<size_t>( std::clamp( sea( mastery ), -1, 4 ) + 1 )] * 0.01; };
            const size_t side = static_cast<size_t>( unit.figure.side );
            offense[side] = std::max( offense[side], term( hero.offense ) );
            defense[side] = std::max( defense[side], term( hero.defense ) );
        }
        if ( setup.town ) {
            static constexpr std::array<double, 4> fort{ 1.0, 1.25, 1.5, 2.0 };
            const double f = fort[static_cast<size_t>( std::clamp( setup.castleLevel, 0, 3 ) )];
            offense[1] *= f;
            defense[1] *= f;
        }
        for ( Unit & unit : units ) {
            unit.offense = offense[static_cast<size_t>( unit.figure.side )];
            unit.defense = defense[static_cast<size_t>( unit.figure.side )];
        }

        // FUN_00848660: round by round, the fastest stack that has not acted (FUN_00848A80), until one finds no enemy.
        int32_t round = 1;
        int32_t lastSide = 1;
        for ( int32_t guard = 0; guard < 100000; ++guard ) {
            const auto next = [&]() -> int32_t {
                int32_t pick = -1;
                for ( size_t i = 0; i < units.size(); ++i ) {
                    const Unit & unit = units[i];
                    if ( !unit.alive() || unit.acted )
                        continue;
                    if ( pick < 0 || unit.speed > units[static_cast<size_t>( pick )].speed
                         || ( unit.speed == units[static_cast<size_t>( pick )].speed && units[static_cast<size_t>( pick )].figure.side != lastSide ) )
                        pick = static_cast<int32_t>( i );
                }
                return pick;
            };
            int32_t pick = next();
            if ( pick < 0 ) {
                for ( Unit & unit : units )
                    unit.acted = unit.retaliated = false;
                pick = next();
                if ( pick < 0 )
                    break;
                ++round;
            }
            lastSide = units[static_cast<size_t>( pick )].figure.side;
            sim.round = round;
            if ( !act( sim, static_cast<size_t>( pick ) ) )
                break;
        }

        Result result;
        result.rounds = round;
        result.armies.sides = { setup.attacker, setup.defender };
        bool attackerLives = false, defenderLives = false;
        for ( const Unit & unit : units ) {
            if ( unit.figure.slot >= 0 ) // summoned stacks leave with the battle
                result.armies.figures.push_back( unit.figure );
            if ( unit.alive() )
                ( unit.figure.side == 0 ? attackerLives : defenderLives ) = true;
        }
        result.winner = attackerLives ? 0 : defenderLives ? 1 : -1;
        if ( outcome != nullptr && live != nullptr ) {
            outcome->assign( live->figures.size(), CombatSim::Prediction{} );
            for ( size_t u = 0; u < units.size() && u < sources.size(); ++u ) {
                CombatSim::Prediction & p = ( *outcome )[sources[u]];
                p.firstLoss = units[u].firstLoss < 0 ? 100 : units[u].firstLoss; // FUN_00848660's end: 100 for one that never lost
                p.death = units[u].died < 0 ? round + 1 : units[u].died; // and the rounds + 1 for one that lives
                p.losses = std::max( 0, units[u].figure.startCount - units[u].count() );
            }
        }
        if ( quiet )
            return result;
        std::cout << "Quick combat (simulated): " << round << " rounds,";
        for ( const Unit & unit : units )
            std::cout << " " << ( unit.figure.side == 0 ? "A" : "D" ) << unit.figure.slot << " " << unit.figure.startCount << "->" << unit.count();
        std::cout << " (ratio " << ( units.empty() ? 0.0 : units.front().ratio ) << " / " << ( units.empty() ? 0.0 : units.back().ratio ) << ")" << std::endl;
        return result;
    }

    Result run( const Game::CombatSetup & setup, const uint32_t seed, const int32_t difficulty )
    {
        return simulate( setup, seed, difficulty, nullptr, false, nullptr );
    }

    std::vector<Prediction> predict( const CombatArmies::Armies & armies, const uint32_t seed, const int32_t difficulty )
    {
        Game::CombatSetup setup;
        setup.attacker = armies.sides[0];
        setup.defender = armies.sides[1];
        std::vector<Prediction> outcome( armies.figures.size() );
        simulate( setup, seed, difficulty, &armies, true, &outcome );
        return outcome;
    }
}
