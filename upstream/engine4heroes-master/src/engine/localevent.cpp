/***************************************************************************
 *   engine4heroes: https://github.com/ihhub/engine4heroes                 *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2019 - 2025                                             *
 *                                                                         *
 *   Free Heroes2 Engine: http://sourceforge.net/projects/fheroes2         *
 *   Copyright (C) 2008 by Andrey Afletdinov <fheroes2@gmail.com>          *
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

#include "localevent.h"

#include <cassert>
#include <cmath>
#include <cstdlib>
#include <map>
#include <ostream>
#include <set>
#include <utility>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic push

#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wswitch-default"
#endif

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_touch.h>
#include <SDL3/SDL_version.h>
#include <SDL3/SDL_video.h>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

#include "audio.h"
#include "image.h"
#include "logging.h"
#include "screen.h"

namespace
{
    const uint32_t globalLoopSleepTime{ 1 };

    // If such or more ms has passed after pressing the mouse button, then this is a long press.
    const uint32_t mouseButtonLongPressTimeout{ 850 };

    char getCharacterFromPressedKey( const engine4heroes::Key key, int32_t mod )
    {
        if ( ( mod & engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT ) && ( mod & engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) ) {
            mod = mod & ~( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS );
        }

        switch ( key ) {
        case engine4heroes::Key::KEY_1:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '!' : '1' );
        case engine4heroes::Key::KEY_2:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '@' : '2' );
        case engine4heroes::Key::KEY_3:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '#' : '3' );
        case engine4heroes::Key::KEY_4:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '$' : '4' );
        case engine4heroes::Key::KEY_5:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '%' : '5' );
        case engine4heroes::Key::KEY_6:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '^' : '6' );
        case engine4heroes::Key::KEY_7:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '&' : '7' );
        case engine4heroes::Key::KEY_8:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '*' : '8' );
        case engine4heroes::Key::KEY_9:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '(' : '9' );
        case engine4heroes::Key::KEY_0:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? ')' : '0' );
        case engine4heroes::Key::KEY_KP_0:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '0';
            break;
        case engine4heroes::Key::KEY_KP_1:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '1';
            break;
        case engine4heroes::Key::KEY_KP_2:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '2';
            break;
        case engine4heroes::Key::KEY_KP_3:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '3';
            break;
        case engine4heroes::Key::KEY_KP_4:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '4';
            break;
        case engine4heroes::Key::KEY_KP_5:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '5';
            break;
        case engine4heroes::Key::KEY_KP_6:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '6';
            break;
        case engine4heroes::Key::KEY_KP_7:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '7';
            break;
        case engine4heroes::Key::KEY_KP_8:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '8';
            break;
        case engine4heroes::Key::KEY_KP_9:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '9';
            break;
        case engine4heroes::Key::KEY_KP_PERIOD:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '.';
            break;
        case engine4heroes::Key::KEY_KP_DIVIDE:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '/';
            break;
        case engine4heroes::Key::KEY_KP_MULTIPLY:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '*';
            break;
        case engine4heroes::Key::KEY_KP_MINUS:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '-';
            break;
        case engine4heroes::Key::KEY_KP_PLUS:
            if ( engine4heroes::KeyModifier::KEY_MODIFIER_NUM & mod )
                return '+';
            break;
        case engine4heroes::Key::KEY_MINUS:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '_' : '-' );
        case engine4heroes::Key::KEY_EQUALS:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '+' : '=' );
        case engine4heroes::Key::KEY_BACKSLASH:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '|' : '\\' );
        case engine4heroes::Key::KEY_LEFT_BRACKET:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '{' : '[' );
        case engine4heroes::Key::KEY_RIGHT_BRACKET:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '}' : ']' );
        case engine4heroes::Key::KEY_SEMICOLON:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? ':' : ';' );
        case engine4heroes::Key::KEY_QUOTE:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '"' : '\'' );
        case engine4heroes::Key::KEY_COMMA:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '<' : ',' );
        case engine4heroes::Key::KEY_PERIOD:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '>' : '.' );
        case engine4heroes::Key::KEY_SLASH:
            return ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT & mod ? '?' : '/' );
        case engine4heroes::Key::KEY_EXCLAIM:
            return '!';
        case engine4heroes::Key::KEY_AT:
            return '@';
        case engine4heroes::Key::KEY_HASH:
            return '#';
        case engine4heroes::Key::KEY_DOLLAR:
            return '$';
        case engine4heroes::Key::KEY_AMPERSAND:
            return '&';
        case engine4heroes::Key::KEY_ASTERISK:
            return '*';
        case engine4heroes::Key::KEY_LEFT_PARENTHESIS:
            return '(';
        case engine4heroes::Key::KEY_RIGHT_PARENTHESIS:
            return ')';
        case engine4heroes::Key::KEY_DOUBLE_QUOTE:
            return '"';
        case engine4heroes::Key::KEY_PLUS:
            return '+';
        case engine4heroes::Key::KEY_COLON:
            return ':';
        case engine4heroes::Key::KEY_LESS:
            return '<';
        case engine4heroes::Key::KEY_GREATER:
            return '>';
        case engine4heroes::Key::KEY_QUESTION:
            return '?';
        case engine4heroes::Key::KEY_CARET:
            return '^';
        case engine4heroes::Key::KEY_UNDERSCORE:
            return '_';
        case engine4heroes::Key::KEY_SPACE:
            return ' ';
        case engine4heroes::Key::KEY_A:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'A' : 'a' );
        case engine4heroes::Key::KEY_B:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'B' : 'b' );
        case engine4heroes::Key::KEY_C:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'C' : 'c' );
        case engine4heroes::Key::KEY_D:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'D' : 'd' );
        case engine4heroes::Key::KEY_E:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'E' : 'e' );
        case engine4heroes::Key::KEY_F:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'F' : 'f' );
        case engine4heroes::Key::KEY_G:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'G' : 'g' );
        case engine4heroes::Key::KEY_H:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'H' : 'h' );
        case engine4heroes::Key::KEY_I:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'I' : 'i' );
        case engine4heroes::Key::KEY_J:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'J' : 'j' );
        case engine4heroes::Key::KEY_K:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'K' : 'k' );
        case engine4heroes::Key::KEY_L:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'L' : 'l' );
        case engine4heroes::Key::KEY_M:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'M' : 'm' );
        case engine4heroes::Key::KEY_N:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'N' : 'n' );
        case engine4heroes::Key::KEY_O:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'O' : 'o' );
        case engine4heroes::Key::KEY_P:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'P' : 'p' );
        case engine4heroes::Key::KEY_Q:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'Q' : 'q' );
        case engine4heroes::Key::KEY_R:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'R' : 'r' );
        case engine4heroes::Key::KEY_S:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'S' : 's' );
        case engine4heroes::Key::KEY_T:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'T' : 't' );
        case engine4heroes::Key::KEY_U:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'U' : 'u' );
        case engine4heroes::Key::KEY_V:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'V' : 'v' );
        case engine4heroes::Key::KEY_W:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'W' : 'w' );
        case engine4heroes::Key::KEY_X:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'X' : 'x' );
        case engine4heroes::Key::KEY_Y:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'Y' : 'y' );
        case engine4heroes::Key::KEY_Z:
            return ( ( engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT | engine4heroes::KeyModifier::KEY_MODIFIER_CAPS ) & mod ? 'Z' : 'z' );
        default:
            break;
        }

        return 0;
    }
}

namespace EventProcessing
{
    std::set<uint32_t> eventTypeStatus;

    class EventEngine
    {
    public:
        static void initEvents()
        {
            // Full list of events can be found at https://wiki.libsdl.org/SDL3/SDL_EventType
            setEventProcessingState( SDL_EVENT_QUIT, true );
            // This is a very serious situation and we should handle it.
            setEventProcessingState( SDL_EVENT_LOW_MEMORY, true );
            // SDL3 splits the old SDL_WINDOWEVENT into one event type per window event. Only the ones
            // we act on are listed here; the rest are delivered and skipped like any unhandled event.
            setEventProcessingState( SDL_EVENT_WINDOW_CLOSE_REQUESTED, true );
            setEventProcessingState( SDL_EVENT_WINDOW_FOCUS_GAINED, true );
            setEventProcessingState( SDL_EVENT_WINDOW_FOCUS_LOST, true );
            setEventProcessingState( SDL_EVENT_WINDOW_RESIZED, true );
            // Events after which the window may no longer match the game's size (keepWindowSharp).
            setEventProcessingState( SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, true );
            setEventProcessingState( SDL_EVENT_WINDOW_MAXIMIZED, true );
            setEventProcessingState( SDL_EVENT_WINDOW_RESTORED, true );
            setEventProcessingState( SDL_EVENT_WINDOW_DISPLAY_CHANGED, true );
            setEventProcessingState( SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED, true );
            setEventProcessingState( SDL_EVENT_KEY_DOWN, true );
            setEventProcessingState( SDL_EVENT_KEY_UP, true );
            // SDL_EVENT_TEXT_INPUT and SDL_EVENT_TEXT_EDITING are enabled and disabled by SDL_StartTextInput() and SDL_StopTextInput() functions.
            // Do not enable them here.
            setEventProcessingState( SDL_EVENT_TEXT_EDITING, false );
            setEventProcessingState( SDL_EVENT_TEXT_INPUT, false );
            setEventProcessingState( SDL_EVENT_KEYMAP_CHANGED, false );
            setEventProcessingState( SDL_EVENT_MOUSE_MOTION, true );
            setEventProcessingState( SDL_EVENT_MOUSE_BUTTON_DOWN, true );
            setEventProcessingState( SDL_EVENT_MOUSE_BUTTON_UP, true );
            setEventProcessingState( SDL_EVENT_MOUSE_WHEEL, true );
            setEventProcessingState( SDL_EVENT_JOYSTICK_AXIS_MOTION, true );
            setEventProcessingState( SDL_EVENT_JOYSTICK_BALL_MOTION, true );
            setEventProcessingState( SDL_EVENT_JOYSTICK_HAT_MOTION, true );
            setEventProcessingState( SDL_EVENT_JOYSTICK_BUTTON_DOWN, true );
            setEventProcessingState( SDL_EVENT_JOYSTICK_BUTTON_UP, true );
            setEventProcessingState( SDL_EVENT_JOYSTICK_ADDED, true );
            setEventProcessingState( SDL_EVENT_JOYSTICK_REMOVED, true );
            setEventProcessingState( SDL_EVENT_GAMEPAD_AXIS_MOTION, true );
            setEventProcessingState( SDL_EVENT_GAMEPAD_BUTTON_DOWN, true );
            setEventProcessingState( SDL_EVENT_GAMEPAD_BUTTON_UP, true );
            setEventProcessingState( SDL_EVENT_GAMEPAD_ADDED, true );
            setEventProcessingState( SDL_EVENT_GAMEPAD_REMOVED, true );
            setEventProcessingState( SDL_EVENT_GAMEPAD_REMAPPED, true );
            setEventProcessingState( SDL_EVENT_FINGER_DOWN, true );
            setEventProcessingState( SDL_EVENT_FINGER_UP, true );
            setEventProcessingState( SDL_EVENT_FINGER_MOTION, true );
            // We do not support clipboard within the engine.
            setEventProcessingState( SDL_EVENT_CLIPBOARD_UPDATE, false );
            // We do not support drag and drop capability for the application.
            setEventProcessingState( SDL_EVENT_DROP_FILE, false );
            setEventProcessingState( SDL_EVENT_DROP_TEXT, false );
            setEventProcessingState( SDL_EVENT_DROP_BEGIN, false );
            setEventProcessingState( SDL_EVENT_DROP_COMPLETE, false );
            setEventProcessingState( SDL_EVENT_RENDER_TARGETS_RESET, true );
            setEventProcessingState( SDL_EVENT_RENDER_DEVICE_RESET, true );
            // We do not support custom user events as of now.
            setEventProcessingState( SDL_EVENT_USER, false );

            // TODO: verify why we disabled processing of these events.
            setEventProcessingState( SDL_EVENT_AUDIO_DEVICE_ADDED, false );
            setEventProcessingState( SDL_EVENT_AUDIO_DEVICE_REMOVED, false );
            setEventProcessingState( SDL_EVENT_SENSOR_UPDATE, false );

            // TODO: we don't process these events. Add the logic.
            setEventProcessingState( SDL_EVENT_TERMINATING, false );
            setEventProcessingState( SDL_EVENT_WILL_ENTER_BACKGROUND, false );
            setEventProcessingState( SDL_EVENT_DID_ENTER_BACKGROUND, false );
            setEventProcessingState( SDL_EVENT_WILL_ENTER_FOREGROUND, false );
            setEventProcessingState( SDL_EVENT_DID_ENTER_FOREGROUND, false );
        }

        static int32_t getCurrentKeyModifiers()
        {
            return getKeyModifierFromSDL( SDL_GetModState() );
        }

        static void initTouchpad()
        {
            if ( !SDL_SetHint( SDL_HINT_MOUSE_TOUCH_EVENTS, "0" ) ) {
                ERROR_LOG( "Failed to set the " SDL_HINT_MOUSE_TOUCH_EVENTS " hint." )
            }
            if ( !SDL_SetHint( SDL_HINT_TOUCH_MOUSE_EVENTS, "0" ) ) {
                ERROR_LOG( "Failed to set the " SDL_HINT_TOUCH_MOUSE_EVENTS " hint." )
            }

            int touchDeviceCount = 0;
            SDL_TouchID * touchDevices = SDL_GetTouchDevices( &touchDeviceCount );
            SDL_free( touchDevices );

            if ( touchDeviceCount <= 0 ) {
                return;
            }

            // On devices with touchpad/touchscreen the software-rendered mouse cursor is mandatory
            // to properly convert touch events to mouse events and render the cursor especially
            // if no hardware mouse device is present and the hardware cursor is disabled by OS.
            engine4heroes::cursor().enableSoftwareEmulation( true );
        }

        void initController()
        {
            int gamepadCount = 0;
            SDL_JoystickID * gamepads = SDL_GetGamepads( &gamepadCount );
            if ( gamepads == nullptr ) {
                ERROR_LOG( "Failed to get the list of gamepads. Error description: " << SDL_GetError() )
                return;
            }

            for ( int i = 0; i < gamepadCount; ++i ) {
                _gameController = SDL_OpenGamepad( gamepads[i] );
                if ( _gameController != nullptr ) {
                    // We force enable the software-rendered mouse cursor to properly convert controller events to mouse events
                    // and render the cursor especially if no hardware mouse device is present and the hardware cursor is disabled by OS.
                    engine4heroes::cursor().enableSoftwareEmulation( true );
                    break;
                }

                ERROR_LOG( "Failed to open a controller with ID " << gamepads[i] << ". Error description: " << SDL_GetError() )
            }

            SDL_free( gamepads );
        }

        void closeController()
        {
            if ( _gameController != nullptr && SDL_GamepadConnected( _gameController ) ) {
                SDL_CloseGamepad( _gameController );
                _gameController = nullptr;
            }
        }

        bool isControllerValid() const
        {
            return _gameController != nullptr;
        }

        static void sleep( const uint32_t milliseconds )
        {
            SDL_Delay( milliseconds );
        }

        bool handleEvents( LocalEvent & eventHandler, const bool allowExit, bool & updateDisplay )
        {
            updateDisplay = false;

            SDL_Event event;

            while ( SDL_PollEvent( &event ) ) {
                // SDL3 reports pointer positions in window coordinates. Map them onto the logical game
                // canvas (letterboxing and scaling included), as SDL2 did on its own for a logical size.
                // Finger events stay normalized (0-1), which is what onTouchFingerEvent() expects.
                const bool isFingerEvent
                    = ( event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_MOTION );
                if ( SDL_Window * window = isFingerEvent ? nullptr : SDL_GetWindowFromEvent( &event ); window != nullptr ) {
                    if ( SDL_Renderer * renderer = SDL_GetRenderer( window ); renderer != nullptr ) {
                        SDL_ConvertEventToRenderCoordinates( renderer, &event );
                    }
                }

                // Most SDL events should be processed sequentially one event at a time, but for some
                // event types, the processing of intermediate events may be skipped in order to gain
                // overall event processing speed.
                bool processImmediately = true;

                switch ( event.type ) {
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    if ( allowExit ) {
                        // Try to perform clear exit to catch all memory leaks, for example.
                        return false;
                    }
                    processImmediately = false;
                    break;
                case SDL_EVENT_WINDOW_FOCUS_GAINED:
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                case SDL_EVENT_WINDOW_MAXIMIZED:
                case SDL_EVENT_WINDOW_RESTORED:
                case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
                case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                    if ( onWindowEvent( event.window ) ) {
                        updateDisplay = true;
                    }
                    else {
                        processImmediately = false;
                    }
                    break;
                case SDL_EVENT_KEY_DOWN:
                case SDL_EVENT_KEY_UP:
                    onKeyboardEvent( eventHandler, event.key );
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                    onMouseMotionEvent( eventHandler, event.motion );
                    processImmediately = false;
                    break;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    onMouseButtonEvent( eventHandler, event.button );
                    break;
                case SDL_EVENT_MOUSE_WHEEL:
                    onMouseWheelEvent( eventHandler, event.wheel );
                    break;
                case SDL_EVENT_GAMEPAD_REMOVED:
                    onControllerRemovedEvent( event.gdevice );
                    break;
                case SDL_EVENT_GAMEPAD_ADDED:
                    onControllerAddedEvent( event.gdevice );
                    break;
                case SDL_EVENT_JOYSTICK_AXIS_MOTION:
                case SDL_EVENT_JOYSTICK_BALL_MOTION:
                case SDL_EVENT_JOYSTICK_HAT_MOTION:
                case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
                case SDL_EVENT_JOYSTICK_BUTTON_UP:
                case SDL_EVENT_JOYSTICK_ADDED:
                case SDL_EVENT_JOYSTICK_REMOVED:
                case SDL_EVENT_GAMEPAD_REMAPPED:
                    // SDL requires joystick events to be enabled in order to handle controller events.
                    // This is because the controller related code depends on the joystick related code.
                    // See SDL_gamecontroller.c within SDL source code for implementation details.
                    processImmediately = false;
                    break;
                case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                    onControllerAxisEvent( eventHandler, event.gaxis );
                    processImmediately = false;
                    break;
                case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                case SDL_EVENT_GAMEPAD_BUTTON_UP:
                    onControllerButtonEvent( eventHandler, event.gbutton );
                    break;
                case SDL_EVENT_FINGER_DOWN:
                case SDL_EVENT_FINGER_UP:
                case SDL_EVENT_FINGER_MOTION:
                    onTouchEvent( eventHandler, event.tfinger );
                    if ( event.type == SDL_EVENT_FINGER_MOTION ) {
                        processImmediately = false;
                    }
                    break;
                case SDL_EVENT_RENDER_TARGETS_RESET:
                    // We need to just update the screen. This event usually happens when we switch between fullscreen and windowed modes.
                    updateDisplay = true;
                    break;
                case SDL_EVENT_RENDER_DEVICE_RESET:
                    onRenderDeviceResetEvent();
                    updateDisplay = true;
                    break;
                case SDL_EVENT_TEXT_INPUT:
                    // Keyboard events on Android should be processed here. Use event.text.text to extract text input.
                    break;
                case SDL_EVENT_TEXT_EDITING:
                    // An event when a user pressed a button on a keyboard. Not all buttons are supported. This event should be used mainly on Android devices.
                    break;
                case SDL_EVENT_QUIT:
                    if ( allowExit ) {
                        // Try to perform clear exit to catch all memory leaks, for example.
                        return false;
                    }
                    processImmediately = false;
                    break;
                case SDL_EVENT_LOW_MEMORY:
                    // According to SDL this event can only happen on Android or iOS.
                    // We need to deallocate some memory but we need to be careful not to deallocate images that are in use at the moment.
                    // As of now we have no logic for this so we at least log this event.
                    DEBUG_LOG( DBG_ENGINE, DBG_WARN, "OS indicates low memory. Release some resources." )
                    break;
                default:
                    // If this assertion blows up then we included an event type but we didn't add logic for it.
                    assert( eventTypeStatus.count( event.type ) == 0 );

                    // This is a new event type which we do not handle. It might have been added in a newer version of SDL.
                    processImmediately = false;
                    break;
                }

                // If the current event does require immediate processing, then we need to return immediately.
                if ( processImmediately ) {
                    break;
                }

                // Otherwise, we can process it later along with the newly received events, if any.
            }

            return true;
        }

        static const char * getKeyName( const engine4heroes::Key key )
        {
            if ( key == engine4heroes::Key::KEY_MOUSE_BUTTON_BACKWARD ) {
                return "Mouse Backward";
            }

            if ( key == engine4heroes::Key::KEY_MOUSE_BUTTON_FORWARD ) {
                return "Mouse Forward";
            }

            return SDL_GetKeyName( static_cast<SDL_Keycode>( getSDLKey( key ) ) );
        }

    private:
        SDL_Gamepad * _gameController{ nullptr };

        static void setEventProcessingState( const uint32_t eventType, const bool enable )
        {
            if ( const auto [dummy, inserted] = eventTypeStatus.emplace( eventType ); !inserted ) {
                assert( 0 );
            }

            SDL_SetEventEnabled( eventType, enable );
        }

        static int32_t getKeyModifierFromSDL( const int sdlModifier )
        {
            int32_t modifier = engine4heroes::KeyModifier::KEY_MODIFIER_NONE;
            if ( sdlModifier & SDL_KMOD_CTRL ) {
                modifier |= engine4heroes::KeyModifier::KEY_MODIFIER_CTRL;
            }
            if ( sdlModifier & SDL_KMOD_SHIFT ) {
                modifier |= engine4heroes::KeyModifier::KEY_MODIFIER_SHIFT;
            }
            if ( sdlModifier & SDL_KMOD_ALT ) {
                modifier |= engine4heroes::KeyModifier::KEY_MODIFIER_ALT;
            }
            if ( sdlModifier & SDL_KMOD_CAPS ) {
                modifier |= engine4heroes::KeyModifier::KEY_MODIFIER_CAPS;
            }
            if ( sdlModifier & SDL_KMOD_NUM ) {
                modifier |= engine4heroes::KeyModifier::KEY_MODIFIER_NUM;
            }

            return modifier;
        }

        static int getSDLKey( const engine4heroes::Key key )
        {
            switch ( key ) {
            case engine4heroes::Key::NONE:
            case engine4heroes::Key::LAST_KEY:
                return SDLK_UNKNOWN;
            case engine4heroes::Key::KEY_BACKSPACE:
                return SDLK_BACKSPACE;
            case engine4heroes::Key::KEY_ENTER:
                return SDLK_RETURN;
            case engine4heroes::Key::KEY_ESCAPE:
                return SDLK_ESCAPE;
            case engine4heroes::Key::KEY_SPACE:
                return SDLK_SPACE;
            case engine4heroes::Key::KEY_EXCLAIM:
                return SDLK_EXCLAIM;
            case engine4heroes::Key::KEY_DOUBLE_QUOTE:
                return SDLK_DBLAPOSTROPHE;
            case engine4heroes::Key::KEY_HASH:
                return SDLK_HASH;
            case engine4heroes::Key::KEY_DOLLAR:
                return SDLK_DOLLAR;
            case engine4heroes::Key::KEY_AMPERSAND:
                return SDLK_AMPERSAND;
            case engine4heroes::Key::KEY_QUOTE:
                return SDLK_APOSTROPHE;
            case engine4heroes::Key::KEY_BACKQUOTE:
                return SDLK_GRAVE;
            case engine4heroes::Key::KEY_LEFT_PARENTHESIS:
                return SDLK_LEFTPAREN;
            case engine4heroes::Key::KEY_RIGHT_PARENTHESIS:
                return SDLK_RIGHTPAREN;
            case engine4heroes::Key::KEY_ASTERISK:
                return SDLK_ASTERISK;
            case engine4heroes::Key::KEY_PLUS:
                return SDLK_PLUS;
            case engine4heroes::Key::KEY_COMMA:
                return SDLK_COMMA;
            case engine4heroes::Key::KEY_MINUS:
                return SDLK_MINUS;
            case engine4heroes::Key::KEY_PERIOD:
                return SDLK_PERIOD;
            case engine4heroes::Key::KEY_SLASH:
                return SDLK_SLASH;
            case engine4heroes::Key::KEY_COLON:
                return SDLK_COLON;
            case engine4heroes::Key::KEY_SEMICOLON:
                return SDLK_SEMICOLON;
            case engine4heroes::Key::KEY_LESS:
                return SDLK_LESS;
            case engine4heroes::Key::KEY_EQUALS:
                return SDLK_EQUALS;
            case engine4heroes::Key::KEY_GREATER:
                return SDLK_GREATER;
            case engine4heroes::Key::KEY_QUESTION:
                return SDLK_QUESTION;
            case engine4heroes::Key::KEY_AT:
                return SDLK_AT;
            case engine4heroes::Key::KEY_LEFT_BRACKET:
                return SDLK_LEFTBRACKET;
            case engine4heroes::Key::KEY_BACKSLASH:
                return SDLK_BACKSLASH;
            case engine4heroes::Key::KEY_RIGHT_BRACKET:
                return SDLK_RIGHTBRACKET;
            case engine4heroes::Key::KEY_CARET:
                return SDLK_CARET;
            case engine4heroes::Key::KEY_UNDERSCORE:
                return SDLK_UNDERSCORE;
            case engine4heroes::Key::KEY_LEFT_ALT:
                return SDLK_LALT;
            case engine4heroes::Key::KEY_RIGHT_ALT:
                return SDLK_RALT;
            case engine4heroes::Key::KEY_LEFT_CONTROL:
                return SDLK_LCTRL;
            case engine4heroes::Key::KEY_RIGHT_CONTROL:
                return SDLK_RCTRL;
            case engine4heroes::Key::KEY_LEFT_SHIFT:
                return SDLK_LSHIFT;
            case engine4heroes::Key::KEY_RIGHT_SHIFT:
                return SDLK_RSHIFT;
            case engine4heroes::Key::KEY_TAB:
                return SDLK_TAB;
            case engine4heroes::Key::KEY_DELETE:
                return SDLK_DELETE;
            case engine4heroes::Key::KEY_PAGE_UP:
                return SDLK_PAGEUP;
            case engine4heroes::Key::KEY_PAGE_DOWN:
                return SDLK_PAGEDOWN;
            case engine4heroes::Key::KEY_F1:
                return SDLK_F1;
            case engine4heroes::Key::KEY_F2:
                return SDLK_F2;
            case engine4heroes::Key::KEY_F3:
                return SDLK_F3;
            case engine4heroes::Key::KEY_F4:
                return SDLK_F4;
            case engine4heroes::Key::KEY_F5:
                return SDLK_F5;
            case engine4heroes::Key::KEY_F6:
                return SDLK_F6;
            case engine4heroes::Key::KEY_F7:
                return SDLK_F7;
            case engine4heroes::Key::KEY_F8:
                return SDLK_F8;
            case engine4heroes::Key::KEY_F9:
                return SDLK_F9;
            case engine4heroes::Key::KEY_F10:
                return SDLK_F10;
            case engine4heroes::Key::KEY_F11:
                return SDLK_F11;
            case engine4heroes::Key::KEY_F12:
                return SDLK_F12;
            case engine4heroes::Key::KEY_LEFT:
                return SDLK_LEFT;
            case engine4heroes::Key::KEY_RIGHT:
                return SDLK_RIGHT;
            case engine4heroes::Key::KEY_UP:
                return SDLK_UP;
            case engine4heroes::Key::KEY_DOWN:
                return SDLK_DOWN;
            case engine4heroes::Key::KEY_0:
                return SDLK_0;
            case engine4heroes::Key::KEY_1:
                return SDLK_1;
            case engine4heroes::Key::KEY_2:
                return SDLK_2;
            case engine4heroes::Key::KEY_3:
                return SDLK_3;
            case engine4heroes::Key::KEY_4:
                return SDLK_4;
            case engine4heroes::Key::KEY_5:
                return SDLK_5;
            case engine4heroes::Key::KEY_6:
                return SDLK_6;
            case engine4heroes::Key::KEY_7:
                return SDLK_7;
            case engine4heroes::Key::KEY_8:
                return SDLK_8;
            case engine4heroes::Key::KEY_9:
                return SDLK_9;
            case engine4heroes::Key::KEY_A:
                return SDLK_A;
            case engine4heroes::Key::KEY_B:
                return SDLK_B;
            case engine4heroes::Key::KEY_C:
                return SDLK_C;
            case engine4heroes::Key::KEY_D:
                return SDLK_D;
            case engine4heroes::Key::KEY_E:
                return SDLK_E;
            case engine4heroes::Key::KEY_F:
                return SDLK_F;
            case engine4heroes::Key::KEY_G:
                return SDLK_G;
            case engine4heroes::Key::KEY_H:
                return SDLK_H;
            case engine4heroes::Key::KEY_I:
                return SDLK_I;
            case engine4heroes::Key::KEY_J:
                return SDLK_J;
            case engine4heroes::Key::KEY_K:
                return SDLK_K;
            case engine4heroes::Key::KEY_L:
                return SDLK_L;
            case engine4heroes::Key::KEY_M:
                return SDLK_M;
            case engine4heroes::Key::KEY_N:
                return SDLK_N;
            case engine4heroes::Key::KEY_O:
                return SDLK_O;
            case engine4heroes::Key::KEY_P:
                return SDLK_P;
            case engine4heroes::Key::KEY_Q:
                return SDLK_Q;
            case engine4heroes::Key::KEY_R:
                return SDLK_R;
            case engine4heroes::Key::KEY_S:
                return SDLK_S;
            case engine4heroes::Key::KEY_T:
                return SDLK_T;
            case engine4heroes::Key::KEY_U:
                return SDLK_U;
            case engine4heroes::Key::KEY_V:
                return SDLK_V;
            case engine4heroes::Key::KEY_W:
                return SDLK_W;
            case engine4heroes::Key::KEY_X:
                return SDLK_X;
            case engine4heroes::Key::KEY_Y:
                return SDLK_Y;
            case engine4heroes::Key::KEY_Z:
                return SDLK_Z;
            case engine4heroes::Key::KEY_PRINT:
                return SDLK_PRINTSCREEN;
            case engine4heroes::Key::KEY_KP_0:
                return SDLK_KP_0;
            case engine4heroes::Key::KEY_KP_1:
                return SDLK_KP_1;
            case engine4heroes::Key::KEY_KP_2:
                return SDLK_KP_2;
            case engine4heroes::Key::KEY_KP_3:
                return SDLK_KP_3;
            case engine4heroes::Key::KEY_KP_4:
                return SDLK_KP_4;
            case engine4heroes::Key::KEY_KP_5:
                return SDLK_KP_5;
            case engine4heroes::Key::KEY_KP_6:
                return SDLK_KP_6;
            case engine4heroes::Key::KEY_KP_7:
                return SDLK_KP_7;
            case engine4heroes::Key::KEY_KP_8:
                return SDLK_KP_8;
            case engine4heroes::Key::KEY_KP_9:
                return SDLK_KP_9;
            case engine4heroes::Key::KEY_KP_PERIOD:
                return SDLK_KP_PERIOD;
            case engine4heroes::Key::KEY_KP_DIVIDE:
                return SDLK_KP_DIVIDE;
            case engine4heroes::Key::KEY_KP_MULTIPLY:
                return SDLK_KP_MULTIPLY;
            case engine4heroes::Key::KEY_KP_MINUS:
                return SDLK_KP_MINUS;
            case engine4heroes::Key::KEY_KP_PLUS:
                return SDLK_KP_PLUS;
            case engine4heroes::Key::KEY_KP_ENTER:
                return SDLK_KP_ENTER;
            case engine4heroes::Key::KEY_KP_EQUALS:
                return SDLK_KP_EQUALS;
            case engine4heroes::Key::KEY_HOME:
                return SDLK_HOME;
            case engine4heroes::Key::KEY_END:
                return SDLK_END;
            case engine4heroes::Key::KEY_MOUSE_BUTTON_BACKWARD:
                return SDL_BUTTON_X1;
            case engine4heroes::Key::KEY_MOUSE_BUTTON_FORWARD:
                return SDL_BUTTON_X2;
            default:
                // Did you add a new key? Add the logic above!
                assert( 0 );
                break;
            }

            return SDLK_UNKNOWN;
        }

        static engine4heroes::Key getKeyFromSDL( int sdlKey )
        {
            // SDL interprets keyboard Numpad Enter as a separate key. However, in the game we should handle it in the same way as the normal Enter.
            if ( sdlKey == SDLK_KP_ENTER ) {
                sdlKey = SDLK_RETURN;
            }

            static std::map<int, engine4heroes::Key> sdlValueToKey;
            if ( sdlValueToKey.empty() ) {
                // The map is empty let's populate it.
                for ( int32_t i = static_cast<int32_t>( engine4heroes::Key::NONE ); i < static_cast<int32_t>( engine4heroes::Key::LAST_KEY ); ++i ) {
                    const engine4heroes::Key key = static_cast<engine4heroes::Key>( i );
                    const auto [dummy, isEmplaced] = sdlValueToKey.try_emplace( getSDLKey( key ), key );
                    if ( !isEmplaced ) {
                        assert( 0 );
                    }
                }
            }

            auto iter = sdlValueToKey.find( sdlKey );
            if ( iter == sdlValueToKey.end() ) {
                return engine4heroes::Key::NONE;
            }

            return iter->second;
        }

        // Returns true if frame rendering is required.
        static bool onWindowEvent( const SDL_WindowEvent & event )
        {
            if ( event.type == SDL_EVENT_WINDOW_FOCUS_LOST ) {
                LocalEvent::StopSounds();
                return false;
            }

            // Back in focus, resized, maximised, restored or on another display: the window must still match the
            // game's size, or the picture is scaled and blurred (BaseRenderEngine::keepWindowSharp).
            engine4heroes::engine().keepWindowSharp();

            if ( event.type == SDL_EVENT_WINDOW_FOCUS_GAINED ) {
                LocalEvent::ResumeSounds();
            }

            return true;
        }

        static void onMouseMotionEvent( LocalEvent & eventHandler, const SDL_MouseMotionEvent & motion )
        {
            eventHandler.onMouseMotionEvent( { static_cast<int32_t>( motion.x ), static_cast<int32_t>( motion.y ) } );
        }

        static void onMouseButtonEvent( LocalEvent & eventHandler, const SDL_MouseButtonEvent & button )
        {
            LocalEvent::MouseButtonType buttonType = LocalEvent::MouseButtonType::MOUSE_BUTTON_UNKNOWN;
            switch ( button.button ) {
            case SDL_BUTTON_LEFT:
                buttonType = LocalEvent::MouseButtonType::MOUSE_BUTTON_LEFT;
                break;
            case SDL_BUTTON_MIDDLE:
                buttonType = LocalEvent::MouseButtonType::MOUSE_BUTTON_MIDDLE;
                break;
            case SDL_BUTTON_RIGHT:
                buttonType = LocalEvent::MouseButtonType::MOUSE_BUTTON_RIGHT;
                break;
            case SDL_BUTTON_X1:
                // We treat the Backward mouse button as a normal keyboard button to allow to use it for hot-key mapping.
                eventHandler.onKeyboardEvent( engine4heroes::Key::KEY_MOUSE_BUTTON_BACKWARD, 0,
                                              button.down ? LocalEvent::KeyboardEventState::KEY_DOWN : LocalEvent::KeyboardEventState::KEY_UP );
                return;
            case SDL_BUTTON_X2:
                // We treat the Forward mouse button as a normal keyboard button to allow to use it for hot-key mapping.
                eventHandler.onKeyboardEvent( engine4heroes::Key::KEY_MOUSE_BUTTON_FORWARD, 0,
                                              button.down ? LocalEvent::KeyboardEventState::KEY_DOWN : LocalEvent::KeyboardEventState::KEY_UP );
                return;
            default:
                VERBOSE_LOG( "Unknown mouse button " << static_cast<int>( button.button ) )
                return;
            }

            eventHandler.onMouseButtonEvent( button.down, buttonType, { static_cast<int32_t>( button.x ), static_cast<int32_t>( button.y ) } );
        }

        static void onKeyboardEvent( LocalEvent & eventHandler, const SDL_KeyboardEvent & event )
        {
            const engine4heroes::Key key = getKeyFromSDL( event.key );
            if ( key == engine4heroes::Key::NONE ) {
                // We do not process this key.
                return;
            }

            LocalEvent::KeyboardEventState state = LocalEvent::KeyboardEventState::KEY_UNKNOWN;
            switch ( event.type ) {
            case SDL_EVENT_KEY_DOWN:
                state = LocalEvent::KeyboardEventState::KEY_DOWN;
                break;
            case SDL_EVENT_KEY_UP:
                state = LocalEvent::KeyboardEventState::KEY_UP;
                break;
            default:
                // We don't handle other events for now.
                break;
            }

            eventHandler.onKeyboardEvent( key, getKeyModifierFromSDL( event.mod ), state );
        }

        static void onMouseWheelEvent( LocalEvent & eventHandler, const SDL_MouseWheelEvent & wheel )
        {
            eventHandler.onMouseWheelEvent( { wheel.integer_x, wheel.integer_y } );
        }

        static void onControllerAxisEvent( LocalEvent & eventHandler, const SDL_GamepadAxisEvent & motion )
        {
            LocalEvent::ControllerAxisType axisType = LocalEvent::ControllerAxisType::CONTROLLER_AXIS_UNKNOWN;
            switch ( motion.axis ) {
            case SDL_GAMEPAD_AXIS_LEFTX:
                axisType = LocalEvent::ControllerAxisType::CONTROLLER_AXIS_LEFT_X;
                break;
            case SDL_GAMEPAD_AXIS_LEFTY:
                axisType = LocalEvent::ControllerAxisType::CONTROLLER_AXIS_LEFT_Y;
                break;
            case SDL_GAMEPAD_AXIS_RIGHTX:
                axisType = LocalEvent::ControllerAxisType::CONTROLLER_AXIS_RIGHT_X;
                break;
            case SDL_GAMEPAD_AXIS_RIGHTY:
                axisType = LocalEvent::ControllerAxisType::CONTROLLER_AXIS_RIGHT_Y;
                break;
            default:
                // We don't process other axes.
                break;
            }

            eventHandler.onControllerAxisEvent( axisType, motion.value );
        }

        static void onControllerButtonEvent( LocalEvent & eventHandler, const SDL_GamepadButtonEvent & button )
        {
            LocalEvent::ControllerButtonType buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_UNKNOWN;

            switch ( button.button ) {
            case SDL_GAMEPAD_BUTTON_SOUTH:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_A;
                break;
            case SDL_GAMEPAD_BUTTON_EAST:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_B;
                break;
            case SDL_GAMEPAD_BUTTON_WEST:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_X;
                break;
            case SDL_GAMEPAD_BUTTON_NORTH:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_Y;
                break;
            case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_RIGHT_SHOULDER;
                break;
            case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_LEFT_SHOULDER;
                break;
            case SDL_GAMEPAD_BUTTON_DPAD_UP:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_UP;
                break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_DOWN;
                break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_RIGHT;
                break;
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_LEFT;
                break;
            case SDL_GAMEPAD_BUTTON_BACK:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_BACK;
                break;
            case SDL_GAMEPAD_BUTTON_START:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_START;
                break;
            case SDL_GAMEPAD_BUTTON_GUIDE:
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_GUIDE;
                break;
            default:
                // We don't handle other buttons for now.
                break;
            }

#if defined( TARGET_NINTENDO_SWITCH )
            // Custom button mapping for Nintendo Switch
            if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_A ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_B;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_B ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_A;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_X ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_START;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_Y ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_GUIDE;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_RIGHT_SHOULDER ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_RIGHT;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_LEFT_SHOULDER ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_LEFT;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_BACK ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_X;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_START ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_Y;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_GUIDE ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_BACK;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_LEFT ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_LEFT_SHOULDER;
            }
            else if ( buttonType == LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_DPAD_RIGHT ) {
                buttonType = LocalEvent::ControllerButtonType::CONTROLLER_BUTTON_RIGHT_SHOULDER;
            }
#endif

            eventHandler.onControllerButtonEvent( button.down, buttonType );
        }

        static void onTouchEvent( LocalEvent & eventHandler, const SDL_TouchFingerEvent & event )
        {
            LocalEvent::TouchFingerEventType fingerEventType = LocalEvent::TouchFingerEventType::FINGER_EVENT_UNKNOWN;

            switch ( event.type ) {
            case SDL_EVENT_FINGER_DOWN:
                fingerEventType = LocalEvent::TouchFingerEventType::FINGER_EVENT_DOWN;
                break;
            case SDL_EVENT_FINGER_UP:
                fingerEventType = LocalEvent::TouchFingerEventType::FINGER_EVENT_UP;
                break;
            case SDL_EVENT_FINGER_MOTION:
                fingerEventType = LocalEvent::TouchFingerEventType::FINGER_EVENT_MOTION;
                break;
            default:
                // We don't handle any other events.
                break;
            }

            eventHandler.onTouchFingerEvent( fingerEventType, static_cast<int64_t>( event.touchID ), static_cast<int64_t>( event.fingerID ), { event.x, event.y } );
        }

        static void onRenderDeviceResetEvent()
        {
            LocalEvent::onRenderDeviceResetEvent();
        }

        void onControllerRemovedEvent( const SDL_GamepadDeviceEvent & event )
        {
            if ( _gameController == nullptr ) {
                // Nothing to handle.
                return;
            }

            const SDL_Gamepad * removedController = SDL_GetGamepadFromID( event.which );
            if ( removedController == nullptr ) {
                ERROR_LOG( "Failed to remove a controller with ID " << event.which << ". Error description: " << SDL_GetError() )
                return;
            }

            if ( removedController == _gameController ) {
                SDL_CloseGamepad( _gameController );
                _gameController = nullptr;
            }
        }

        void onControllerAddedEvent( const SDL_GamepadDeviceEvent & event )
        {
            if ( _gameController == nullptr ) {
                _gameController = SDL_OpenGamepad( event.which );
                if ( _gameController != nullptr ) {
                    // We force enable the software-rendered mouse cursor to properly convert controller events to mouse events
                    // and render the cursor especially if no hardware mouse device is present and the hardware cursor is disabled by OS.
                    engine4heroes::cursor().enableSoftwareEmulation( true );
                }
                else {
                    ERROR_LOG( "Failed to open a controller with ID " << event.which << ". Error description: " << SDL_GetError() )
                }
            }
        }
    };
}

namespace engine4heroes
{
    const char * KeySymGetName( const Key key )
    {
        return EventProcessing::EventEngine::getKeyName( key );
    }

    size_t InsertKeySym( std::string & res, size_t pos, const Key key, const int32_t mod )
    {
        switch ( key ) {
        case engine4heroes::Key::KEY_BACKSPACE:
            if ( !res.empty() && pos ) {
                if ( pos >= res.size() )
                    res.resize( res.size() - 1 );
                else
                    res.erase( pos - 1, 1 );
                --pos;
            }
            break;
        case engine4heroes::Key::KEY_DELETE:
            if ( pos < res.size() ) {
                res.erase( pos, 1 );
            }
            break;

        case engine4heroes::Key::KEY_LEFT:
            if ( pos )
                --pos;
            break;
        case engine4heroes::Key::KEY_RIGHT:
            if ( pos < res.size() )
                ++pos;
            break;
        case engine4heroes::Key::KEY_HOME:
            pos = 0;
            break;
        case engine4heroes::Key::KEY_END:
            pos = res.size();
            break;

        default: {
            const char c = getCharacterFromPressedKey( key, mod );

            if ( c ) {
                res.insert( pos, 1, c );
                ++pos;
            }
        }
        }

        return pos;
    }
}

LocalEvent::LocalEvent()
    : _engine( std::make_unique<EventProcessing::EventEngine>() )
    , _mouseButtonLongPressDelay( mouseButtonLongPressTimeout )
{
    // Do nothing.
}

void LocalEvent::initController()
{
    _engine->initController();
}

void LocalEvent::CloseController()
{
    _engine->closeController();
}

LocalEvent & LocalEvent::Get()
{
    static LocalEvent le;

    return le;
}

bool LocalEvent::HandleEvents( const bool sleepAfterEventProcessing /* = true */, const bool allowExit /* = false */ )
{
    // Event processing might be computationally heavy.
    // We want to make sure that we do not slow down by going into sleep mode when it is not needed.
    const engine4heroes::Time eventProcessingTimer;

    ++_eventRound;

    // Mouse area must be updated only once so we will use only the latest area for rendering.
    _mouseCursorRenderArea = {};

    // We shouldn't reset the MOUSE_PRESSED and KEY_HOLD here because these are "ongoing" states
    resetStates( KEY_PRESSED );
    resetStates( MOUSE_MOTION );
    resetStates( MOUSE_RELEASED );
    resetStates( MOUSE_WHEEL );

    // MOUSE_PRESSED is an "ongoing" state, so we shouldn't reset the MOUSE_TOUCH while that state is active
    if ( !( _actionStates & MOUSE_PRESSED ) ) {
        resetStates( MOUSE_TOUCH );
    }

    bool isDisplayRefreshRequired = false;

    if ( !_engine->handleEvents( *this, allowExit, isDisplayRefreshRequired ) ) {
        return false;
    }

    if ( _engine->isControllerValid() ) {
        ProcessControllerAxisMotion();
    }

    if ( _afterEventsHook ) {
        _afterEventsHook();
    }

    // We can have more than one event which requires rendering. We must render only once and only when sleeping is expected.
    engine4heroes::Rect renderRoi;

    engine4heroes::Display & display = engine4heroes::Display::instance();

    // To maintain color cycling animation we need to render the whole frame with an updated palette.
    if ( isDisplayRefreshRequired ) {
        renderRoi = { 0, 0, display.width(), display.height() };
    }
    else {
        renderRoi = _mouseCursorRenderArea;
    }

    static_assert( globalLoopSleepTime == 1, "Since you have changed the sleep time, make sure that the sleep does not last too long." );

    if ( sleepAfterEventProcessing ) {
        if ( renderRoi != engine4heroes::Rect() ) {
            display.render( renderRoi );
        }

#ifndef __EMSCRIPTEN__
        // Make sure not to delay any further if the processing time within this function was more than the expected waiting time.
        if ( eventProcessingTimer.getMs() < globalLoopSleepTime ) {
            EventProcessing::EventEngine::sleep( globalLoopSleepTime );
        }
#endif
    }
    else {
        // Since rendering is going to be just after the call of this method we need to update rendering area only.
        if ( renderRoi != engine4heroes::Rect() ) {
            display.updateNextRenderRoi( renderRoi );
        }
    }

#ifdef __EMSCRIPTEN__
    // When a WebAssembly app is running in a browser, the sleep time is used to perform various "background" operations on the main thread (such
    // as feeding the audio streams) by yielding to the browser's event loop using the Emscripten Asyncify mechanism. Therefore, it is preferable
    // to always force the main thread to fall asleep, otherwise, for example, the following deadlock is possible: the main thread waits in a loop
    // for an audio playback to finish, but it never finishes because new chunks are not feeded to it, because the main thread never goes to sleep.
    EventProcessing::EventEngine::sleep( globalLoopSleepTime );
#endif

    return true;
}

