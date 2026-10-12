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

#include "game_window_layer.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "image.h"
#include "image_tool.h"
#include "localevent.h"
#include "math_base.h"
#include "screen.h"

namespace
{
    // heroes4.exe's t_dialog_box (vtable 0x00985D14; UI.md "Moving windows"): a left press that no child
    // window takes reaches the dialog (t_window passes unhandled presses to its parent, 0x0071FF60), which
    // takes the mouse and notes the point (+0x24, 0x00677130); each move then shifts the window by the
    // pointer's step when the whole window stays inside its parent (+0x38, 0x006772A0), and the release
    // does the last step and lets the mouse go (+0x28, 0x00677160).
    struct Layer
    {
        // The screen the window was opened on; the window is whatever differs from it.
        engine4heroes::Image base;
        engine4heroes::Point offset{ 0, 0 };
        bool movable{ true };
        // Every area the dialog tested a left press or click against: its controls.
        std::vector<engine4heroes::Rect> controls;
    };

    enum class Drag : uint8_t
    {
        NONE,
        // Pressed on the window, outside every control known so far: a drag once the pointer moves,
        // unless the dialog turns out to test the point after all.
        PENDING,
        DRAGGING
    };

    struct State
    {
        std::vector<Layer> layers;
        std::function<void( engine4heroes::Image & )> animator;
        int32_t pauses{ 0 };
        // The first window's picture is kept moving (animator set and no pause when it opened).
        bool animated{ false };
        engine4heroes::Image backdrop;
        engine4heroes::Image composed;
        std::chrono::steady_clock::time_point nextBackdropFrame;
        bool busy{ false };
        bool renderPending{ false };
        // freezeScreen: the picture kept on screen; thawScreen: the one faded from, until fadeUntil.
        engine4heroes::Image frozen;
        engine4heroes::Image fadeFrom;
        engine4heroes::Image faded;
        std::chrono::steady_clock::time_point fadeStart;
        std::chrono::steady_clock::time_point fadeUntil;

        Drag drag{ Drag::NONE };
        engine4heroes::Point pressScreen;
        engine4heroes::Point pressWindow; // the same point in the window's own coordinates
        uint64_t pressRound{ 0 };
        engine4heroes::Point lastPointer;
        engine4heroes::Rect bounds; // the moving window's extent in its own coordinates
    };

    State & state()
    {
        static State instance;
        return instance;
    }

    constexpr auto backdropFrameTime = std::chrono::milliseconds( 33 );
    constexpr int32_t dragThreshold = 3;

    bool contains( const engine4heroes::Rect & r, const engine4heroes::Point & p )
    {
        return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
    }

    // Whether the window (`frame` against `base`) covers `p`.
    bool onWindow( const engine4heroes::Image & frame, const engine4heroes::Image & base, const engine4heroes::Point & p )
    {
        if ( p.x < 0 || p.y < 0 || p.x >= frame.width() || p.y >= frame.height() || base.width() != frame.width() || base.height() != frame.height() )
            return false;
        // Within the row's span of changed pixels (as compose takes the window).
        const size_t row = static_cast<size_t>( p.y ) * static_cast<size_t>( frame.width() );
        const uint32_t * in = frame.image() + row;
        const uint32_t * under = base.image() + row;
        bool before = false, after = false;
        for ( int32_t x = 0; x <= p.x && !before; ++x )
            before = in[x] != under[x];
        for ( int32_t x = p.x; x < frame.width() && !after; ++x )
            after = in[x] != under[x];
        return before && after;
    }

    // The window's extent: every pixel of `frame` that differs from `base`.
    engine4heroes::Rect windowBounds( const engine4heroes::Image & frame, const engine4heroes::Image & base )
    {
        const int32_t w = frame.width(), h = frame.height();
        if ( base.width() != w || base.height() != h )
            return { 0, 0, w, h };
        int32_t left = w, top = h, right = -1, bottom = -1;
        const uint32_t * in = frame.image();
        const uint32_t * under = base.image();
        for ( int32_t y = 0; y < h; ++y ) {
            const size_t row = static_cast<size_t>( y ) * static_cast<size_t>( w );
            if ( std::memcmp( in + row, under + row, sizeof( uint32_t ) * static_cast<size_t>( w ) ) == 0 )
                continue;
            top = std::min( top, y );
            bottom = y;
            for ( int32_t x = 0; x < w; ++x )
                if ( in[row + x] != under[row + x] ) {
                    left = std::min( left, x );
                    right = std::max( right, x );
                }
        }
        if ( right < 0 )
            return { 0, 0, 0, 0 };
        return { left, top, right - left + 1, bottom - top + 1 };
    }

