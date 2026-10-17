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

#include "combat_ai.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>

#include "combat_effects.h"
#include "combat_turns.h"

namespace
{
    using CombatArmies::Figure;

    int32_t currentDifficulty = 1;

    // Where a stack stands for the zone-of-control test: its anchor, footprint and facing.
    struct Spot
    {
        int32_t row{ 0 };
        int32_t col{ 0 };
        int32_t size{ 2 };
        int32_t facing{ 0 };
    };

    Spot spotOf( const Figure & figure )
    {
        return { figure.row, figure.col, figure.size, figure.facing };
    }

    int32_t angleDifference( const int32_t a, const int32_t b )
    {
        const int32_t d = std::abs( a - b ) % 360;
        return d > 180 ? 360 - d : d;
    }

    // FUN_005F6580 as CombatMelee::engaged takes it (COMBAT.md 13a), with the stacks where the AI puts them: `other` standing at `o`
    // engages a stack at `s` - it can act, is near enough to strike without moving and faces it within 100 degrees.
    bool engagesAt( const Figure & other, const Spot & o, const Spot & s )
    {
        if ( !CombatEffects::canAct( other ) )
            return false;
        const int32_t weaponReach = CombatMelee::weaponReach( other );
        const int32_t dr = ( s.row * 16 + s.size * 8 ) - ( o.row * 16 + o.size * 8 );
        const int32_t dc = ( s.col * 16 + s.size * 8 ) - ( o.col * 16 + o.size * 8 );
        const int32_t distance = static_cast<int32_t>( std::sqrt( static_cast<double>( dr * dr + dc * dc ) ) );
        if ( distance > s.size * 8 + ( o.size + 2 + 2 * weaponReach ) * 8 )
            return false;
        const int32_t facingAngle = ( ( 8 - o.facing ) % 8 ) * 45;
        return angleDifference( CombatMelee::angleOf( dr, dc ), facingAngle ) * 2 <= 200;
    }

    // The damage each stack takes in a simulated exchange (FUN_005F75D0's map), by figure index.
    using Losses = std::map<size_t, int32_t>;

    struct Candidate
    {
        CombatAi::Decision::Kind kind{ CombatAi::Decision::Kind::DEFEND };
        int32_t target{ -1 };
        CombatMelee::Place place;
        int32_t turns{ 1 }; // melee action +0x48
        bool blocked{ false }; // melee action +0x4C: no place to strike the target from
        double score{ 0 };
        double jitter{ 0 };

        double sum() const
        {
            return score + jitter;
        }
    };

    class Ai
    {
    public:
        Ai( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, const size_t acting, Battlefield::BattleRandom & random )
            : _armies( armies )
            , _obstacles( obstacles )
            , _acting( acting )
            , _random( random )
            , _difficulty( currentDifficulty )
        {
            const size_t count = armies.figures.size();
            _reaches.resize( count );
            for ( size_t i = 0; i < count; ++i )
                if ( CombatTurns::alive( armies.figures[i] ) )
                    _reaches[i] = CombatTurns::search( armies, i, obstacles );
            _worth.assign( count, -1.0 );
            _threat.assign( count, { 0.0, 0.0 } );
        }

        CombatAi::Decision decide();

    private:
        const Figure & figure( const size_t i ) const
        {
            return _armies.figures[i];
        }

        bool enemies( const size_t a, const size_t b ) const
        {
            return figure( a ).side != figure( b ).side;
        }

        static bool numbers( const Figure & f, CombatMelee::Numbers & n )
        {
            return CombatMelee::numbers( f, n ) && f.stack.count > 0;
        }

    public:
        // vtable +0x44 (FUN_0063D680): its attack - a hero's ranged one when shooting; a shooter's halved in melee.
        static double attackOf( const Figure & f, const bool ranged )
        {
            CombatMelee::Numbers n;
            if ( !CombatMelee::numbers( f, n ) )
                return 0;
            if ( ranged )
                return n.rangedAttack > 0 ? n.rangedAttack : n.attack;
            return f.stack.ranged && !f.stack.hero ? n.attack * 0.5 : n.attack;
        }

        static double averageDamage( const Figure & f )
        {
            CombatMelee::Numbers n;
            if ( !CombatMelee::numbers( f, n ) )
                return 0;
            return ( n.damageLow + n.damageHigh ) * 0.5;
        }

    private:
        // The movement points' turns to a place costing `cost` (FUN_0050E640: (cost - 1) / move + 1, at least 1).
        int32_t turnsFor( const size_t i, const uint32_t cost ) const
        {
            const int32_t movement = std::max( _reaches[i].movement, 1 );
            return std::max( 1, ( static_cast<int32_t>( cost ) - 1 ) / movement + 1 );
        }

        // FUN_0050BE10 / FUN_0055E1B0: the cheapest place `i` can ever strike `target` from; false when there is none.
        bool cheapestPlace( const size_t i, const size_t target, CombatMelee::Place & place ) const
        {
            if ( _reaches[i].figure < 0 )
                return false;
            const std::vector<CombatMelee::Place> places = CombatMelee::places( _armies, _reaches[i], target, true );
            if ( places.empty() )
                return false;
            place = *std::min_element( places.begin(), places.end(), []( const CombatMelee::Place & a, const CombatMelee::Place & b ) { return a.cost < b.cost; } );
            return true;
        }

        // FUN_005EC030 + FUN_0050E640: the turns to the nearest enemy it can strike (5 with none).
        int32_t nearestTurns( const size_t i ) const
        {
            int32_t best = -1;
            for ( size_t e = 0; e < _armies.figures.size(); ++e ) {
                if ( !enemies( i, e ) || !CombatTurns::alive( figure( e ) ) )
                    continue;
                CombatMelee::Place place;
                if ( !cheapestPlace( i, e, place ) )
                    continue;
                const int32_t turns = turnsFor( i, place.cost );
                if ( best < 0 || turns < best )
                    best = turns;
                if ( best == 1 )
                    break;
            }
            return best < 0 ? 5 : best;
        }

