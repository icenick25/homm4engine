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

#include "combat_melee.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include "adv_actor_model.h"
#include "game_artifact_effects.h"
#include "adv_object_model.h"
#include "combat_effects.h"
#include "combat_siege.h"
#include "combat_sounds.h"
#include "game_adventuremap.h"
#include "game_mainmenu.h"
#include "game_spells.h"
#include "game_town.h"

namespace
{
    using CombatArmies::Figure;

    // FUN_005F6F70: a spent retaliation's mark, below the key it was spent at until the next round.
    constexpr int32_t retaliationRound = 3000000;

    // FUN_0051EDA0: the difference of two angles, 0..180.
    int32_t angleDifference( const int32_t a, const int32_t b )
    {
        const int32_t d = std::abs( a - b ) % 360;
        return d > 180 ? 360 - d : d;
    }

    std::pair<int32_t, int32_t> centre( const Figure & figure )
    {
        return { figure.row * 16 + figure.size * 8, figure.col * 16 + figure.size * 8 };
    }

    std::string describe( const Figure & figure )
    {
        return std::string( figure.side == 0 ? "attacker" : "defender" ) + " slot " + std::to_string( figure.slot ) + " (" + std::to_string( figure.stack.count )
               + "x#" + std::to_string( figure.stack.creature ) + ")";
    }

    // FUN_00656FC0: a creature's missile (creature id -> one of the 22 at 0x00A73CB8), and whether it arcs
    // (FUN_007A2760). Empty when it has none.
    std::pair<std::string, bool> missileOf( const int32_t creature )
    {
        static constexpr std::array<std::pair<int32_t, const char *>, 17> table{ { { 2, "heavy_bolt" },
                                                                                   { 5, "beam" },
                                                                                   { 8, "spear" },
                                                                                   { 11, "arrow" },
                                                                                   { 13, "boulder" },
                                                                                   { 14, "spittle" },
                                                                                   { 20, "arrow" },
                                                                                   { 22, "fire_bolt" },
                                                                                   { 29, "pebble" },
                                                                                   { 35, "magic" },
                                                                                   { 40, "magic" },
                                                                                   { 46, "axe" },
                                                                                   { 57, "lightning" },
                                                                                   { 66, "thorn" },
                                                                                   { 69, "boulder" },
                                                                                   { 68, "magic" },
                                                                                   { 71, "fireball" } } };
        static constexpr std::array<const char *, 10> arcing{ "arrow", "axe", "boulder", "heavy_bolt", "pebble", "potion", "spear", "spittle", "thorn", "fireball" };
        for ( const auto & [id, name] : table )
            if ( id == creature ) {
                const bool arc = std::find_if( arcing.begin(), arcing.end(), [name = name]( const char * a ) { return std::string( a ) == name; } ) != arcing.end();
                // Creature 71's fireball is missile 21, the arcing one (21 fireball repeats 6's name).
                return { name, arc };
            }
        return { std::string(), false };
    }

    // C9, FUN_005F2C50 (luck on, as for every melee blow and shot): draw(target id, attacker id, 0x1B) % 10 below the
    // target's luck - 2/3 of the damage (at least 1, +0xA4A); below minus its luck - x 1.5 (+0xA48) (COMBAT.md 17c).
    int32_t withLuck( Figure & target, const Figure & attacker, Battlefield::BattleRandom & random, int32_t damage )
    {
        const int32_t roll = random( target.id, attacker.id, 0x1B ) % 10;
        const int32_t luck = CombatTurns::luck( target );
        target.luckResult = 0;
        if ( roll < luck ) {
            damage = std::max( 1, damage * 2 / 3 );
            target.luckResult = 1;
        }
        else if ( roll < -luck ) {
            damage += damage >> 1;
            target.luckResult = 2;
        }
        return damage;
    }

    // FUN_005F2C50: the blow adds to the target's pending damage, at most what the stack has left.
    int32_t takeDamage( Figure & target, const int32_t damage )
    {
        const int32_t room = std::max( 0, CombatMelee::totalHitPoints( target ) - target.pending );
        const int32_t taken = std::min( damage, room );
        target.pending += taken;
        return taken;
    }

    // C10d, FUN_005F53C0 when a stack dies: one with rebirth, dead to bring back (not lost for good) and the spell points for Rebirth
    // (FUN_005EBED0) casts it on itself (🟡 the spell effects 0x12 / 0x35 that stop or replace it: C15).
    bool rebirthReady( const Figure & figure )
    {
        // Guardian Angel goes first (FUN_005F53C0); an illusion (Phantom Image, 0x12) comes back neither way.
        return figure.stack.count == 0 && !figure.hasEffect( CombatEffects::GUARDIAN_ANGEL ) && !figure.hasEffect( CombatEffects::PHANTOM_IMAGE )
               && CombatMelee::hasAbility( figure, "rebirth" ) && figure.startCount - figure.lostForGood > 0
               && figure.spellPoints >= Game::Spells::info( CombatEffects::REBIRTH ).cost && CombatEffects::canAffect( figure, CombatEffects::REBIRTH );
    }

    // COMBAT.md 17a: Guardian Angel on a stack that has just lost `deaths` - at once while some are left (FUN_005EF290 / FUN_005F3CB0 ->
    // FUN_005F4F20), after the death of the last when there are dead to bring back and it is no illusion (FUN_005F53C0 -> FUN_005F5100).
    bool angelReady( const Figure & figure, const int32_t deaths )
    {
        if ( deaths <= 0 || !figure.hasEffect( CombatEffects::GUARDIAN_ANGEL ) )
            return false;
        return figure.stack.count > 0
               || ( !figure.hasEffect( CombatEffects::PHANTOM_IMAGE ) && figure.startCount - figure.lostForGood - figure.stack.count > 0 );
    }

    // FUN_005EF290: the pending damage becomes wounds and deaths; returns the deaths.
    int32_t resolve( Figure & target )
    {
        // C10c: the poison the hits brought - the stack's poison becomes the larger of it and what it had (the Poison effect put on
        // when new).
        if ( target.pendingPoison > 0 ) {
            const int32_t added = target.pendingPoison - ( target.hasEffect( CombatEffects::POISON ) ? target.poison : 0 );
            if ( added > 0 ) {
                if ( !target.hasEffect( CombatEffects::POISON ) )
                    CombatEffects::add( target, CombatEffects::POISON, false );
                target.poison += added;
            }
            target.pendingPoison = 0;
        }
        CombatMelee::Numbers numbers;
        if ( !CombatMelee::numbers( target, numbers ) || target.pending <= 0 ) {
            target.pending = 0;
            return 0;
        }
        // C10c: damage ends Blind.
        CombatEffects::remove( target, CombatEffects::BLIND );
        target.wounds += target.pending;
        target.pending = 0;
        int32_t deaths = std::min( target.wounds / numbers.hitPoints, target.stack.count );
        // ARTIFACTS.md 8b, FUN_005F3D20: while the stack has losses to cancel (+0xA6C, the Robe of the Guardian's 3) a loss is cancelled and
        // counted off (combat_action.guardian_robe_effect and the Robe of the Guardian's effect 0xBF: endPhase's ROBE phase).
        if ( deaths > 0 && target.stack.lossesBlocked > 0 ) {
            --target.stack.lossesBlocked;
            target.wounds -= deaths * numbers.hitPoints;
            deaths = 0;
        }
        target.stack.count -= deaths;
        target.wounds -= deaths * numbers.hitPoints;
        if ( target.stack.count <= 0 ) {
            target.stack.count = 0;
            target.wounds = 0;
        }
        return deaths;
    }

    // FUN_00583C90 / FUN_00583B90 (C10b): the living stack standing on each cell its footprint covers.
    std::map<std::pair<int32_t, int32_t>, size_t> standing( const CombatArmies::Armies & armies )
    {
        std::map<std::pair<int32_t, int32_t>, size_t> cells;
        for ( size_t index = 0; index < armies.figures.size(); ++index ) {
            const Figure & figure = armies.figures[index];
            if ( !CombatMelee::fights( figure ) )
                continue;
            const std::vector<uint8_t> mask = CombatObstacles::footprint( figure.size );
            for ( int32_t i = 0; i < figure.size; ++i )
                for ( int32_t j = 0; j < figure.size; ++j )
                    if ( mask[static_cast<size_t>( i * figure.size + j )] != 0 )
                        cells.emplace( std::make_pair( figure.row + i, figure.col + j ), index );
        }
        return cells;
    }

    // The distance from the centres, 1/16 cell.
    int32_t centreDistance( const int32_t dr, const int32_t dc )
    {
        return static_cast<int32_t>( std::sqrt( static_cast<double>( dr * dr + dc * dc ) ) );
    }
}

namespace CombatMelee
{
    std::vector<std::pair<int32_t, int32_t>> smokeClouds;

    void setSmokeClouds( const std::vector<std::pair<int32_t, int32_t>> & centres )
    {
        smokeClouds = centres;
    }

    // S5: the power a spell effect on the stack was put with (0: none).
    int32_t effectPower( const Figure & figure, const int32_t spell )
    {
        for ( const Figure::SpellEffect & effect : figure.effects )
            if ( effect.spell == spell )
                return effect.power;
        return 0;
    }

    bool hasAbility( const Figure & figure, const char * keyword )
    {
        // FUN_005EDCC0 (the combat creature's, heroes' too) case 0x1B: the Freezing Attack effect (the Cold potion) is freeze - a 30%
        // chance to freeze on a melee hit (COMBAT.md 17a, "The boosts in battle"; 🟡 the case's other effect-given abilities: C15).
        if ( std::strcmp( keyword, "freeze" ) == 0 && figure.hasEffect( CombatEffects::FREEZING_ATTACK ) )
            return true;
        // S5 (COMBAT.md 28i), FUN_005EDCC0's other cases - the abilities spell effects give: chaos / death / life_protection from the Chaos (0x75),
        // Death (0x76) and Life (0x77) Wards, cold / fire_resistance from Cold (0x14) and Fire Resistance (0x28), first_strike from First Strike (0x2D)
        // and Snake Strike (0x8F), long_range and siege_machine from Precision (0x73), magic_immunity from Anti-Magic (3), magic_mirror from Magic
        // Mirror (0x4A), mechanical for an illusion (Create Illusion 0x40, Phantom Image 0x12), undead for the raised (Animate Dead 2, Death Call 0x18).
        static const std::array<std::pair<const char *, std::array<int32_t, 2>>, 15> given{ { { "chaos_protection", { 0x75, -1 } },
                                                                                             { "cold_resistance", { 0x14, -1 } },
                                                                                             { "death_protection", { 0x76, -1 } },
                                                                                             { "fire_resistance", { 0x28, -1 } },
                                                                                             { "first_strike", { 0x2D, 0x8F } },
                                                                                             { "life_protection", { 0x77, -1 } },
                                                                                             { "long_range", { 0x73, -1 } },
                                                                                             { "siege_machine", { 0x73, -1 } },
                                                                                             { "magic_immunity", { 3, -1 } },
                                                                                             { "magic_mirror", { 0x4A, -1 } },
                                                                                             { "mechanical", { 0x40, 0x12 } },
                                                                                             { "undead", { 2, 0x18 } },
                                                                                             { "fire_shield", { 0x2A, -1 } }, // 🟡 the Fire Shield spell, inferred
                                                                                             { "vampire", { 0xB6, -1 } }, // 🟡 Vampiric Touch, inferred
                                                                                             { "flying", { 0x2E, -1 } } } }; // 🟡 Flight's is not in FUN_005EDCC0
        for ( const auto & [name, spells] : given )
            if ( std::strcmp( keyword, name ) == 0 )
                for ( const int32_t spell : spells )
                    if ( spell >= 0 && figure.hasEffect( spell ) )
                        return true;
        // ARTIFACTS.md 8b: the abilities heroes' worn artifacts give it (t_stack +0xA70: a hero's own through FUN_00726870 / FUN_005D0790, the
        // influences through FUN_005D0100 -> FUN_005F12F0), set as the battle starts.
        if ( !figure.stack.artifactAbilities.empty() && figure.stack.artifactAbilities.count( Game::ArtifactEffects::abilityId( keyword ) ) != 0 )
            return true;
        if ( figure.stack.hero ) {
            // K2 (SKILLS.md 9), the t_hero stack interface's +0x68, FUN_00730DC0: its artifacts' abilities first (above), then by its Melee (12)
            // and Archery (13) masteries - normal_melee always; first_strike from Expert Melee, strikes_twice
            // at Grandmaster; ranged with any Archery, siege_machine (full damage behind walls) from Advanced, long_range (no range penalty)
            // from Expert, ranged_first_strike from Master, shoots_twice at Grandmaster.
            const Game::CombatArmy::Stack & hero = figure.stack;
            const std::string name = keyword;
            if ( name == "normal_melee" )
                return true;
            if ( name == "first_strike" )
                return hero.melee > 1;
            if ( name == "strikes_twice" )
                return hero.melee > 3;
            if ( name == "ranged" )
                return hero.archery >= 0;
            if ( name == "siege_machine" )
                return hero.archery > 0;
            if ( name == "long_range" )
                return hero.archery > 1;
            if ( name == "ranged_first_strike" )
                return hero.archery > 2;
            if ( name == "shoots_twice" )
                return hero.archery > 3;
            return false;
        }
        // FUN_005EDCC0, the combat creature's own answer: no_ranged_penalties (the catapult) counts as long_range and
        // siege_machine (C10b; the spell effects' abilities wait for C15).
        const bool viaNoPenalties = std::strcmp( keyword, "long_range" ) == 0 || std::strcmp( keyword, "siege_machine" ) == 0;
        for ( const char * ability : Game::creatureAbilityKeywords( figure.stack.creature ) )
            if ( std::strcmp( ability, keyword ) == 0 || ( viaNoPenalties && std::strcmp( ability, "no_ranged_penalties" ) == 0 ) )
                return true;
        return false;
    }

    int32_t weaponReach( const Figure & figure )
    {
        return hasAbility( figure, "long_weapon" ) ? 6 : 2;
    }

    int32_t attackCount( const Figure & figure, const bool ranged )
    {
        // FUN_005F2160 (the spell effects 0x7A / 0x82 that add strikes wait for C15; extra_melee_attack /
        // extra_ranged_attack belong to no creature of the table).
        int32_t count = 1;
        // S5 (COMBAT.md 28i): Quickness (0x7A) makes it 2, Cat Reflexes (0x82) one more - melee and shots alike.
        if ( figure.hasEffect( 0x7A ) )
            count = 2;
        if ( figure.hasEffect( 0x82 ) )
            ++count;
        if ( hasAbility( figure, ranged ? "shoots_twice" : "strikes_twice" ) )
            ++count;
        if ( ranged && figure.shots < count )
            count = std::max( figure.shots, 1 );
        return count;
    }