void LocalEvent::StopSounds()
{
    Audio::Mute();
}

void LocalEvent::ResumeSounds()
{
    Audio::Unmute();
}

void LocalEvent::onMouseWheelEvent( engine4heroes::Point position )
{
    setStates( MOUSE_WHEEL );
    _mouseReleaseMiddlePos = _mouseCursorPos;
    _mouseWheelMovementOffset = position;
}

void LocalEvent::onTouchFingerEvent( const TouchFingerEventType eventType, const int64_t touchId, const int64_t fingerId, engine4heroes::PointBase2D<float> position )
{
    // ID of a finger here is a composite thing, and consists of a touch device id and a finger id. This
    // should allow gestures to be handled correctly even when using different touchpads for different
    // fingers.
    const auto eventFingerId = std::make_pair( touchId, fingerId );

    switch ( eventType ) {
    case TouchFingerEventType::FINGER_EVENT_DOWN:
        if ( !_fingerIds.first ) {
            _fingerIds.first = eventFingerId;
        }
        else if ( !_fingerIds.second ) {
            _fingerIds.second = eventFingerId;
        }
        else {
            // Gestures of more than two fingers are not supported, ignore
            return;
        }

        break;
    case TouchFingerEventType::FINGER_EVENT_UP:
    case TouchFingerEventType::FINGER_EVENT_MOTION:
        if ( eventFingerId != _fingerIds.first && eventFingerId != _fingerIds.second ) {
            // An event from an unknown finger, ignore
            return;
        }

        break;
    default:
        // Unknown event, this should never happen
        assert( 0 );
        return;
    }

    if ( eventFingerId == _fingerIds.first ) {
        const engine4heroes::Display & display = engine4heroes::Display::instance();

#if defined( TARGET_NINTENDO_SWITCH )
        // TODO: verify where it is even needed to do such weird woodoo magic for these targets.
        const engine4heroes::Size screenResolution = engine4heroes::engine().getCurrentScreenResolution(); // current resolution of screen
        const engine4heroes::Rect windowRect = engine4heroes::engine().getActiveWindowROI(); // scaled (logical) resolution
        assert( windowRect.width > 0 );

        _emulatedPointerPos.x = static_cast<double>( screenResolution.width * position.x - windowRect.x ) * ( static_cast<double>( display.width() ) / windowRect.width );
        _emulatedPointerPos.y
            = static_cast<double>( screenResolution.height * position.y - windowRect.y ) * ( static_cast<double>( display.height() ) / windowRect.height );
#else
        _emulatedPointerPos.x = static_cast<double>( position.x ) * display.width();
        _emulatedPointerPos.y = static_cast<double>( position.y ) * display.height();
#endif

        _mouseCursorPos.x = static_cast<int32_t>( _emulatedPointerPos.x );
        _mouseCursorPos.y = static_cast<int32_t>( _emulatedPointerPos.y );

        setStates( MOUSE_MOTION );
        setStates( MOUSE_TOUCH );

        if ( _globalMouseMotionEventHook ) {
            _mouseCursorRenderArea = _globalMouseMotionEventHook( _mouseCursorPos.x, _mouseCursorPos.y );
        }

        // If there is a two-finger gesture in progress, the first finger is only used to move the cursor.
        // The operation of the left mouse button is not simulated.
        if ( !_isTwoFingerGestureInProgress ) {
            if ( eventType == TouchFingerEventType::FINGER_EVENT_DOWN ) {
                _mousePressLeftPos = _mouseCursorPos;

                _mouseButtonLongPressDelay.reset();

                setStates( MOUSE_PRESSED );
            }
            else if ( eventType == TouchFingerEventType::FINGER_EVENT_UP ) {
                _mouseReleaseLeftPos = _mouseCursorPos;

                resetStates( MOUSE_PRESSED );
                resetStates( DRAG_ONGOING );

                setStates( MOUSE_RELEASED );
            }

            _currentMouseButton = MouseButtonType::MOUSE_BUTTON_LEFT;
        }
    }
    else if ( eventFingerId == _fingerIds.second ) {
        if ( eventType == TouchFingerEventType::FINGER_EVENT_DOWN ) {
            _mousePressRightPos = _mouseCursorPos;

            _mouseButtonLongPressDelay.reset();

            setStates( MOUSE_PRESSED );
            setStates( MOUSE_TOUCH );

            // When the second finger touches the screen, the two-finger gesture processing begins. This
            // gesture simulates the operation of the right mouse button and ends when both fingers are
            // removed from the screen.
            _isTwoFingerGestureInProgress = true;
        }
        else if ( eventType == TouchFingerEventType::FINGER_EVENT_UP ) {
            _mouseReleaseRightPos = _mouseCursorPos;

            resetStates( MOUSE_PRESSED );
            resetStates( DRAG_ONGOING );

            setStates( MOUSE_RELEASED );
            setStates( MOUSE_TOUCH );
        }

        _currentMouseButton = MouseButtonType::MOUSE_BUTTON_RIGHT;
    }

    // The finger no longer touches the screen, reset its state
    if ( eventType == TouchFingerEventType::FINGER_EVENT_UP ) {
        if ( eventFingerId == _fingerIds.first ) {
            _fingerIds.first.reset();
        }
        else if ( eventFingerId == _fingerIds.second ) {
            _fingerIds.second.reset();
        }
        else {
            // An event from an unknown finger, this should never happen
            assert( 0 );
        }

        // Both fingers are removed from the screen, cancel the two-finger gesture
        if ( !_fingerIds.first && !_fingerIds.second ) {
            _isTwoFingerGestureInProgress = false;
        }
    }
}