        // FUN_005EC110 🟡: 1 / the smallest divisor of a shot at an enemy (the original also weighs the target's defenses).
        double shotFactor( const size_t i ) const
        {
            int32_t least = 0;
            for ( size_t e = 0; e < _armies.figures.size(); ++e )
                if ( enemies( i, e ) && CombatTurns::alive( figure( e ) ) ) {
                    const int32_t divisor = std::max( 1, CombatMelee::shotDivisor( _armies, _obstacles, i, e ) );
                    if ( least == 0 || divisor < least )
                        least = divisor;
                }
            return least > 0 ? 1.0 / least : 0.0;
        }

        // AI.md 3g: what one hit point of the stack is worth - the biggest of its melee, ranged, spell and aura values
        // (FUN_005EC320 / FUN_005EC470 / FUN_005ECE10 / FUN_005ECF50), each per hit point.
        double worth( const size_t i )
        {
            if ( _worth[i] >= 0 )
                return _worth[i];
            const Figure & f = figure( i );
            CombatMelee::Numbers n;
            double result = 0;
            if ( numbers( f, n ) ) {
                const double average = averageDamage( f );
                const double hp = std::max( n.hitPoints, 1 );
                // A hero of a human side on the easiest difficulty is worth half (FUN_0057BA40 == 0, FUN_00573790 false).
                const double easyHero = f.stack.hero && _difficulty == 0 && !_armies.sides[static_cast<size_t>( f.side )].computer ? 0.5 : 1.0;
                const double melee
                    = attackOf( f, false ) * ( CombatMelee::attackCount( f, false ) + 1 ) * ( 1.0 / nearestTurns( i ) ) * average * 0.5 / hp * easyHero;
                double ranged = 0;
                if ( CombatMelee::canShoot( _armies, i ) )
                    ranged = attackOf( f, true ) * ( CombatMelee::attackCount( f, true ) + 1 ) * shotFactor( i ) * average * 0.5 / hp * easyHero;
                // 🟡 The spell value (FUN_005ECE10: the best spell it knows) and the aura value (FUN_005ECF50: the effects it gives
                // its side) wait for the creatures' spells (S7) and the AI's spells (S8).
                result = std::max( { 0.0, melee, ranged } );
            }
            _worth[i] = result;
            return result;
        }

        // AI.md 3g, FUN_005ED1D0: what `damage` to the stack is worth.
        double value( const size_t i, const int32_t damage )
        {
            if ( damage <= 0 )
                return 0;
            const Figure & f = figure( i );
            CombatMelee::Numbers n;
            if ( !numbers( f, n ) )
                return 0;
            const int32_t hp = std::max( n.hitPoints, 1 );
            // 🟡 The absorbing spell effects 0x10 / 0x44 and 0x35's saved creatures are not taken off.
            const int32_t total = damage + f.wounds;
            const int32_t kills = std::min( total / hp, f.stack.count );
            double v = damage * 0.75 + ( total - kills * hp ) * 0.25 + kills * hp * 0.5;
            v *= worth( i );
            if ( f.hasEffect( CombatEffects::HYPNOTIZE ) || f.hasEffect( CombatEffects::CHARM ) || f.hasEffect( CombatEffects::BERSERK ) )
                v *= 0.5;
            return v;
        }

        // FUN_005EE850: the creatures left after `damage`.
        int32_t countAfter( const size_t i, const int32_t damage ) const
        {
            const Figure & f = figure( i );
            CombatMelee::Numbers n;
            if ( !numbers( f, n ) )
                return 0;
            if ( damage < 1 )
                return f.stack.count;
            const int32_t killed = ( f.wounds + damage ) / std::max( n.hitPoints, 1 );
            return std::max( 0, f.stack.count - std::max( killed, 0 ) );
        }

        // FUN_005EFA80: what being free to shoot is worth to a shooter that takes `damage` - its ranged against its melee strength.
        double freeWorth( const size_t i, const int32_t damage = 0 ) const
        {
            const Figure & f = figure( i );
            if ( !f.stack.ranged || f.shots <= 0 || damage >= CombatMelee::totalHitPoints( f ) )
                return 0;
            const double average = averageDamage( f );
            const double ranged = ( CombatMelee::attackCount( f, true ) + 1 ) * attackOf( f, true ) * average * 0.5;
            const double melee = ( CombatMelee::attackCount( f, false ) + 1 ) * attackOf( f, false ) * average * 0.5;
            if ( ranged < melee )
                return 0;
            return ( ranged - melee ) * countAfter( i, damage );
        }

        // FUN_0050CE70: the enemies engaging `i` where it stands.
        std::vector<size_t> engagers( const size_t i ) const
        {
            std::vector<size_t> result;
            for ( size_t j = 0; j < _armies.figures.size(); ++j )
                if ( enemies( i, j ) && CombatTurns::alive( figure( j ) ) && engagesAt( figure( j ), spotOf( figure( j ) ), spotOf( figure( i ) ) ) )
                    result.push_back( j );
            return result;
        }

        // FUN_0050CCD0 / FUN_005F67D0: the enemies `i` engages standing at `at`.
        std::vector<size_t> engagedBy( const size_t i, const Spot & at ) const
        {
            std::vector<size_t> result;
            for ( size_t j = 0; j < _armies.figures.size(); ++j )
                if ( enemies( i, j ) && CombatTurns::alive( figure( j ) ) && engagesAt( figure( i ), at, spotOf( figure( j ) ) ) )
                    result.push_back( j );
            return result;
        }

