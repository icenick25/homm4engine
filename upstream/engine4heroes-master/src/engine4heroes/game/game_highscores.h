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

#include <array>
#include <cstdint>
#include <string>

// DIFFICULTY_PLAN D8d (UI.md "The high scores"): heroes4.exe's two tables of ten (standard and campaign), kept in
// data\high_scores.dat - gzip, a u16 version 0, then each table's entries: int32 rank creature, then u16-length strings days, score,
// player name and map name (FUN_007436A0 / FUN_007433A0, FUN_00741770 / FUN_00741580).
namespace HighScores
{
    struct Entry
    {
        std::string days;
        std::string mapName;
        std::string playerName;
        std::string score;
        int32_t rank{ -1 }; // a creature id (FUN_0081B560)
        bool fresh{ false }; // +0x4C: the one just put in
    };

    struct Tables
    {
        std::array<Entry, 10> standard;
        std::array<Entry, 10> campaign;
    };

    // FUN_0081B560: the creature a score of `total` (out of 1000) is ranked as - the creatures of the installed expansion by
    // experience value, then id; index ((count - 1) x total + 500) / 1000, at most the last.
    int32_t rankCreature( int32_t total, int32_t expansion = 2 );

    // FUN_00741B80: the default tables (strings.text player_name_1..10.high_score / player_name_campaign_*, map_name_*; the days and
    // scores at 0x00A6F810 / 0x00A6F838).
    Tables defaults();

    // FUN_007433A0: the engine's save\high_scores.dat, else the original game's Data\high_scores.dat, else the defaults.
    Tables load();

    // FUN_007436A0: written to the engine's save\high_scores.dat (the original game's file is never touched). False when it failed.
    bool save( const Tables & tables );

    // FUN_007430A0: put a score in above the first one lower; the tenth drops out. Returns its place (0-9), -1 when it is not good
    // enough. The other entries' "fresh" marks are cleared.
    int32_t insert( Tables & tables, bool campaign, int32_t days, int32_t score, const std::string & playerName, const std::string & mapName, int32_t rank );
}