    // What goes on screen: the backdrop, then each window - the pixels it changed over the screen it was
    // opened on - at its offset. Nothing (the frame as it is) while no window has moved and the backdrop
    // stands still.
    const engine4heroes::Image * compose( const engine4heroes::Image & frame )
    {
        State & s = state();
        if ( s.layers.empty() )
            return nullptr;
        if ( s.busy )
            return s.composed.empty() ? nullptr : &s.composed;
        const bool moved = std::any_of( s.layers.begin(), s.layers.end(), []( const Layer & layer ) { return layer.offset.x != 0 || layer.offset.y != 0; } );
        if ( !moved && !s.animated )
            return nullptr;
        const int32_t w = frame.width(), h = frame.height();
        engine4heroes::Copy( s.animated ? s.backdrop : s.layers.front().base, s.composed );
        if ( s.composed.width() != w || s.composed.height() != h )
            return nullptr;
        uint32_t * out = s.composed.image();
        for ( size_t i = 0; i < s.layers.size(); ++i ) {
            const engine4heroes::Image & over = i + 1 < s.layers.size() ? s.layers[i + 1].base : frame;
            const engine4heroes::Image & under = s.layers[i].base;
            if ( over.width() != w || over.height() != h || under.width() != w || under.height() != h )
                continue;
            const engine4heroes::Point offset = s.layers[i].offset;
            const uint32_t * src = over.image();
            const uint32_t * ref = under.image();
            for ( int32_t y = 0; y < h; ++y ) {
                const int32_t toY = y + offset.y;
                if ( toY < 0 || toY >= h )
                    continue;
                const size_t row = static_cast<size_t>( y ) * static_cast<size_t>( w );
                if ( std::memcmp( src + row, ref + row, sizeof( uint32_t ) * static_cast<size_t>( w ) ) == 0 )
                    continue;
                // The window's part of the row: everything from its first changed pixel to its last. A window
                // pixel that happens to equal the screen under it (black over black) is still the window's -
                // taken pixel by pixel, the live backdrop showed through such pixels (sparkling gem piles in
                // View World's black).
                uint32_t * target = out + static_cast<size_t>( toY ) * static_cast<size_t>( w );
                int32_t first = 0, last = w - 1;
                while ( first < w && src[row + first] == ref[row + first] )
                    ++first;
                while ( last > first && src[row + last] == ref[row + last] )
                    --last;
                for ( int32_t x = first; x <= last; ++x ) {
                    const int32_t toX = x + offset.x;
                    if ( toX >= 0 && toX < w )
                        target[toX] = src[row + x];
                }
            }
        }
        return &s.composed;
    }

    bool fading()
    {
        const State & s = state();
        return !s.fadeFrom.empty() && std::chrono::steady_clock::now() < s.fadeUntil;
    }

    // The display's compositor: the frozen picture, or the windows' picture (compose) cross-faded from the
    // picture that was frozen while the fade lasts.
    const engine4heroes::Image * composeShown( const engine4heroes::Image & frame )
    {
        State & s = state();
        if ( !s.frozen.empty() )
            return &s.frozen;
        const engine4heroes::Image * windows = compose( frame );
        if ( s.fadeFrom.empty() )
            return windows;
        const engine4heroes::Image & to = windows != nullptr ? *windows : frame;
        const auto now = std::chrono::steady_clock::now();
        if ( now >= s.fadeUntil || s.fadeFrom.width() != to.width() || s.fadeFrom.height() != to.height() ) {
            s.fadeFrom = {};
            return windows;
        }
        const double total = static_cast<double>( std::chrono::duration_cast<std::chrono::microseconds>( s.fadeUntil - s.fadeStart ).count() );
        const double done = static_cast<double>( std::chrono::duration_cast<std::chrono::microseconds>( now - s.fadeStart ).count() );
        const uint32_t alpha = static_cast<uint32_t>( std::clamp( done / std::max( total, 1.0 ), 0.0, 1.0 ) * 256.0 ); // of the new picture
        engine4heroes::Copy( to, s.faded );
        uint32_t * out = s.faded.image();
        const uint32_t * from = s.fadeFrom.image();
        const size_t count = static_cast<size_t>( to.width() ) * static_cast<size_t>( to.height() );
        for ( size_t i = 0; i < count; ++i ) {
            const uint32_t a = from[i], b = out[i];
            if ( a == b )
                continue;
            const uint32_t rb = ( ( ( a & 0x00ff00ffu ) * ( 256 - alpha ) + ( b & 0x00ff00ffu ) * alpha ) >> 8 ) & 0x00ff00ffu;
            const uint32_t g = ( ( ( a & 0x0000ff00u ) * ( 256 - alpha ) + ( b & 0x0000ff00u ) * alpha ) >> 8 ) & 0x0000ff00u;
            out[i] = ( b & 0xff000000u ) | rb | g;
        }
        return &s.faded;
    }