        // Whether nobody but `by` engages `j` now (FUN_005E4640's test).
        bool onlyEngager( const size_t j, const size_t by ) const
        {
            for ( const size_t k : engagers( j ) )
                if ( k != by )
                    return false;
            return true;
        }

        // FUN_005E4640: the free-to-shoot worth of the stacks in `list` nobody but `by` engages.
        double blockedOnlyBy( const std::vector<size_t> & list, const size_t by ) const
        {
            double sum = 0;
            for ( const size_t j : list )
                if ( onlyEngager( j, by ) )
                    sum += freeWorth( j );
            return sum;
        }

        // FUN_005E4560: what the stack's place is worth for shooting - the enemy shooters only it engages, less its own shooting
        // when it is engaged.
        double blocking( const size_t i ) const
        {
            double sum = blockedOnlyBy( engagedBy( i, spotOf( figure( i ) ) ), i );
            const double own = freeWorth( i );
            if ( own > 0 && !engagers( i ).empty() )
                sum -= own;
            return sum;
        }

        // FUN_005E13F0: what `damage` to `i` frees of the enemy shooters it engages - each one's free worth times the share of its
        // engagers' hit points the damage takes away.
        double freeing( const int32_t damage, const size_t i ) const
        {
            double sum = 0;
            const int32_t own = CombatMelee::totalHitPoints( figure( i ) );
            for ( const size_t j : engagedBy( i, spotOf( figure( i ) ) ) ) {
                const double worthFree = freeWorth( j );
                if ( worthFree <= 0 )
                    continue;
                int32_t others = 0;
                for ( const size_t k : engagers( j ) )
                    if ( k != i )
                        others += CombatMelee::totalHitPoints( figure( k ) );
                const int32_t all = others + own;
                if ( all <= 0 )
                    continue;
                const int32_t remaining = others + ( damage < own ? own - damage : 0 );
                sum += ( 1.0 - static_cast<double>( remaining ) / all ) * worthFree;
            }
            return sum;
        }

        // The simulated stacks: hurt one (its count and the top creature's wounds), noting the damage.
        static void hurt( CombatArmies::Armies & sim, const size_t i, const int32_t damage, Losses & losses )
        {
            Figure & f = sim.figures[i];
            CombatMelee::Numbers n;
            if ( damage <= 0 || !numbers( f, n ) )
                return;
            losses[i] += damage;
            const int32_t hp = std::max( n.hitPoints, 1 );
            const int32_t total = std::max( 0, f.stack.count * hp - f.wounds );
            const int32_t left = std::max( 0, total - damage );
            f.stack.count = ( left + hp - 1 ) / hp;
            f.wounds = f.stack.count * hp - left;
        }

        // FUN_005EEBF0's expectation: the average of the blow's least and most (charging after `moved`).
        static int32_t meleeDamage( const CombatArmies::Armies & sim, const size_t a, const size_t t, const int32_t moved )
        {
            const Figure & attacker = sim.figures[a];
            const Figure & target = sim.figures[t];
            CombatMelee::Numbers n;
            if ( !numbers( attacker, n ) || !CombatTurns::alive( target ) )
                return 0;
            const int32_t low = CombatMelee::modify( attacker, target, n.damageLow * attacker.stack.count, false, moved );
            const int32_t high = CombatMelee::modify( attacker, target, n.damageHigh * attacker.stack.count, false, moved );
            return ( low + high ) / 2;
        }

        // One strike - the target and whoever else its area takes (C10b), each from the state before it.
        static void strike( CombatArmies::Armies & sim, const size_t a, const size_t t, const int32_t moved, Losses & losses )
        {
            if ( !CombatTurns::alive( sim.figures[a] ) || !CombatTurns::alive( sim.figures[t] ) )
                return;
            std::vector<std::pair<size_t, int32_t>> blows{ { t, meleeDamage( sim, a, t, moved ) } };
            for ( const size_t v : CombatMelee::areaVictims( sim, a, t ) )
                blows.emplace_back( v, meleeDamage( sim, a, v, moved ) );
            for ( const auto & [victim, damage] : blows )
                hurt( sim, victim, damage, losses );
        }

        // FUN_005F78C0 / FUN_005F75D0: `a` (in `sim`, already at its place) strikes `t` after `moved` points, `t` striking back when
        // `retaliates` - first strike (0x17, not against 0x18) puts one blow first, else they land together - then its other strikes.
        static Losses exchange( CombatArmies::Armies & sim, const size_t a, const size_t t, const int32_t moved, const bool retaliates )
        {
            Losses losses;
            int32_t strikes = CombatMelee::attackCount( sim.figures[a], false );
            if ( retaliates ) {
                --strikes;
                const Figure & attacker = sim.figures[a];
                const Figure & target = sim.figures[t];
                const bool attackerFirst = CombatMelee::hasAbility( attacker, "first_strike" ) && !CombatMelee::hasAbility( target, "first_strike_immunity" );
                const bool targetFirst = CombatMelee::hasAbility( target, "first_strike" ) && !CombatMelee::hasAbility( attacker, "first_strike_immunity" );
                if ( attackerFirst == targetFirst ) {
                    const int32_t back = meleeDamage( sim, t, a, 0 );
                    strike( sim, a, t, moved, losses );
                    hurt( sim, a, back, losses );
                }
                else if ( attackerFirst ) {
                    strike( sim, a, t, moved, losses );
                    if ( CombatTurns::alive( sim.figures[t] ) )
                        hurt( sim, a, meleeDamage( sim, t, a, 0 ), losses );
                }
                else {
                    hurt( sim, a, meleeDamage( sim, t, a, 0 ), losses );
                    strike( sim, a, t, moved, losses );
                }
            }
            for ( ; strikes > 0; --strikes )
                strike( sim, a, t, moved, losses );
            return losses;
        }

