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

namespace CombatArmies
{
    struct Figure;
}

// The battle's sounds (COMBAT_SPELLS_PLAN S6, COMBAT.md 28h): heroes4.exe plays a stack's sound for an action as its animation starts
// (FUN_007DCC40 with the sound flag -> FUN_005ED520: the stack's per-action sound, "sound.<creature>.<action>"), its walk sound looped
// while it walks (FUN_007DE960, action 10, loop flag 1), and a spell's sound "sound.spell.<keyword>" (FUN_00611400: "spell." + the id's
// keyword, FUN_00864E00) with its art over a stack (FUN_005754B0) or when a damage spell or missile spell goes off (FUN_0056B660,
// FUN_00612790).
namespace CombatSounds
{
    // Muted: nothing is played (the computer's instant turns, headless runs). H4_COMBAT_SOUNDLOG=1 prints every sound asked for.
    void setMuted( bool muted );
    bool muted();

    // "sound.<figure>.<action>.h4d" for the figure's combat actor ("combat_actor.dwarf.h4d" -> "sound.dwarf.melee.h4d"); melee_up /
    // melee_down use the melee sound. Empty when the archive has none.
    std::string actionResource( const CombatArmies::Figure & figure, const std::string & action );
    void action( const CombatArmies::Figure & figure, const std::string & action );

    // The walk sound to loop while the figure walks (empty: none).
    std::string walkResource( const CombatArmies::Figure & figure );

    // "sound.spell.<keyword>.h4d" (the keyword, else the name lowered; empty when none).
    std::string spellResource( int32_t spell );
    // Plays it, once within 120 ms of the same sound (a mass spell's stacks all go at once).
    void spell( int32_t spell );
    // A sound resource by name, the same once-only rule.
    void play( const std::string & resource );
}
