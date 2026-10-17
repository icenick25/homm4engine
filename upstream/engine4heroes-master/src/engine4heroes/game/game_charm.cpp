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

#include "game_charm.h"

#include <algorithm>
#include <functional>
#include <string>

#include "adv_actor_model.h"
#include "game_mainmenu.h"
#include "game_town.h"

namespace
{
    // FUN_00732140: Charm's value (skill 0x1A) is the table at 0x009891E8 by mastery (none 0, then 15 / 20 / 25 / 30 / 35),
    // Diplomacy's (0x14) twice that; both + the hero's artifacts (FUN_007254D0, I4).
    constexpr std::array<int32_t, 6> charmValues{ 0, 15, 20, 25, 30, 35 };

    int32_t charmValue( const Game::Charm::Member & hero )
    {
        return charmValues[static_cast<size_t>( std::clamp( hero.charm, -1, 4 ) + 1 )] + hero.charmBonus;
    }

    int32_t diplomacyValue( const Game::Charm::Member & hero )
    {
        return charmValues[static_cast<size_t>( std::clamp( hero.diplomacy, -1, 4 ) + 1 )] * 2 + hero.diplomacyBonus;
    }

    // FUN_00641BD0: the army's living hero with the highest value (the first of equal ones; none when every value is 0).
    template <typename Value>
    const Game::Charm::Member * bestHero( const std::vector<Game::Charm::Member> & army, const Value & value )
    {
        const Game::Charm::Member * best = nullptr;
        int32_t bestValue = 0;
        for ( const Game::Charm::Member & member : army )
            if ( member.hero && member.alive && value( member ) > bestValue ) {
                bestValue = value( member );
                best = &member;
            }
        return best;
    }

    int32_t experienceOf( const int32_t creature )
    {
        const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( creature );
        return info != nullptr && info->experience > 0 ? info->experience : AdvActor::creatureStrength( creature );
    }

    int32_t goldCostOf( const int32_t creature )
    {
        const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( creature );
        return info != nullptr ? info->cost[H4Map::MATERIAL_GOLD] : 0;
    }

    bool hasAbility( const int32_t creature, const char * keyword )
    {
        for ( const char * ability : Game::creatureAbilityKeywords( creature ) )
            if ( std::string( ability ) == keyword )
                return true;
        return false;
    }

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

    // Charm or Diplomacy's share of each stack, `percent` of its count, while the experience the skill may win lasts:
    // the cap tables (0x0097AA6C Charm 60 / 120 / 180 / 240 / 300, 0x0097AA84 Diplomacy 120 / 240 / 360 / 480 / 600 by
    // mastery) plus a tenth for each of the hero's levels above the first.
    Game::Charm::Stacks share( const Game::Charm::Stacks & stacks, const int32_t percent, const int32_t cap, const int32_t level,
                               const std::function<bool( int32_t )> & allowed )
    {
        Game::Charm::Stacks won;
        int32_t left = cap + ( level - 1 ) * cap / 10;
        for ( const auto & [creature, count] : stacks ) {
            if ( !allowed( creature ) )
                continue;
            int32_t joining = count * percent / 100;
            if ( joining <= 0 )
                continue;
            const int32_t each = experienceOf( creature );
            if ( each <= 0 )
                continue;
            joining = std::min( joining, left / each );
            if ( joining <= 0 )
                continue;
            left -= each * joining;
            won.emplace_back( creature, joining );
        }
        return won;
    }
}

namespace Game::Charm
{
    int32_t creatureAlignment( const int32_t creature )
    {
        // table.creatures' order (0 life, 1 order, 2 might, 3 nature, 4 chaos, 5 death) onto the wheel.
        static constexpr std::array<int32_t, 6> wheel{ 0, 1, 5, 4, 3, 2 };
        const int32_t alignment = AdvActor::creatureAlignment( creature );
        return alignment >= 0 && alignment < 6 ? wheel[static_cast<size_t>( alignment )] : -1;
    }

    int32_t worth( const std::vector<Member> & army )
    {
        // FUN_006411D0 sums each slot's vtable +0x2C(-1): a creature stack's count x experience value, a hero's
        // (level + 1) x 100 (FUN_00730890, t_hero +0x6A0).
        int32_t total = 0;
        for ( const Member & member : army ) {
            if ( member.hero )
                total += ( member.level + 1 ) * 100;
            else if ( member.creature >= 0 && member.count > 0 )
                total += member.count * experienceOf( member.creature );
        }
        return total;
    }