void LocalEvent::onControllerAxisEvent( const ControllerAxisType axisType, const int16_t value )
{
    if ( axisType == ControllerAxisType::CONTROLLER_AXIS_LEFT_X ) {
        if ( std::abs( value ) > CONTROLLER_L_DEADZONE ) {
            _controllerLeftXAxis = value;
        }
        else {
            _controllerLeftXAxis = 0;
        }
    }
    else if ( axisType == ControllerAxisType::CONTROLLER_AXIS_LEFT_Y ) {
        if ( std::abs( value ) > CONTROLLER_L_DEADZONE ) {
            _controllerLeftYAxis = value;
        }
        else {
            _controllerLeftYAxis = 0;
        }
    }
    else if ( axisType == ControllerAxisType::CONTROLLER_AXIS_RIGHT_X ) {
        if ( std::abs( value ) > CONTROLLER_R_DEADZONE ) {
            _controllerRightXAxis = value;
        }
        else {
            _controllerRightXAxis = 0;
        }
    }
    else if ( axisType == ControllerAxisType::CONTROLLER_AXIS_RIGHT_Y ) {
        if ( std::abs( value ) > CONTROLLER_R_DEADZONE ) {
            _controllerRightYAxis = value;
        }
        else {
            _controllerRightYAxis = 0;
        }
    }
}

