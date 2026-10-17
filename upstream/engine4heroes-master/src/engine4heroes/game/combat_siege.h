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
#include <vector>

namespace CombatObstacles
{
    struct Obstacle;
}

namespace CombatArmies
{
    struct Figure;
}

// Sieges (COMBAT.md 30, COMBAT_PLAN.md C16). A battle against a town with a Fort, Citadel or Castle is fought before its
// walls: heroes4.exe's battlefield (FUN_00560150 / FUN_005617C0) takes the town's castle level (battlefield +0x60) and the
// layout `castle.<faction>.<fort / citadel / castle>` - which castle pieces (walls, gate, posts, corner tower, keep, paved
// yard, archer towers) stand where.
namespace CombatSiege
{
    // One piece of the layout: a combat_object model at a position in 1/16 cell (x16 the grid row, y16 the column) with its
    // header's footprint (width rows x height columns), whether it blocks, lies flat, and its obstacle type (34 castle_gate,
    // 35 castle_tower, 36 castle_wall, 37 special).
    struct Piece
    {
        std::string resource; // "combat_object.castle.life.fort.wall_front.h4d"
        int32_t x16{ 0 };
        int32_t y16{ 0 };
        int32_t width{ 1 };
        int32_t height{ 1 };
        bool blocking{ false };
        bool flat{ false };
        int32_t type{ 37 };
        int32_t raise{ 0 }; // the header's +0x08 byte: how high a stack stands on it (an archer tower: 138)
    };

    struct Castle
    {
        int32_t faction{ -1 }; // 0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might (0x00996634)
        int32_t level{ 0 }; // 1 fort, 2 citadel, 3 castle (0x00A5B5C8); 0 no walls
        std::vector<Piece> pieces;
        // battlefield +0x64, the castle row: the largest (x16 >> 4) + width - the far edge of the wall line. Nothing is placed
        // above it and the moat lies just outside it.
        int32_t row{ 0 };
        // battlefield +0x5C: the largest x16 >> 4.
        int32_t front{ 0 };
        // FUN_00577D00: the gate's cell (its position >> 4); -1 without one.
        int32_t gateRow{ -1 };
        int32_t gateCol{ -1 };

        bool empty() const
        {
            return pieces.empty();
        }
    };

    // The six factions' names as the layouts spell them; -1 for anything else.
    int32_t factionIndex( const std::string & faction );

    // FUN_005607D0: the layout of a faction's castle level (cached); empty for level 0, an unknown faction or a missing
    // resource.
    const Castle & castle( int32_t faction, int32_t level );

    // FUN_0062D930 (COMBAT.md 10a): the defender's formation in a battle of this castle level - 3 behind a Fort's or Citadel's
    // walls, 4 in a Castle (its archer towers' places) - or its own one without walls.
    int32_t defenderFormation( int32_t level, int32_t own );

    // C16b (COMBAT.md 30h): the gate - t_castle_gate (FUN_005BFE60), an attackable object of the defenders'. Its hit points by the
    // castle level (0x0097EC20: 50, 100, 150), at most 50 taken a blow (0x0097EC30), its art by damage (FUN_005C0140:
    // `combat_object.castle.<faction>.<level>.gate.<intact / light_damage / heavy_damage / destroyed>`, state (4 hp - 3 damage - 1) /
    // hp: 3 .. 0), opened for a defender walking through and closed after (FUN_005C06B0: a frame a tick, 14 frames), its sounds
    // `sound.<level>.<faction>.open / flinch / die`.
    struct Gate
    {
        int32_t obstacle{ -1 }; // its index in the battle's obstacles (the castle pieces come first: the same in the sprites)
        int32_t faction{ -1 };
        int32_t level{ 0 };
        int32_t hitPoints{ 0 };
        int32_t damage{ 0 };
        int32_t state{ 3 }; // 3 intact, 2 light damage, 1 heavy damage, 0 destroyed
        // FUN_005C0490 / FUN_005C06B0: 0 still, 1 opening, 2 closing, 3 falling (destroyed); the frame shown and when the mode began.
        int32_t mode{ 0 };
        int32_t frame{ 0 };
        int32_t fromFrame{ 0 };
        uint32_t modeStart{ 0 };

        bool exists() const
        {
            return obstacle >= 0;
        }
        bool destroyed() const
        {
            return exists() && damage >= hitPoints;
        }
    };

    // The gate of the battle's castle pieces (type 34), or none.
    Gate makeGate( const Castle & castle, const std::vector<CombatObstacles::Obstacle> & obstacles );

    // The gate's art for its state, and its sounds ("open", "flinch", "die").
    std::string gateArt( const Gate & gate );
    std::string gateSound( const Gate & gate, const char * name );

    // FUN_005BFF70: a blow of `damage` on the gate - capped at what is left and at 50 (0x0097EC30) - taken; returns the damage
    // taken. The state follows; true in `changed` when its art changes (0: destroyed).
    int32_t hitGate( Gate & gate, int32_t damage, bool & changed );

    // FUN_005C06B0's frame at `timeMs` for the gate's mode (`frames` in its art, `frameMs` a frame); true while it still moves.
    bool animateGate( Gate & gate, int32_t frames, int32_t frameMs, uint32_t timeMs );

    // FUN_005C0970: open - destroyed, or its opening animation at its last frame.
    bool gateOpen( const Gate & gate, int32_t frames );

    // The battle's walls for FUN_00570350 (set when the battle starts, the gate's openness as it changes): the cells under castle
    // walls (type 36) and under the gate (34), and the castle level's factor 0x0097CB68 (1.0, 1.25, 1.5, 2.0).
    void setWalls( int32_t level, const std::vector<std::pair<int32_t, int32_t>> & wallCells, const std::vector<std::pair<int32_t, int32_t>> & gateCells );
    void setGateClosed( bool closed );
    bool gateClosed();
    // C16c: battlefield +0x5C, the castle's front row (the largest piece row; the wall line), or 0 without walls.
    void setFront( int32_t front );
    // FUN_0057B7F0: a castle stands and the row lies inside it (above its front row).
    bool inside( int32_t row );
    // FUN_0056FF60's wall test: a cell under a castle wall (type 36) or under the closed gate.
    bool wallAt( int32_t row, int32_t col );
    // FUN_00570350: a castle wall - or the closed gate - on the line from one point to another (1/16 cell): 0 none, 1 when the line
    // runs down the rows (out of the castle), 2 up them (into it).
    int32_t wallBetween( int32_t fromX16, int32_t fromY16, int32_t toX16, int32_t toY16 );
    // FUN_0057BA30: the castle level's wall factor.
    double wallFactor();

    // C16d (COMBAT.md 30j): the archer towers (type 35 pieces) of the battle's castle - set with the walls.
    void setTowers( const Castle & castle );
    // FUN_00577960: the tower a footprint of `size` anchored at (row, col) lies on (any of its cells on the tower's), or -1.
    int32_t towerAt( int32_t row, int32_t col, int32_t size );
    // A tower's cells (its rectangle, as the castle pieces block) and its centre (1/16 cell).
    std::vector<std::pair<int32_t, int32_t>> towerCells( int32_t tower );
    std::pair<int32_t, int32_t> towerCentre( int32_t tower );
    // FUN_005F6C00 / FUN_005F6C50: a stack on a tower stands raised by the tower's height; off it, on the ground.
    void settle( CombatArmies::Figure & figure );
}