    bool numbers( const Figure & figure, Numbers & out )
    {
        if ( figure.stack.hero ) {
            // C11a, COMBAT.md 19: the hero's own numbers (the t_hero vtable at +8, FUN_0072A1F0 / FUN_0072A090 / FUN_0072A130 / FUN_00732090 / FUN_00732060 and
            // the defense multiplier FUN_007368D0), 🟡 without the artifacts' and abilities' terms (C11b).
            const Game::CombatArmy::Stack & hero = figure.stack;
            const int32_t level = std::max( hero.level, 1 );
            out.hitPoints = ( 100 * ( ( level * 100 - 100 ) / 10 + 100 ) ) / 100;
            out.damageLow = 16 + ( 16 * level - 16 ) / 10;
            out.damageHigh = 24 + ( 24 * level - 24 ) / 10;
            static constexpr std::array<double, 6> meleeAdd{ 1.0, 1.5, 2.0, 3.0, 4.0, 4.0 };
            static constexpr std::array<double, 6> rangedAdd{ 0.7, 1.0, 1.5, 2.0, 3.0, 3.0 };
            static constexpr std::array<double, 6> meleeY{ 1.0, 1.5, 2.0, 3.0, 4.0, 6.0 };
            static constexpr std::array<double, 6> rangedY{ 1.0, 1.0, 1.5, 2.0, 2.0, 2.0 };
            static constexpr std::array<double, 6> defenseZ{ 1.0, 1.5, 2.0, 3.0, 4.0, 6.0 };
            const auto at = []( const int32_t mastery ) { return static_cast<size_t>( std::clamp( mastery, -1, 4 ) + 1 ); };
            // I3 (ARTIFACTS.md 5c): the worn artifacts' attack (FUN_007250C0, the melee or ranged byte) and defense (FUN_00725180) in
            // hundredths, their hit points percent (FUN_0072A180) and weapon damage (FUN_00725860, all elements as one - 🟡 the elements'
            // resistances are not traced).
            using namespace Game::ArtifactEffects;
            out.hitPoints = ( ( sum( hero.equipped, HIT_POINTS_PERCENT ) + 100 ) * ( ( level * 100 - 100 ) / 10 + 100 ) ) / 100;
            out.damageLow += weaponDamage( hero.equipped, level, false );
            out.damageHigh += weaponDamage( hero.equipped, level, false );
            out.attack = std::max( 0.5, meleeAdd[at( hero.melee )] + hero.damageBonus * 0.1 + Game::ArtifactEffects::attack( hero.equipped, false ) * 0.01 );
            out.rangedAttack = std::max( 0.5, rangedAdd[at( hero.archery )] + hero.damageBonus * 0.07 + Game::ArtifactEffects::attack( hero.equipped, true ) * 0.01 );
            out.meleeMultiplier = meleeY[at( hero.melee )];
            out.rangedMultiplier = rangedY[at( hero.archery )];
            out.defense = 1.0; // the virtual base's +4 (FUN_0063EAC0): the constant 1
            out.defenseMultiplier = std::max( 0.5, defenseZ[at( hero.toughness )] + hero.defenseBonus * 0.1 + Game::ArtifactEffects::defense( hero.equipped, SELF, false ) * 0.01 );
            out.rangedDefenseMultiplier
                = std::max( 0.5, defenseZ[at( hero.toughness )] + hero.defenseBonus * 0.1 + Game::ArtifactEffects::defense( hero.equipped, SELF, true ) * 0.01 );
            // The same Bless / Curse ends for a hero (the original's dialog shows a blessed hero's 78-117 as 117-117); the hit points and
            // the damage through the effects as a creature's (the same combat creature functions).
            out.hitPoints = CombatEffects::hitPoints( figure, out.hitPoints );
            out.damageLow = CombatEffects::damage( figure, out.damageLow, false );
            out.damageHigh = CombatEffects::damage( figure, out.damageHigh, true );
            if ( figure.hasEffect( CombatEffects::BLESS ) )
                out.damageLow = out.damageHigh;
            else if ( figure.hasEffect( CombatEffects::CURSE ) )
                out.damageHigh = out.damageLow;
            return true;
        }
        const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( figure.stack.creature );
        if ( creature == nullptr )
            return false;
        out.hitPoints = std::max( creature->hitPoints, 1 );
        out.damageLow = std::max( creature->damageLow, 0 );
        out.damageHigh = std::max( creature->damageHigh, out.damageLow );
        out.attack = creature->attack;
        out.defense = creature->defense;
        // COMBAT.md 17a: FUN_005EFEA0's hit points (Health Boost + 25%, ...) and FUN_005EE020's damage ends (Strength + 25%, ...).
        out.hitPoints = std::max( CombatEffects::hitPoints( figure, out.hitPoints ), 1 );
        out.damageLow = CombatEffects::damage( figure, out.damageLow, false );
        out.damageHigh = CombatEffects::damage( figure, out.damageHigh, true );
        // C10e, FUN_005EDFC0 / FUN_005EE110: Bless - the low end is the high; Curse - the high end is the low.
        if ( figure.hasEffect( CombatEffects::BLESS ) )
            out.damageLow = out.damageHigh;
        else if ( figure.hasEffect( CombatEffects::CURSE ) )
            out.damageHigh = out.damageLow;
        return true;
    }

    bool fights( const Figure & figure )
    {
        Numbers ignored;
        return figure.stack.count > 0 && numbers( figure, ignored );
    }

    int32_t totalHitPoints( const Figure & figure )
    {
        Numbers numbers;
        if ( !CombatMelee::numbers( figure, numbers ) )
            return 0;
        return std::max( 0, figure.stack.count * numbers.hitPoints - figure.wounds );
    }

    double factor( const Figure & attacker, const Figure & target, const bool ranged )
    {
        Numbers a, t;
        if ( !numbers( attacker, a ) || !numbers( target, t ) )
            return 1;
        // FUN_0063D680: in melee a shooter without normal_melee has half its attack.
        double attack = ranged && a.rangedAttack > 0 ? a.rangedAttack : !ranged && attacker.stack.ranged && !attacker.stack.hero ? a.attack * 0.5 : a.attack;
        // C10e: the effects on the attack (FUN_005EE170) and on the target's defense multiplier (FUN_005F1ED0).
        attack *= CombatEffects::attackFactor( attacker, ranged );
        // C11b, FUN_005EE170: x (1 + the Offense percent of its hero's army / 100).
        attack *= 1.0 + attacker.stack.attackPercent * 0.01;
        // FUN_00650E30: attack x Y / (Z x D) with Y (vtable +0x28) 1.0 for a creature and Z the defense multiplier
        // (FUN_0063D7B0 / FUN_005F1ED0): x 2 insubstantial, x 2 more against shots when skeletal, x 1.25 defending (14c, 18a);
        // when Y > D the defense counts as at most 1.
        // C11a: a hero's Y and Z come from its skills (COMBAT.md 19).
        const double y = ranged ? a.rangedMultiplier : a.meleeMultiplier;
        // I3: a hero's Z against shots from its worn ranged defense.
        double z = ( target.defending ? 1.25 : 1.0 ) * ( ranged && t.rangedDefenseMultiplier > 0 ? t.rangedDefenseMultiplier : t.defenseMultiplier );
        if ( hasAbility( target, "insubstantial" ) )
            z *= 2;
        if ( ranged && hasAbility( target, "skeletal" ) )
            z *= 2;
        z *= CombatEffects::defenseFactor( target, ranged );
        // C11b, FUN_005F1ED0: x (100 + the Defense percent) / 100.
        z *= ( 100 + target.stack.defensePercent ) / 100.0;
        double defense = t.defense;
        if ( y <= defense )
            attack *= y;
        else
            defense = std::min( defense, 1.0 );
        if ( defense <= 0 )
            return 20;
        return std::clamp( attack / ( z * defense ), 0.05, 20.0 );
    }

    // FUN_0056E680 (COMBAT.md 12f, 30h): the blow is melee_up (7) when a castle wall or the closed gate is on the line between the two
    // centres (FUN_00570350) - when the figure has that art, else melee.
    std::string meleeAction( const Figure & striker, const Figure & victim )
    {
        if ( victim.raised || CombatSiege::wallBetween( striker.positionX() + striker.size * 8, striker.positionY() + striker.size * 8, victim.positionX() + victim.size * 8,
                                       victim.positionY() + victim.size * 8 )
             != 0 ) {
            const AdvActor::Model * actor = striker.stack.figure.empty() ? nullptr : AdvActor::combatModel( striker.stack.figure );
            if ( actor != nullptr && actor->group( "melee_up" ) != nullptr )
                return "melee_up";
        }
        return "melee";
    }

