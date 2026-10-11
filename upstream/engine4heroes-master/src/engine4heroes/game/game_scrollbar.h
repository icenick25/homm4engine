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

#include <algorithm>
#include <chrono>
#include <cstdint>

#include "audio_manager.h"
#include "localevent.h"
#include "math_base.h"
#include "resource_id.h"

namespace Game
{
    // The mouse handling of heroes4.exe's t_scrollbar (scrollbar.cpp, FUN_0083AC10; UI.md "Scroll bars"), shared by
    // every slider and scroll bar; each caller keeps its own art and draws from value(), thumbOffset() and held():
    //   - an arrow acts when pressed, not on release: one step, the button sound (miscellaneous.button), and while
    //     it stays held and the pointer on it, a step after 500 ms and then every 10 ms (FUN_0083B2E0 /
    //     FUN_0083B410 start the timer, FUN_0083C380 repeats, FUN_0083B540 stops it on release);
    //   - a press on the track off the thumb moves a page, (maximum - minimum) / 5 (integer, so none below a
    //     range of 5), towards the press (FUN_0083AED0);
    //   - a press on the thumb drags it, keeping where it was taken; the value is the thumb's place along its
    //     travel, rounded (FUN_0083B570), and follows the pointer until the release.
    class ScrollInput
    {
    public:
        // `decrease`: the left / up arrow; `increase`: the right / down one; `track`: where the thumb runs;
        // `thumbLength`: the thumb's size along it.
        void setGeometry( const engine4heroes::Rect & decrease, const engine4heroes::Rect & increase, const engine4heroes::Rect & track, const int32_t thumbLength,
                          const bool vertical )
        {
            _decrease = decrease;
            _increase = increase;
            _track = track;
            _thumbLength = thumbLength;
            _vertical = vertical;
        }

        void setRange( const int32_t minimum, const int32_t maximum )
        {
            _minimum = minimum;
            _maximum = std::max( minimum, maximum );
            _value = std::clamp( _value, _minimum, _maximum );
        }

        // A page other than (maximum - minimum) / 5, as some dialogs set it (scroll bar +0x110); negative restores it.
        void setPage( const int32_t page )
        {
            _page = page;
        }

        void setValue( const int32_t value )
        {
            _value = std::clamp( value, _minimum, _maximum );
        }

        int32_t value() const
        {
            return _value;
        }

        int32_t minimum() const
        {
            return _minimum;
        }

        int32_t maximum() const
        {
            return _maximum;
        }

        // The thumb's start along the track, from the track's start.
        int32_t thumbOffset() const
        {
            const int32_t travel = std::max( 0, trackLength() - _thumbLength );
            return _maximum > _minimum ? ( _value - _minimum ) * travel / ( _maximum - _minimum ) : 0;
        }

        // The arrow to show pressed: -1 the decrease arrow, 1 the increase one, 0 neither - the held one while the
        // pointer is on it.
        int32_t pressedArrow( const LocalEvent & events ) const
        {
            return heldLook( events );
        }

        bool dragging() const
        {
            return _dragging;
        }

        // This frame's mouse. True when the value changed; `looksChanged` (when given) is set when an arrow's
        // pressed look should change.
        bool handle( LocalEvent & events, bool * looksChanged = nullptr )
        {
            const int32_t before = _value;
            const int32_t heldBefore = _held;
            const bool down = events.isMouseLeftButtonPressed();
            const engine4heroes::Point mouse = events.getMouseCursorPos();
            const auto now = std::chrono::steady_clock::now();
            if ( down && !_wasDown ) {
                const engine4heroes::Point press = events.getMouseLeftButtonPressedPos();
                if ( _decrease & press )
                    pressArrow( -1, now );
                else if ( _increase & press )
                    pressArrow( 1, now );
                else if ( _track & press ) {
                    const int32_t thumbStart = along( _track ) + thumbOffset();
                    const int32_t at = along( press );
                    if ( at >= thumbStart && at < thumbStart + _thumbLength ) {
                        _dragging = true;
                        _grab = at - thumbStart;
                    }
                    else
                        setValue( _value + ( at < thumbStart ? -page() : page() ) );
                }
            }
            if ( _held != 0 ) {
                const engine4heroes::Rect & arrow = _held < 0 ? _decrease : _increase;
                if ( !down )
                    _held = 0;
                else if ( ( arrow & mouse ) && now >= _next ) {
                    setValue( _value + _held );
                    _next = now + std::chrono::milliseconds( 10 );
                }
            }
            if ( _dragging ) {
                const int32_t travel = trackLength() - _thumbLength;
                if ( travel > 0 && _maximum > _minimum ) {
                    const int32_t position = std::clamp( along( mouse ) - _grab - along( _track ), 0, travel );
                    setValue( ( position * ( _maximum - _minimum ) + travel / 2 ) / travel + _minimum );
                }
                if ( !down )
                    _dragging = false;
            }
            _wasDown = down;
            if ( looksChanged != nullptr )
                *looksChanged = *looksChanged || heldLook( events ) != _shownLook || _held != heldBefore;
            _shownLook = heldLook( events );
            return _value != before;
        }

    private:
        int32_t trackLength() const
        {
            return _vertical ? _track.height : _track.width;
        }

        int32_t along( const engine4heroes::Point & point ) const
        {
            return _vertical ? point.y : point.x;
        }

        int32_t along( const engine4heroes::Rect & rect ) const
        {
            return _vertical ? rect.y : rect.x;
        }

        int32_t page() const
        {
            return _page >= 0 ? _page : ( _maximum - _minimum ) / 5;
        }

        void pressArrow( const int32_t direction, const std::chrono::steady_clock::time_point now )
        {
            _held = direction;
            _next = now + std::chrono::milliseconds( 500 );
            setValue( _value + direction );
            AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
        }

        // The arrow shown pressed: the held one while the pointer is on it.
        int32_t heldLook( const LocalEvent & events ) const
        {
            if ( _held == 0 )
                return 0;
            return events.isMouseCursorPosInArea( _held < 0 ? _decrease : _increase ) ? _held : 0;
        }

        engine4heroes::Rect _decrease;
        engine4heroes::Rect _increase;
        engine4heroes::Rect _track;
        int32_t _thumbLength{ 0 };
        bool _vertical{ false };
        int32_t _minimum{ 0 };
        int32_t _maximum{ 0 };
        int32_t _value{ 0 };
        int32_t _page{ -1 };
        int32_t _held{ 0 };
        int32_t _shownLook{ 0 };
        bool _dragging{ false };
        int32_t _grab{ 0 };
        bool _wasDown{ true }; // a press still down when the control appears (the one that opened it) is not one on it
        std::chrono::steady_clock::time_point _next;
    };
}
