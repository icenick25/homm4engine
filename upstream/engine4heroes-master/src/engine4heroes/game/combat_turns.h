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
#include <utility>
#include <vector>

#include "combat_armies.h"
#include "combat_battlefield.h"
#include "combat_obstacles.h"
#include "terrain_raster.h"

// Whose turn it is and moving (COMBAT.md 11, COMBAT_PLAN.md C5): heroes4.exe gives the turn to the living
// stack with the highest speed key (FUN_0056F3B0), lets it move as far as its movement points carry it on
// the combat grid (the path search FUN_0060D610: 100 a step, 150 a corner step, only where its footprint
// fits), shades the cells it can reach and walks it there (t_play_combat_walk).
namespace CombatTurns
{
    using Cell = std::pair<int32_t, int32_t>;

    // The Combat Speed option (Configuration::combatSpeedPercent, heroes4.exe FUN_007C8EA0): an animation frame lasts
    // 100000 / (fps x percent) ms (FUN_007DCC40, the walk FUN_007DE2A0 / FUN_007DEDD0, the impacts FUN_005D4230), a missile's tick
    // 5000 / percent (FUN_007A37F0), a message or a floating number its time x 100 / percent (FUN_006065B0, FUN_005661F0) - read
    // at each use, so a change in the Options dialog applies at once.
    int32_t frameMs( int32_t fps );
    uint32_t scaled( uint32_t ms );

    // FUN_0060D610 / FUN_00572370: a flier - flying (0x19) or the spell effect 0x2E, not under Bind Flyer (7).
    bool flies( const CombatArmies::Figure & figure );
    // C10g: teleport (0x4A, archdevil, evil sorceress) - its reach is searched like a flier's without zones of control
    // (FUN_0060C700), and it moves by vanishing and appearing (FUN_0087E0C0).
    bool teleports( const CombatArmies::Figure & figure );

    // FUN_0056F3B0 / FUN_005F3180: the figure that acts next this round, or -1 when every living one has.
    int32_t nextFigure( const CombatArmies::Armies & armies, int32_t lastSide );

    // FUN_005F3180 / FUN_005F3110: a figure's turn key - speed + 1000 (not after a bad-morale freeze) + 1000 more with good
    // morale (its roll below its morale before the check), negated once it has waited (COMBAT.md 11a, 17b).
    int32_t turnKey( const CombatArmies::Figure & figure );

    // FUN_005F0020: a figure's morale - 0 for the undead and the mechanical, -10 after a bad-morale freeze (effect 0x91)
    // and 10 after good morale (0x94) this round, else its own clamped to -10..10 (COMBAT.md 17a).
    int32_t morale( const CombatArmies::Figure & figure );

    // FUN_005EFF50: its luck, clamped to -10..10.
    int32_t luck( const CombatArmies::Figure & figure );

    // FUN_005F3710: the once-a-round morale check as the figure comes to act - 1 bad morale (the roll above 9 + morale: it
    // freezes and acts later this round), 2 good morale (the roll below its morale), 0 nothing (or already checked).
    int32_t checkMorale( CombatArmies::Figure & figure );

    // A living stack (or a hero).
    bool alive( const CombatArmies::Figure & figure );

    // FUN_005ED400: a new round - nobody has acted or waited; a spent retaliation's mark moves on a round.
    // C9: each figure's morale roll for the round, draw(0, id, 0x1C) % 10, and the checks reset.
    void newRound( CombatArmies::Armies & armies, Battlefield::BattleRandom & random );

    // FUN_00567EF0 / FUN_005F6FB0: `figure` is activated - every stack whose retaliation mark its key has
    // reached may retaliate again (COMBAT.md 12e).
    void activate( CombatArmies::Armies & armies, size_t figure );

    // Where a figure can go: per anchor cell of the combat grid the cheapest cost and the step it came from.
    struct Reach
    {
        int32_t figure{ -1 };
        std::vector<uint32_t> cost; // by cell index; unreachable: max
        std::vector<int32_t> previous; // by cell index; -1 at the start
        std::vector<bool> standable; // the figure's footprint fits there
        int32_t movement{ 0 };