        static int32_t shotDamage( const CombatArmies::Armies & sim, const std::vector<CombatObstacles::Obstacle> & obstacles, const size_t s, const size_t t )
        {
            if ( !CombatTurns::alive( sim.figures[s] ) || !CombatTurns::alive( sim.figures[t] ) )
                return 0;
            const auto [low, high] = CombatMelee::shotEstimate( sim, obstacles, s, t );
            return ( low + high ) / 2;
        }

        // FUN_005F79A0: `s` shoots `t` (its strike count, FUN_005F2160(1)); a target that can shoot back does so after the first shot
        // (above the easiest difficulty).
        Losses shots( const size_t s, const size_t t ) const
        {
            CombatArmies::Armies sim = _armies;
            Losses losses;
            int32_t count = CombatMelee::attackCount( sim.figures[s], true );
            const bool back = _difficulty > 0 && !sim.figures[t].retaliated && CombatMelee::canShoot( sim, t );
            if ( back ) {
                hurt( sim, t, shotDamage( sim, _obstacles, s, t ), losses );
                if ( CombatTurns::alive( sim.figures[t] ) )
                    hurt( sim, s, shotDamage( sim, _obstacles, t, s ), losses );
                --count;
            }
            for ( ; count > 0; --count )
                hurt( sim, t, shotDamage( sim, _obstacles, s, t ), losses );
            return losses;
        }

        // AI.md 3i, FUN_0050E6E0 / FUN_0050E730: the most damage value an enemy is expected to do to `i` next turn - in melee (kind 0)
        // or shooting (1). Each enemy that can act is taken to hit one of its nearest targets; its smallest value over them goes to
        // each of them.
        double threatOn( const size_t i, const int32_t kind )
        {
            if ( _difficulty <= 0 )
                return 0;
            const int32_t side = figure( i ).side;
            if ( !_threatDone[static_cast<size_t>( side )][static_cast<size_t>( kind )] ) {
                _threatDone[static_cast<size_t>( side )][static_cast<size_t>( kind )] = true;
                for ( size_t j = 0; j < _armies.figures.size(); ++j )
                    if ( figure( j ).side == side )
                        _threat[j][static_cast<size_t>( kind )] = 0;
                for ( size_t e = 0; e < _armies.figures.size(); ++e ) {
                    const Figure & enemy = figure( e );
                    if ( enemy.side == side || e == _acting || !CombatTurns::alive( enemy ) || CombatEffects::lostTurn( enemy ) >= 0
                         || enemy.hasEffect( CombatEffects::FROZEN ) || enemy.hasEffect( CombatEffects::SONG_OF_PEACE ) )
                        continue;
                    std::vector<size_t> targets;
                    double least = 0;
                    if ( kind == 0 ) {
                        if ( CombatMelee::canShoot( _armies, e ) )
                            continue;
                        int32_t fewest = -1;
                        std::vector<std::pair<size_t, CombatMelee::Place>> nearest;
                        for ( size_t t = 0; t < _armies.figures.size(); ++t ) {
                            if ( figure( t ).side != side || !CombatTurns::alive( figure( t ) ) )
                                continue;
                            CombatMelee::Place place;
                            if ( !cheapestPlace( e, t, place ) )
                                continue;
                            const int32_t turns = turnsFor( e, place.cost );
                            if ( fewest < 0 || turns < fewest ) {
                                fewest = turns;
                                nearest.clear();
                            }
                            if ( turns == fewest )
                                nearest.emplace_back( t, place );
                        }
                        for ( const auto & [t, place] : nearest ) {
                            CombatArmies::Armies sim = _armies;
                            Figure & mover = sim.figures[e];
                            mover.row = place.row;
                            mover.col = place.col;
                            mover.facing = CombatMelee::facingOf( place.angle );
                            const int32_t moved = static_cast<int32_t>( std::min<uint32_t>( place.cost, static_cast<uint32_t>( std::max( _reaches[e].movement, 0 ) ) ) );
                            const Losses losses = exchange( sim, e, t, moved, CombatMelee::retaliates( figure( e ), figure( t ) ) );
                            const auto found = losses.find( t );
                            const double v = value( t, found != losses.end() ? found->second : 0 );
                            if ( targets.empty() || v < least )
                                least = v;
                            targets.push_back( t );
                        }
                    }
                    else {
                        if ( !CombatMelee::canShoot( _armies, e ) )
                            continue;
                        for ( size_t t = 0; t < _armies.figures.size(); ++t ) {
                            if ( figure( t ).side != side || !CombatTurns::alive( figure( t ) ) )
                                continue;
                            const Losses losses = shots( e, t );
                            const auto found = losses.find( t );
                            const double v = value( t, found != losses.end() ? found->second : 0 );
                            if ( targets.empty() || v < least )
                                least = v;
                            targets.push_back( t );
                        }
                    }
                    for ( const size_t t : targets )
                        _threat[t][static_cast<size_t>( kind )] = std::max( _threat[t][static_cast<size_t>( kind )], least );
                }
            }
            return _threat[i][static_cast<size_t>( kind )];
        }

        // FUN_005E1530: whether `t` threatens the acting side this turn - it can shoot, or it reaches a place to strike one of them.
        bool threatens( const size_t t ) const
        {
            if ( CombatMelee::canShoot( _armies, t ) )
                return true;
            for ( size_t s = 0; s < _armies.figures.size(); ++s ) {
                if ( !enemies( t, s ) || !CombatTurns::alive( figure( s ) ) )
                    continue;
                CombatMelee::Place place;
                if ( cheapestPlace( t, s, place ) && place.cost <= static_cast<uint32_t>( std::max( _reaches[t].movement, 0 ) ) )
                    return true;
            }
            return false;
        }