void LocalEvent::onControllerButtonEvent( const bool isPressed, const ControllerButtonType buttonType )
{
    if ( isPressed ) {
        setStates( KEY_PRESSED );
    }
    else {
        resetStates( KEY_PRESSED );
    }

    if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_A || buttonType == ControllerButtonType::CONTROLLER_BUTTON_B ) {
        if ( isAnyKeyPressed() ) {
            _mouseButtonLongPressDelay.reset();

            setStates( MOUSE_PRESSED );
        }
        else {
            resetStates( MOUSE_PRESSED );
            resetStates( DRAG_ONGOING );

            setStates( MOUSE_RELEASED );
        }

        if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_A ) {
            if ( isAnyKeyPressed() ) {
                _mousePressLeftPos = _mouseCursorPos;
            }
            else {
                _mouseReleaseLeftPos = _mouseCursorPos;
            }

            _currentMouseButton = MouseButtonType::MOUSE_BUTTON_LEFT;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_B ) {
            if ( isAnyKeyPressed() ) {
                _mousePressRightPos = _mouseCursorPos;
            }
            else {
                _mouseReleaseRightPos = _mouseCursorPos;
            }

            _currentMouseButton = MouseButtonType::MOUSE_BUTTON_RIGHT;
        }

        resetStates( KEY_PRESSED );
    }
    else if ( isAnyKeyPressed() ) {
        if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_RIGHT_SHOULDER ) {
            _controllerPointerSpeed *= _controllerTriggerCursorSpeedup;
            _currentKeyboardValue = engine4heroes::Key::NONE;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_GUIDE ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_ESCAPE;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_DPAD_DOWN ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_SPACE;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_DPAD_LEFT ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_H;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_DPAD_RIGHT ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_T;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_X ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_E;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_Y ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_C;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_BACK ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_F;
        }
        else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_START ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_ENTER;
        }
        else {
            _currentKeyboardValue = engine4heroes::Key::NONE;
        }
    }
    else if ( buttonType == ControllerButtonType::CONTROLLER_BUTTON_RIGHT_SHOULDER ) {
        _controllerPointerSpeed /= _controllerTriggerCursorSpeedup;
    }
}