        // This turn: within the movement points, a place it can stand on.
        bool reachable( int32_t row, int32_t col ) const;
        // The anchors from the start to (row, col), both included; empty when unreachable this turn.
        std::vector<Cell> path( int32_t row, int32_t col ) const;
        // The search has no movement limit (FUN_005F7AD0(0) for FUN_005714A0): a place it can stand on in some later turn, and
        // the path there.
        bool reachableLater( int32_t row, int32_t col ) const;
        std::vector<Cell> pathLater( int32_t row, int32_t col ) const;
        // FUN_005714A0: the turns it takes to get there (1 this turn, at most 4; -1 never) - each turn as far along the path as
        // the movement points go to a place it can stand on.
        int32_t turnsTo( int32_t row, int32_t col ) const;
        // This turn's part of the way there: the path to the farthest place on it the stack can reach and stand on now.
        std::vector<Cell> thisTurn( int32_t row, int32_t col ) const;
    };

    // FUN_0060CC00 / FUN_0060D610 for one figure.
    Reach search( const CombatArmies::Armies & armies, size_t figure, const std::vector<CombatObstacles::Obstacle> & obstacles );

    // S4e (COMBAT.md 28k): the battle's Quicksand cells (by cellIndex; empty: none) - a walker coming onto them ends its turn's movement there.
    void setQuicksand( const std::vector<bool> & cells );
    bool quicksandAt( int32_t row, int32_t col );

    // A cell index of the combat grid, or -1.
    int32_t cellIndex( int32_t row, int32_t col );

    // The combat cell under a point of the 1180x1024 field (the ground's height taken into account), or
    // (-1, -1).
    Cell cellAt( const Battlefield::Field & field, int32_t fieldX, int32_t fieldY );

    // The same point in 1/16 cell (row, column), or (-1, -1) off the grid.
    Cell pointAt( const Battlefield::Field & field, int32_t fieldX, int32_t fieldY );

    // FUN_0057BAE0: every cell a reachable position's footprint covers (but the start's), tinted (50, 50, 200).
    void drawShading( TerrainRaster::Surface & surface, const Battlefield::Field & field, const CombatArmies::Armies & armies, const Reach & reach );

    // FUN_00588B60: the grid - every cell tinted by the parity of row + column with table.combat_grid_colors
    // for the terrain family `family` (0 water .. 8 subterranean).
    void drawGrid( TerrainRaster::Surface & surface, const Battlefield::Field & field, int32_t family );

    // t_play_combat_walk (FUN_007DEC80 / FUN_007DEFD0): a figure walking a path.
    class Walk
    {
    public:
        Walk() = default;
        Walk( const CombatArmies::Armies & armies, size_t figure, std::vector<Cell> path, uint32_t startMs );

        bool active() const
        {
            return _figure >= 0;
        }
        int32_t figure() const
        {
            return _figure;
        }
        const std::vector<Cell> & path() const
        {
            return _path;
        }
        // C16b: the walk begins again at `startMs` (held while the castle gate opens before it, FUN_0056BC30).
        void restart( const uint32_t startMs )
        {
            _start = startMs;
        }

        // Poses the figure for `timeMs`; returns false once the walk is over (the figure then stands on the
        // path's end, waiting).
        bool update( CombatArmies::Armies & armies, uint32_t timeMs );

    private:
        struct Phase
        {
            const char * action;
            int32_t frames;
            int32_t frameMs;
            int32_t distance; // 1/16 cell the phase carries the figure
        };

        int32_t _figure{ -1 };
        std::vector<Cell> _path;
        std::vector<int32_t> _stepLength; // 16 a side step, 24 a corner step
        int32_t _length{ 0 };
        std::vector<Phase> _phases;
        int32_t _animated{ 0 };
        uint32_t _start{ 0 };
        bool _teleport{ false }; // C10g: prewalk where it stands, then postwalk on the destination (FUN_0087E0C0)
        int32_t _facing{ 0 };
    };
}