        // The jitter (FUN_005DFBC0 -> FUN_00603930): the battle's draw for (a, b, kind) / 32767 x the score x 0.15.
        double jitter( const double score, const int32_t a, const int32_t b, const int32_t kind ) const
        {
            return _random( a, b, kind ) / 32767.0 * score * 0.15;
        }

        Candidate meleeCandidate( size_t target, const CombatMelee::Place & place, int32_t turns, bool blocked );
        double meleeScore( const Candidate & candidate );
        bool better( const Candidate & next, const Candidate & kept ) const;

        const CombatArmies::Armies & _armies;
        const std::vector<CombatObstacles::Obstacle> & _obstacles;
        size_t _acting;
        Battlefield::BattleRandom & _random;
        int32_t _difficulty;
        std::vector<CombatTurns::Reach> _reaches;
        std::vector<double> _worth;
        std::vector<std::array<double, 2>> _threat;
        std::array<std::array<bool, 2>, 2> _threatDone{};
        int32_t _rounds{ -1 };
    };

    // AI.md 3e, FUN_005E4030: the melee action's score.
    double Ai::meleeScore( const Candidate & candidate )
    {
        const size_t self = _acting;
        const size_t target = static_cast<size_t>( candidate.target );
        const Figure & attacker = figure( self );
        const Figure & victim = figure( target );
        const int32_t movement = std::max( _reaches[self].movement, 0 );
        const int32_t moved = candidate.blocked ? movement : std::min( static_cast<int32_t>( candidate.place.cost ), movement );
        // FUN_005E3FA0: the target strikes back when it can and the difficulty is above the easiest.
        const bool retaliates = _difficulty > 0 && CombatMelee::retaliates( attacker, victim );
        CombatArmies::Armies sim = _armies;
        Figure & mover = sim.figures[self];
        const Spot at{ candidate.blocked ? attacker.row : candidate.place.row, candidate.blocked ? attacker.col : candidate.place.col, attacker.size,
                       candidate.blocked ? attacker.facing : CombatMelee::facingOf( candidate.place.angle ) };
        mover.row = at.row;
        mover.col = at.col;
        mover.facing = at.facing;
        const Losses losses = exchange( sim, self, target, moved, retaliates );
        // FUN_005F7500: + the value of the damage to enemies, - to friends.
        double score = 0;
        for ( const auto & [index, damage] : losses )
            score += enemies( self, index ) ? value( index, damage ) : -value( index, damage );
        const auto lossOf = [&losses]( const size_t i ) {
            const auto found = losses.find( i );
            return found != losses.end() ? found->second : 0;
        };
        // FUN_0050C450: the round the stack is predicted to die in (or the rounds the battle lasts + 1).
        if ( _rounds < 0 )
            _rounds = CombatAi::predict( _armies, _obstacles )[self].death;
        const bool late = _rounds < candidate.turns;
        if ( !candidate.blocked ) {
            const double ownFree = freeWorth( self );
            double position = blocking( target ) - blocking( self );
            if ( ownFree > 0 && engagesAt( victim, spotOf( victim ), spotOf( attacker ) ) )
                position -= ownFree;
            const Spot targetSpot{ victim.row, victim.col, victim.size,
                                   retaliates ? CombatMelee::facingOf( candidate.place.angle + 180 ) : victim.facing };
            // Surviving, it engages the enemy shooters in front of its new place that nobody else does.
            if ( lossOf( self ) < CombatMelee::totalHitPoints( attacker ) )
                position += blockedOnlyBy( engagedBy( self, at ), self );
            // The target surviving goes on engaging the shooters of ours in front of it that only it engages.
            std::vector<size_t> targetEngages;
            if ( lossOf( target ) < CombatMelee::totalHitPoints( victim ) ) {
                targetEngages = engagedBy( target, targetSpot );
                position -= blockedOnlyBy( targetEngages, target );
            }
            // A shooter walking into melee loses its shots when, after the blows, the target or another enemy engages it.
            if ( ownFree > 0 && std::find( targetEngages.begin(), targetEngages.end(), self ) == targetEngages.end() ) {
                bool loses = retaliates && lossOf( target ) < CombatMelee::totalHitPoints( victim );
                if ( !loses )
                    for ( size_t j = 0; j < _armies.figures.size() && !loses; ++j )
                        loses = j != target && enemies( self, j ) && CombatTurns::alive( figure( j ) ) && engagesAt( figure( j ), spotOf( figure( j ) ), at );
                if ( loses )
                    position -= ownFree;
            }
            // 🟡 The place's danger (FUN_0050ED50: the per-cell threat map FUN_0050EE70, above the second difficulty) is not built - 0.
            if ( !late || position < 0 )
                score += position;
        }
        // Its own losses count only up to what the target threatens anyway (FUN_0050E6E0(target, melee), as the original has it).
        if ( lossOf( self ) > 0 )
            score += std::min( value( self, lossOf( self ) ), threatOn( target, 0 ) );
        if ( late )
            score = std::min( score, static_cast<double>( -candidate.turns ) );
        if ( score > 0 )
            score /= candidate.turns;
        return score;
    }

    Candidate Ai::meleeCandidate( const size_t target, const CombatMelee::Place & place, const int32_t turns, const bool blocked )
    {
        Candidate candidate;
        candidate.kind = CombatAi::Decision::Kind::MELEE;
        candidate.target = static_cast<int32_t>( target );
        candidate.place = place;
        candidate.turns = turns;
        candidate.blocked = blocked;
        candidate.score = meleeScore( candidate );
        candidate.jitter = jitter( candidate.score, figure( target ).id, figure( _acting ).id, 2 );
        return candidate;
    }