    void updateCompositor()
    {
        const State & s = state();
        engine4heroes::Display & display = engine4heroes::Display::instance();
        if ( !s.layers.empty() || !s.frozen.empty() || !s.fadeFrom.empty() )
            display.setCompositor( composeShown );
        else
            display.setCompositor( {} );
    }

    LocalEvent::PointerVerdict filterPointer( const LocalEvent::PointerEvent & event )
    {
        State & s = state();
        if ( s.layers.empty() )
            return LocalEvent::PointerVerdict::DELIVER;
        Layer & top = s.layers.back();
        LocalEvent & events = LocalEvent::Get();
        const engine4heroes::Display & display = engine4heroes::Display::instance();

        if ( !event.motion && event.leftButton && event.pressed ) {
            const engine4heroes::Point at = event.position - top.offset;
            const bool control = std::any_of( top.controls.begin(), top.controls.end(), [&at]( const engine4heroes::Rect & r ) { return contains( r, at ); } );
            if ( top.movable && !control && onWindow( display, top.base, at ) ) {
                s.drag = Drag::PENDING;
                s.pressScreen = event.position;
                s.pressWindow = at;
                s.pressRound = events.getEventRound();
            }
            else
                s.drag = Drag::NONE;
            return LocalEvent::PointerVerdict::DELIVER;
        }
        if ( !event.motion && event.leftButton && !event.pressed ) {
            const bool dragged = s.drag == Drag::DRAGGING;
            s.drag = Drag::NONE;
            // The press was dropped when the drag began: the release is nobody's click.
            return dragged ? LocalEvent::PointerVerdict::SWALLOW : LocalEvent::PointerVerdict::DELIVER;
        }
        if ( !event.motion )
            return LocalEvent::PointerVerdict::DELIVER;

        LocalEvent::PointerVerdict verdict = LocalEvent::PointerVerdict::SWALLOW;
        if ( s.drag == Drag::PENDING ) {
            // The dialog must have had a round to test the pressed point (a control it only tests while
            // the button is down) before the move counts as a drag.
            const engine4heroes::Point step = event.position - s.pressScreen;
            if ( events.getEventRound() <= s.pressRound || std::max( std::abs( step.x ), std::abs( step.y ) ) < dragThreshold )
                return LocalEvent::PointerVerdict::DELIVER;
            s.drag = Drag::DRAGGING;
            s.lastPointer = s.pressScreen;
            s.bounds = windowBounds( display, top.base );
            verdict = LocalEvent::PointerVerdict::SWALLOW_AND_DROP_PRESS;
        }
        if ( s.drag != Drag::DRAGGING )
            return LocalEvent::PointerVerdict::DELIVER;

        // Kept wholly on screen, each axis on its own (the original drops a step that would leave the
        // parent; clamping keeps the window under the pointer up to the edge).
        engine4heroes::Point offset = top.offset + ( event.position - s.lastPointer );
        s.lastPointer = event.position;
        if ( s.bounds.width > 0 && s.bounds.height > 0 ) {
            offset.x = std::clamp( offset.x, -s.bounds.x, display.width() - s.bounds.x - s.bounds.width );
            offset.y = std::clamp( offset.y, -s.bounds.y, display.height() - s.bounds.y - s.bounds.height );
        }
        if ( offset.x != top.offset.x || offset.y != top.offset.y ) {
            top.offset = offset;
            events.setPointerOffset( offset );
            s.renderPending = true;
        }
        return verdict;
    }