void LocalEvent::ProcessControllerAxisMotion()
{
    const double deltaTime = _controllerTimer.getS() * 1000.0;
    _controllerTimer.reset();

    if ( _controllerLeftXAxis != 0 || _controllerLeftYAxis != 0 ) {
        setStates( MOUSE_MOTION );

        const int32_t xSign = ( _controllerLeftXAxis < 0 ) ? -1 : 1;
        const int32_t ySign = ( _controllerLeftYAxis < 0 ) ? -1 : 1;

        _emulatedPointerPos.x += pow( std::abs( _controllerLeftXAxis ), _controllerAxisSpeedup ) * xSign * deltaTime * _controllerPointerSpeed;
        _emulatedPointerPos.y += pow( std::abs( _controllerLeftYAxis ), _controllerAxisSpeedup ) * ySign * deltaTime * _controllerPointerSpeed;

        const engine4heroes::Display & display = engine4heroes::Display::instance();

        if ( _emulatedPointerPos.x < 0 )
            _emulatedPointerPos.x = 0;
        else if ( _emulatedPointerPos.x >= display.width() )
            _emulatedPointerPos.x = display.width() - 1;

        if ( _emulatedPointerPos.y < 0 )
            _emulatedPointerPos.y = 0;
        else if ( _emulatedPointerPos.y >= display.height() )
            _emulatedPointerPos.y = display.height() - 1;

        _mouseCursorPos.x = static_cast<int32_t>( _emulatedPointerPos.x );
        _mouseCursorPos.y = static_cast<int32_t>( _emulatedPointerPos.y );

        if ( _globalMouseMotionEventHook ) {
            _mouseCursorRenderArea = _globalMouseMotionEventHook( _mouseCursorPos.x, _mouseCursorPos.y );
        }
    }

    // map scroll with right stick
    if ( _controllerRightXAxis != 0 || _controllerRightYAxis != 0 ) {
        _controllerScrollActive = true;
        setStates( KEY_PRESSED );

        if ( _controllerRightXAxis < 0 ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_LEFT;
        }
        else if ( _controllerRightXAxis > 0 ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_RIGHT;
        }
        else if ( _controllerRightYAxis < 0 ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_UP;
        }
        else if ( _controllerRightYAxis > 0 ) {
            _currentKeyboardValue = engine4heroes::Key::KEY_DOWN;
        }
    }
    else if ( _controllerScrollActive ) {
        resetStates( KEY_PRESSED );
        _controllerScrollActive = false;
    }
}

