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

#include "game_scrollmenu.h"

#include <algorithm>
#include <chrono>

#include "configuration.h"
#include "game_assets.h"
#include "h4d_file.h"
#include "image.h"
#include "localevent.h"
#include "screen.h"
#include "ui_text.h"

namespace
{
    std::vector<engine4heroes::Sprite> loadLayers( const std::string & resource )
    {
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        return data.empty() ? std::vector<engine4heroes::Sprite>{} : File::getImages( resource, data );
    }

    // Keep SDL input and the software cursor alive between animation frames.
    // A raw sleep makes the pointer appear frozen until the whole scroll finishes.
    bool animateWhileHandlingEvents( LocalEvent & events, const std::chrono::milliseconds duration )
    {
        const auto deadline = std::chrono::steady_clock::now() + duration;
        while ( std::chrono::steady_clock::now() < deadline ) {
            if ( !events.HandleEvents( true, true ) )
                return false;
        }
        return true;
    }
}

namespace Game
{
    int32_t showScrollMenu( std::vector<ScrollMenuEntry> entries, const int32_t x, const int32_t y, int32_t bodyHeight,
                            const std::function<void()> & updateBackground )
    {
        const std::vector<engine4heroes::Sprite> art = loadLayers( "layers.scroll_menu.h4d" );
        if ( art.size() < 18 || entries.empty() )
            return -1;

        // The parchment's writing column: from x + 43 to just short of the right border. A
        // one-line entry wider than that wraps onto a second line at a space, as the original's
        // town menu writes "Purchase / Building".
        constexpr int32_t columnWidth = 128;
        for ( ScrollMenuEntry & entry : entries ) {
            if ( !entry.second.empty() || entry.y >= 0 )
                continue;
            const auto width = []( const std::string & text ) {
                return engine4heroes::Text{ text, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } }.width();
            };
            if ( width( entry.first ) <= columnWidth )
                continue;
            size_t split = std::string::npos;
            for ( size_t space = entry.first.find( ' ' ); space != std::string::npos; space = entry.first.find( ' ', space + 1 ) ) {
                if ( width( entry.first.substr( 0, space ) ) > columnWidth )
                    break;
                split = space;
            }
            if ( split == std::string::npos )
                continue;
            entry.second = entry.first.substr( split + 1 );
            entry.first.resize( split );
        }

        // Rows without a given place follow one another from the top of the body, 3 px apart.
        int32_t nextRow = 106;
        for ( ScrollMenuEntry & entry : entries ) {
            if ( entry.height <= 0 )
                entry.height = entry.second.empty() ? 28 : 44;
            if ( entry.y < 0 )
                entry.y = nextRow;
            nextRow = entry.y + entry.height + 3;
        }
        if ( bodyHeight <= 0 )
            bodyHeight = entries.back().y + entries.back().height + 8 - 102;

        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        engine4heroes::Image background;
        engine4heroes::Copy( display, background );
        const bool showAnimations = Configuration::instance().isShowAnimationsEnabled();
        auto nextBackgroundFrame = std::chrono::steady_clock::now();
        const auto refreshBackground = [&]() {
            if ( !updateBackground || std::chrono::steady_clock::now() < nextBackgroundFrame )
                return false;
            // Remove the scroll before updating the map, then retain the refreshed map as the
            // backdrop for the next scroll frame. The callback deliberately does not present on
            // its own, preventing a one-frame flash without the menu.
            engine4heroes::Copy( background, display );
            updateBackground();
            engine4heroes::Copy( display, background );
            nextBackgroundFrame = std::chrono::steady_clock::now() + std::chrono::milliseconds( 16 );
            return true;
        };