    // FUN_005E55F0: between two enemies' melee candidates - one that can get there before a blocked one, one this turn before a
    // later one, else the bigger sum.
    bool Ai::better( const Candidate & next, const Candidate & kept ) const
    {
        if ( kept.blocked != next.blocked )
            return kept.blocked;
        if ( !kept.blocked && ( kept.turns < 2 ) != ( next.turns < 2 ) )
            return next.turns < 2;
        return kept.sum() < next.sum();
    }

    CombatAi::Decision Ai::decide()
    {
        using Kind = CombatAi::Decision::Kind;
        const Figure & self = figure( _acting );
        std::ostringstream why;
        bool have = false;
        Candidate best;

        // 1. FUN_005E55F0 / FUN_005E5A60: melee, or walking towards, each enemy it may attack.
        // 🟡 The siege's hold-back (defenders inside standing walls, weaker than 3 x the attackers) waits for C16.
        for ( size_t e = 0; e < _armies.figures.size(); ++e ) {
            const Figure & enemy = figure( e );
            if ( !enemies( _acting, e ) || !CombatTurns::alive( enemy ) || CombatEffects::attackBlocked( self, enemy ) )
                continue;
            const std::vector<CombatMelee::Place> places = CombatMelee::places( _armies, _reaches[_acting], e, true );
            bool found = false;
            Candidate kept;
            if ( places.empty() ) {
                // 🟡 No place at all (FUN_005E3800's blocked branch, turns 10): it heads for the enemy as near as it gets.
                CombatMelee::Place none;
                none.row = enemy.row;
                none.col = enemy.col;
                kept = meleeCandidate( e, none, 10, true );
                found = true;
            }
            else {
                const CombatMelee::Place cheapest
                    = *std::min_element( places.begin(), places.end(), []( const CombatMelee::Place & a, const CombatMelee::Place & b ) { return a.cost < b.cost; } );
                int32_t turns = turnsFor( _acting, cheapest.cost );
                if ( turns < 2 && self.hasEffect( CombatEffects::SONG_OF_PEACE ) )
                    turns = 2;
                if ( turns < 2 ) {
                    for ( const CombatMelee::Place & place : places ) {
                        if ( place.cost > static_cast<uint32_t>( std::max( _reaches[_acting].movement, 0 ) ) )
                            continue;
                        const Candidate next = meleeCandidate( e, place, 1, false );
                        if ( !found || kept.sum() < next.sum() ) {
                            kept = next;
                            found = true;
                        }
                    }
                }
                else {
                    // 🟡 FUN_005E3AC0's other way round (a cheaper path when the turns are above 2) is not taken.
                    kept = meleeCandidate( e, cheapest, turns, false );
                    found = true;
                }
            }
            if ( found && ( !have || better( kept, best ) ) ) {
                best = kept;
                have = true;
            }
        }

        // 2. FUN_005DFF50: shooting, not under Song of Peace - a single shot at each enemy, or (area_effect / large_area_effect) an
        // area shot at each one's centre (🟡 the original aims at every cell, grouping them by the stacks hit).
        if ( CombatMelee::canShoot( _armies, _acting ) && !self.hasEffect( CombatEffects::SONG_OF_PEACE ) ) {
            const bool area = CombatMelee::shotRadius( self ) > 0;
            for ( size_t e = 0; e < _armies.figures.size(); ++e ) {
                const Figure & enemy = figure( e );
                if ( !enemies( _acting, e ) || !CombatTurns::alive( enemy ) || CombatEffects::attackBlocked( self, enemy ) )
                    continue;
                Candidate next;
                next.kind = Kind::SHOOT;
                next.target = static_cast<int32_t>( e );
                if ( area ) {
                    // FUN_005E7050: each stack hit - the damage's value and what it frees - x -2 for a friend.
                    uint32_t key = 0;
                    for ( const size_t v : CombatMelee::blastVictims( _armies, _acting, enemy.row * 16 + enemy.size * 8, enemy.col * 16 + enemy.size * 8 ) ) {
                        const int32_t damage = shotDamage( _armies, _obstacles, _acting, v );
                        double part = value( v, damage ) + freeing( damage, v );
                        if ( !enemies( _acting, v ) )
                            part *= -2;
                        next.score += part;
                        key = static_cast<uint32_t>( figure( v ).id ) | ( key >> 31 ) | ( key << 1 );
                    }
                    next.jitter = jitter( next.score, static_cast<int32_t>( key ), self.id, 4 );
                }
                else {
                    // FUN_005E7330: the value of the shots' damage and what it frees, less the return fire beyond the shooter's threat.
                    const Losses losses = shots( _acting, e );
                    const auto dealt = losses.find( e );
                    if ( dealt != losses.end() && dealt->second > 0 )
                        next.score = value( e, dealt->second ) + freeing( dealt->second, e );
                    const auto taken = losses.find( _acting );
                    if ( taken != losses.end() && taken->second > 0 ) {
                        const double lost = value( _acting, taken->second );
                        const double threat = threatOn( _acting, 1 );
                        next.score -= threat <= lost ? lost - threat : 0;
                    }
                    next.jitter = jitter( next.score, enemy.id, self.id, 5 );
                }
                if ( !have || best.sum() < next.sum() ) {
                    best = next;
                    have = true;
                }
            }
        }

        // 3. 🟡 The spells (FUN_005E0A90) wait for S8; 4. the siege moves (FUN_005E6DB0) for C16.

        CombatAi::Decision decision;
        if ( !have ) {
            // 5. Nothing: wait once, then defend.
            decision.kind = self.waited ? Kind::DEFEND : Kind::WAIT;
            decision.why = self.waited ? "nothing to do: defends" : "nothing to do: waits";
            return decision;
        }
        decision.target = best.target;
        decision.score = best.sum();
        const Figure & target = figure( static_cast<size_t>( best.target ) );
        why << "slot " << target.slot << " (score " << best.score << " + " << best.jitter << ")";
        if ( best.kind == Kind::SHOOT ) {
            decision.kind = Kind::SHOOT;
            decision.why = "shoots " + why.str();
            return decision;
        }
        // FUN_005E46B0, the melee action's perform: above the second difficulty a stack that has not waited (and is not berserk) waits
        // when it cannot strike this turn, or the target is no threat to its side this turn.
        const bool berserk = self.hasEffect( CombatEffects::BERSERK ) || CombatMelee::hasAbility( self, "berserk" );
        if ( !self.waited && !berserk && _difficulty > 1
             && ( best.blocked || best.turns > 1 || !threatens( static_cast<size_t>( best.target ) ) ) ) {
            decision.kind = Kind::WAIT;
            decision.why = "waits before going for " + why.str();
            return decision;
        }
        if ( best.blocked ) {
            // Towards the enemy: the cell this turn nearest it.
            const CombatTurns::Reach & reach = _reaches[_acting];
            const int32_t tr = target.row * 16 + target.size * 8, tc = target.col * 16 + target.size * 8;
            const auto distance = [&]( const int32_t row, const int32_t col ) {
                const int32_t dr = row * 16 + self.size * 8 - tr, dc = col * 16 + self.size * 8 - tc;
                return dr * dr + dc * dc;
            };
            int32_t bestDistance = distance( self.row, self.col );
            for ( int32_t row = 0; row < 128; ++row )
                for ( int32_t col = 0; col < 128; ++col ) {
                    if ( !reach.reachable( row, col ) )
                        continue;
                    const int32_t d = distance( row, col );
                    if ( d < bestDistance ) {
                        bestDistance = d;
                        decision.row = row;
                        decision.col = col;
                    }
                }
            decision.kind = decision.row >= 0 ? Kind::MOVE : Kind::DEFEND;
            decision.why = ( decision.row >= 0 ? "heads (blocked) for " : "blocked from " ) + why.str();
            return decision;
        }
        if ( best.place.cost > static_cast<uint32_t>( std::max( _reaches[_acting].movement, 0 ) ) ) {
            decision.kind = Kind::MOVE;
            decision.row = best.place.row;
            decision.col = best.place.col;
            decision.why = "walks towards " + why.str() + ", " + std::to_string( best.turns ) + " turns";
            return decision;
        }
        decision.kind = Kind::MELEE;
        decision.place = best.place;
        decision.why = "strikes " + why.str() + " from " + std::to_string( best.place.row ) + "," + std::to_string( best.place.col );
        return decision;
    }
}