void LocalEvent::onRenderDeviceResetEvent()
{
    // All textures has to be recreated. The only way to do it is to reset everything and render it back.
    engine4heroes::Display & display = engine4heroes::Display::instance();
    engine4heroes::Image temp;

    engine4heroes::Copy( display, temp );
    display.release();
    engine4heroes::Copy( temp, display );
}

void LocalEvent::onKeyboardEvent( const engine4heroes::Key key, const int32_t keyModifier, const KeyboardEventState keyState )
{
    if ( keyState == KeyboardEventState::KEY_DOWN ) {
        setStates( KEY_PRESSED );
        setStates( KEY_HOLD );

        if ( _globalKeyDownEventHook ) {
            _globalKeyDownEventHook( key, keyModifier );
        }
    }
    else if ( keyState == KeyboardEventState::KEY_UP ) {
        resetStates( KEY_PRESSED );
        resetStates( KEY_HOLD );
    }

    _currentKeyboardValue = key;
}

void LocalEvent::onMouseMotionEvent( engine4heroes::Point position )
{
    // The cursor itself is drawn at its screen position.
    if ( _globalMouseMotionEventHook ) {
        _mouseCursorRenderArea = _globalMouseMotionEventHook( position.x, position.y );
    }

    if ( _pointerFilter ) {
        const PointerVerdict verdict = _pointerFilter( { true, false, false, position } );
        if ( verdict == PointerVerdict::SWALLOW_AND_DROP_PRESS ) {
            resetStates( MOUSE_PRESSED );
            resetStates( DRAG_ONGOING );
        }
        if ( verdict != PointerVerdict::DELIVER ) {
            return;
        }
    }

    setStates( MOUSE_MOTION );
    _mouseCursorPos = position - _pointerOffset;
    _emulatedPointerPos.x = position.x;
    _emulatedPointerPos.y = position.y;
}