    int32_t modify( const Figure & attacker, const Figure & target, const int32_t damage, const bool ranged, const int32_t moved )
    {
        // FUN_005EE380 (COMBAT.md 12c, 18a), in its order; the spell effects wait for C15.
        double value = damage;
        // 1. charging after more than 500 movement points: x (moved / 35 + 85) / 100.
        if ( !ranged && moved > 500 && hasAbility( attacker, "charging" ) )
            value = static_cast<double>( static_cast<int32_t>( value ) * ( moved / 35 + 85 ) / 100 );
        // 2. against a giant (a level 4 creature, FUN_005F6540): giantslayer, melee / ranged giantslayer x 2.
        if ( const Game::Town::CreatureInfo * info = target.stack.hero ? nullptr : Game::Town::creatureInfoById( target.stack.creature ) ) {
            if ( info->level > 3
                 && ( hasAbility( attacker, "giantslayer" ) || hasAbility( attacker, ranged ? "ranged_giantslayer" : "melee_giantslayer" ) ) )
                value *= 2;
            // S5: else the Slayer spell (0x8C) - its help's 50% more (🟡 FUN_005EE380's factor for it not read).
            else if ( info->level > 3 && attacker.hasEffect( 0x8C ) )
                value *= 1.5;
        }
        // 3. C16b (COMBAT.md 30h): a melee blow across a castle wall or the closed gate (FUN_00570350, centre to centre) - x the castle
        //    level's factor striking out of the castle, / it striking in (FILD, FMUL / FDIVR, __ftol). Shots pass no wall here (FUN_00575FE0).
        if ( !ranged ) {
            const int32_t wall = CombatSiege::wallBetween( attacker.positionX() + attacker.size * 8, attacker.positionY() + attacker.size * 8,
                                                           target.positionX() + target.size * 8, target.positionY() + target.size * 8 );
            if ( wall == 1 )
                value = static_cast<double>( static_cast<int32_t>( static_cast<int32_t>( value ) * CombatSiege::wallFactor() ) );
            else if ( wall == 2 )
                value = static_cast<double>( static_cast<int32_t>( static_cast<int32_t>( value ) / CombatSiege::wallFactor() ) );
        }
        // 4. attack / defense, truncated (__ftol).
        int32_t result = static_cast<int32_t>( factor( attacker, target, ranged ) * static_cast<float>( value ) );
        // 5. the attacker's alignment against the target's protection from it: x 100 / 150.
        if ( !attacker.stack.hero ) {
            std::string alignment = Game::creatureAlignmentName( attacker.stack.creature );
            std::transform( alignment.begin(), alignment.end(), alignment.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            // S5, FUN_005EE380's switch on the attacker's alignment: the Life (0x77), Order (0x79), Death (0x76), Chaos (0x75) and Nature (0x78) Wards
            // protect as the abilities do.
            if ( ( alignment == "life" && hasAbility( target, "life_protection" ) ) || ( alignment == "death" && hasAbility( target, "death_protection" ) )
                 || ( alignment == "chaos" && hasAbility( target, "chaos_protection" ) ) || ( alignment == "order" && target.hasEffect( 0x79 ) )
                 || ( alignment == "nature" && target.hasEffect( 0x78 ) ) )
                result = result * 100 / 150;
        }
        // 6. fire (fire_attack, breath, arc breath; large_area_effect shooting) against fire_resistance, cold_attack against
        //    cold_resistance: halved.
        const bool fire = hasAbility( attacker, "fire_attack" ) || hasAbility( attacker, "breath_attack" ) || hasAbility( attacker, "arc_breath_attack" )
                          || ( ranged && hasAbility( attacker, "large_area_effect" ) );
        if ( fire && hasAbility( target, "fire_resistance" ) )
            result /= 2;
        if ( hasAbility( attacker, "cold_attack" ) && hasAbility( target, "cold_resistance" ) )
            result /= 2;
        // 7. at least 1.
        return std::max( result, 1 );
    }

    std::pair<int32_t, int32_t> estimate( const Figure & attacker, const Figure & target )
    {
        Numbers a;
        if ( !numbers( attacker, a ) )
            return { 0, 0 };
        return { modify( attacker, target, a.damageLow * attacker.stack.count ), modify( attacker, target, a.damageHigh * attacker.stack.count ) };
    }

    int32_t roll( const Figure & attacker, const Figure & target, Battlefield::BattleRandom & random, const bool ranged, const int32_t moved )
    {
        Numbers a;
        if ( !numbers( attacker, a ) )
            return 0;
        // FUN_005EE690: a roll per creature below 10; ten rolls scaled to the count from 10 on.
        const int32_t spread = a.damageHigh - a.damageLow + 1;
        int32_t total = 0;
        const int32_t rolls = std::min( attacker.stack.count, 10 );
        for ( int32_t i = 0; i < rolls; ++i )
            total += random( target.id, attacker.id, 0 ) % spread + a.damageLow;
        if ( attacker.stack.count >= 10 )
            total = attacker.stack.count * total / 10;
        return modify( attacker, target, total, ranged, moved );
    }

    int32_t gateDamage( const Figure & attacker, const int32_t gateX16, const int32_t gateY16, Battlefield::BattleRandom & random, const int32_t moved )
    {
        Numbers a;
        if ( !numbers( attacker, a ) )
            return 0;
        // FUN_005EE690: the gate is no creature - its key in the draws is 0.
        const int32_t spread = a.damageHigh - a.damageLow + 1;
        int32_t total = 0;
        for ( int32_t i = 0; i < std::min( attacker.stack.count, 10 ); ++i )
            total += random( 0, attacker.id, 0 ) % spread + a.damageLow;
        if ( attacker.stack.count >= 10 )
            total = attacker.stack.count * total / 10;
        // FUN_005EE380: 1. charging; 3. the wall on the line - the closed gate itself, struck from outside: / the factor.
        int32_t value = total;
        if ( moved > 500 && hasAbility( attacker, "charging" ) )
            value = value * ( moved / 35 + 85 ) / 100;
        const int32_t wall = CombatSiege::wallBetween( attacker.positionX() + attacker.size * 8, attacker.positionY() + attacker.size * 8, gateX16, gateY16 );
        if ( wall == 1 )
            value = static_cast<int32_t>( value * CombatSiege::wallFactor() );
        else if ( wall == 2 )
            value = static_cast<int32_t>( value / CombatSiege::wallFactor() );
        // 4. FUN_00650E30 with the gate's defense and defense multiplier 1.0 (0x0063D8F0 -> 0x00978E14): its attack (as in factor) when
        //    the melee multiplier is at most 1, else attack / 1; clamped to [0.05, 20], truncated. Steps 2, 5 and 6 find nothing on a gate.
        double attack = attacker.stack.ranged && !attacker.stack.hero ? a.attack * 0.5 : a.attack;
        attack *= CombatEffects::attackFactor( attacker, false );
        attack *= 1.0 + attacker.stack.attackPercent * 0.01;
        if ( a.meleeMultiplier <= 1.0 )
            attack *= a.meleeMultiplier;
        const int32_t result = static_cast<int32_t>( std::clamp( attack, 0.05, 20.0 ) * static_cast<float>( value ) );
        return std::max( result, 1 );
    }

    int32_t angleOf( const int32_t rows, const int32_t columns )
    {
        const int32_t degrees = static_cast<int32_t>( std::atan2( static_cast<double>( columns ), static_cast<double>( -rows ) ) * 180.0 / 3.14159265358979323846 );
        return ( ( 360 - degrees ) % 360 + 360 ) % 360;
    }

    const char * cursorDirection( const int32_t angle )
    {
        // FUN_0055EDB0's sixteen, counter-clockwise from north-east as the angles run (🟡 the array's order).
        static constexpr std::array<const char *, 16> names{ "northeast",     "north_northeast", "north", "north_northwest", "northwest",       "west_northwest",
                                                             "west",          "west_southwest",  "southwest", "south_southwest", "south", "south_southeast",
                                                             "southeast",     "east_southeast",  "east",  "east_northeast" };
        return names[static_cast<size_t>( ( ( angle * 4 + 45 ) / 90 ) & 15 )];
    }

    int32_t facingOf( const int32_t angle )
    {
        // The facings run clockwise from north-east, the angles counter-clockwise.
        const int32_t step = ( ( angle % 360 + 360 ) % 360 + 22 ) / 45 % 8;
        return ( 8 - step ) % 8;
    }

    // C16d, FUN_0050C4E0 (FUN_005F64F0): a stack on a tower is struck at the tower - its place and size (7) stand in for the stack's.
    Figure struckAt( const Figure & target )
    {
        Figure result = target;
        if ( !target.raised )
            return result;
        const int32_t tower = CombatSiege::towerAt( target.row, target.col, target.size );
        const std::vector<std::pair<int32_t, int32_t>> cells = CombatSiege::towerCells( tower );
        if ( cells.empty() )
            return result;
        int32_t r0 = cells.front().first, c0 = cells.front().second, r1 = r0, c1 = c0;
        for ( const auto & [r, c] : cells ) {
            r0 = std::min( r0, r );
            c0 = std::min( c0, c );
            r1 = std::max( r1, r );
            c1 = std::max( c1, c );
        }
        result.row = r0;
        result.col = c0;
        result.size = std::max( r1 - r0, c1 - c0 ) + 1;
        result.x16 = result.y16 = -1;
        return result;
    }

    // Of two places within 12 degrees the one nearer the target goes (🟡 the list taken in angle order).
    std::vector<Place> prune( std::vector<Place> result )
    {
        std::stable_sort( result.begin(), result.end(), []( const Place & a, const Place & b ) { return a.angle < b.angle; } );
        for ( int32_t i = static_cast<int32_t>( result.size() ) - 1, counter = static_cast<int32_t>( result.size() ); i >= 0 && result.size() > 1; --i, --counter ) {
            const int32_t j = counter % static_cast<int32_t>( result.size() );
            if ( i >= static_cast<int32_t>( result.size() ) || i == j )
                continue;
            if ( angleDifference( result[static_cast<size_t>( i )].angle, result[static_cast<size_t>( j )].angle ) < 12 ) {
                const int32_t gone = result[static_cast<size_t>( i )].distance < result[static_cast<size_t>( j )].distance ? i : j;
                result.erase( result.begin() + gone );
            }
        }
        return result;
    }

    std::vector<Place> places( const CombatArmies::Armies & armies, const CombatTurns::Reach & reach, const size_t targetIndex, const bool later )
    {
        std::vector<Place> result;
        if ( reach.figure < 0 || targetIndex >= armies.figures.size() )
            return result;
        const Figure & attacker = armies.figures[static_cast<size_t>( reach.figure )];
        const Figure target = struckAt( armies.figures[targetIndex] );
        // FUN_005EFA30: reach 2, 6 with long_weapon.
        const int32_t reach2 = CombatMelee::weaponReach( attacker );
        const int32_t limit = 16 * reach2 + 8 + 8 * attacker.size + 8 * target.size;
        const auto [targetRow, targetCol] = centre( target );
        for ( int32_t row = target.row - reach2 - attacker.size; row <= target.row + target.size + reach2; ++row )
            for ( int32_t col = target.col - reach2 - attacker.size; col <= target.col + target.size + reach2; ++col ) {
                if ( later ? !reach.reachableLater( row, col ) : !reach.reachable( row, col ) )
                    continue;
                const int32_t dr = targetRow - ( row * 16 + attacker.size * 8 );
                const int32_t dc = targetCol - ( col * 16 + attacker.size * 8 );
                const int32_t distance = static_cast<int32_t>( std::sqrt( static_cast<double>( dr * dr + dc * dc ) ) );
                if ( distance > limit )
                    continue;
                result.push_back( { angleOf( dr, dc ), row, col, distance, reach.cost[static_cast<size_t>( CombatTurns::cellIndex( row, col ) )] } );
            }
        return prune( std::move( result ) );
    }

    std::vector<Place> gatePlaces( const CombatArmies::Armies & armies, const CombatTurns::Reach & reach, const CombatObstacles::Obstacle & gate, const bool later )
    {
        std::vector<Place> result;
        if ( reach.figure < 0 )
            return result;
        const Figure & attacker = armies.figures[static_cast<size_t>( reach.figure )];
        const int32_t reach2 = CombatMelee::weaponReach( attacker );
        const int32_t limit = 16 * reach2 + 8 + 8 * attacker.size;
        const std::vector<std::pair<int32_t, int32_t>> cells = CombatObstacles::cellsOf( gate );
        if ( cells.empty() )
            return result;
        int32_t r0 = cells.front().first, r1 = r0, c0 = cells.front().second, c1 = c0;
        for ( const auto & [r, c] : cells ) {
            r0 = std::min( r0, r ); r1 = std::max( r1, r + 1 );
            c0 = std::min( c0, c ); c1 = std::max( c1, c + 1 );
        }
        for ( int32_t row = r0 - reach2 - attacker.size; row <= r1 + reach2; ++row )
            for ( int32_t col = c0 - reach2 - attacker.size; col <= c1 + reach2; ++col ) {
                if ( later ? !reach.reachableLater( row, col ) : !reach.reachable( row, col ) )
                    continue;
                // 🟡 To the gate's nearest point (the gate's own footprint test, FUN_0050C4E0 with an obstacle, was not followed).
                const int32_t ax = row * 16 + attacker.size * 8, ay = col * 16 + attacker.size * 8;
                const int32_t dr = std::clamp( ax, r0 * 16, r1 * 16 ) - ax, dc = std::clamp( ay, c0 * 16, c1 * 16 ) - ay;
                const int32_t distance = static_cast<int32_t>( std::sqrt( static_cast<double>( dr * dr + dc * dc ) ) );
                if ( distance > limit )
                    continue;
                result.push_back( { angleOf( dr, dc ), row, col, distance, reach.cost[static_cast<size_t>( CombatTurns::cellIndex( row, col ) )] } );
            }
        return prune( std::move( result ) );
    }

    const Place * choose( const std::vector<Place> & places, const Figure & target, const int32_t x16, const int32_t y16 )
    {
        const auto [targetRow, targetCol] = centre( struckAt( target ) );
        return chooseAt( places, targetRow, targetCol, x16, y16 );
    }

    const Place * chooseAt( const std::vector<Place> & places, const int32_t targetRow, const int32_t targetCol, const int32_t x16, const int32_t y16 )
    {
        const int32_t mouse = angleOf( targetRow - x16, targetCol - y16 );
        const Place * best = nullptr;
        int32_t bestDifference = 500;
        for ( const Place & place : places ) {
            const int32_t difference = angleDifference( mouse, place.angle );
            if ( difference < bestDifference ) {
                bestDifference = difference;
                best = &place;
            }
        }
        return best;
    }

    bool retaliates( const Figure & attacker, const Figure & target )
    {
        // FUN_005F2810 (COMBAT.md 18b): not twice before the mark is passed; not against no_retaliation; not when the attacker's
        // long weapon outreaches the target's and the gap between them is more than the target's reach (spells: C15).
        if ( !fights( attacker ) || !fights( target ) || target.retaliated || hasAbility( attacker, "no_retaliation" ) )
            return false;
        // C10c: not under Stun (0x9A).
        if ( target.hasEffect( CombatEffects::STUN ) )
            return false;
        // C10f: not against panic (the bone dragon's Fear) when the Panic spell can touch the target, unless it has death_protection.
        if ( hasAbility( attacker, "panic" ) && CombatEffects::canAffect( target, CombatEffects::PANIC ) && !hasAbility( target, "death_protection" ) )
            return false;
        // S5 (COMBAT.md 28i): nor against an attacker under Aura of Fear (0x24) when its fear effect (0x25) can touch the target, unless death_protection.
        if ( attacker.hasEffect( 0x24 ) && CombatEffects::canAffect( target, 0x25 ) && !hasAbility( target, "death_protection" ) )
            return false;
        const int32_t attackerReach = weaponReach( attacker ), targetReach = weaponReach( target );
        if ( targetReach < attackerReach ) {
            const auto [ar, ac] = centre( attacker );
            const auto [tr, tc] = centre( target );
            const int32_t distance = static_cast<int32_t>( std::sqrt( static_cast<double>( ( ar - tr ) * ( ar - tr ) + ( ac - tc ) * ( ac - tc ) ) ) );
            if ( ( ( distance - 8 * attacker.size - 8 * target.size + 8 ) >> 4 ) > targetReach )
                return false;
        }
        return true;
    }

    bool engaged( const CombatArmies::Armies & armies, const size_t figureIndex )
    {
        const Figure & self = armies.figures[figureIndex];
        // C16d, FUN_005F6910: a stack on a tower (+0x9BC) is never engaged - it shoots whoever stands by.
        if ( self.raised )
            return false;
        const auto [selfRow, selfCol] = centre( self );
        for ( const Figure & other : armies.figures ) {
            // C10c: only an enemy that can act (FUN_005560F0) engages.
            if ( other.side == self.side || !CombatEffects::canAct( other ) )
                continue;
            // FUN_005F6580: near enough to strike without moving (reach 2; 6 with long_weapon) ...
            const int32_t weaponReach = CombatMelee::weaponReach( other );
            const auto [otherRow, otherCol] = centre( other );
            const int32_t dr = selfRow - otherRow, dc = selfCol - otherCol;
            const int32_t distance = static_cast<int32_t>( std::sqrt( static_cast<double>( dr * dr + dc * dc ) ) );
            if ( distance > self.size * 8 + ( other.size + 2 + 2 * weaponReach ) * 8 )
                continue;
            // ... and facing the shooter: within 100 degrees (🟡 the angle conventions taken as the screen's).
            const int32_t towards = angleOf( dr, dc );
            const int32_t facingAngle = ( ( 8 - other.facing ) % 8 ) * 45;
            if ( angleDifference( towards, facingAngle ) * 2 <= 200 )
                return true;
        }
        return false;
    }

    bool canShoot( const CombatArmies::Armies & armies, const size_t figure )
    {
        const Figure & self = armies.figures[figure];
        // C10e: not under Forgetfulness (the spell effect 0x2F of FUN_005708E0).
        return fights( self ) && self.stack.ranged && self.shots > 0 && !self.hasEffect( CombatEffects::FORGETFULNESS ) && !engaged( armies, figure );
    }

    int32_t wallState( const CombatArmies::Armies & armies, const size_t shooterIndex, const int32_t toX16, const int32_t toY16, const int32_t targetIndex,
                       int32_t * firstStack )
    {
        if ( firstStack != nullptr )
            *firstStack = -1;
        // FUN_0056FF60 (COMBAT.md 30i): the cells from the one next to the shooter to the point's, k = n - 1 .. 0 counting from the point
        // (cell = point - d x k / n). The wall part: k of the first wall cell met (`firstWall`) and of the last (`lastWall`); k of the
        // shooter's own last cell (`shooterEdge`) and of each other stack's first (`edge`). At each stack met past a wall - friends passed,
        // unless it is the target - a shot into the castle (the rows falling) is obstructed when that stack is at most 4 cells past the
        // first wall, else blocked; one out of it is blocked when the shooter stands more than 4 cells inside the last wall. A line into
        // the castle that crosses a wall and meets no stack is blocked. 🟡 A stack on a tower (+0x9BC) is not modelled (C16d).
        if ( shooterIndex >= armies.figures.size() )
            return 0;
        const Figure & shooter = armies.figures[shooterIndex];
        const int32_t fromX16 = shooter.positionX() + shooter.size * 8, fromY16 = shooter.positionY() + shooter.size * 8;
        const int32_t dx = toX16 - fromX16, dy = toY16 - fromY16;
        const int32_t n = std::max( std::abs( dx ), std::abs( dy ) ) >> 4;
        const auto covers = []( const Figure & figure, const int32_t r, const int32_t c ) {
            const int32_t i = r - figure.row, j = c - figure.col;
            return i >= 0 && j >= 0 && i < figure.size && j < figure.size && CombatObstacles::footprint( figure.size )[static_cast<size_t>( i * figure.size + j )];
        };
        int32_t state = 0, firstWall = 0, lastWall = 0, shooterEdge = 0, edge = 0;
        bool wallSeen = false;
        int32_t lastStack = -1, hit = -1;
        for ( int32_t k = n - 1; k >= 0; --k ) {
            const int32_t r = ( toX16 - dx * k / n ) >> 4, c = ( toY16 - dy * k / n ) >> 4;
            if ( !CombatObstacles::insideGrid( r, c ) )
                continue;
            if ( CombatSiege::wallAt( r, c ) ) {
                if ( !wallSeen )
                    firstWall = k;
                wallSeen = true;
                lastWall = k;
            }
            int32_t stack = -1;
            for ( size_t i = 0; i < armies.figures.size() && stack < 0; ++i )
                if ( fights( armies.figures[i] ) && covers( armies.figures[i], r, c ) )
                    stack = static_cast<int32_t>( i );
            if ( stack == static_cast<int32_t>( shooterIndex ) ) {
                shooterEdge = k;
                continue;
            }
            if ( stack >= 0 && stack != lastStack ) {
                lastStack = stack;
                edge = k;
            }
            if ( stack < 0 )
                continue;
            const Figure & other = armies.figures[static_cast<size_t>( stack )];
            if ( ( other.side == shooter.side && stack != targetIndex ) || other.hasEffect( CombatEffects::SANCTUARY ) )
                continue;
            if ( wallSeen && !shooter.raised ) { // C16d: a shooter on a tower shoots over the walls
                if ( dx < 0 ) {
                    if ( firstWall - edge > 4 )
                        state = 2;
                    else
                        state = std::max( state, 1 );
                }
                else if ( shooterEdge - lastWall > 4 ) {
                    state = 2;
                    continue;
                }
            }
            // The first stack met is returned; a stack on a tower met later replaces it and makes the line obstructed (C16d).
            if ( hit < 0 || other.raised ) {
                hit = stack;
                if ( other.raised )
                    state = 1;
            }
        }
        if ( firstStack != nullptr )
            *firstStack = hit;
        if ( wallSeen && hit < 0 && dx < 0 )
            return 2;
        return state;
    }

    int32_t shotDivisor( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, const size_t shooterIndex,
                         const size_t targetIndex )
    {
        const Figure & shooter = armies.figures[shooterIndex];
        const Figure & target = armies.figures[targetIndex];
        // C16c (COMBAT.md 30i): FUN_00570960 - a shot the castle walls block cannot be made (0), even by a siege machine.
        // FUN_00570960 calls the walk with no target, so friends are passed and the first other stack on the line must be the target:
        // another enemy (in any battle) stands in the way - no shot.
        int32_t first = -1;
        const int32_t walls = wallState( armies, shooterIndex, target.positionX() + target.size * 8, target.positionY() + target.size * 8, -1, &first );
        if ( walls == 2 || first != static_cast<int32_t>( targetIndex ) )
            return 0;
        const auto [fromRow, fromCol] = centre( shooter );
        const auto [toRow, toCol] = centre( target );
        const int32_t dr = toRow - fromRow, dc = toCol - fromCol;
        // FUN_005F1C20: the gap between the two in cells; FUN_00650DC0: half damage beyond 39 (the abilities' long and
        // short range wait for C10).
        const int32_t distance = static_cast<int32_t>( std::sqrt( static_cast<double>( dr * dr + dc * dc ) ) );
        const int32_t gap = ( distance - 8 * shooter.size - 8 * target.size + 8 ) >> 4;
        // C10a: long_range has no distance penalty, short_range half from 20 cells and a quarter from 40; a siege_machine
        // shoots through obstacles (FUN_00650DC0, 18c).
        int32_t divisor = gap > 39 ? 2 : 1;
        if ( hasAbility( shooter, "long_range" ) )
            divisor = 1;
        else if ( hasAbility( shooter, "short_range" ) )
            divisor = gap < 20 ? 1 : gap < 40 ? 2 : 4;
        // S4e (COMBAT.md 28k): a Smoke cloud (t_summon_smoke, 3 x 3 cells) on the line halves the shot (🟡 a siege machine's too; the cloud's own
        // test not traced - the line's cells inside its square).
        {
            const int32_t lineSteps = std::max( 1, std::max( std::abs( dr ), std::abs( dc ) ) >> 3 );
            bool smoky = false;
            for ( const auto & [cr, cc] : smokeClouds )
                for ( int32_t i = 1; i < lineSteps && !smoky; ++i ) {
                    const int32_t row = ( fromRow + dr * i / lineSteps ) >> 4, col = ( fromCol + dc * i / lineSteps ) >> 4;
                    smoky = std::abs( row - cr ) <= 1 && std::abs( col - cc ) <= 1;
                }
            if ( smoky )
                divisor *= 2;
        }
        if ( hasAbility( shooter, "siege_machine" ) )
            return divisor;
        // C16c: the walls obstruct a shot into the castle at a stack close behind them: x 2 (FUN_00650DC0's obstructed).
        if ( walls == 1 )
            return divisor * 2;
        // FUN_0056FF60: the cells on the line, one a step; one under an obstacle that stops missiles (byte 1 & 0x20;
        // 🟡 taken as the blocking, standing obstacles) halves it again. The castle walls and the gate count only through wallState.
        const int32_t steps = std::max( std::abs( dr ), std::abs( dc ) ) >> 4;
        for ( int32_t i = 1; i < steps; ++i ) {
            const int32_t row = ( fromRow + dr * i / steps ) >> 4, col = ( fromCol + dc * i / steps ) >> 4;
            for ( const CombatObstacles::Obstacle & obstacle : obstacles ) {
                if ( !obstacle.blocking || obstacle.flat )
                    continue;
                if ( obstacle.x16 >= 0 && ( obstacle.type == 36 || obstacle.type == 34 ) )
                    continue;
                const std::vector<std::pair<int32_t, int32_t>> cells = CombatObstacles::cellsOf( obstacle );
                if ( std::find( cells.begin(), cells.end(), std::make_pair( row, col ) ) != cells.end() )
                    return divisor * 2;
            }
        }
        return divisor;
    }

    std::vector<size_t> areaVictims( const CombatArmies::Armies & armies, const size_t attackerIndex, const size_t targetIndex, std::vector<size_t> * resisted )
    {
        std::vector<size_t> result;
        const Figure & attacker = armies.figures[attackerIndex];
        const Figure & target = armies.figures[targetIndex];
        const bool arcBreath = hasAbility( attacker, "arc_breath_attack" );
        const bool hydra = hasAbility( attacker, "hydra_strike" );
        const bool heads = hydra || hasAbility( attacker, "3_headed_attack" );
        const auto [fromRow, fromCol] = centre( attacker );
        const auto [toRow, toCol] = centre( target );
        const auto cells = standing( armies );
        std::set<size_t> listed{ attackerIndex, targetIndex };
        const auto occupant = [&cells]( const int32_t row, const int32_t col ) {
            const auto found = cells.find( { row, col } );
            return found == cells.end() ? int64_t{ -1 } : static_cast<int64_t>( found->second );
        };
        if ( arcBreath || heads ) {
            // FUN_0056D100 -> FUN_0056CDA0: reach = the weapon's + 9 (arc breath) or + 2 (FUN_0056D0B0); the arc FUN_005F0120 - 90,
            // 135 for 3_headed_attack and arc breath, all round for hydra_strike - about the attack's direction rounded to 45
            // degrees (FUN_0051EDD0); the mask FUN_0088AEB0: the disk of diameter n = size + 2 x reach round the attacker.
            const int32_t reach = weaponReach( attacker ) + ( arcBreath ? 9 : 2 );
            const int32_t arc = hydra ? 360 : 135;
            const int32_t direction = ( ( angleOf( toRow - fromRow, toCol - fromCol ) * 2 + 45 ) / 90 & 7 ) * 45;
            const int32_t n = attacker.size + 2 * reach;
            for ( int32_t i = 0; i < n; ++i )
                for ( int32_t j = 0; j < n; ++j ) {
                    const int32_t vr = 2 * i + 1 - n, vc = 2 * j + 1 - n;
                    if ( vr * vr + vc * vc > n * n )
                        continue;
                    if ( arc < 360 && 2 * angleDifference( angleOf( vr, vc ), direction ) > arc )
                        continue;
                    const int64_t found = occupant( attacker.row - reach + i, attacker.col - reach + j );
                    if ( found < 0 || listed.count( static_cast<size_t>( found ) ) != 0 )
                        continue;
                    const Figure & other = armies.figures[static_cast<size_t>( found )];
                    // 3-headed and hydra: enemies only (FUN_0040CEF0; 🟡 berserk's exception waits for C10c); arc breath: friends
                    // too, not fire_resistance. 🟡 Spell effect 0x89 (never hit) waits for C15.
                    if ( heads && other.side == attacker.side )
                        continue;
                    if ( arcBreath && hasAbility( other, "fire_resistance" ) )
                        continue;
                    listed.insert( static_cast<size_t>( found ) );
                    result.push_back( static_cast<size_t>( found ) );
                }
        }
        else if ( hasAbility( attacker, "breath_attack" ) ) {
            // FUN_0056DBF0 -> FUN_0056D620: the line from the attacker through the target, a cell a step along the longer
            // axis, while within (size + 18 + 2 x weapon reach) x 8 sixteenths of the start; anyone met but the two (🟡 from
            // centre to centre - the original walks between the positions FUN_0040F340 gives).
            const int32_t dr = toRow - fromRow, dc = toCol - fromCol;
            const int32_t steps = std::max( std::abs( dr ), std::abs( dc ) );
            const int32_t limit = ( attacker.size + 18 + 2 * weaponReach( attacker ) ) * 8;
            for ( int32_t k = 1; steps > 0; ++k ) {
                const int32_t r = fromRow + static_cast<int32_t>( static_cast<int64_t>( dr ) * 16 * k / steps );
                const int32_t c = fromCol + static_cast<int32_t>( static_cast<int64_t>( dc ) * 16 * k / steps );
                if ( centreDistance( r - fromRow, c - fromCol ) > limit || r < 0 || c < 0 || !CombatObstacles::insideGrid( r >> 4, c >> 4 ) )
                    break;
                const int64_t found = occupant( r >> 4, c >> 4 );
                if ( found < 0 || listed.count( static_cast<size_t>( found ) ) != 0 )
                    continue;
                listed.insert( static_cast<size_t>( found ) );
                // A fire_resistance creature behind takes nothing (combat_action.fire_resistance).
                if ( hasAbility( armies.figures[static_cast<size_t>( found )], "fire_resistance" ) ) {
                    if ( resisted != nullptr )
                        resisted->push_back( static_cast<size_t>( found ) );
                    continue;
                }
                result.push_back( static_cast<size_t>( found ) );
            }
        }
        return result;
    }

    int32_t shotRadius( const Figure & shooter )
    {
        // FUN_005FAE80 (area_effect or large_area_effect), FUN_005768D0's radius by creature.
        if ( !hasAbility( shooter, "area_effect" ) && !hasAbility( shooter, "large_area_effect" ) )
            return 0;
        switch ( shooter.stack.creature ) {
        case 13: // cyclops
        case 69: // gargantuan
            return 0x50;
        case 71: // catapult
            return 0x80;
        default:
            return 0;
        }
    }

    std::vector<size_t> blastVictims( const CombatArmies::Armies & armies, const size_t shooterIndex, const int32_t x16, const int32_t y16 )
    {
        std::vector<size_t> result;
        const Figure & shooter = armies.figures[shooterIndex];
        const int32_t radius = shotRadius( shooter );
        const bool greekFire = shooter.stack.creature == 71;
        for ( size_t index = 0; index < armies.figures.size(); ++index ) {
            const Figure & figure = armies.figures[index];
            // S4c: FUN_005769B0 passes over a stack under Sanctuary (0x89).
            if ( !fights( figure ) || figure.hasEffect( CombatEffects::SANCTUARY ) )
                continue;
            // FUN_005F4540: from the point to the stack's edge. C16c (FUN_005769B0): a blast outside the castle spares the stacks inside it (their
            // anchor row above the front row); one inside reaches every stack in range.
            if ( CombatSiege::inside( figure.positionX() >> 4 ) && !CombatSiege::inside( x16 >> 4 ) )
                continue;
            const auto [row, col] = centre( figure );
            const int32_t distance = centreDistance( row - x16, col - y16 ) - 8 * figure.size;
            if ( greekFire && hasAbility( figure, "fire_resistance" ) && distance >= 1 )
                continue;
            if ( distance < radius )
                result.push_back( index );
        }
        return result;
    }

    std::pair<int32_t, int32_t> shotEstimate( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles,
                                              const size_t shooter, const size_t target )
    {
        Numbers a;
        const Figure & attacker = armies.figures[shooter];
        if ( !numbers( attacker, a ) )
            return { 0, 0 };
        const Figure & victim = armies.figures[target];
        const int32_t divisor = std::max( 1, shotDivisor( armies, obstacles, shooter, target ) );
        return { std::max( 1, modify( attacker, victim, a.damageLow * attacker.stack.count, true ) / divisor ),
                 std::max( 1, modify( attacker, victim, a.damageHigh * attacker.stack.count, true ) / divisor ) };
    }

    Exchange::Animation Exchange::animation( const Figure & figure, const std::string & action, const int32_t facing, const uint32_t start )
    {
        Animation result;
        result.figure = -1;
        result.action = action;
        result.facing = facing;
        result.start = start;
        result.hold = action == "die";
        const AdvActor::Model * actor = figure.stack.figure.empty() ? nullptr : AdvActor::combatModel( figure.stack.figure );
        const AdvActor::ActionGroup * group = actor != nullptr ? actor->group( action ) : nullptr;
        Figure probe = figure;
        probe.action = action;
        probe.facing = facing;
        const AdvObject::Model * model = group != nullptr ? CombatArmies::poseModel( probe ) : nullptr;
        if ( model == nullptr || group == nullptr || model->frameCount() <= 0 ) {
            // No art for it: a short pause in place of the animation.
            result.frames = 1;
            result.frameMs = static_cast<int32_t>( CombatTurns::scaled( 300 ) );
            result.keyFrame = 0;
            result.action = "wait";
            result.hold = false;
            return result;
        }
        result.frames = model->frameCount();
        // FUN_007DCC40: 100000 / (fps x the combat speed %).
        result.frameMs = CombatTurns::frameMs( group->fps );
        result.keyFrame = std::clamp( group->keyFrame, 0, result.frames - 1 );
        return result;
    }

    Exchange::Animation Exchange::blockReaction( const Figure & figure, const int32_t facing, const uint32_t start )
    {
        // 🟡 The block effect's art (spell effect 0xBD, FUN_00575960) comes with C15.
        Animation result = animation( figure, "block", facing, start );
        if ( result.action != "block" )
            result = animation( figure, "flinch", figure.facing, start );
        return result;
    }

    Exchange::Exchange( CombatArmies::Armies & armies, const size_t attackerIndex, const size_t targetIndex, const int32_t activeKey,
                        Battlefield::BattleRandom & random, const uint32_t startMs, const int32_t moved )
        : _attacker( static_cast<int32_t>( attackerIndex ) )
        , _target( static_cast<int32_t>( targetIndex ) )
        , _involved{ static_cast<int32_t>( targetIndex ), static_cast<int32_t>( attackerIndex ) }
        , _random( &random )
        , _moved( moved )
    {
        Figure & attacker = armies.figures[attackerIndex];
        Figure & target = armies.figures[targetIndex];

        // FUN_0056EF40 (COMBAT.md 12e, 18b): whether the target strikes back - its retaliation then spent (FUN_005F6F70),
        // unless it has unlimited_retaliation - and who strikes first: AF the attacker has first_strike and the target not
        // first_strike_immunity, DF the reverse; a target's first strike counts only against an attacker that walked up to
        // it (+0x314, the movement spent, at least 4). AF == DF: both at once; else the first, then the other.
        _activeKey = activeKey;
        // C10d, step 1: the block rolls, the target's then the attacker's (FUN_005F3F20).
        for ( Figure & figure : armies.figures )
            figure.blocked = false;
        CombatEffects::rollBlock( target, random );
        CombatEffects::rollBlock( attacker, random );
        if ( target.blocked || attacker.blocked )
            _log.push_back( std::string( "block roll: " ) + ( target.blocked ? "the target blocks" : "" ) + ( target.blocked && attacker.blocked ? ", " : "" )
                            + ( attacker.blocked ? "the attacker blocks" : "" ) );
        // C10f: the bone dragon's Fear sends the target running once the blows are over (FUN_0056EBC0).
        if ( hasAbility( attacker, "panic" ) )
            _panicked = static_cast<int32_t>( targetIndex );
        const bool retaliation = retaliates( attacker, target );
        // C10c: a target that cannot act (Blind, Frozen) is struck first; it strikes back after if it can by then - a Blind one
        // hit loses its Blind - and only then is its retaliation spent.
        const bool targetCan = CombatEffects::canAct( target );
        if ( retaliation && targetCan && !hasAbility( target, "unlimited_retaliation" ) ) {
            target.retaliated = true;
            target.retaliationMark = activeKey - retaliationRound;
        }
        bool attackerFirst = hasAbility( attacker, "first_strike" ) && !hasAbility( target, "first_strike_immunity" );
        bool targetFirst = hasAbility( target, "first_strike" ) && !hasAbility( attacker, "first_strike_immunity" );
        if ( !attackerFirst && moved < 4 )
            targetFirst = false;
        // C10d: either blocked - the attacker first too.
        if ( !targetCan || target.blocked || attacker.blocked ) {
            attackerFirst = true;
            targetFirst = false;
        }
        const int32_t a = _attacker, t = _target;
        if ( !retaliation )
            _phases.push_back( { false, a, t, false, false } );
        else if ( attackerFirst == targetFirst )
            _phases.push_back( { false, a, t, true, false } );
        else if ( attackerFirst ) {
            _phases.push_back( { false, a, t, false, false } );
            Phase back{ false, t, a, false, true };
            back.mark = !targetCan;
            _phases.push_back( back );
        }
        else {
            _phases.push_back( { false, t, a, false, true } );
            _phases.push_back( { false, a, t, false, false } );
        }
        if ( retaliation )
            _log.push_back( std::string( "the blows: " ) + ( attackerFirst == targetFirst ? "together" : attackerFirst ? "the attacker first" : "the target first" ) );
        // FUN_0056EBC0: the further strikes (strikes_twice), the attacker's alone, while both stand.
        for ( int32_t extra = attackCount( attacker, false ) - 1; extra > 0; --extra )
            _phases.push_back( { false, a, t, false, false } );
        _phaseEnd = startPhase( armies, _phases.front(), startMs );
        _nextPhase = 1;
    }

    int32_t Exchange::takeOrPass( CombatArmies::Armies & armies, Figure & target, int32_t damage )
    {
        // S5 (COMBAT.md 28k), FUN_005ED1D0's absorbing effects: Heavenly Shield (0x10) and Life Drain's extra (0x44) take the damage first, their power
        // spent (gone at 0).
        for ( const int32_t pool : { 0x10, 0x44 } )
            for ( Figure::SpellEffect & effect : target.effects )
                if ( effect.spell == pool && effect.power > 0 && damage > 0 ) {
                    const int32_t absorbed = std::min( effect.power, damage );
                    effect.power -= absorbed;
                    damage -= absorbed;
                    _log.push_back( describe( target ) + ": " + Game::Spells::info( pool ).name + " takes " + std::to_string( absorbed ) );
                }
        target.effects.erase( std::remove_if( target.effects.begin(), target.effects.end(),
                                              []( const Figure::SpellEffect & e ) { return ( e.spell == 0x10 || e.spell == 0x44 ) && e.power <= 0; } ),
                              target.effects.end() );
        // Martyr (t_spell_martyr, 0x4F; the client's effect martyr_client 0xC1 holds the martyr's id): the damage goes to the martyr while it stands
        // (FUN_005F5290 ends the links when it falls).
        for ( const Figure::SpellEffect & effect : target.effects )
            if ( effect.spell == 0xC1 )
                for ( size_t i = 0; i < armies.figures.size(); ++i )
                    if ( armies.figures[i].id == effect.power && &armies.figures[i] != &target && fights( armies.figures[i] ) && armies.figures[i].hasEffect( 0x4F ) ) {
                        involve( static_cast<int32_t>( i ) );
                        _log.push_back( describe( armies.figures[i] ) + " takes " + std::to_string( damage ) + " for " + describe( target ) + " (Martyr)" );
                        const int32_t taken = takeDamage( armies.figures[i], damage );
                        _martyrs.emplace_back( static_cast<int32_t>( i ), taken );
                        return 0;
                    }
        return takeDamage( target, damage );
    }

    void Exchange::painMirror( const Figure & hit, const int32_t hitIndex, const int32_t striker, const int32_t dealt )
    {
        // S5, FUN_005FAFC0: Pain Mirror (0x6A) on the one struck - (half the damage + 1) / 2 back at the striker as the spell's damage (🟡 the cap at
        // the target's hit points read from the help).
        if ( dealt <= 0 || striker < 0 || !hit.hasEffect( 0x6A ) )
            return;
        const int32_t back = std::min( ( dealt + 1 ) / 2, totalHitPoints( hit ) );
        if ( back > 0 )
            _followUps.push_back( { false, hitIndex, striker, false, false, Kind::SPELL_DAMAGE, back, 0x6A } );
    }

    uint32_t Exchange::addImpact( const std::string & resource, const int32_t x16, const int32_t y16, const uint32_t arrives )
    {
        uint32_t end = arrives;
        Effect effect;
        effect.resource = resource;
        effect.start = arrives;
        effect.x16 = x16;
        effect.y16 = y16;
        // 🟡 Which groups heroes4.exe plays is not traced: prewalk, walk and postwalk in turn when the actor has art in walk
        // (the fireball's 5 + 3 + 3 frames, the missiles' flight group), else the first group with art (the puff's
        // cast_spell) - in the first facing that has it.
        const AdvActor::Model * actor = AdvActor::combatModel( effect.resource );
        std::string groups;
        const auto artOf = [&]( const AdvActor::ActionGroup & group, const int32_t facing ) {
            const AdvObject::Model * model = AdvActor::combatObjectModel( effect.resource, group.name, facing );
            return model != nullptr && model->frameCount() > 0 ? model : nullptr;
        };
        if ( actor != nullptr ) {
            for ( const AdvActor::ActionGroup & group : actor->groups )
                for ( int32_t facing = 0; facing < 8; ++facing )
                    if ( const AdvObject::Model * model = artOf( group, facing ) ) {
                        groups += " " + group.name + "/" + std::to_string( facing ) + ":" + std::to_string( model->frameCount() );
                        break;
                    }
            const AdvActor::ActionGroup * walkGroup = actor->group( "walk" );
            for ( int32_t facing = 0; facing < 8 && effect.segments.empty(); ++facing ) {
                if ( walkGroup != nullptr && artOf( *walkGroup, facing ) != nullptr ) {
                    for ( const char * name : { "prewalk", "walk", "postwalk" } )
                        if ( const AdvActor::ActionGroup * group = actor->group( name ) )
                            if ( const AdvObject::Model * model = artOf( *group, facing ) )
                                effect.segments.push_back( { group->name, model->frameCount(), std::max( group->fps, 1 ), CombatTurns::frameMs( group->fps ) } );
                }
                else
                    for ( const AdvActor::ActionGroup & group : actor->groups )
                        if ( const AdvObject::Model * model = artOf( group, facing ); model != nullptr && effect.segments.empty() )
                            effect.segments.push_back( { group.name, model->frameCount(), std::max( group.fps, 1 ), CombatTurns::frameMs( group.fps ) } );
                effect.facing = facing;
            }
        }
        if ( !effect.segments.empty() ) {
            uint32_t length = 0;
            std::string played;
            for ( const Effect::Segment & segment : effect.segments ) {
                length += segment.duration();
                played += " " + segment.group + " " + std::to_string( segment.frames ) + "@" + std::to_string( segment.fps );
            }
            end = std::max( end, arrives + length );
            _effects.push_back( effect );
            _log.push_back( "impact " + effect.resource + ":" + played + " (" + std::to_string( length ) + " ms); with art:" + groups );
        }
        else
            _log.push_back( "no art for " + effect.resource );
        return end;
    }

    uint32_t Exchange::startPhase( CombatArmies::Armies & armies, const Phase & phase, const uint32_t start )
    {
        Figure & striker = armies.figures[static_cast<size_t>( phase.striker )];
        Figure & victim = armies.figures[static_cast<size_t>( phase.victim )];
        const auto [strikerRow, strikerCol] = centre( striker );
        const auto [victimRow, victimCol] = centre( victim );
        const int32_t angle = angleOf( victimRow - strikerRow, victimCol - strikerCol );
        const int32_t strikerFacing = facingOf( angle );
        const int32_t victimFacing = facingOf( angle + 180 );
        Battlefield::BattleRandom & random = *_random;
        uint32_t end = start;
        const auto push = [&]( Animation animation, const int32_t figure ) {
            animation.figure = figure;
            _animations.push_back( animation );
            end = std::max( end, animation.end() );
            return animation;
        };

        if ( phase.kind == Kind::SWING ) {
            // C16b: the swing at the gate; the screen applies the blow at its key frame.
            involve( phase.striker );
            _swingKey = push( animation( striker, phase.action, phase.facing, start ), phase.striker ).key();
            return end;
        }
        if ( phase.kind == Kind::SPELL_DAMAGE ) {
            // C10b, FUN_00552930 (the fire shield) / the Lightning spell cast (FUN_006142C0); C10c the turn's poison (FUN_00567EF0):
            // the spell's name with the source's picture, the damage straight in - no luck, no defense - and the losses at once.
            involve( phase.victim );
            // S6: a missile brings it - the damage lands when it arrives.
            uint32_t hit = start;
            if ( !phase.missile.empty() ) {
                const auto [toX, toY] = centre( victim );
                if ( phase.missileFrom >= 0 ) {
                    const Figure & from = armies.figures[static_cast<size_t>( phase.missileFrom )];
                    const auto [fromX, fromY] = centre( from );
                    hit = launch( phase.missile, fromX, fromY, from.height / 2, toX, toY, victim.height / 2, start );
                }
                else
                    hit = launch( phase.missile, toX - 160, toY - 160, 400, toX, toY, victim.height / 2, start ); // 🟡 the fall's start not traced
            }
            const int32_t dealt = takeOrPass( armies, victim, phase.damage );
            const bool dies = victim.pending > 0 && victim.pending >= totalHitPoints( victim );
            push( animation( victim, dies ? "die" : "flinch", dies && phase.striker != phase.victim ? victimFacing : victim.facing, hit ), phase.victim );
            // 🟡 How long the spell's message and effect last: at least 0.6 s here.
            end = std::max( end, hit + CombatTurns::scaled( 600 ) );
            _notes.push_back( { phase.striker, "=" + Game::Spells::info( phase.spell ).name, start, end } );
            _spellAnims.push_back( { phase.victim, phase.spell, hit } );
            _log.push_back( Game::Spells::info( phase.spell ).name + " of " + describe( striker ) + " on " + describe( victim ) + ": " + std::to_string( dealt )
                            + " damage" );
            return end;
        }
        if ( phase.kind == Kind::KILL ) {
            // C10f: turned to stone (FUN_005532C0, combat_action.stone_gaze) or devoured (FUN_00552490, combat_action.devour) - that
            // many creatures die outright and are lost for good, the deaths' number shown (🟡 the effects' animations: C15).
            involve( phase.victim );
            const int32_t killed = std::min( phase.damage, victim.stack.count );
            victim.stack.count -= killed;
            victim.lostForGood += killed;
            if ( victim.stack.count == 0 )
                victim.wounds = 0;
            push( animation( victim, victim.stack.count == 0 ? "die" : "flinch", victim.stack.count == 0 ? victimFacing : victim.facing, start ), phase.victim );
            end = std::max( end, start + CombatTurns::scaled( 600 ) );
            _notes.push_back( { phase.striker, phase.spell == CombatEffects::STONE_GAZE ? "combat_action.stone_gaze" : "combat_action.devour", start, end } );
            _spellAnims.push_back( { phase.victim, phase.spell, start } );
            Loss loss;
            loss.figure = phase.victim;
            loss.deaths = killed;
            if ( phase.spell == CombatEffects::STONE_GAZE )
                loss.icon = "stoned"; // FUN_00878D90 -> FUN_00566B60(.., 3)
            _losses.push_back( loss );
            _log.push_back( describe( victim ) + ": " + std::to_string( killed ) + ( phase.spell == CombatEffects::STONE_GAZE ? " turned to stone" : " devoured" ) );
            if ( angelReady( victim, killed ) )
                _followUps.push_back( { false, phase.victim, phase.victim, false, false, Kind::ANGEL, killed, CombatEffects::GUARDIAN_ANGEL } );
            // C10d: the last of a phoenix stack turned to stone - the dead of earlier blows may be reborn.
            if ( killed > 0 && rebirthReady( victim ) )
                _followUps.push_back( { false, phase.victim, phase.victim, false, false, Kind::REBIRTH, 0, CombatEffects::REBIRTH } );
            return end;
        }
        if ( phase.kind == Kind::ROBE ) {
            // ARTIFACTS.md 8b, FUN_005F3D20: combat_action.guardian_robe_effect with the stack's picture and the Robe of the Guardian's effect
            // (FUN_00575960(stack, 0xBF)).
            involve( phase.victim );
            end = std::max( end, start + CombatTurns::scaled( 1000 ) );
            _notes.push_back( { phase.victim, "combat_action.guardian_robe_effect", start, end } );
            _spellAnims.push_back( { phase.victim, 0xBF, start } );
            _log.push_back( describe( victim ) + ": the Robe of the Guardian cancels the losses (" + std::to_string( victim.stack.lossesBlocked ) + " left)" );
            return end;
        }
        if ( phase.kind == Kind::RESISTED ) {
            // C10d, FUN_00575DC0: combat_action.magic_resistance with the target's picture (priority 3; 🟡 the Magic Resistance
            // effect's art, C15).
            involve( phase.victim );
            end = std::max( end, start + CombatTurns::scaled( 1000 ) );
            _notes.push_back( { phase.victim, "combat_action.magic_resistance", start, end } );
            _spellAnims.push_back( { phase.victim, 0x4B, start } ); // S6, FUN_00575DC0: FUN_00575960(stack, Magic Resistance) - its art and sound
            _log.push_back( describe( victim ) + " resists " + Game::Spells::info( phase.spell ).name + " (magic resistance "
                            + std::to_string( CombatEffects::magicResistance( victim, phase.spell ) ) + "%)" );
            return end;
        }
        if ( phase.kind == Kind::ANGEL ) {
            // COMBAT.md 17a, FUN_005F4F20: combat_action.guardian_angel_effect with the stack's picture (priority 2), Guardian Angel's art
            // (FUN_005754B0), the creatures back; a stack that had died stands again (FUN_005F4BA0) and its army member loses the effect
            // (FUN_005F5100: member vtable +0xE4(0x35, 0)). 🟡 The number FUN_005F4D60 shows for them is not in.
            involve( phase.victim );
            const bool wasDead = victim.stack.count == 0;
            const int32_t power = [&victim]() {
                for ( const Figure::SpellEffect & effect : victim.effects )
                    if ( effect.spell == CombatEffects::GUARDIAN_ANGEL )
                        return effect.power;
                return 0;
            }();
            const int32_t back = CombatEffects::guardianAngel( victim, phase.damage );
            if ( wasDead ) {
                victim.angelOnMember = -1;
                if ( back > 0 )
                    push( animation( victim, "wait", victim.facing, start ), phase.victim );
            }
            end = std::max( end, start + CombatTurns::scaled( 1000 ) );
            _notes.push_back( { phase.victim, "combat_action.guardian_angel_effect", start, end } );
            _spellAnims.push_back( { phase.victim, CombatEffects::GUARDIAN_ANGEL, start } );
            _log.push_back( describe( victim ) + ": Guardian Angel brings back " + std::to_string( back ) + " of " + std::to_string( phase.damage ) + " (power "
                            + std::to_string( power ) + " -> " + std::to_string( power - back ) + ( wasDead ? ", the stack stands again" : "" ) + ")" );
            return end;
        }
        if ( phase.kind == Kind::HEAL || phase.kind == Kind::REBIRTH || phase.kind == Kind::RAISE ) {
            // C10d: regeneration (FUN_005679F0) takes `damage` off the wounds; Rebirth (FUN_00804020, t_rebirth_spell) spends its
            // cost of the phoenixes' spell points and heals its power - Power x the stack's count at the start (55 x, the 20% of
            // the help) - at most the wounds and the dead (FUN_00803B70), resurrecting as FUN_005F38F0 does (a lone reborn phoenix
            // comes back with 55 hit points). The number "+n" shows (🟡 the spells' art and the revival's animation, C15).
            involve( phase.victim );
            Numbers numbers;
            int32_t healed = 0;
            std::string what;
            if ( phase.kind == Kind::HEAL ) {
                healed = std::min( phase.damage, victim.wounds );
                victim.wounds -= healed;
                // S5: a heal spell (Heal FUN_0061C190: the top creature's wounds) shows its own name and art.
                const bool regenerating = phase.spell == CombatEffects::REGENERATION && phase.striker == phase.victim;
                _notes.push_back( { phase.victim, regenerating ? std::string( "combat_action.regenerate_ability" ) : "=" + Game::Spells::info( phase.spell ).name, start,
                                    start + CombatTurns::scaled( 1000 ) } );
                _spellAnims.push_back( { phase.victim, phase.spell, start } );
                what = regenerating ? " regenerates " : " is healed ";
            }
            else if ( phase.kind == Kind::RAISE && CombatMelee::numbers( victim, numbers ) ) {
                // S5, FUN_00804020 (Resurrection) / FUN_00803B70: the power in hit points - at most the wounds and the dead not lost for good -
                // the wounds first, then whole creatures (FUN_005F38F0); a stack that had died stands again (FUN_005F4BA0).
                const int32_t hp = std::max( numbers.hitPoints, 1 );
                const bool wasDead = victim.stack.count == 0;
                const int32_t room = std::max( 0, victim.startCount - victim.lostForGood - victim.stack.count );
                const int32_t heal = std::min( phase.damage, victim.wounds + hp * room );
                const int32_t raised = std::clamp( ( hp - victim.wounds - 1 + heal ) / hp, 0, room );
                const int32_t rest = std::min( heal - raised * hp, victim.wounds );
                victim.wounds -= rest;
                victim.stack.count += raised;
                healed = rest + raised * hp;
                if ( wasDead && victim.stack.count > 0 )
                    push( animation( victim, "wait", victim.facing, start ), phase.victim );
                _notes.push_back( { phase.striker, "=" + Game::Spells::info( phase.spell ).name, start, start + CombatTurns::scaled( 1000 ) } );
                _spellAnims.push_back( { phase.victim, phase.spell, start } );
                what = " raised: " + std::to_string( raised ) + " back, ";
            }
            else if ( CombatMelee::numbers( victim, numbers ) ) {
                const Game::Spells::Info & rebirth = Game::Spells::info( CombatEffects::REBIRTH );
                victim.spellPoints -= rebirth.cost;
                const int32_t hp = std::max( numbers.hitPoints, 1 );
                const int32_t room = std::max( 0, victim.startCount - victim.lostForGood - victim.stack.count );
                const int32_t heal = std::min( rebirth.powerBase * victim.startCount, victim.wounds + hp * room );
                const int32_t raised = std::clamp( ( hp - victim.wounds - 1 + heal ) / hp, 0, room );
                const int32_t rest = std::min( heal - raised * hp, victim.wounds );
                victim.wounds -= rest;
                victim.stack.count += raised;
                healed = rest + raised * hp;
                // It stands again.
                push( animation( victim, "wait", victim.facing, start ), phase.victim );
                _notes.push_back( { phase.victim, "=" + rebirth.name, start, start + CombatTurns::scaled( 1000 ) } );
                _spellAnims.push_back( { phase.victim, CombatEffects::REBIRTH, start } );
                what = " is reborn: " + std::to_string( raised ) + " back, ";
            }
            end = std::max( end, start + CombatTurns::scaled( 1000 ) );
            if ( healed > 0 ) {
                Loss loss;
                loss.figure = phase.victim;
                loss.healed = healed;
                loss.icon = "heal"; // FUN_005F38F0 / FUN_005679F0: icon 2
                _losses.push_back( loss );
            }
            _log.push_back( describe( victim ) + what + std::to_string( healed ) + " hit points" + ( phase.kind == Kind::REBIRTH
                                                                                                         ? " (" + std::to_string( victim.spellPoints ) + " spell points left)"
                                                                                                         : std::string() ) );
            return end;
        }
        if ( phase.kind == Kind::EFFECT ) {
            // C10c (COMBAT.md 18f): the effect goes on - Stun directly (FUN_00553440), Blind and Frozen as the attacker's cast
            // (FUN_007659E0 / FUN_00575F70) - with "%spell_name"-style combat_action.cause_effect and the attacker's picture.
            // 🟡 The effect's animation (FUN_00575960) comes with the spells' art (C15).
            involve( phase.victim );
            // C10f: a mantis's Bind goes on through its link (FUN_005F4A60).
            if ( phase.spell == CombatEffects::BIND )
                CombatEffects::bind( armies, static_cast<size_t>( phase.striker ), static_cast<size_t>( phase.victim ) );
            else if ( phase.spell == CombatEffects::POISON && phase.damage > 0 ) {
                // ARTIFACTS.md 8b: an artifact's Poison on a strike, with the striker's power (the damage field) - as the Poison spell
                // (t_poison_spell FUN_0061B980): the power less the resistance each turn.
                const int32_t damage = CombatEffects::spellDamage( victim, &striker, phase.damage, CombatEffects::POISON );
                CombatEffects::add( victim, CombatEffects::POISON, phase.victim == _attacker, damage );
                victim.poison = std::max( victim.poison, damage );
            }
            else
                CombatEffects::add( victim, phase.spell, phase.victim == _attacker, phase.damage ); // a strike spell's power (0 for the abilities')
            end = std::max( end, start + CombatTurns::scaled( 1000 ) );
            _notes.push_back( { phase.striker, "cause_effect:" + Game::Spells::info( phase.spell ).name, start, end } );
            _spellAnims.push_back( { phase.victim, phase.spell, start } );
            int32_t turns = 0;
            for ( const Figure::SpellEffect & effect : victim.effects )
                if ( effect.spell == phase.spell )
                    turns = effect.turns;
            _log.push_back( describe( victim ) + " gets " + Game::Spells::info( phase.spell ).name + " from " + describe( striker ) + " (" + std::to_string( turns )
                            + " turns)" );
            return end;
        }

        if ( phase.shot ) {
            // FUN_00575FE0 (ranged): the roll through the ranged modifiers, divided by the penalties (13b); a shot used unless
            // the shooter has unlimited_shots. C10b, FUN_00569310: an area shot lands on the target's centre (🟡 heroes4.exe can
            // also aim it at a cell - the action record type 1, FUN_005694B0) and everyone in its radius gets a roll of his
            // own, with his own divisor.
            const int32_t radius = shotRadius( striker );
            const auto [aimX, aimY] = centre( victim );
            std::vector<size_t> hits{ static_cast<size_t>( phase.victim ) };
            if ( radius > 0 ) {
                hits = blastVictims( armies, static_cast<size_t>( phase.striker ), aimX, aimY );
                // The target's own edge is always within the radius; keep it first.
                hits.erase( std::remove( hits.begin(), hits.end(), static_cast<size_t>( phase.victim ) ), hits.end() );
                hits.insert( hits.begin(), static_cast<size_t>( phase.victim ) );
            }
            std::vector<std::pair<size_t, int32_t>> dealtTo;
            for ( const size_t index : hits ) {
                Figure & hit = armies.figures[index];
                involve( static_cast<int32_t>( index ) );
                const int32_t divisor = shotDivisor( armies, *_obstacles, static_cast<size_t>( phase.striker ), index );
                const auto [low, high] = shotEstimate( armies, *_obstacles, static_cast<size_t>( phase.striker ), index );
                // C10d: each stack the shot reaches rolls its block (FUN_005695B0 / FUN_00569310); blocked, it takes nothing.
                CombatEffects::rollBlock( hit, random );
                // FUN_00575FE0: divided when the divisor is above 1 (a victim the walls hide - 0 - takes it whole).
                const int32_t rolled = std::max( 1, divisor > 1 ? roll( striker, hit, random, true ) / divisor : roll( striker, hit, random, true ) );
                const int32_t dealt = hit.blocked ? 0 : takeOrPass( armies, hit, withLuck( hit, striker, random, rolled ) );
                dealtTo.emplace_back( index, dealt );
                painMirror( hit, static_cast<int32_t>( index ), phase.striker, dealt );
                // C10c: poison and the hit's effects, as in melee (the venom spawn shoots its poison).
                if ( hasAbility( striker, "poison" ) && CombatEffects::canAffect( hit, CombatEffects::POISON ) )
                    hit.pendingPoison += hasAbility( hit, "death_protection" ) ? dealt >> 3 : dealt >> 2;
                _hits.push_back( { phase.striker, static_cast<int32_t>( index ), dealt, true, striker.stack.count } );
                _log.push_back( describe( striker ) + ( index != static_cast<size_t>( phase.victim ) ? " hits " : phase.back ? " shoots back at " : " shoots " )
                                + describe( hit ) + ": " + ( hit.blocked ? std::string( "blocked" ) : std::to_string( dealt ) + " damage" ) + " (" + std::to_string( low ) + "-" + std::to_string( high )
                                + ( divisor > 1 ? ", divided by " + std::to_string( divisor ) : std::string() ) + ")" );
            }
            if ( !hasAbility( striker, "unlimited_shots" ) )
                --striker.shots;
            _log.push_back( std::to_string( striker.shots ) + " shots left" );
            // 🟡 An area shot aims at the ground (FUN_005694B0's point), a single one at half the target's height.
            const uint32_t arrives = shoot( striker, phase.striker, strikerFacing, aimX, aimY, radius > 0 ? 0 : victim.height / 2, start );
            end = std::max( end, arrives );
            if ( radius > 0 ) {
                // FUN_0056AD10: the cyclops' and gargantuan's boulder puff, the catapult's fireball, where it lands.
                end = std::max( end, addImpact( striker.stack.creature == 71 ? "combat_actor.spells.fireball.h4d" : "combat_actor.missile.boulder_puff.h4d", aimX, aimY, arrives ) );
            }
            for ( const auto & [index, dealt] : dealtTo ) {
                Figure & hit = armies.figures[index];
                if ( dealt <= 0 && !hit.blocked )
                    continue;
                const bool dies = hit.pending > 0 && hit.pending >= totalHitPoints( hit );
                const auto [hitRow, hitCol] = centre( hit );
                const int32_t facingShooter = facingOf( angleOf( strikerRow - hitRow, strikerCol - hitCol ) );
                push( hit.blocked ? blockReaction( hit, facingShooter, arrives ) : animation( hit, dies ? "die" : "flinch", dies ? facingShooter : hit.facing, arrives ),
                      static_cast<int32_t>( index ) );
            }
            return end;
        }

        // FUN_0056EF40 -> FUN_0056E680 -> FUN_00575FE0: the blow (and, together, the one back) rolled before anyone dies - the
        // striker's victims first, then the target's.
        // C16b: melee_up when a castle wall is on the line (FUN_00570350).
        const Animation strike = push( animation( striker, meleeAction( striker, victim ), strikerFacing, start ), phase.striker );
        Animation counter;
        if ( phase.together )
            counter = push( animation( victim, meleeAction( victim, striker ), victimFacing, start ), phase.victim );
        meleeBlows( armies, phase.striker, phase.victim, strike, phase.together ? &counter : nullptr, phase.back, end );
        if ( phase.together )
            meleeBlows( armies, phase.victim, phase.striker, counter, &strike, true, end );
        return end;
    }

    void Exchange::involve( const int32_t figure )
    {
        if ( std::find( _involved.begin(), _involved.end(), figure ) == _involved.end() )
            _involved.push_back( figure );
    }

    int32_t Exchange::meleeBlows( CombatArmies::Armies & armies, const int32_t strikerIndex, const int32_t victimIndex, const Animation & strike,
                                  const Animation * ownSwing, const bool back, uint32_t & end )
    {
        Figure & striker = armies.figures[static_cast<size_t>( strikerIndex )];
        Battlefield::BattleRandom & random = *_random;
        // C10b (COMBAT.md 18d): arc breath, 3-headed and hydra strike everyone in their arc, breath the stacks behind.
        std::vector<size_t> resisted;
        std::vector<size_t> hits{ static_cast<size_t>( victimIndex ) };
        for ( const size_t other : areaVictims( armies, static_cast<size_t>( strikerIndex ), static_cast<size_t>( victimIndex ), &resisted ) )
            hits.push_back( other );
        // FUN_00575FE0: the walk's cost counts for the stack acting (battlefield +0x28) only.
        const int32_t moved = strikerIndex == _attacker ? _moved : 0;
        const auto [strikerRow, strikerCol] = centre( striker );
        int32_t mainDealt = 0;
        for ( const size_t index : hits ) {
            Figure & hit = armies.figures[index];
            const bool main = index == static_cast<size_t>( victimIndex );
            involve( static_cast<int32_t>( index ) );
            // C10d: an area's other victims roll their own block (FUN_0056D100); a blocked stack takes nothing - no luck drawn.
            if ( !main )
                CombatEffects::rollBlock( hit, random );
            const auto [low, high] = estimate( striker, hit );
            const int32_t rolled = roll( striker, hit, random, false, moved );
            const int32_t dealt = hit.blocked ? 0 : takeOrPass( armies, hit, withLuck( hit, striker, random, rolled ) );
            if ( main )
                mainDealt = dealt;
            painMirror( hit, static_cast<int32_t>( index ), strikerIndex, dealt );
            _log.push_back( describe( striker ) + ( !main ? " also hits " : back ? " retaliates on " : " attacks " ) + describe( hit ) + ": "
                            + ( hit.blocked ? "blocked" : std::to_string( dealt ) + " damage" ) + " (" + std::to_string( low ) + "-" + std::to_string( high )
                            + ", attack / defense " + std::to_string( factor( striker, hit ) ).substr( 0, 4 ) + ")" );
            // FUN_005F62E0: the victim of a blow dies (facing the striker) when the blow takes all it has, else it flinches - once
            // the blow's key frame is reached and, for one striking back at the same time, its own swing is over. C10d: a blocked
            // stack plays its block, facing the striker (flinch when it has no block art).
            if ( dealt > 0 || hit.blocked ) {
                const auto [hitRow, hitCol] = centre( hit );
                const int32_t facingStriker = facingOf( angleOf( strikerRow - hitRow, strikerCol - hitCol ) );
                const bool dies = hit.pending > 0 && hit.pending >= totalHitPoints( hit );
                const bool swinging = main && ownSwing != nullptr;
                const uint32_t at = std::max( strike.key(), swinging ? ownSwing->end() : 0 );
                Animation reaction = hit.blocked ? blockReaction( hit, facingStriker, at )
                                                 : animation( hit, dies ? "die" : "flinch", dies || swinging ? facingStriker : hit.facing, at );
                reaction.figure = static_cast<int32_t>( index );
                _animations.push_back( reaction );
                end = std::max( end, reaction.end() );
            }
            // FUN_00553440, for every melee hit: an efreet's fire shield burns its striker for a quarter of the damage (rounded
            // up; halved again when the efreet has chaos_protection), unless the Fire Shield spell cannot touch the striker
            // (🟡 taken as magic_immunity or fire_resistance) - before the damage is resolved.
            if ( dealt > 0 && hasAbility( hit, "fire_shield" ) && !hasAbility( striker, "magic_immunity" ) && !hasAbility( striker, "fire_resistance" ) ) {
                int32_t burn = ( dealt + 3 ) >> 2;
                if ( hasAbility( hit, "chaos_protection" ) )
                    burn = ( burn + 1 ) >> 1;
                _followUps.push_back( { false, static_cast<int32_t>( index ), strikerIndex, false, false, Kind::SPELL_DAMAGE, burn, 42 } ); // Fire Shield
            }
            // S5 (COMBAT.md 28i), FUN_00553440: Retribution (0x3B) on the one struck - its power less the striker's resistance (FUN_0040D000) back at the
            // striker when the spell may touch it; Fire Aura (0x2C) on the striker - its power as fire_aura_effect (0x26) damage on the one struck.
            if ( dealt > 0 && hit.hasEffect( 0x3B ) && CombatEffects::canAffect( striker, 0x3B ) )
                if ( const int32_t retribution = CombatEffects::spellDamage( striker, nullptr, effectPower( hit, 0x3B ), 0x3B ); retribution > 0 )
                    _followUps.push_back( { false, static_cast<int32_t>( index ), strikerIndex, false, false, Kind::SPELL_DAMAGE, retribution, 0x3B } );
            if ( striker.hasEffect( 0x2C ) && CombatEffects::canAffect( hit, 0x26 ) )
                if ( const int32_t burn = CombatEffects::spellDamage( hit, nullptr, effectPower( striker, 0x2C ), 0x26 ); burn > 0 )
                    _followUps.push_back( { false, strikerIndex, static_cast<int32_t>( index ), false, false, Kind::SPELL_DAMAGE, burn, 0x2C } );
            // Poison Attack (0x70) on the striker: the Poison spell's effect with its power (half against death_protection, FUN_00553440's first step).
            if ( striker.hasEffect( 0x70 ) && CombatEffects::canAffect( hit, CombatEffects::POISON ) )
                hit.pendingPoison += hasAbility( hit, "death_protection" ) ? effectPower( striker, 0x70 ) >> 1 : effectPower( striker, 0x70 );
            // C10c, FUN_00575FE0: a poisonous striker's hit brings a quarter of its damage as poison (half that against
            // death_protection); the rest of FUN_00553440 runs once the damage is resolved (endPhase).
            if ( hasAbility( striker, "poison" ) && CombatEffects::canAffect( hit, CombatEffects::POISON ) )
                hit.pendingPoison += hasAbility( hit, "death_protection" ) ? dealt >> 3 : dealt >> 2;
            _hits.push_back( { strikerIndex, static_cast<int32_t>( index ), dealt, false, striker.stack.count } );
        }
        // FUN_0056DBF0: a fire_resistance stack behind a breath takes nothing - its message over the blow's.
        for ( const size_t index : resisted ) {
            involve( static_cast<int32_t>( index ) );
            _notes.push_back( { static_cast<int32_t>( index ), "combat_action.fire_resistance", strike.start, strike.end() } );
            _log.push_back( describe( armies.figures[index] ) + " resists the breath" );
        }
        return mainDealt;
    }

    void Exchange::endPhase( CombatArmies::Armies & armies )
    {
        // FUN_005EF290: the losses, once every blow of the phase has landed; the dead stay on die's last frame.
        for ( const int32_t index : _involved ) {
            Figure & figure = armies.figures[static_cast<size_t>( index )];
            const int32_t before = figure.stack.count;
            const int32_t damage = figure.pending;
            const int32_t robeBefore = figure.stack.lossesBlocked;
            const int32_t deaths = resolve( figure );
            if ( figure.stack.lossesBlocked < robeBefore )
                _followUps.push_back( { false, index, index, false, false, Kind::ROBE, 0, 0xBF } );
            if ( damage > 0 )
                _losses.push_back( { index, damage, deaths, figure.luckResult } );
            figure.luckResult = 0;
            if ( deaths > 0 || ( damage > 0 && figure.stack.count == 0 ) )
                _log.push_back( describe( figure ) + ": " + std::to_string( deaths ) + " of " + std::to_string( before ) + " killed"
                                + ( figure.stack.count == 0 ? ", the stack is dead" : "" ) );
            if ( angelReady( figure, deaths ) )
                _followUps.push_back( { false, index, index, false, false, Kind::ANGEL, deaths, CombatEffects::GUARDIAN_ANGEL } );
            // C10d: a phoenix stack that died is reborn.
            if ( before > 0 && rebirthReady( figure ) )
                _followUps.push_back( { false, index, index, false, false, Kind::REBIRTH, 0, CombatEffects::REBIRTH } );
            const Animation * last = nullptr;
            for ( const Animation & animation : _animations )
                if ( animation.figure == index && ( last == nullptr || animation.start >= last->start ) )
                    last = &animation;
            if ( last != nullptr )
                figure.facing = last->facing;
            if ( figure.stack.count == 0 && last != nullptr && last->hold ) {
                figure.action = last->action;
                figure.frame = last->frames - 1;
            }
            else {
                figure.action = "wait";
                figure.frame = -1;
            }
        }
        // C10c, FUN_00553440 once a hit's damage is resolved (COMBAT.md 18f) - only on a victim that lived: stunning (ranged_stun
        // shooting), in melee blinding and freezing, then the lightning (C10b). The effects follow the phase.
        Battlefield::BattleRandom & random = *_random;
        for ( const Hit & hit : _hits ) {
            const Figure & striker = armies.figures[static_cast<size_t>( hit.striker )];
            const Figure & victim = armies.figures[static_cast<size_t>( hit.victim )];
            if ( !fights( victim ) )
                continue;
            const auto effect = [&]( const int32_t spell ) { _followUps.push_back( { false, hit.striker, hit.victim, false, false, Kind::EFFECT, 0, spell } ); };
            // C10e (COMBAT.md 18g): a cast of the striker's (FUN_007659E0 - the immunity and resist roll, then the effect). C10d: a
            // failed resist roll shows combat_action.magic_resistance (FUN_00575DC0).
            const auto holds = [&]( const int32_t spell ) {
                bool resisted = false;
                if ( CombatEffects::takesHold( striker, victim, spell, random, &resisted ) )
                    return true;
                if ( resisted )
                    _followUps.push_back( { false, hit.striker, hit.victim, false, false, Kind::RESISTED, 0, spell } );
                return false;
            };
            const auto cast = [&]( const int32_t spell ) {
                if ( holds( spell ) )
                    effect( spell );
                else
                    _log.push_back( describe( victim ) + " is not touched by " + Game::Spells::info( spell ).name );
            };
            const bool living = !hasAbility( victim, "undead" ) && !hasAbility( victim, "mechanical" ) && !hasAbility( victim, "elemental" );
            // random_curse (FUN_00552CB0): one of nine the target can take and does not have, draw(target, attacker, 0xC) % count.
            if ( hasAbility( striker, "random_curse" ) ) {
                std::vector<int32_t> candidates;
                for ( const int32_t spell : { CombatEffects::MISFORTUNE, CombatEffects::CANCELLATION, CombatEffects::CURSE, CombatEffects::DISRUPTING_RAY,
                                              CombatEffects::FATIGUE, CombatEffects::SORROW, CombatEffects::WEAKNESS, CombatEffects::COWARDICE,
                                              CombatEffects::FORGETFULNESS } )
                    if ( CombatEffects::canAffect( victim, spell ) && !victim.hasEffect( spell ) )
                        candidates.push_back( spell );
                if ( !candidates.empty() ) {
                    const int32_t pick = random( victim.id, striker.id, 0xC ) % static_cast<int32_t>( candidates.size() );
                    _log.push_back( "random curse: " + std::to_string( candidates.size() ) + " to choose from, " + Game::Spells::info( candidates[static_cast<size_t>( pick )] ).name );
                    cast( candidates[static_cast<size_t>( pick )] );
                }
            }
            // C10f, stone gaze (FUN_00553030): per gazer a per-mille chance by the target's level (250 / 100 / 50 / 20) x its resist
            // chance, only when gazers x chance > 499; that many draw(target, gazer, 0x14) % 1000 below it are turned to stone.
            if ( hasAbility( striker, "stone_gaze" ) && CombatEffects::canAffect( victim, CombatEffects::STONE_GAZE ) ) {
                const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( victim.stack.creature );
                static constexpr std::array<int32_t, 5> perMille{ 2, 250, 100, 50, 20 };
                // C10d: x the chance to take hold (FUN_005F2230: 100 - its magic resistance) / 100.
                const int32_t chance = info != nullptr ? perMille[static_cast<size_t>( std::clamp( info->level, 0, 4 ) )]
                                                             * ( 100 - CombatEffects::magicResistance( victim, CombatEffects::STONE_GAZE ) ) / 100
                                                       : 0;
                if ( hit.count * chance > 499 ) {
                    int32_t stoned = 0;
                    for ( int32_t i = 0; i < std::min( hit.count, 100 ); ++i )
                        if ( random( victim.id, striker.id, 0x14 ) % 1000 < chance )
                            ++stoned;
                    if ( hit.count > 100 )
                        stoned = stoned * hit.count / 100;
                    _log.push_back( "stone gaze: " + std::to_string( chance ) + " per mille, " + std::to_string( stoned ) + " turned to stone" );
                    if ( stoned > 0 )
                        _followUps.push_back( { false, hit.striker, hit.victim, false, false, Kind::KILL, stoned, CombatEffects::STONE_GAZE } );
                }
            }
            // ARTIFACTS.md 8b, FUN_005D0C40 from FUN_00553440: a hero's worn artifacts' spells on whom it strikes (kind 49: the Poison Arrow's
            // Poison on a shot, Tynan's Dagger's Sorrow in melee, the bard set's Song of Peace), each cast as the striker's (FUN_007659E0).
            if ( striker.stack.hero )
                for ( const int32_t spell : Game::ArtifactEffects::strikeSpells( striker.stack.equipped, hit.ranged ) ) {
                    const auto power = striker.stack.strikePowers.find( spell );
                    if ( holds( spell ) )
                        _followUps.push_back( { false, hit.striker, hit.victim, false, false, Kind::EFFECT,
                                                power != striker.stack.strikePowers.end() ? power->second : 0, spell } );
                    else
                        _log.push_back( describe( victim ) + " is not touched by " + Game::Spells::info( spell ).name );
                }
            // weakness (any hit, not on undead / mechanical / elemental).
            if ( hasAbility( striker, "weakness" ) && living )
                cast( CombatEffects::WEAKNESS );
            // Stun: not undead, mechanical, elemental; draw(target, attacker, 0x12) % 100 < damage x 100 / (hit points left + damage) - 5.
            if ( hasAbility( striker, hit.ranged ? "ranged_stun" : "stunning" ) && !hasAbility( victim, "undead" ) && !hasAbility( victim, "mechanical" )
                 && !hasAbility( victim, "elemental" ) ) {
                const int32_t roll = random( victim.id, striker.id, 0x12 ) % 100;
                const int32_t chance = hit.damage * 100 / std::max( totalHitPoints( victim ) + hit.damage, 1 ) - 5;
                _log.push_back( "stun roll " + std::to_string( roll ) + " against " + std::to_string( chance ) );
                if ( roll < chance )
                    effect( CombatEffects::STUN );
            }
            if ( !hit.ranged ) {
                // C10e: aging - Aging cast on every melee hit.
                if ( hasAbility( striker, "aging" ) )
                    cast( CombatEffects::AGING );
                // Blinding: draw(target, attacker, 0x16) % 100 < 30, then the Blind cast (immunity, the resist roll).
                if ( hasAbility( striker, "blinding" ) ) {
                    const int32_t roll = random( victim.id, striker.id, 0x16 ) % 100;
                    _log.push_back( "blinding roll " + std::to_string( roll ) + " against 30" );
                    if ( roll < 30 && holds( CombatEffects::BLIND ) )
                        effect( CombatEffects::BLIND );
                }
                // C10e: curse - Curse cast on every melee hit.
                if ( hasAbility( striker, "curse" ) )
                    cast( CombatEffects::CURSE );
                // Freezing (FUN_00554470): Frozen must be able to touch it, draw(target, attacker, 0x13) % 100 < 30, the resist check.
                if ( hasAbility( striker, "freeze" ) && CombatEffects::canAffect( victim, CombatEffects::FROZEN ) ) {
                    const int32_t roll = random( victim.id, striker.id, 0x13 ) % 100;
                    _log.push_back( "freeze roll " + std::to_string( roll ) + " against 30" );
                    if ( roll < 30 && holds( CombatEffects::FROZEN ) )
                        effect( CombatEffects::FROZEN );
                }
                // C10f, devouring: a draw(target, attacker, 0x15) % 10 == 0 per sea monster (100 draws scaled from 101 on), at most
                // (count + 9) / 10 swallowed.
                if ( hasAbility( striker, "devouring" ) ) {
                    int32_t eaten = 0;
                    for ( int32_t i = 0; i < std::min( hit.count, 100 ); ++i )
                        if ( random( victim.id, striker.id, 0x15 ) % 10 == 0 )
                            ++eaten;
                    if ( hit.count > 100 )
                        eaten = eaten * hit.count / 100;
                    eaten = std::min( eaten, ( hit.count + 9 ) / 10 );
                    _log.push_back( "devouring: " + std::to_string( eaten ) + " swallowed" );
                    if ( eaten > 0 )
                        _followUps.push_back( { false, hit.striker, hit.victim, false, false, Kind::KILL, eaten, CombatEffects::DEVOUR } );
                }
                // C10f, hypnotize: draw(target, attacker, 0x17) % 10 < 3 and Charm takes hold - the target fights for the other side
                // for a turn.
                if ( hasAbility( striker, "hypnotize" ) ) {
                    const int32_t roll = random( victim.id, striker.id, 0x17 ) % 10;
                    _log.push_back( "hypnotize roll " + std::to_string( roll ) + " against 3" );
                    if ( roll < 3 && holds( CombatEffects::CHARM ) )
                        effect( CombatEffects::CHARM );
                }
                // C10f, binding: a living mantis binds a target that is not insubstantial.
                if ( hasAbility( striker, "binding" ) && fights( striker ) && !hasAbility( victim, "insubstantial" ) )
                    effect( CombatEffects::BIND );
            }
            // C10b: a thunderbird's lightning, 30 per bird at the hit; C10d: less the victim's magic resistance (FUN_0040D000, 🟡 inferred:
            // the cast through t_damage_spell is not followed).
            if ( hasAbility( striker, "lightning" ) && CombatEffects::canAffect( victim, 69 ) )
                _followUps.push_back( { false, hit.striker, hit.victim, false, false, Kind::SPELL_DAMAGE,
                                      CombatEffects::spellDamage( victim, &striker, 30 * hit.count, 69 ), 69 } );
        }
        // C10f, FUN_005549D0 after every melee hit has had its effects: a vampire heals (damage + 1) / 2 (halved again, rounded up,
        // against death_protection) from a living target, resurrecting up to its starting count (FUN_005F38F0).
        for ( const Hit & hit : _hits ) {
            Figure & striker = armies.figures[static_cast<size_t>( hit.striker )];
            const Figure & victim = armies.figures[static_cast<size_t>( hit.victim )];
            if ( hit.ranged || !fights( striker ) || !hasAbility( striker, "vampire" ) || hasAbility( victim, "undead" ) || hasAbility( victim, "mechanical" )
                 || hasAbility( victim, "elemental" ) || hit.damage <= 0 )
                continue;
            Numbers numbers;
            if ( !CombatMelee::numbers( striker, numbers ) || ( striker.wounds == 0 && striker.stack.count >= striker.startCount ) )
                continue;
            int32_t heal = ( hit.damage + 1 ) >> 1;
            if ( hasAbility( victim, "death_protection" ) )
                heal = ( heal + 1 ) >> 1;
            const int32_t hp = numbers.hitPoints;
            const int32_t room = std::max( 0, striker.startCount - striker.lostForGood - striker.stack.count );
            const int32_t raised = std::clamp( ( hp - striker.wounds - 1 + heal ) / hp, 0, room );
            const int32_t rest = std::min( heal - raised * hp, striker.wounds );
            striker.wounds -= rest;
            striker.stack.count += raised;
            const int32_t healed = rest + raised * hp;
            _log.push_back( describe( striker ) + " drains " + std::to_string( heal ) + ": " + std::to_string( raised ) + " raised, " + std::to_string( healed ) + " healed" );
            if ( healed > 0 ) {
                Loss loss;
                loss.figure = hit.striker;
                loss.healed = healed;
                loss.icon = "heal"; // FUN_005F38F0 / FUN_005679F0: icon 2
                _losses.push_back( loss );
            }
        }
        // C10f: a dead mantis lets go.
        for ( size_t index = 0; index < armies.figures.size(); ++index )
            if ( armies.figures[index].binding >= 0 && !fights( armies.figures[index] ) )
                CombatEffects::release( armies, index );
        _hits.clear();
    }

    uint32_t Exchange::shoot( const Figure & shooter, const int32_t shooterIndex, const int32_t facing, const int32_t toX, const int32_t toY, const int32_t toZ,
                              const uint32_t start )
    {
        // FUN_00568900: the ranged animation (12); the missile leaves at its key frame (FUN_00569F40).
        Animation swing = animation( shooter, "ranged", facing, start );
        swing.figure = shooterIndex;
        _animations.push_back( swing );
        const auto [name, arc] = missileOf( shooter.stack.creature );
        const AdvActor::Model * actor = name.empty() ? nullptr : AdvActor::combatModel( "combat_actor.missile." + name + ".h4d" );
        if ( actor == nullptr ) {
            _log.push_back( "no missile art for creature " + std::to_string( shooter.stack.creature ) + ( name.empty() ? std::string() : " (" + name + ")" ) );
            return swing.key();
        }
        Missile missile;
        missile.resource = "combat_actor.missile." + name + ".h4d";
        missile.start = swing.key();
        std::tie( missile.fromX, missile.fromY ) = centre( shooter );
        missile.toX = toX;
        missile.toY = toY;
        // 🟡 It leaves at half the shooter's height (heroes4.exe: the actor's eight launch points, not read) and aims at
        // half the target's (vtable +0x30 / 2).
        missile.fromZ = shooter.height / 2;
        missile.toZ = toZ;
        missile.facing = facingOf( angleOf( missile.toX - missile.fromX, missile.toY - missile.fromY ) );
        const double length = std::sqrt( static_cast<double>( ( missile.toX - missile.fromX ) * ( missile.toX - missile.fromX )
                                                              + ( missile.toY - missile.fromY ) * ( missile.toY - missile.fromY )
                                                              + ( missile.toZ - missile.fromZ ) * ( missile.toZ - missile.fromZ ) ) );
        // FUN_007A37F0: the header's middle distance (+0x10, FUN_005D55F0) a tick.
        const int32_t step = std::max( actor->walkDistance, 1 );
        missile.ticks = std::max( 1, ( static_cast<int32_t>( length ) + step - 1 ) / step );
        missile.tickMs = static_cast<int32_t>( CombatTurns::scaled( 50 ) );
        missile.arc = arc;
        _missiles.push_back( missile );
        std::string groups;
        for ( const AdvActor::ActionGroup & group : actor->groups )
            groups += " " + group.name;
        _log.push_back( "missile " + name + ( arc ? " (arcing)" : "" ) + ": " + std::to_string( missile.ticks ) + " ticks of " + std::to_string( step )
                        + ", groups" + groups );
        return missile.end();
    }

    std::vector<CombatObstacles::Sprite> Exchange::missiles( const Battlefield::Field & field, const uint32_t timeMs ) const
    {
        std::vector<CombatObstacles::Sprite> result;
        for ( const Missile & missile : _missiles ) {
            if ( timeMs < missile.start || timeMs >= missile.end() )
                continue;
            const AdvActor::Model * actor = AdvActor::combatModel( missile.resource );
            if ( actor == nullptr || actor->groups.empty() )
                continue;
            const AdvActor::ActionGroup * group = actor->group( "walk" ) != nullptr ? actor->group( "walk" ) : &actor->groups.front();
            const AdvObject::Model * model = nullptr;
            for ( const int32_t turn : { 0, 1, -1, 2, -2, 3, -3, 4 } )
                if ( ( model = AdvActor::combatObjectModel( missile.resource, group->name, ( missile.facing + turn + 8 ) % 8 ) ) != nullptr )
                    break;
            if ( model == nullptr )
                continue;
            // FUN_007A3B00: a tick moves it along the line; an arcing one rises at 2 x the ticks and falls 4 a tick.
            const int32_t tick = static_cast<int32_t>( ( timeMs - missile.start ) / static_cast<uint32_t>( missile.tickMs ) );
            const int32_t x16 = missile.fromX + ( missile.toX - missile.fromX ) * tick / missile.ticks;
            const int32_t y16 = missile.fromY + ( missile.toY - missile.fromY ) * tick / missile.ticks;
            int32_t z = missile.fromZ + ( missile.toZ - missile.fromZ ) * tick / missile.ticks;
            if ( missile.arc )
                z += 2 * missile.ticks * tick - 2 * tick * ( tick - 1 );
            const int32_t size = std::max( actor->combatSize, 0 );
            CombatObstacles::Sprite sprite = CombatObstacles::standingAt( field, model, x16 - size * 8, y16 - size * 8, size );
            sprite.y -= z;
            sprite.frame = static_cast<int32_t>( ( timeMs - missile.start ) / static_cast<uint32_t>( CombatTurns::frameMs( group->fps ) ) )
                           % std::max( model->frameCount(), 1 );
            result.push_back( sprite );
        }
        // C10b: the impacts, their first group played once (FUN_005D4230: a frame every 100000 / (fps x combat speed %) ms; the
        // fireball's scale FUN_00564D00 not applied), standing on the point.
        for ( const Effect & effect : _effects ) {
            if ( timeMs < effect.start )
                continue;
            const AdvActor::Model * actor = AdvActor::combatModel( effect.resource );
            if ( actor == nullptr )
                continue;
            // The segment playing.
            uint32_t elapsed = timeMs - effect.start;
            const Effect::Segment * segment = nullptr;
            for ( const Effect::Segment & each : effect.segments ) {
                if ( elapsed < each.duration() ) {
                    segment = &each;
                    break;
                }
                elapsed -= each.duration();
            }
            const AdvObject::Model * model = segment != nullptr ? AdvActor::combatObjectModel( effect.resource, segment->group, effect.facing ) : nullptr;
            if ( model == nullptr )
                continue;
            const int32_t frame = std::min( static_cast<int32_t>( elapsed / static_cast<uint32_t>( segment->frameMs ) ), model->frameCount() - 1 );
            const int32_t size = std::max( actor->combatSize, 0 );
            CombatObstacles::Sprite sprite = CombatObstacles::standingAt( field, model, effect.x16 - size * 8, effect.y16 - size * 8, size );
            sprite.frame = frame;
            result.push_back( sprite );
        }
        return result;
    }

    Exchange::Exchange( CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, const size_t shooterIndex,
                        const size_t targetIndex, const int32_t activeKey, Battlefield::BattleRandom & random, const uint32_t startMs )
        : _attacker( static_cast<int32_t>( shooterIndex ) )
        , _target( static_cast<int32_t>( targetIndex ) )
        , _involved{ static_cast<int32_t>( targetIndex ), static_cast<int32_t>( shooterIndex ) }
        , _random( &random )
        , _obstacles( &obstacles )
    {
        Figure & shooter = armies.figures[shooterIndex];
        Figure & target = armies.figures[targetIndex];
        // FUN_005695B0: the target shoots back when it can and has not retaliated, its retaliation spent unless unlimited_retaliation;
        // shoots_twice adds a shot (FUN_005F2160). K2 (SKILLS.md 9, disassembly 0x00569676-0x00569704): the shot back goes with the
        // shot - both rolled before either's losses (the path to FUN_00568EE0 right after the shooter's FUN_00575FE0) - unless the
        // shooter has ranged_first_strike and the target not (or the target cannot answer, FUN_005560F0): then the shot lands first
        // and the survivors shoot back after (FUN_0057EEA0 -> FUN_00569E80).
        _activeKey = activeKey;
        const bool retaliation = fights( target ) && !target.retaliated && CombatEffects::canAct( target ) && canShoot( armies, targetIndex );
        if ( retaliation && !hasAbility( target, "unlimited_retaliation" ) ) {
            target.retaliated = true;
            target.retaliationMark = activeKey - retaliationRound;
        }
        const bool shooterFirst = hasAbility( shooter, "ranged_first_strike" ) && !hasAbility( target, "ranged_first_strike" );
        const int32_t s = _attacker, t = _target;
        _phases.push_back( { true, s, t, false, false } );
        if ( retaliation ) {
            Phase back{ true, t, s, false, true };
            back.withPrevious = !shooterFirst;
            _phases.push_back( back );
            _log.push_back( std::string( "the shots: " ) + ( shooterFirst ? "the shooter first" : "together" ) );
        }
        for ( int32_t extra = attackCount( shooter, true ) - 1; extra > 0; --extra )
            _phases.push_back( { true, s, t, false, false } );
        _phaseEnd = startPhase( armies, _phases.front(), startMs );
        _nextPhase = 1;
        while ( _nextPhase < _phases.size() && _phases[_nextPhase].withPrevious )
            _phaseEnd = std::max( _phaseEnd, startPhase( armies, _phases[_nextPhase++], startMs ) );
    }

    Exchange::Exchange( CombatArmies::Armies & armies, const size_t figure, const int32_t spell, const int32_t damage, Battlefield::BattleRandom & random,
                        const uint32_t startMs )
        : _attacker( static_cast<int32_t>( figure ) )
        , _target( static_cast<int32_t>( figure ) )
        , _involved{ static_cast<int32_t>( figure ) }
        , _random( &random )
    {
        const int32_t f = _attacker;
        _phases.push_back( { false, f, f, false, false, Kind::SPELL_DAMAGE, damage, spell } );
        _phaseEnd = startPhase( armies, _phases.front(), startMs );
        _nextPhase = 1;
    }

    Exchange Exchange::regenerate( CombatArmies::Armies & armies, const size_t figure, const int32_t healed, Battlefield::BattleRandom & random,
                                   const uint32_t startMs )
    {
        Exchange result;
        result._attacker = result._target = static_cast<int32_t>( figure );
        result._involved = { static_cast<int32_t>( figure ) };
        result._random = &random;
        const int32_t f = result._attacker;
        result._phases.push_back( { false, f, f, false, false, Kind::HEAL, healed, 0x83 } );
        result._phaseEnd = result.startPhase( armies, result._phases.front(), startMs );
        result._nextPhase = 1;
        return result;
    }

    Exchange Exchange::spellHeal( CombatArmies::Armies & armies, const size_t caster, const size_t figure, const int32_t spell, const int32_t hitPoints, const bool raise,
                                  Battlefield::BattleRandom & random, const uint32_t startMs )
    {
        return spellHeals( armies, caster, { { figure, hitPoints, raise } }, spell, random, startMs );
    }

    Exchange Exchange::spellHeals( CombatArmies::Armies & armies, const size_t caster, const std::vector<std::tuple<size_t, int32_t, bool>> & targets, const int32_t spell,
                                   Battlefield::BattleRandom & random, const uint32_t startMs )
    {
        Exchange result;
        if ( targets.empty() )
            return result;
        result._attacker = result._target = static_cast<int32_t>( std::get<0>( targets.front() ) );
        result._random = &random;
        for ( const auto & [figure, hitPoints, raise] : targets ) {
            result.involve( static_cast<int32_t>( figure ) );
            Phase phase{ false, static_cast<int32_t>( caster ), static_cast<int32_t>( figure ), false, false, raise ? Kind::RAISE : Kind::HEAL, hitPoints, spell };
            phase.withPrevious = !result._phases.empty();
            result._phases.push_back( phase );
        }
        result._phaseEnd = result.startPhase( armies, result._phases.front(), startMs );
        result._nextPhase = 1;
        while ( result._nextPhase < result._phases.size() && result._phases[result._nextPhase].withPrevious )
            result._phaseEnd = std::max( result._phaseEnd, result.startPhase( armies, result._phases[result._nextPhase++], startMs ) );
        return result;
    }

    Exchange Exchange::swing( CombatArmies::Armies & armies, const size_t figure, const std::string & action, const int32_t facing,
                              Battlefield::BattleRandom & random, const uint32_t startMs )
    {
        Exchange result;
        result._attacker = result._target = static_cast<int32_t>( figure );
        result._involved = { static_cast<int32_t>( figure ) };
        result._random = &random;
        const int32_t f = result._attacker;
        Phase phase{ false, f, f, false, false, Kind::SWING };
        phase.action = action;
        phase.facing = facing;
        result._phases.push_back( phase );
        result._phaseEnd = result.startPhase( armies, result._phases.front(), startMs );
        result._nextPhase = 1;
        return result;
    }

    uint32_t Exchange::launch( const std::string & name, const int32_t fromX, const int32_t fromY, const int32_t fromZ, const int32_t toX, const int32_t toY,
                               const int32_t toZ, const uint32_t start )
    {
        const std::string resource = name.rfind( "spells.", 0 ) == 0 ? "combat_actor." + name + ".h4d" : "combat_actor.missile." + name + ".h4d";
        const AdvActor::Model * actor = AdvActor::combatModel( resource );
        if ( actor == nullptr ) {
            _log.push_back( "no missile art " + name );
            return start;
        }
        // As a shot's (t_move_missile, FUN_007A37F0): the header's middle distance a tick, a tick every 5000 / the combat speed % ms.
        Missile missile;
        missile.resource = resource;
        missile.start = start;
        missile.fromX = fromX;
        missile.fromY = fromY;
        missile.fromZ = fromZ;
        missile.toX = toX;
        missile.toY = toY;
        missile.toZ = toZ;
        missile.facing = facingOf( angleOf( toX - fromX, toY - fromY ) );
        const double length = std::sqrt( static_cast<double>( ( toX - fromX ) * ( toX - fromX ) + ( toY - fromY ) * ( toY - fromY ) + ( toZ - fromZ ) * ( toZ - fromZ ) ) );
        const int32_t step = std::max( actor->walkDistance, 1 );
        missile.ticks = std::max( 1, ( static_cast<int32_t>( length ) + step - 1 ) / step );
        missile.tickMs = static_cast<int32_t>( CombatTurns::scaled( 50 ) );
        _missiles.push_back( missile );
        _log.push_back( "missile " + name + ": " + std::to_string( missile.ticks ) + " ticks of " + std::to_string( step ) );
        return missile.end();
    }

    Exchange Exchange::spellMissiles( CombatArmies::Armies & armies, const std::vector<std::pair<size_t, int32_t>> & targets, const int32_t spell,
                                      Battlefield::BattleRandom & random, const uint32_t startMs, const std::string & missile, const int32_t source, const bool chain,
                                      const bool together, const bool fromSky )
    {
        Exchange result;
        if ( targets.empty() )
            return result;
        result._attacker = result._target = static_cast<int32_t>( targets.front().first );
        result._random = &random;
        int32_t from = source;
        for ( const auto & [figure, damage] : targets ) {
            const int32_t f = static_cast<int32_t>( figure );
            result.involve( f );
            Phase phase{ false, source >= 0 ? source : f, f, false, false, Kind::SPELL_DAMAGE, damage, spell };
            phase.withPrevious = together && !result._phases.empty();
            phase.missile = missile;
            phase.missileFrom = fromSky ? -1 : from;
            if ( chain )
                from = f; // the next leap starts from this stack
            result._phases.push_back( phase );
        }
        result._phaseEnd = result.startPhase( armies, result._phases.front(), startMs );
        result._nextPhase = 1;
        while ( result._nextPhase < result._phases.size() && result._phases[result._nextPhase].withPrevious )
            result._phaseEnd = std::max( result._phaseEnd, result.startPhase( armies, result._phases[result._nextPhase++], startMs ) );
        return result;
    }

    Exchange Exchange::spellDamages( CombatArmies::Armies & armies, const std::vector<std::pair<size_t, int32_t>> & targets, const int32_t spell,
                                     Battlefield::BattleRandom & random, const uint32_t startMs, const bool together, const std::string & impactArt,
                                     const std::vector<std::pair<int32_t, int32_t>> & impacts )
    {
        Exchange result;
        if ( targets.empty() )
            return result;
        uint32_t impactEnd = startMs;
        for ( const auto & [x16, y16] : impacts )
            impactEnd = std::max( impactEnd, result.addImpact( impactArt, x16, y16, startMs ) );
        result._attacker = result._target = static_cast<int32_t>( targets.front().first );
        result._random = &random;
        for ( const auto & [figure, damage] : targets ) {
            const int32_t f = static_cast<int32_t>( figure );
            result.involve( f );
            Phase phase{ false, f, f, false, false, Kind::SPELL_DAMAGE, damage, spell };
            phase.withPrevious = together && !result._phases.empty();
            result._phases.push_back( phase );
        }
        result._phaseEnd = result.startPhase( armies, result._phases.front(), startMs );
        result._nextPhase = 1;
        while ( result._nextPhase < result._phases.size() && result._phases[result._nextPhase].withPrevious )
            result._phaseEnd = std::max( result._phaseEnd, result.startPhase( armies, result._phases[result._nextPhase++], startMs ) );
        result._phaseEnd = std::max( result._phaseEnd, impactEnd );
        return result;
    }

    bool Exchange::update( CombatArmies::Armies & armies, const uint32_t timeMs )
    {
        if ( _attacker < 0 )
            return false;
        // S6: each animation's sound as it starts (FUN_007DCC40 -> FUN_005ED520); one that is already over is skipped.
        for ( Animation & animation : _animations )
            if ( !animation.sounded && animation.start <= timeMs && animation.figure >= 0 ) {
                animation.sounded = true;
                if ( timeMs < animation.end() )
                    CombatSounds::action( armies.figures[static_cast<size_t>( animation.figure )], animation.action );
            }
        if ( timeMs >= _phaseEnd ) {
            endPhase( armies );
            // C10b: the fire shields and lightning the phase's hits queued (FUN_00575BB0) come next.
            _phases.insert( _phases.begin() + static_cast<std::ptrdiff_t>( _nextPhase ), _followUps.begin(), _followUps.end() );
            _followUps.clear();
            // The next blow, while its striker and its victim stand (a shot needs one left); a fire shield or lightning only needs
            // its victim.
            while ( _nextPhase < _phases.size() ) {
                const Phase phase = _phases[_nextPhase++];
                Figure & striker = armies.figures[static_cast<size_t>( phase.striker )];
                const Figure & victim = armies.figures[static_cast<size_t>( phase.victim )];
                // C10c: a blow (a retaliation, a further strike) needs its striker able to act (FUN_0056F290 / FUN_0056EBC0).
                // C10d: Rebirth is for a stack that has just died.
                if ( ( phase.kind == Kind::BLOW && ( !fights( striker ) || !CombatEffects::canAct( striker ) ) )
                     || ( !fights( victim ) && phase.kind != Kind::REBIRTH && phase.kind != Kind::ANGEL && phase.kind != Kind::RAISE )
                     || ( phase.shot && striker.shots <= 0 ) )
                    continue;
                if ( phase.mark && !hasAbility( striker, "unlimited_retaliation" ) ) {
                    striker.retaliated = true;
                    striker.retaliationMark = _activeKey - retaliationRound;
                }
                _phaseEnd = startPhase( armies, phase, timeMs );
                // S4b: the phases that go with it start now too.
                while ( _nextPhase < _phases.size() && _phases[_nextPhase].withPrevious ) {
                    const Phase together = _phases[_nextPhase++];
                    if ( fights( armies.figures[static_cast<size_t>( together.victim )] ) )
                        _phaseEnd = std::max( _phaseEnd, startPhase( armies, together, timeMs ) );
                }
                return true;
            }
            _attacker = _target = -1;
            return false;
        }
        for ( const int32_t index : _involved ) {
            Figure & figure = armies.figures[static_cast<size_t>( index )];
            const Animation * current = nullptr;
            for ( const Animation & animation : _animations )
                if ( animation.figure == index && animation.start <= timeMs && ( current == nullptr || animation.start >= current->start ) )
                    current = &animation;
            if ( current == nullptr )
                continue;
            figure.facing = current->facing;
            if ( timeMs < current->end() ) {
                figure.action = current->action;
                figure.frame = static_cast<int32_t>( ( timeMs - current->start ) / static_cast<uint32_t>( current->frameMs ) );
            }
            else if ( current->hold ) {
                figure.action = current->action;
                figure.frame = current->frames - 1;
            }
            else {
                figure.action = "wait";
                figure.frame = -1;
            }
        }
        return true;
    }

    bool Exchange::message( const uint32_t timeMs, int32_t & figure, std::string & key ) const
    {
        if ( _attacker < 0 )
            return false;
        // C10b: a priority 2 message (FUN_005D47C0) - fire resistance, a spell's name - wins over the blows'.
        for ( const Note & note : _notes )
            if ( timeMs >= note.start && timeMs < note.end ) {
                figure = note.figure;
                key = note.key;
                return true;
            }
        std::vector<const Animation *> blows;
        for ( const Animation & animation : _animations )
            if ( animation.action == "melee" || animation.action == "melee_up" || animation.action == "ranged" )
                blows.push_back( &animation );
        std::stable_sort( blows.begin(), blows.end(), []( const Animation * a, const Animation * b ) { return a->start < b->start; } );
        uint32_t shownUntil = 0;
        for ( const Animation * blow : blows ) {
            if ( blow->start < shownUntil )
                continue; // rejected: an equal-priority message is showing
            if ( timeMs >= blow->start && timeMs < blow->end() ) {
                figure = blow->figure;
                const bool back = blow->figure != _attacker;
                key = std::string( "combat_action." ) + ( blow->action != "ranged" ? "melee_" : "ranged_" ) + ( back ? "retaliation" : "attack" );
                return true;
            }
            shownUntil = blow->end();
        }
        return false;
    }
}