    void noteControl( const engine4heroes::Rect & area )
    {
        State & s = state();
        if ( s.layers.empty() || area.width <= 0 || area.height <= 0 )
            return;
        Layer & top = s.layers.back();
        if ( s.drag == Drag::PENDING && contains( area, s.pressWindow ) )
            s.drag = Drag::NONE;
        if ( std::find( top.controls.begin(), top.controls.end(), area ) == top.controls.end() && top.controls.size() < 4096 )
            top.controls.push_back( area );
    }

    // H4_TEST_WINDOW=<image>[:<dx>,<dy>] (tests only): a second after the first window opens, a press on it
    // (on its first pixel that no control holds) and a move by dx,dy (default -200,-120) go through the drag
    // filter; another second later the screen as shown is saved there and the game ends.
    // H4_TEST_WINDOW_MOVABLE=1 lets an unmovable window move for the test.
    void testStep()
    {
        static const char * spec = std::getenv( "H4_TEST_WINDOW" );
        if ( spec == nullptr )
            return;
        State & s = state();
        Layer & top = s.layers.back();
        engine4heroes::Display & display = engine4heroes::Display::instance();
        static int32_t step = 0;
        static auto since = std::chrono::steady_clock::now();
        static engine4heroes::Point pressed;
        const auto now = std::chrono::steady_clock::now();
        std::string path = spec;
        engine4heroes::Point move{ -200, -120 };
        if ( const size_t colon = path.find( ':', 2 ); colon != std::string::npos ) {
            std::sscanf( path.c_str() + colon + 1, "%d,%d", &move.x, &move.y );
            path.resize( colon );
        }
        if ( step == 0 ) {
            since = now;
            step = 1;
            return;
        }
        if ( step == 1 && now - since >= std::chrono::seconds( 1 ) ) {
            if ( std::getenv( "H4_TEST_WINDOW_MOVABLE" ) != nullptr )
                top.movable = true;
            const engine4heroes::Rect bounds = windowBounds( display, top.base );
            bool found = false;
            for ( int32_t y = bounds.y + 4; y < bounds.y + bounds.height && !found; y += 4 )
                for ( int32_t x = bounds.x + 4; x < bounds.x + bounds.width && !found; x += 4 ) {
                    const engine4heroes::Point p{ x, y };
                    if ( onWindow( display, top.base, p )
                         && std::none_of( top.controls.begin(), top.controls.end(), [&p]( const engine4heroes::Rect & r ) { return contains( r, p ); } ) ) {
                        pressed = p;
                        found = true;
                    }
                }
            std::cout << "Test window: " << bounds.width << "x" << bounds.height << " at " << bounds.x << "," << bounds.y << ", " << top.controls.size()
                      << " control areas, " << ( top.movable ? "movable" : "not movable" ) << ", press at " << pressed.x << "," << pressed.y << std::endl;
            filterPointer( { false, true, true, pressed + top.offset } );
            step = 2;
            return;
        }
        if ( step == 2 ) {
            const LocalEvent::PointerVerdict verdict = filterPointer( { true, false, false, pressed + top.offset + move } );
            filterPointer( { false, false, true, pressed + top.offset + move } );
            std::cout << "Test window: move " << move.x << "," << move.y << " -> offset " << top.offset.x << "," << top.offset.y << " (verdict "
                      << static_cast<int>( verdict ) << "), backdrop " << ( s.animated ? "animated" : "still" ) << std::endl;
            since = now;
            step = 3;
            return;
        }
        if ( step == 3 && now - since >= std::chrono::seconds( 1 ) ) {
            const engine4heroes::Image * shown = compose( display );
            engine4heroes::save( shown != nullptr ? *shown : display, path );
            std::cout << "Test window: saved " << path << std::endl;
            std::_Exit( EXIT_SUCCESS );
        }
    }