        const int32_t bottomY = 102 + bodyHeight;
        const auto repeatBody = [&]( const engine4heroes::Sprite & sprite, const int32_t offsetX, const int32_t visible ) {
            for ( int32_t done = 0; done < visible; ) {
                const int32_t count = std::min( sprite.height(), visible - done );
                engine4heroes::Blit( sprite, 0, 0, display, x + offsetX, y + 102 + done, sprite.width(), count );
                done += count;
            }
        };
        const auto draw = [&]( const int32_t visible, const int32_t hovered, const bool complete ) {
            engine4heroes::Copy( background, display );
            engine4heroes::Blit( art[17], display, x, y );
            if ( visible > 0 ) {
                repeatBody( art[14], 6, visible );
                repeatBody( art[13], 6, visible );
                repeatBody( art[15], 186, visible );
                repeatBody( art[0], 21, visible );
                if ( complete ) {
                    engine4heroes::Blit( art[14], 0, art[14].height() - 45, display, x + 6, y + bottomY, art[14].width(), 45 );
                    engine4heroes::Blit( art[1], display, x + 26, y + bottomY );
                    engine4heroes::Blit( art[12], display, x + 8, y + bottomY + 43 );
                }
                else {
                    const int32_t frame = 12 - std::clamp( visible * 9 / bodyHeight, 0, 9 );
                    engine4heroes::Blit( art[frame], display, x + 7, y + 94 + visible );
                }
            }
            if ( complete ) {
                for ( size_t i = 0; i < entries.size(); ++i ) {
                    const ScrollMenuEntry & entry = entries[i];
                    if ( static_cast<int32_t>( i ) == hovered ) {
                        engine4heroes::Image highlight( 140, entry.height );
                        highlight.fill( 0xFFA75A55u );
                        engine4heroes::Blit( highlight, display, x + 38, y + entry.y );
                    }
                    const engine4heroes::FontColor color = static_cast<int32_t>( i ) == hovered ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY;
                    // A single word still too wide for the column drops to the small font,
                    // lowered to sit on the same baseline.
                    const auto drawLine = [&]( const std::string & line, const int32_t top ) {
                        const engine4heroes::Text normal{ line, { engine4heroes::FontSize::NORMAL, color } };
                        if ( normal.width() <= columnWidth ) {
                            normal.draw( x + 43, top, display );
                            return;
                        }
                        const engine4heroes::Text small{ line, { engine4heroes::FontSize::SMALL, color } };
                        small.draw( x + 43, top + normal.height() - small.height(), display );
                    };
                    drawLine( entry.first, y + entry.y + 2 );
                    if ( !entry.second.empty() )
                        drawLine( entry.second, y + entry.y + 23 );
                }
            }
            display.render();
        };

        constexpr int32_t animationFrames = 12;
        if ( showAnimations ) {
            for ( int32_t frame = 0; frame <= animationFrames; ++frame ) {
                refreshBackground();
                draw( bodyHeight * frame / animationFrames, -1, frame == animationFrames );
                if ( !animateWhileHandlingEvents( events, std::chrono::milliseconds( 15 ) ) ) {
                    engine4heroes::Copy( background, display );
                    display.render();
                    return -1;
                }
            }
        }
        else {
            draw( bodyHeight, -1, true );
        }

        int32_t hovered = -1;
        int32_t selection = -1;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            const engine4heroes::Point mouse = events.getMouseCursorPos();
            int32_t next = -1;
            for ( size_t i = 0; i < entries.size(); ++i ) {
                if ( engine4heroes::Rect{ x + 38, y + entries[i].y, 140, entries[i].height } & mouse ) {
                    next = static_cast<int32_t>( i );
                    break;
                }
            }
            const bool backgroundChanged = refreshBackground();
            if ( next != hovered || backgroundChanged ) {
                hovered = next;
                draw( bodyHeight, hovered, true );
            }
            if ( events.MouseClickLeft() ) {
                selection = hovered;
                break;
            }
        }
        if ( showAnimations ) {
            for ( int32_t frame = animationFrames - 1; frame >= 0; --frame ) {
                refreshBackground();
                draw( bodyHeight * frame / animationFrames, -1, false );
                if ( !animateWhileHandlingEvents( events, std::chrono::milliseconds( 12 ) ) )
                    break;
            }
        }
        engine4heroes::Copy( background, display );
        display.render();
        return selection;
    }
}