    Offer offer( const std::vector<Member> & attacker, const std::vector<Member> & defender )
    {
        Offer result;
        // Nothing unless the attacker is worth at least three times the defender.
        if ( worth( attacker ) < worth( defender ) * 3 )
            return result;
        // The defender's creatures as one army (FUN_006410D0 merges a creature into its first stack).
        Stacks stacks;
        for ( const Member & member : defender ) {
            if ( member.hero || member.creature < 0 || member.count <= 0 )
                continue;
            const auto same = std::find_if( stacks.begin(), stacks.end(), [&member]( const auto & stack ) { return stack.first == member.creature; } );
            if ( same != stacks.end() )
                same->second += member.count;
            else if ( stacks.size() < 7 )
                stacks.emplace_back( member.creature, member.count );
        }
        // Mermaids (38) and sea monsters (52) never join.
        const auto joins = []( const int32_t creature ) { return creature != 38 && creature != 52; };

        const Member * charmer = bestHero( attacker, charmValue );
        const Member * diplomat = bestHero( attacker, diplomacyValue );
        const int32_t charm = charmer != nullptr ? charmValue( *charmer ) : 0;
        const int32_t diplomacy = diplomat != nullptr ? diplomacyValue( *diplomat ) : 0;
        // The defender's heroes resist with the better of their Diplomacy and twice their Charm.
        const Member * defendingCharmer = bestHero( defender, charmValue );
        const Member * defendingDiplomat = bestHero( defender, diplomacyValue );
        const int32_t resistance = std::max( defendingDiplomat != nullptr ? diplomacyValue( *defendingDiplomat ) : 0,
                                             defendingCharmer != nullptr ? charmValue( *defendingCharmer ) * 2 : 0 );

        // Charm: (its value - half the resistance) % of each stack, not undead or mechanical ones.
        if ( charmer != nullptr && charm > resistance / 2 ) {
            static constexpr std::array<int32_t, 5> cap{ 60, 120, 180, 240, 300 };
            result.charmMastery = charmer->charm;
            result.charmed = share( stacks, charm - resistance / 2, cap[static_cast<size_t>( std::clamp( charmer->charm, 0, 4 ) )], charmer->level,
                                    [&joins]( const int32_t creature ) { return joins( creature ) && !hasAbility( creature, "undead" ) && !hasAbility( creature, "mechanical" ); } );
        }
        // Diplomacy: (its value - the resistance) % of each stack whose alignment is not across the wheel from any member of
        // the attacking army.
        if ( diplomat != nullptr && diplomacy > resistance ) {
            std::array<bool, 6> friendly{ true, true, true, true, true, true };
            for ( const Member & member : attacker ) {
                if ( !member.hero && ( member.creature < 0 || member.count <= 0 ) )
                    continue;
                const int32_t alignment = member.alignment >= 0 ? member.alignment : creatureAlignment( member.creature );
                if ( alignment < 0 )
                    continue;
                for ( int32_t other = 0; other < 6; ++other )
                    if ( relation( alignment, other ) == 3 )
                        friendly[static_cast<size_t>( other )] = false;
            }
            static constexpr std::array<int32_t, 5> cap{ 120, 240, 360, 480, 600 };
            result.diplomacyMastery = diplomat->diplomacy;
            result.bribed = share( stacks, diplomacy - resistance, cap[static_cast<size_t>( std::clamp( diplomat->diplomacy, 0, 4 ) )], diplomat->level,
                                   [&joins, &friendly]( const int32_t creature ) {
                                       const int32_t alignment = creatureAlignment( creature );
                                       return joins( creature ) && ( alignment < 0 || friendly[static_cast<size_t>( alignment )] );
                                   } );
            // The fee (FUN_0069A530): half the bribed creatures' gold cost.
            for ( const auto & [creature, count] : result.bribed )
                result.fee += count * goldCostOf( creature );
            result.fee /= 2;
        }
        if ( result.charmed.empty() )
            result.charmMastery = -1;
        if ( result.bribed.empty() )
            result.diplomacyMastery = -1;
        return result;
    }

    void remove( Stacks & defender, const Stacks & taken )
    {
        for ( auto [creature, count] : taken )
            for ( auto & stack : defender ) {
                if ( stack.first != creature || stack.second <= 0 )
                    continue;
                if ( count <= stack.second ) {
                    stack.second -= count;
                    break;
                }
                count -= stack.second;
                stack.second = 0;
            }
    }
}