    void afterEvents()
    {
        State & s = state();
        if ( s.layers.empty() )
            return;
        testStep();
        engine4heroes::Display & display = engine4heroes::Display::instance();
        const auto now = std::chrono::steady_clock::now();
        if ( s.animated && s.animator && now >= s.nextBackdropFrame ) {
            s.nextBackdropFrame = now + backdropFrameTime;
            s.busy = true;
            s.animator( s.backdrop );
            s.busy = false;
            s.renderPending = true;
        }
        // A fade (thawScreen) shows a step about every 16 ms until it ends.
        static std::chrono::steady_clock::time_point nextFadeFrame;
        if ( !s.fadeFrom.empty() && now >= nextFadeFrame ) {
            nextFadeFrame = now + std::chrono::milliseconds( 16 );
            s.renderPending = true;
        }
        if ( s.renderPending ) {
            s.renderPending = false;
            display.render();
        }
        if ( s.fadeFrom.empty() && s.frozen.empty() )
            s.faded.clear();
    }

    void install( const bool on )
    {
        LocalEvent & events = LocalEvent::Get();
        engine4heroes::Display & display = engine4heroes::Display::instance();
        if ( on ) {
            events.setPointerFilter( filterPointer );
            events.setAreaQueryHook( noteControl );
            events.setAfterEventsHook( afterEvents );
            display.setCompositor( composeShown );
        }
        else {
            events.setPointerFilter( {} );
            events.setAreaQueryHook( {} );
            events.setAfterEventsHook( {} );
            events.setPointerOffset( { 0, 0 } );
            updateCompositor(); // kept while the screen is frozen or fading
        }
    }
}

namespace Game
{
    WindowLayer::WindowLayer( const bool movable )
    {
        State & s = state();
        const engine4heroes::Display & display = engine4heroes::Display::instance();
        Layer layer;
        layer.movable = movable;
        engine4heroes::Copy( display, layer.base );
        if ( s.layers.empty() ) {
            s.animated = static_cast<bool>( s.animator ) && s.pauses == 0;
            if ( s.animated ) {
                engine4heroes::Copy( layer.base, s.backdrop );
                s.nextBackdropFrame = std::chrono::steady_clock::now() + backdropFrameTime;
            }
            install( true );
        }
        s.layers.push_back( std::move( layer ) );
        s.drag = Drag::NONE;
        LocalEvent::Get().setPointerOffset( { 0, 0 } );
    }

    WindowLayer::~WindowLayer()
    {
        State & s = state();
        if ( s.layers.empty() )
            return;
        Layer closed = std::move( s.layers.back() );
        s.layers.pop_back();
        s.drag = Drag::NONE;
        engine4heroes::Display & display = engine4heroes::Display::instance();
        if ( !s.layers.empty() ) {
            LocalEvent::Get().setPointerOffset( s.layers.back().offset );
            display.render();
            return;
        }
        install( false );
        // The screen the window covered, as the dialog put it back: moved on to the backdrop's present
        // state, so the screen under it carries on from there.
        const bool restored = closed.base.width() == display.width() && closed.base.height() == display.height()
                              && std::memcmp( closed.base.image(), display.image(), sizeof( uint32_t ) * static_cast<size_t>( display.width() ) * display.height() ) == 0;
        if ( s.animated && restored && s.backdrop.width() == display.width() && s.backdrop.height() == display.height() )
            engine4heroes::Copy( s.backdrop, display );
        s.animated = false;
        s.backdrop.clear();
        s.composed.clear();
        display.render();
    }

    void freezeScreen()
    {
        State & s = state();
        if ( !s.frozen.empty() )
            return;
        engine4heroes::Display & display = engine4heroes::Display::instance();
        const engine4heroes::Image * shown = composeShown( display );
        engine4heroes::Copy( shown != nullptr ? *shown : display, s.frozen );
        s.fadeFrom = {};
        updateCompositor();
    }

    void thawScreen( const int32_t fadeMs )
    {
        State & s = state();
        if ( s.frozen.empty() )
            return;
        // Only a window's event loop steps the fade along (afterEvents).
        if ( fadeMs > 0 && !s.layers.empty() ) {
            s.fadeFrom = std::move( s.frozen );
            s.fadeStart = std::chrono::steady_clock::now();
            s.fadeUntil = s.fadeStart + std::chrono::milliseconds( fadeMs );
        }
        s.frozen = {};
        updateCompositor();
        engine4heroes::Display::instance().render();
    }

    void setWindowBackdropAnimator( std::function<void( engine4heroes::Image & )> animator )
    {
        state().animator = std::move( animator );
    }

    WindowBackdropPause::WindowBackdropPause()
    {
        ++state().pauses;
    }

    WindowBackdropPause::~WindowBackdropPause()
    {
        --state().pauses;
    }
}