namespace CombatAi
{
    void setDifficulty( const int32_t difficulty )
    {
        currentDifficulty = std::clamp( difficulty, 0, 4 );
    }

    int32_t difficulty()
    {
        return currentDifficulty;
    }

    Decision choose( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, const size_t acting,
                     Battlefield::BattleRandom & random )
    {
        if ( acting >= armies.figures.size() )
            return {};
        // Headless: H4_COMBAT_DIFFICULTY=<0..4> stands in for the game's.
        if ( const char * forced = std::getenv( "H4_COMBAT_DIFFICULTY" ) )
            setDifficulty( std::atoi( forced ) );
        Ai ai( armies, obstacles, acting, random );
        return ai.decide();
    }

    std::vector<Prediction> predict( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles )
    {
        CombatArmies::Armies sim = armies;
        const size_t count = sim.figures.size();
        std::vector<Prediction> result( count );
        std::vector<int32_t> start( count );
        for ( size_t i = 0; i < count; ++i )
            start[i] = sim.figures[i].stack.count;
        int32_t round = 0;
        const auto hurt = [&]( const size_t i, const int32_t damage ) {
            Figure & f = sim.figures[i];
            CombatMelee::Numbers n;
            if ( damage <= 0 || f.stack.count <= 0 || !CombatMelee::numbers( f, n ) )
                return;
            const int32_t hp = std::max( n.hitPoints, 1 );
            const int32_t left = std::max( 0, f.stack.count * hp - f.wounds - damage );
            const int32_t before = f.stack.count;
            f.stack.count = ( left + hp - 1 ) / hp;
            f.wounds = f.stack.count * hp - left;
            if ( f.stack.count < before && result[i].firstLoss == 100 )
                result[i].firstLoss = round;
            if ( f.stack.count == 0 )
                result[i].death = round;
        };
        const auto meleeAverage = [&]( const size_t a, const size_t t ) {
            const auto [low, high] = CombatMelee::estimate( sim.figures[a], sim.figures[t] );
            return ( low + high ) / 2;
        };
        const auto shotAverage = [&]( const size_t a, const size_t t ) {
            const auto [low, high] = CombatMelee::shotEstimate( sim, obstacles, a, t );
            return ( low + high ) / 2;
        };
        const auto sideAlive = [&]( const int32_t side ) {
            return std::any_of( sim.figures.begin(), sim.figures.end(), [side]( const Figure & f ) { return f.side == side && CombatTurns::alive( f ); } );
        };
        for ( ; round < 100 && sideAlive( 0 ) && sideAlive( 1 ); ++round ) {
            std::vector<size_t> order;
            for ( size_t i = 0; i < count; ++i ) {
                sim.figures[i].retaliated = false;
                if ( CombatTurns::alive( sim.figures[i] ) )
                    order.push_back( i );
            }
            std::stable_sort( order.begin(), order.end(), [&]( const size_t a, const size_t b ) { return sim.figures[a].stack.speed > sim.figures[b].stack.speed; } );
            for ( const size_t i : order ) {
                Figure & self = sim.figures[i];
                if ( !CombatTurns::alive( self ) || !CombatMelee::fights( self ) )
                    continue;
                const bool shoots = self.stack.ranged && self.shots > 0 && !self.stack.hero;
                // Its target: the enemy it takes the most hit points from.
                int32_t target = -1;
                int32_t mostTaken = -1;
                for ( size_t e = 0; e < count; ++e ) {
                    const Figure & enemy = sim.figures[e];
                    if ( enemy.side == self.side || !CombatTurns::alive( enemy ) || !CombatMelee::fights( enemy ) )
                        continue;
                    const int32_t damage = shoots ? shotAverage( i, e ) * CombatMelee::attackCount( self, true )
                                                  : meleeAverage( i, e ) * CombatMelee::attackCount( self, false );
                    const int32_t taken = std::min( damage, CombatMelee::totalHitPoints( enemy ) );
                    if ( taken > mostTaken ) {
                        mostTaken = taken;
                        target = static_cast<int32_t>( e );
                    }
                }
                if ( target < 0 )
                    continue;
                const size_t t = static_cast<size_t>( target );
                if ( shoots ) {
                    for ( int32_t shot = CombatMelee::attackCount( self, true ); shot > 0 && CombatTurns::alive( sim.figures[t] ); --shot ) {
                        hurt( t, shotAverage( i, t ) );
                        --self.shots;
                    }
                    continue;
                }
                const int32_t back = CombatMelee::retaliates( self, sim.figures[t] ) ? meleeAverage( t, i ) : 0;
                hurt( t, meleeAverage( i, t ) );
                if ( back > 0 ) {
                    hurt( i, back );
                    sim.figures[t].retaliated = true;
                }
                for ( int32_t strike = CombatMelee::attackCount( self, false ) - 1; strike > 0 && CombatTurns::alive( self ) && CombatTurns::alive( sim.figures[t] ); --strike )
                    hurt( t, meleeAverage( i, t ) );
            }
        }
        for ( size_t i = 0; i < count; ++i ) {
            if ( CombatTurns::alive( sim.figures[i] ) )
                result[i].death = round;
            result[i].losses = std::max( 0, start[i] - sim.figures[i].stack.count );
        }
        return result;
    }

