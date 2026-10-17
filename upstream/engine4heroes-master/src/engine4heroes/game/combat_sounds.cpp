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

#include "combat_sounds.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <map>
#include <vector>

#include "audio_manager.h"
#include "combat_armies.h"
#include "game_assets.h"
#include "game_spells.h"

namespace
{
    bool soundsMuted = false;

    bool logged()
    {
        static const bool on = std::getenv( "H4_COMBAT_SOUNDLOG" ) != nullptr;
        return on;
    }

    std::string lowered( std::string text )
    {
        std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return text;
    }

    // Whether the archive has the resource (cached).
    bool exists( const std::string & resource )
    {
        static std::map<std::string, bool> known;
        const auto found = known.find( resource );
        if ( found != known.end() )
            return found->second;
        const bool present = !Assets::getRawResource( resource ).empty();
        known.emplace( resource, present );
        return present;
    }

    uint32_t clockMs()
    {
        static const auto start = std::chrono::steady_clock::now();
        return static_cast<uint32_t>( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - start ).count() );
    }

    // "combat_actor.dwarf.h4d" -> "dwarf".
    std::string actorName( const std::string & figure )
    {
        std::string name = figure;
        if ( name.rfind( "combat_actor.", 0 ) == 0 )
            name = name.substr( 13 );
        if ( name.size() > 4 && name.compare( name.size() - 4, 4, ".h4d" ) == 0 )
            name.resize( name.size() - 4 );
        return name;
    }
}

namespace CombatSounds
{
    void setMuted( const bool muted )
    {
        soundsMuted = muted;
    }

    bool muted()
    {
        return soundsMuted;
    }

    std::string actionResource( const CombatArmies::Figure & figure, const std::string & action )
    {
        if ( figure.stack.figure.empty() || action.empty() || action == "wait" )
            return {};
        // The sounds are per action group (block, cast_spell, die, fidget, flinch, melee, ranged, walk, prewalk, postwalk); the melee
        // variants over a wall share the melee one (🟡 FUN_005ED520's table +0xB80 is filled per action id, not traced).
        const std::string group = action == "melee_up" || action == "melee_down" ? std::string( "melee" ) : action;
        const std::string resource = "sound." + actorName( figure.stack.figure ) + "." + group + ".h4d";
        return exists( resource ) ? resource : std::string();
    }

    void action( const CombatArmies::Figure & figure, const std::string & action )
    {
        play( actionResource( figure, action ) );
    }

    std::string walkResource( const CombatArmies::Figure & figure )
    {
        return actionResource( figure, "walk" );
    }

    std::string spellResource( const int32_t spell )
    {
        const Game::Spells::Info & info = Game::Spells::info( spell );
        // FUN_00611400: "spell." + the keyword (FUN_00864E00), as the sound loader names it; the archive spells a few otherwise.
        std::vector<std::string> names{ lowered( info.keyword ), lowered( info.name ) };
        if ( names[0] == "fireball" )
            names.push_back( "fire ball" ); // 🟡 the blast's own sound (combat_actor.spells.fire ball), inferred
        if ( names[0] == "raise ghost" )
            names.push_back( "raise ghosts" );
        if ( names[0] == "nature haste" )
            names.push_back( "natural haste" );
        for ( const std::string & name : names )
            if ( !name.empty() && exists( "sound.spell." + name + ".h4d" ) )
                return "sound.spell." + name + ".h4d";
        return {};
    }

    void spell( const int32_t spell )
    {
        play( spellResource( spell ) );
    }

    void play( const std::string & resource )
    {
        if ( resource.empty() )
            return;
        static std::map<std::string, uint32_t> lastPlayed;
        const uint32_t now = clockMs();
        const auto last = lastPlayed.find( resource );
        if ( last != lastPlayed.end() && now - last->second < 120 )
            return;
        lastPlayed[resource] = now;
        if ( logged() )
            std::cout << "  sound " << resource << ( soundsMuted ? " (muted)" : "" ) << std::endl;
        if ( !soundsMuted )
            AudioManager::playSoundResource( resource );
    }
}