void LocalEvent::onMouseButtonEvent( const bool isPressed, const MouseButtonType buttonType, engine4heroes::Point position )
{
    if ( _pointerFilter ) {
        const PointerVerdict verdict = _pointerFilter( { false, isPressed, buttonType == MouseButtonType::MOUSE_BUTTON_LEFT, position } );
        if ( verdict == PointerVerdict::SWALLOW_AND_DROP_PRESS ) {
            resetStates( MOUSE_PRESSED );
            resetStates( DRAG_ONGOING );
        }
        if ( verdict != PointerVerdict::DELIVER ) {
            return;
        }
    }
    _emulatedPointerPos.x = position.x;
    _emulatedPointerPos.y = position.y;
    position = position - _pointerOffset;

    if ( isPressed ) {
        _mouseButtonLongPressDelay.reset();

        setStates( MOUSE_PRESSED );
    }
    else {
        resetStates( MOUSE_PRESSED );
        resetStates( DRAG_ONGOING );

        setStates( MOUSE_RELEASED );
    }

    _currentMouseButton = buttonType;

    _mouseCursorPos = position;

    if ( _actionStates & MOUSE_PRESSED ) {
        switch ( buttonType ) {
        case MouseButtonType::MOUSE_BUTTON_LEFT:
            _mousePressLeftPos = _mouseCursorPos;
            break;

        case MouseButtonType::MOUSE_BUTTON_MIDDLE:
            _mousePressMiddlePos = _mouseCursorPos;
            break;

        case MouseButtonType::MOUSE_BUTTON_RIGHT:
            _mousePressRightPos = _mouseCursorPos;
            break;

        default:
            assert( 0 );
            break;
        }
    }
    // Mouse button has been released
    else {
        switch ( buttonType ) {
        case MouseButtonType::MOUSE_BUTTON_LEFT:
            _mouseReleaseLeftPos = _mouseCursorPos;
            break;

        case MouseButtonType::MOUSE_BUTTON_MIDDLE:
            _mouseReleaseMiddlePos = _mouseCursorPos;
            break;

        case MouseButtonType::MOUSE_BUTTON_RIGHT:
            _mouseReleaseRightPos = _mouseCursorPos;
            break;

        default:
            assert( 0 );
            break;
        }
    }
}