    bool givesUp( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, const size_t acting,
                  Battlefield::BattleRandom & random, const bool computerPlayer )
    {
        if ( acting >= armies.figures.size() )
            return false;
        if ( const char * forced = std::getenv( "H4_COMBAT_DIFFICULTY" ) )
            setDifficulty( std::atoi( forced ) );
        const int32_t side = armies.figures[acting].side;
        // A computer player: never on the easiest difficulty, on the second only when the draw (FUN_006376A0(100, side, 0, 10)) is below 50.
        if ( computerPlayer && ( currentDifficulty == 0 || ( currentDifficulty == 1 && random( side, 0, 10 ) % 100 > 49 ) ) )
            return false;
        // FUN_005E2730 / FUN_0050E0F0: the sides' strengths, FUN_005EFCB0 summed - 🟡 here sqrt(offense x defense), offense the stack's
        // count x (low + high) x (strikes + 1) x attack x 0.25 (melee, or ranged when it can shoot and that is more), defense its
        // total hit points x its defense x 0.5.
        std::array<double, 2> strength{ 0, 0 };
        for ( size_t i = 0; i < armies.figures.size(); ++i ) {
            const Figure & f = armies.figures[i];
            CombatMelee::Numbers n;
            if ( !CombatTurns::alive( f ) || !CombatMelee::numbers( f, n ) )
                continue;
            const double spread = n.damageLow + n.damageHigh;
            double offense = f.stack.count * spread * ( CombatMelee::attackCount( f, false ) + 1 ) * Ai::attackOf( f, false ) * 0.25;
            if ( CombatMelee::canShoot( armies, i ) )
                offense = std::max( offense, f.stack.count * spread * ( CombatMelee::attackCount( f, true ) + 1 ) * Ai::attackOf( f, true ) * 0.25 );
            const double defense = CombatMelee::totalHitPoints( f ) * n.defense * n.defenseMultiplier * 0.5;
            strength[static_cast<size_t>( f.side )] += std::sqrt( std::max( 0.0, offense * defense ) );
        }
        const double own = strength[static_cast<size_t>( side )];
        const double other = strength[static_cast<size_t>( 1 - side )];
        std::cout << "  give up? strength " << own << " against " << other << std::endl;
        if ( other < own * 2 )
            return false;
        const std::vector<Prediction> prediction = predict( armies, obstacles );
        bool allDieSoon = true;
        bool losingSoon = false;
        bool hurtsThem = false;
        for ( size_t i = 0; i < armies.figures.size(); ++i ) {
            const Figure & f = armies.figures[i];
            if ( !CombatTurns::alive( f ) )
                continue;
            if ( f.side == side ) {
                if ( prediction[i].death > 1 )
                    allDieSoon = false;
                if ( prediction[i].firstLoss - ( i == acting ? 1 : 0 ) < 2 )
                    losingSoon = true;
            }
            else if ( prediction[i].losses > 0 )
                hurtsThem = true;
        }
        std::cout << "  give up? losing soon " << losingSoon << ", all die soon " << allDieSoon
                  << ", hurts them " << hurtsThem << std::endl;
        return losingSoon && ( allDieSoon || !hurtsThem );
    }
}
