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
#include <functional>

namespace engine4heroes
{
    class Image;
}

namespace Game
{
    // A movable window over the screen (heroes4.exe t_dialog_box, UI.md "Moving windows"). Made at the
    // start of a dialog, before it draws: the screen as it is then is what the window lies on, and
    // whatever the dialog draws over it is the window. A left press on the window where none of its
    // controls takes it (no click or press area the dialog tests holds the point) and a move drag the
    // window, kept wholly on screen; the dialog meanwhile sees the mouse in its own unmoved
    // coordinates, so it needs no changes. Windows nest: the newest is the one that moves.
    // Only heroes4.exe's t_dialog_box family moves (its left-press slot +0x24 is 0x00677130): t_basic_dialog
    // (the message and question boxes), t_split_creatures_dialog, t_hire_hero_dialog, the spell target
    // dialogs, t_dialog_necromancy... The other windows (marketplace, recruit, army screen, teleporter,
    // caravans, kingdom overview, spell book...) pass a press to their parent (0x0071FF60): `movable`
    // false - they still lie over the live backdrop.
    class WindowLayer
    {
    public:
        explicit WindowLayer( bool movable = true );
        ~WindowLayer();

        WindowLayer( const WindowLayer & ) = delete;
        WindowLayer & operator=( const WindowLayer & ) = delete;
    };

    // The screen under the windows kept alive: about every 33 ms the animator is given the picture the
    // first window lies on, to bring up to date (the adventure map's animations, which go on behind its
    // windows). Set by the adventure map while it runs; empty: the picture stands still.
    void setWindowBackdropAnimator( std::function<void( engine4heroes::Image & )> animator );

    // The screen as shown now stays on screen, whatever is drawn, until thawScreen: a switch that closes a
    // window and opens another (the army screen's army list) happens out of sight.
    void freezeScreen();
    // The drawn screen shows again, cross-faded from the frozen picture over `fadeMs` (0: at once). Nothing
    // when the screen is not frozen.
    void thawScreen( int32_t fadeMs );

    // While one lives, windows opened lie on a still picture (a full screen of its own, such as the town
    // screen, has replaced the adventure map).
    class WindowBackdropPause
    {
    public:
        WindowBackdropPause();
        ~WindowBackdropPause();

        WindowBackdropPause( const WindowBackdropPause & ) = delete;
        WindowBackdropPause & operator=( const WindowBackdropPause & ) = delete;
    };
}