bool LocalEvent::MouseClickLeft()
{
    if ( !( _actionStates & MOUSE_RELEASED ) ) {
        return false;
    }

    if ( _currentMouseButton != MouseButtonType::MOUSE_BUTTON_LEFT ) {
        return false;
    }

    if ( _mouseButtonLongPressDelay.isTriggered() ) {
        return false;
    }

    resetStates( MOUSE_RELEASED );

    return true;
}

bool LocalEvent::MouseClickLeft( const engine4heroes::Rect & area )
{
    noteArea( area );

    if ( !( _actionStates & MOUSE_RELEASED ) ) {
        return false;
    }

    if ( _currentMouseButton != MouseButtonType::MOUSE_BUTTON_LEFT ) {
        return false;
    }

    if ( !( area & _mousePressLeftPos ) || !( area & _mouseReleaseLeftPos ) ) {
        return false;
    }

    if ( _mouseButtonLongPressDelay.isTriggered() ) {
        return false;
    }

    resetStates( MOUSE_RELEASED );

    return true;
}

bool LocalEvent::MouseClickMiddle()
{
    if ( !( _actionStates & MOUSE_RELEASED ) ) {
        return false;
    }

    if ( _currentMouseButton != MouseButtonType::MOUSE_BUTTON_MIDDLE ) {
        return false;
    }

    if ( _mouseButtonLongPressDelay.isTriggered() ) {
        return false;
    }

    resetStates( MOUSE_RELEASED );

    return true;
}

bool LocalEvent::MouseClickRight()
{
    if ( !( _actionStates & MOUSE_RELEASED ) ) {
        return false;
    }

    if ( _currentMouseButton != MouseButtonType::MOUSE_BUTTON_RIGHT ) {
        return false;
    }

    if ( _mouseButtonLongPressDelay.isTriggered() ) {
        return false;
    }

    resetStates( MOUSE_RELEASED );

    return true;
}

bool LocalEvent::MouseClickRight( const engine4heroes::Rect & area )
{
    if ( !( _actionStates & MOUSE_RELEASED ) ) {
        return false;
    }

    if ( _currentMouseButton != MouseButtonType::MOUSE_BUTTON_RIGHT ) {
        return false;
    }

    if ( !( area & _mousePressRightPos ) || !( area & _mouseReleaseRightPos ) ) {
        return false;
    }

    if ( _mouseButtonLongPressDelay.isTriggered() ) {
        return false;
    }

    resetStates( MOUSE_RELEASED );

    return true;
}

bool LocalEvent::MouseLongPressLeft( const engine4heroes::Rect & rt )
{
    noteArea( rt );

    if ( !( _actionStates & MOUSE_PRESSED ) ) {
        return false;
    }

    if ( _currentMouseButton != MouseButtonType::MOUSE_BUTTON_LEFT ) {
        return false;
    }

    if ( !( rt & _mousePressLeftPos ) ) {
        return false;
    }

    if ( !_mouseButtonLongPressDelay.isPassed() ) {
        return false;
    }

    if ( _mouseButtonLongPressDelay.isTriggered() ) {
        return false;
    }

    _mouseButtonLongPressDelay.setTriggered();

    return true;
}

int32_t LocalEvent::getCurrentKeyModifiers()
{
    return EventProcessing::EventEngine::getCurrentKeyModifiers();
}

void LocalEvent::initEventEngine()
{
    EventProcessing::EventEngine::initEvents();

    EventProcessing::EventEngine::initTouchpad();
}
