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

#include "game_combat.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "adv_actor_model.h"
#include "adv_object_model.h"
#include "audio.h"
#include "audio_manager.h"
#include "combat_armies.h"
#include "combat_battlefield.h"
#include "combat_effects.h"
#include "combat_melee.h"
#include "combat_obstacles.h"
#include "combat_turns.h"
#include "cursor.h"
#include "game_adventuremap.h"
#include "game_assets.h"
#include "game_mainmenu.h"
#include "game_spells.h"
#include "game_town.h"
#include "game_window_layer.h"
#include "h4d_file.h"
#include "image.h"
#include "image_tool.h"
#include "localevent.h"
#include "resource_id.h"
#include "screen.h"
#include "ui_text.h"

namespace
{
    std::string lowerCase( std::string text )
    {
        std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return text;
    }

    // The images of a "layers.*" resource by their lower-cased names, in file order.
    std::vector<std::pair<std::string, engine4heroes::Sprite>> loadNamedLayers( const std::string & resource )
    {
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        if ( data.empty() )
            return {};
        std::vector<std::string> names;
        std::vector<engine4heroes::Sprite> images = File::getImages( resource, data, &names );
        std::vector<std::pair<std::string, engine4heroes::Sprite>> layers;
        for ( size_t i = 0; i < images.size(); ++i )
            layers.emplace_back( i < names.size() ? lowerCase( names[i] ) : std::string{}, std::move( images[i] ) );
        return layers;
    }

    // A layout image that only marks an area (the button places, the text boxes, the battlefield's
    // "battle_scene"): entirely black, or a bare coloured outline on its 2 px rim (the 1024 layout's
    // purple Health_Text / Spell_Points_Text). The original never draws these (UI.md, "region markers").
    bool isRegionMarker( const engine4heroes::Sprite & piece )
    {
        const uint32_t * pixels = piece.image();
        const int32_t width = piece.width();
        const int32_t height = piece.height();
        bool anyOpaque = false;
        bool allDark = true;
        bool rimOnly = width >= 8 && height >= 8;
        for ( int32_t y = 0; y < height; ++y ) {
            for ( int32_t x = 0; x < width; ++x ) {
                const uint32_t pixel = pixels[static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x )];
                if ( ( pixel >> 24 ) == 0 )
                    continue;
                anyOpaque = true;
                if ( ( pixel & 0xFFu ) >= 16 || ( ( pixel >> 8 ) & 0xFFu ) >= 16 || ( ( pixel >> 16 ) & 0xFFu ) >= 16 )
                    allDark = false;
                if ( x >= 2 && y >= 2 && x < width - 2 && y < height - 2 )
                    rimOnly = false;
            }
            if ( !allDark && !rimOnly )
                return false;
        }
        return anyOpaque && ( allDark || rimOnly );
    }

    // The panel's buttons as heroes4.exe's combat window makes them (FUN_0062EC60, COMBAT.md 7): the
    // layout marker they stand on and their art, "layers.button.combat.<art>.h4d" (Released /
    // Highlighted / Pressed / Disabled, 79x55), its top left on the marker's top left. The "melee"
    // place holds one of five mode buttons - melee, strike and return, shoot, move, cast - by the
    // active creature's mode; until there is one (C5) it shows melee.
    struct PanelButtonInfo
    {
        const char * marker;
        const char * art;
    };
    constexpr std::array<PanelButtonInfo, 8> panelButtons{ { { "cast_spell", "cast_spell" },
                                                             { "defend", "defend" },
                                                             { "wait", "wait" },
                                                             { "melee", "melee" },
                                                             { "auto_attack", "auto" },
                                                             { "combat_options", "options" },
                                                             { "retreat", "retreat" },
                                                             { "surrender", "surrender" } } };

    struct PanelButton
    {
        std::string marker;
        engine4heroes::Rect area;
        std::map<std::string, engine4heroes::Sprite> looks; // released / highlighted / pressed / disabled
        // C8d: the melee place's five mode buttons (FUN_0062EC60: +0x120 shoot, +0x124 strike and return, +0x128 melee,
        // +0x12C cast spell, +0x130 move - the modes 0-4), one shown at a time (FUN_00631F90).
        std::array<std::map<std::string, engine4heroes::Sprite>, 5> modeLooks;
    };

    struct CombatLayout
    {
        int32_t width{ 0 }; // 800, 1024 or 1280
        std::vector<engine4heroes::Sprite> art; // drawn as they are, Background first
        engine4heroes::Rect battlefield{ 0, 0, 0, 0 }; // "battle_scene"
        std::vector<PanelButton> buttons;
        // C8: every layer's place by its lower-cased name (the creature panel's markers: creature_icon, health_text,
        // spell_points_text, shots_text, action_text), and the panel's pieces it shows and hides (FUN_00631940): the
        // three stat icons and the ring round the creature's picture.
        std::map<std::string, engine4heroes::Rect> places;
        std::vector<std::pair<std::string, engine4heroes::Sprite>> statIcons;
        engine4heroes::Sprite ring;
    };

    // heroes4.exe picks "layers.combat.0800 / 1024 / 1280" by the screen width (FUN_0062B6A0); the
    // engine's logical screen is one of those sizes, so the largest that fits is the one.
    CombatLayout loadCombatLayout( const int32_t screenWidth )
    {
        CombatLayout layout;
        for ( const char * name : { "layers.combat.1280.h4d", "layers.combat.1024.h4d", "layers.combat.0800.h4d" } ) {
            const int32_t width = std::atoi( std::string( name ).substr( 14, 4 ).c_str() );
            if ( width > screenWidth )
                continue;
            std::vector<std::pair<std::string, engine4heroes::Sprite>> layers = loadNamedLayers( name );
            if ( layers.empty() )
                continue;
            layout.width = width;
            for ( auto & [pieceName, sprite] : layers ) {
                layout.places[pieceName] = { sprite.x(), sprite.y(), sprite.width(), sprite.height() };
                if ( pieceName == "battle_scene" ) {
                    layout.battlefield = { sprite.x(), sprite.y(), sprite.width(), sprite.height() };
                    continue;
                }
                const auto button = std::find_if( panelButtons.begin(), panelButtons.end(), [&pieceName]( const PanelButtonInfo & b ) { return pieceName == b.marker; } );
                if ( button != panelButtons.end() ) {
                    PanelButton panelButton{ pieceName, { sprite.x(), sprite.y(), 0, 0 }, {} };
                    for ( auto & [look, art] : loadNamedLayers( std::string( "layers.button.combat." ) + button->art + ".h4d" ) )
                        panelButton.looks[look] = std::move( art );
                    if ( pieceName == "melee" ) {
                        static constexpr std::array<const char *, 5> modeArt{ "shoot", "strike_and_return", "melee", "cast_spell", "move" };
                        for ( size_t mode = 0; mode < modeArt.size(); ++mode )
                            for ( auto & [look, art] : loadNamedLayers( std::string( "layers.button.combat." ) + modeArt[mode] + ".h4d" ) )
                                panelButton.modeLooks[mode][look] = std::move( art );
                    }
                    if ( const auto released = panelButton.looks.find( "released" ); released != panelButton.looks.end() ) {
                        panelButton.area.width = released->second.width();
                        panelButton.area.height = released->second.height();
                    }
                    layout.buttons.push_back( std::move( panelButton ) );
                    continue;
                }
                if ( sprite.empty() || isRegionMarker( sprite ) )
                    continue;
                if ( pieceName == "health_icon" || pieceName == "spell_points_icon" || pieceName == "shots_icon" ) {
                    layout.statIcons.emplace_back( pieceName, std::move( sprite ) );
                    continue;
                }
                if ( pieceName == "ring_released" ) {
                    layout.ring = std::move( sprite );
                    continue;
                }
                if ( pieceName == "background" )
                    layout.art.insert( layout.art.begin(), std::move( sprite ) );
                else
                    layout.art.push_back( std::move( sprite ) );
            }
            break;
        }
        return layout;
    }

    // A creature's 52 px picture (layers.icons.creatures.52 by keyword, else by name): heroes4.exe's creature picture
    // takes the 52 px set for a window lower than 82 px (FUN_00656B10), as every combat layout's creature_icon is.
    const engine4heroes::Sprite * creaturePicture( const int32_t creature )
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> icons = loadNamedLayers( "layers.icons.creatures.52.h4d" );
        const std::string keyword = lowerCase( AdvActor::creatureKeyword( creature ) );
        const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( creature );
        const std::string name = info != nullptr ? lowerCase( info->name ) : std::string();
        for ( const std::string & wanted : { keyword, name } )
            for ( const auto & [iconName, icon] : icons )
                if ( !wanted.empty() && iconName == wanted && !icon.empty() )
                    return &icon;
        return nullptr;
    }

    // C8d: heroes4.exe's scroll menu (t_scroll_menu: FUN_00838100 builds it, FUN_00838630 adds an item, FUN_008390D0 shows
    // it; COMBAT.md 16e) on layers.dialog.scroll_menu: the top_bar, then the items - text in prose_antique.20 (font 0x14),
    // black, centred across text_size's 125 px, each its wrapped height + 12 - over the body (left, background, right tiled
    // down), the parchment and bottom_border closing it; it unrolls 40 px a 20 ms tick with the "frame NNN" curls. The
    // hovered item: white on a filled bar. Returns the chosen item's index, -1 when dismissed. `anchor`: the button.
    int32_t showScrollMenu( const std::vector<std::string> & items, const engine4heroes::Rect & anchor, const std::string & previewPath = {} )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> pieces = loadNamedLayers( "layers.dialog.scroll_menu.h4d" );
        const auto find = [&]( const std::string & name ) -> const engine4heroes::Sprite * {
            for ( const auto & [pieceName, sprite] : pieces )
                if ( pieceName == name && !sprite.empty() )
                    return &sprite;
            return nullptr;
        };
        const engine4heroes::Sprite * topBar = find( "top_bar" );
        const engine4heroes::Sprite * textSize = find( "text_size" );
        const engine4heroes::Sprite * left = find( "left" );
        const engine4heroes::Sprite * right = find( "right" );
        const engine4heroes::Sprite * background = find( "background" );
        const engine4heroes::Sprite * parchment = find( "parchment" );
        const engine4heroes::Sprite * bottom = find( "bottom_border" );
        const engine4heroes::Sprite * bottomSize = find( "bottom_border_size" );
        if ( topBar == nullptr || textSize == nullptr || left == nullptr || right == nullptr || background == nullptr || bottom == nullptr || bottomSize == nullptr
             || items.empty() )
            return -1;
        std::vector<const engine4heroes::Sprite *> curls;
        for ( int32_t i = 10; i >= 1; --i ) {
            char name[16];
            std::snprintf( name, sizeof( name ), "frame %03d", i );
            if ( const engine4heroes::Sprite * curl = find( name ) )
                curls.push_back( curl );
        }
        const engine4heroes::FontType font{ engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY };
        std::vector<engine4heroes::Rect> rows; // relative to the menu
        int32_t end = textSize->y();
        for ( const std::string & item : items ) {
            const int32_t height = engine4heroes::Text{ item, font }.height( textSize->width() ) + 12;
            rows.push_back( { textSize->x(), end, textSize->width(), height } );
            end += height;
        }
        const int32_t totalHeight = end + bottomSize->height();
        // 🟡 Its place: the main menu's scroll menu convention (left of the button, its rows level with it), kept on the screen.
        const int32_t menuX = std::clamp( anchor.x - topBar->width() + 18, 0, std::max( 0, display.width() - topBar->width() ) );
        const int32_t menuY = std::clamp( anchor.y - 80, 0, std::max( 0, display.height() - totalHeight ) );
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );

        const auto drawMenu = [&]( const int32_t visibleEnd, const int32_t hovered ) {
            engine4heroes::Copy( under, display );
            const int32_t bodyTop = background->y();
            for ( int32_t y = bodyTop; y < visibleEnd; y += background->height() ) {
                const int32_t h = std::min( background->height(), visibleEnd - y );
                for ( const engine4heroes::Sprite * column : { left, background, right } )
                    engine4heroes::Blit( *column, 0, 0, display, menuX + column->x(), menuY + y, column->width(), h );
            }
            if ( visibleEnd >= end ) {
                if ( parchment != nullptr )
                    engine4heroes::Blit( *parchment, 0, 0, display, menuX + parchment->x(), menuY + end, parchment->width(), bottomSize->height() );
                engine4heroes::Blit( *bottom, display, menuX + bottom->x(), menuY + end + bottom->y() - bottomSize->y() );
                for ( size_t i = 0; i < rows.size(); ++i ) {
                    const engine4heroes::Rect r{ menuX + rows[i].x, menuY + rows[i].y, rows[i].width, rows[i].height };
                    // 🟡 The highlight bar's colour (FUN_0059EBC0( 200, 8 )) as the main menu's scroll menu draws it.
                    if ( static_cast<int32_t>( i ) == hovered )
                        engine4heroes::Fill( display, r.x, r.y, r.width, r.height, 0xFFA75A55u );
                    const engine4heroes::Text text{ items[i], { engine4heroes::FontSize::NORMAL,
                                                                static_cast<int32_t>( i ) == hovered ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY } };
                    text.draw( r.x, r.y + 6, r.width, display );
                }
            }
            else if ( !curls.empty() ) {
                const size_t frame = std::min( curls.size() - 1, static_cast<size_t>( ( visibleEnd - bodyTop ) * static_cast<int32_t>( curls.size() ) / std::max( 1, end - bodyTop ) ) );
                const engine4heroes::Sprite * curl = curls[frame];
                engine4heroes::Blit( *curl, display, menuX + curl->x(), menuY + visibleEnd + curl->y() - bottom->y() );
            }
            engine4heroes::Blit( *topBar, display, menuX + topBar->x(), menuY + topBar->y() );
            display.render();
        };
        if ( !previewPath.empty() ) {
            drawMenu( end, 0 );
            engine4heroes::save( display, previewPath );
            engine4heroes::Copy( under, display );
            return -1;
        }
        // FUN_008390D0's timer (20 ms): the body unrolls 40 px a tick.
        for ( int32_t visible = background->y(); visible < end; visible += 40 ) {
            events.HandleEvents( false, true );
            drawMenu( visible, -1 );
            std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
        }
        int32_t hovered = -2;
        while ( events.HandleEvents( true, true ) ) {
            const engine4heroes::Point mouse = events.getMouseCursorPos();
            int32_t now = -1;
            for ( size_t i = 0; i < rows.size(); ++i )
                if ( engine4heroes::Rect{ menuX + rows[i].x, menuY + rows[i].y, rows[i].width, rows[i].height } & mouse )
                    now = static_cast<int32_t>( i );
            if ( now != hovered ) {
                hovered = now;
                drawMenu( end, hovered );
            }
            if ( events.MouseClickLeft() ) {
                engine4heroes::Copy( under, display );
                display.render();
                return hovered;
            }
            if ( events.isMouseRightButtonPressed() || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                engine4heroes::Copy( under, display );
                display.render();
                return -1;
            }
        }
        return -1;
    }

    // C8d: a floating number (FUN_005661F0, COMBAT.md 16f): "-%i" in the stack's player colour (FUN_005F7420) with a black
    // second colour, in the font for (battlefield width x 40 / 1180) px, the combat_messages icon after it.
    struct FloatingNumber
    {
        std::string text;
        uint32_t colour{ 0xFFFFFFFFu };
        std::string icon; // layers.icons.combat_messages: damage, death, ...
        int32_t x{ 0 }; // the screen point it starts at
        int32_t y{ 0 };
        uint32_t start{ 0 };
    };

    // The player colours of the numbers (FUN_005F7420's table, stored blue-green-red): red, blue, green, orange, purple,
    // teal, gray.
    uint32_t playerNumberColour( const int32_t player )
    {
        static constexpr std::array<uint32_t, 7> colours{ 0xFFFF0000u, 0xFF203EFFu, 0xFF64FF30u, 0xFFFFA021u, 0xFFFF27FFu, 0xFF03D9FFu, 0xFFD9D9D9u };
        return colours[static_cast<size_t>( std::clamp( player, 0, 6 ) )];
    }

    // The number's text in that colour: the white font drawn on a clear image and tinted.
    engine4heroes::Image colouredText( const std::string & text, const engine4heroes::FontSize size, const uint32_t colour )
    {
        const engine4heroes::Text line{ text, { size, engine4heroes::FontColor::WHITE } };
        engine4heroes::Image image( std::max( 1, line.width() + 2 ), std::max( 1, line.height() + 2 ) );
        image.reset();
        line.draw( 0, 0, image );
        uint32_t * pixels = image.image();
        const uint32_t r = ( colour >> 16 ) & 0xFFu, g = ( colour >> 8 ) & 0xFFu, b = colour & 0xFFu;
        for ( int32_t i = 0; i < image.width() * image.height(); ++i ) {
            const uint32_t p = pixels[i];
            if ( ( p >> 24 ) == 0 )
                continue;
            // The image keeps red in the low byte (0xAABBGGRR).
            pixels[i] = ( p & 0xFF000000u ) | ( ( ( p >> 16 ) & 0xFFu ) * b / 255 ) << 16 | ( ( ( p >> 8 ) & 0xFFu ) * g / 255 ) << 8 | ( ( p & 0xFFu ) * r / 255 );
        }
        return image;
    }

    // C8c: the stack dialog (t_dialog_combat_creature, FUN_006A2940, COMBAT.md 16) on layers.dialog.combat.creature, drawn
    // centred over the screen: the creature's 82 px picture in the ring, "<count> <Name>" and its alignment, the statistics
    // (FUN_006A5060) each on a Value_Background under its icon, morale and luck, up to five ability icons, and the spell
    // effect columns' headers. `area` gets each piece's place on the screen, for the help.
    void drawCreatureDialog( engine4heroes::Image & output, const CombatArmies::Figure & figure,
                             std::vector<std::pair<std::string, engine4heroes::Rect>> & area )
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> layout = loadNamedLayers( "layers.dialog.combat.creature.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> pictures82 = loadNamedLayers( "layers.icons.creatures.82.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> moraleIcons = loadNamedLayers( "layers.icons.morale.44.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> abilityIcons = loadNamedLayers( "layers.icons.skills.creature.52.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> okArt = loadNamedLayers( "layers.button.ok.h4d" );
        const auto find = []( const std::vector<std::pair<std::string, engine4heroes::Sprite>> & pieces, const std::string & name ) -> const engine4heroes::Sprite * {
            for ( const auto & [pieceName, sprite] : pieces )
                if ( pieceName == name && !sprite.empty() )
                    return &sprite;
            return nullptr;
        };
        const engine4heroes::Sprite * background = find( layout, "background" );
        if ( background == nullptr )
            return;
        const int32_t left = ( output.width() - background->width() ) / 2;
        const int32_t top = ( output.height() - background->height() ) / 2;
        area.clear();
        const auto place = [&]( const std::string & name ) -> engine4heroes::Rect {
            const engine4heroes::Sprite * marker = find( layout, name );
            return marker == nullptr ? engine4heroes::Rect{ 0, 0, 0, 0 } : engine4heroes::Rect{ left + marker->x(), top + marker->y(), marker->width(), marker->height() };
        };
        const auto centred = [&]( const engine4heroes::Sprite & sprite, const engine4heroes::Rect & box ) {
            engine4heroes::Blit( sprite, output, box.x + ( box.width - sprite.width() ) / 2, box.y + ( box.height - sprite.height() ) / 2 );
        };
        // FUN_006A7020(marker, text, font height (0: the marker's), centred): black.
        const auto write = [&]( const std::string & marker, const std::string & text, const int32_t fontHeight = 0 ) {
            const engine4heroes::Rect box = place( marker );
            if ( box.width <= 0 || text.empty() )
                return;
            const engine4heroes::Text line{ text, { engine4heroes::fontForBoxHeight( fontHeight > 0 ? fontHeight : box.height ), engine4heroes::FontColor::GRAY } };
            line.draw( box.x + ( box.width - line.width() ) / 2, box.y + ( box.height - line.height() ) / 2, output );
        };

        engine4heroes::Blit( *background, output, left + background->x(), top + background->y() );
        // The picture (the creature's vtable +0x48 at 0x52 px: the 82 px set) at the portrait marker, the ring over it.
        if ( !figure.stack.hero ) {
            std::string keyword = lowerCase( AdvActor::creatureKeyword( figure.stack.creature ) );
            const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( figure.stack.creature );
            const engine4heroes::Sprite * picture = find( pictures82, keyword );
            if ( picture == nullptr && info != nullptr )
                picture = find( pictures82, lowerCase( info->name ) );
            if ( picture != nullptr ) {
                const engine4heroes::Rect r = place( "portrait" );
                engine4heroes::Blit( *picture, output, r.x, r.y );
            }
        }
        // The art: every piece but the markers, the frame's own variants and the two morale pictures it never shows.
        static const std::array<const char *, 6> skipped{ "background", "portrait_ring", "value_background", "bad_morale", "good_morale", "ok_button" };
        for ( const auto & [name, sprite] : layout ) {
            if ( sprite.empty() || isRegionMarker( sprite ) || std::find( skipped.begin(), skipped.end(), name ) != skipped.end() )
                continue;
            engine4heroes::Blit( sprite, output, left + sprite.x(), top + sprite.y() );
            area.emplace_back( name, engine4heroes::Rect{ left + sprite.x(), top + sprite.y(), sprite.width(), sprite.height() } );
        }
        if ( const engine4heroes::Sprite * ring = find( layout, "portrait_ring" ) )
            engine4heroes::Blit( *ring, output, left + ring->x(), top + ring->y() );
        if ( const engine4heroes::Sprite * ok = find( okArt, "released" ) ) {
            const engine4heroes::Rect r = place( "ok_button" );
            engine4heroes::Blit( *ok, output, r.x, r.y );
        }

        if ( figure.stack.hero )
            return; // 🟡 a hero's page (level, class, skills, its statistics) comes with C11
        const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( figure.stack.creature );
        CombatMelee::Numbers numbers;
        if ( info == nullptr || !CombatMelee::numbers( figure, numbers ) )
            return;
        // "%i " + the name, capitalised (FUN_0074F600); the alignment (FUN_008A8E70).
        std::string name = std::to_string( figure.stack.count ) + " " + ( figure.stack.count == 1 ? info->name : info->plural );
        if ( figure.stack.count > 0 )
            name[std::to_string( figure.stack.count ).size() + 1] = static_cast<char>( std::toupper( static_cast<unsigned char>( name[std::to_string( figure.stack.count ).size() + 1] ) ) );
        write( "name", name );
        write( "alignment", Game::creatureAlignmentName( figure.stack.creature ) );

        // Each value on a Value_Background (8 px up and left of the value's box, as the layout's own one under Shots_Value).
        const std::string notApplicable = Game::Town::stringsText( "not_applicable.dialog" );
        const bool shooter = figure.stack.ranged;
        const double z = figure.defending ? 1.25 : 1.0;
        const std::vector<std::tuple<std::string, std::string, int32_t>> values{
            { "hit_points_value", std::to_string( numbers.hitPoints ), 0 },
            { "wounds_value", std::to_string( std::max( 0, numbers.hitPoints - figure.wounds ) ), 0 },
            { "melee_attack_value", std::to_string( static_cast<int32_t>( ( shooter ? numbers.attack * 0.5 : numbers.attack ) * CombatEffects::attackFactor( figure, false ) ) ), 0 },
            { "damage_value", std::to_string( std::max( 1, numbers.damageLow ) ) + "-" + std::to_string( std::max( 1, numbers.damageHigh ) ), 16 },
            { "ranged_attack_value", shooter ? std::to_string( static_cast<int32_t>( numbers.attack * CombatEffects::attackFactor( figure, true ) ) ) : notApplicable, shooter ? 0 : 16 },
            { "shots_value", !shooter ? notApplicable : CombatMelee::hasAbility( figure, "unlimited_shots" ) ? Game::Town::stringsText( "infinity_abbreviation.misc" )
                                                                                                    : std::to_string( figure.shots ),
              shooter ? 0 : 16 },
            { "melee_defense_value", std::to_string( static_cast<int32_t>( numbers.defense * z * CombatEffects::defenseFactor( figure, false ) ) ), 0 },
            { "ranged_defense_value", std::to_string( static_cast<int32_t>( numbers.defense * z * CombatEffects::defenseFactor( figure, true ) ) ), 0 },
            { "movement_value", std::to_string( CombatEffects::movement( figure ) / 300 ), 0 }, // C10e: with the effects
            { "speed_value", std::to_string( CombatEffects::speed( figure ) ), 0 },
            { "spell_points_value", "0", 0 } };
        const engine4heroes::Sprite * valueBackground = find( layout, "value_background" );
        for ( const auto & [marker, text, fontHeight] : values ) {
            const engine4heroes::Rect r = place( marker );
            if ( valueBackground != nullptr && r.width > 0 )
                engine4heroes::Blit( *valueBackground, output, r.x - 8, r.y - 8 );
            write( marker, text, fontHeight );
        }
        // Morale and luck (C9, FUN_005F0020 / vtable +0x34): the 44 px icon of the value ("<n> morale") and "0" / "%+i".
        for ( const auto & [marker, word, value] : { std::tuple<const char *, const char *, int32_t>{ "morale", "morale", CombatTurns::morale( figure ) },
                                                     { "luck", "luck", CombatTurns::luck( figure ) } } ) {
            if ( const engine4heroes::Sprite * icon = find( moraleIcons, std::to_string( value ) + " " + word ) )
                centred( *icon, place( marker ) );
            write( std::string( marker ) + "_text", value == 0 ? std::string( "0" ) : ( value > 0 ? "+" : "" ) + std::to_string( value ) );
        }
        // The abilities (the creature's traits +0xC0 list, FUN_00851C90): up to five icons in skill_1..5.
        int32_t slot = 1;
        for ( const std::string ability : Game::creatureAbilityKeywords( figure.stack.creature ) ) {
            if ( slot > 5 )
                break;
            if ( const engine4heroes::Sprite * icon = find( abilityIcons, lowerCase( ability ) ) ) {
                const engine4heroes::Rect r = place( "skill_" + std::to_string( slot ) );
                centred( *icon, r );
                area.emplace_back( "ability:" + ability, r );
                ++slot;
            }
        }
    }

    // The combat screen's arrow (layers.cursor.combat.normal, its hot spot at the tip).
    void showCombatPointer()
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> pointer = loadNamedLayers( "layers.cursor.combat.normal.h4d" );
        if ( pointer.empty() || pointer.front().second.empty() ) {
            Cursor::Get().SetThemes( Cursor::POINTER, true );
            return;
        }
        Cursor::Get().setCustomImage( pointer.front().second, { 0, 0 } );
    }

    // The battlefield: its ground (C2), obstacles (C3) and armies (C4), drawn at 1180x1024 as the game
    // builds it and shrunk for the 800 and 1024 screens (692x600, 885x768) the way FUN_00587620 does.
    struct BattleScene
    {
        Battlefield::Field field;
        TerrainRaster::Surface ground; // the ground alone, full size
        std::vector<CombatObstacles::Sprite> obstacles;
        std::vector<CombatObstacles::Obstacle> obstacleList; // what stands in the way (C5's path search)
        CombatArmies::Armies armies;
        engine4heroes::Rect area{ 0, 0, 0, 0 };
        int32_t family{ 1 }; // the battle tile's terrain family, for the grid's colours
        // What the turn adds (C5): the acting stack's reach (shaded) and the grid.
        CombatTurns::Reach reach;
        bool showGrid{ false };
        bool showShading{ true };
        // C6: the blows' random numbers (FUN_00603690 drawn at the stacks' ids).
        uint32_t seed{ 0 };
        Battlefield::BattleRandom blows{ 0 };
        std::vector<CombatObstacles::Sprite> missiles; // C7: in flight now

        BattleScene( const Game::CombatSetup & setup, const engine4heroes::Rect & sceneArea )
            : area( sceneArea )
        {
            // heroes4.exe seeds each battle with the CRT's rand() (FUN_0080DAF0); H4_BATTLE_SEED fixes it
            // for checks.
            seed = std::random_device{}();
            if ( const char * fixed = std::getenv( "H4_BATTLE_SEED" ) )
                seed = static_cast<uint32_t>( std::strtoul( fixed, nullptr, 10 ) );
            Battlefield::Site site;
            site.map = setup.map;
            site.level = setup.level;
            site.x = setup.row - 1;
            site.y = setup.col - 1;
            field = Battlefield::generate( site, seed );
            std::cout << "Battlefield (seed " << seed << ")" << ( field.river ? ", with a river" : "" ) << ", shifted " << field.shiftX << "," << field.shiftY << ":";
            for ( size_t type = 0; type < field.cells.size(); ++type )
                if ( field.cells[type] > 0 )
                    std::cout << " " << field.cells[type] << "x terrain " << type;
            std::cout << std::endl;

            ground = Battlefield::render( field );
            const CombatObstacles::Placement placement = CombatObstacles::place( field, seed );
            int32_t missing = 0;
            obstacles = CombatObstacles::sprites( field, placement.obstacles, missing );
            obstacleList = placement.obstacles;
            static constexpr std::array<int32_t, 19> familyOf{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 4, 5, 1, 1, 1, 4, 4, 1, 1 };
            family = setup.terrain >= 0 && setup.terrain < 19 ? familyOf[static_cast<size_t>( setup.terrain )] : 1;
            std::cout << "Obstacles: " << placement.obstacles.size() << " (" << placement.placed << " placed, " << placement.clearedForPassage << " cleared in "
                      << placement.passages << " passages" << ( missing > 0 ? ", " + std::to_string( missing ) + " models missing" : std::string() ) << ")" << std::endl;

            armies = CombatArmies::place( setup, placement.obstacles, seed );
            // The stacks' ids (+0xA30, from the battlefield's counter +0x438; 🟡 counted from 1 in placing order),
            // which the blows' draws are keyed by with the counter less one as the modulus.
            for ( size_t i = 0; i < armies.figures.size(); ++i ) {
                armies.figures[i].id = static_cast<int32_t>( i ) + 1;
                // C7: the shots a shooter brings (table.creatures Shots, creature +0xBC).
                if ( const Game::Town::CreatureInfo * creature = armies.figures[i].stack.hero ? nullptr : Game::Town::creatureInfoById( armies.figures[i].stack.creature ) )
                    armies.figures[i].shots = armies.figures[i].stack.ranged ? creature->shots : 0;
            }
            blows = Battlefield::BattleRandom( seed, static_cast<uint32_t>( armies.figures.size() ) );
            for ( const CombatArmies::Figure & figure : armies.figures )
                std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": "
                          << ( figure.stack.hero ? std::string( "hero" ) : std::to_string( figure.stack.count ) + "x#" + std::to_string( figure.stack.creature ) )
                          << " (" << figure.stack.figure << ", size " << figure.size << ") at " << figure.row << "," << figure.col
                          << ( figure.model == nullptr ? ", no art" : "" ) << std::endl;
        }

        // The frame each sprite shows at `timeMs`, to tell when the scene must be drawn again.
        std::vector<int32_t> frames( const uint32_t timeMs ) const
        {
            std::vector<int32_t> result;
            for ( const CombatObstacles::Sprite & sprite : CombatArmies::sprites( field, armies ) )
                result.push_back( sprite.frame >= 0 ? sprite.frame : sprite.model->frameCount() > 1 ? sprite.model->frameAt( timeMs, sprite.phase ) : 0 );
            // The acting stack's label animates too.
            for ( const CombatArmies::Figure & figure : armies.figures )
                if ( figure.active )
                    result.push_back( static_cast<int32_t>( timeMs / 100 ) );
            return result;
        }

        engine4heroes::Image render( const uint32_t timeMs ) const
        {
            TerrainRaster::Surface surface = ground;
            if ( showGrid )
                CombatTurns::drawGrid( surface, field, family );
            if ( showShading )
                CombatTurns::drawShading( surface, field, armies, reach );
            std::vector<CombatObstacles::Sprite> sprites = obstacles;
            for ( const CombatObstacles::Sprite & figure : CombatArmies::sprites( field, armies ) )
                sprites.push_back( figure );
            for ( const CombatObstacles::Sprite & missile : missiles )
                sprites.push_back( missile );
            CombatObstacles::drawSprites( surface, std::move( sprites ), timeMs );
            if ( area.width > 0 && area.height > 0 && ( area.width != surface.width || area.height != surface.height ) ) {
                TerrainRaster::Surface shrunk;
                shrunk.resize( area.width, area.height );
                Battlefield::downscale( surface, shrunk );
                surface = std::move( shrunk );
            }
            engine4heroes::Image image( surface.width, surface.height );
            uint32_t * out = image.image();
            for ( size_t i = 0; i < surface.pixels.size(); ++i )
                out[i] = TerrainRaster::rgb565ToImagePixel( surface.pixels[i] );
            // 🟡 The labels go on the shrunk field unshrunk (heroes4.exe shrinks them with it).
            CombatArmies::drawLabels( image, field, armies, 0, 0, static_cast<double>( surface.width ) / Battlefield::fieldWidth,
                                      static_cast<double>( surface.height ) / Battlefield::fieldHeight, timeMs );
            return image;
        }
    };

    // FUN_005798C0: what surrendering costs a side (COMBAT.md 15a) - every living creature's gold cost (traits +0x78) x its
    // count, (level + 1) x 500 a hero (FUN_00731BE0), times the better of its heroes' Charm (90 80 75 70 65 %, the table at
    // 0x009946C4) and Diplomacy (80 70 60 55 50 %, 0x009946DC) - 100 % without either - truncated.
    int32_t surrenderCost( const CombatArmies::Armies & armies, const int32_t side )
    {
        static constexpr std::array<int32_t, 6> charmPercent{ 100, 90, 80, 75, 70, 65 };
        static constexpr std::array<int32_t, 6> diplomacyPercent{ 100, 80, 70, 60, 55, 50 };
        int32_t total = 0;
        int32_t charm = -1;
        int32_t diplomacy = -1;
        for ( const CombatArmies::Figure & figure : armies.figures ) {
            if ( figure.side != side )
                continue;
            if ( figure.stack.hero ) {
                total += ( figure.stack.level + 1 ) * 500;
                charm = std::max( charm, figure.stack.charm );
                diplomacy = std::max( diplomacy, figure.stack.diplomacy );
            }
            else if ( figure.stack.count > 0 ) {
                if ( const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( figure.stack.creature ) )
                    total += info->cost[0] * figure.stack.count;
            }
        }
        const int32_t percent = std::min( charmPercent[static_cast<size_t>( std::clamp( charm, -1, 4 ) + 1 )],
                                          diplomacyPercent[static_cast<size_t>( std::clamp( diplomacy, -1, 4 ) + 1 )] );
        return static_cast<int32_t>( static_cast<double>( static_cast<float>( total ) * static_cast<float>( percent ) ) * 0.01 );
    }

    std::string replaceAll( std::string text, const std::string & token, const std::string & value )
    {
        for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
            text.replace( at, token.size(), value );
        return text;
    }

    // The creature panel's action message (C8, C10b, C10c): a strings.text key, "=<text>" shown as it is (a spell's name), or
    // "cause_effect:<spell name>" - combat_action.cause_effect with the spell's name in it (FUN_00554320).
    std::string actionText( const std::string & key )
    {
        if ( key.rfind( '=', 0 ) == 0 )
            return key.substr( 1 );
        static const std::string causeEffect = "cause_effect:";
        if ( key.rfind( causeEffect, 0 ) == 0 ) {
            const std::string name = key.substr( causeEffect.size() );
            std::string text = Game::Town::stringsText( "combat_action.cause_effect" );
            for ( const char * token : { "%spell_name", "%Spell_Name", "%Spell_name", "%Spell", "%spell" } )
                text = replaceAll( text, token, name );
            return text.empty() ? name : text;
        }
        return Game::Town::stringsText( key );
    }

    void logArmy( const char * side, const Game::CombatArmy & army )
    {
        std::cout << "  " << side << ": " << army.name << " (player " << static_cast<int>( army.player ) << ( army.hero ? ", with a hero" : "" ) << ")";
        for ( const auto & [creature, count] : army.creatures )
            std::cout << " " << count << "x#" << creature;
        std::cout << std::endl;
    }
}

namespace Game
{
    CombatOutcome showCombatScreen( const CombatSetup & setup )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowBackdropPause stillBackdrop; // the battle covers the adventure map

        std::cout << "Battle on terrain " << setup.terrain << ":" << std::endl;
        logArmy( "attacker", setup.attacker );
        logArmy( "defender", setup.defender );

        const CombatLayout layout = loadCombatLayout( display.width() );
        if ( layout.width == 0 ) {
            std::cout << "layers.combat.* not found: no battle screen" << std::endl;
            return CombatOutcome::LEFT;
        }

        // The battle starts with combat.start (heroes4.exe's adventure sound 0x20) and one of the six
        // combat tracks at random (FUN_0062B6A0: rand() % 6); the map's music comes back afterwards.
        const AudioManager::MusicRestorer restoreMusic;
        AudioManager::setAmbientSounds( {} );
        AudioManager::PlaySound( AudioId::COMBAT_START );
        AudioManager::PlayMusicAsync( AudioId::COMBAT_MUSIC_1 + std::rand() % 6, Music::PlaybackMode::REWIND_AND_PLAY_INFINITE );

        const auto buttonAt = [&layout]( const std::string & marker ) -> const PanelButton * {
            for ( const PanelButton & b : layout.buttons )
                if ( b.marker == marker )
                    return &b;
            return nullptr;
        };
        BattleScene scene( setup, layout.battlefield );
        // C8b: the Options dialog's choices last from battle to battle (🟡 heroes4.exe keeps them in its settings).
        static Game::CombatOptions combatOptions;
        scene.showShading = combatOptions.movementShadow;
        scene.showGrid = combatOptions.grid;
        // FUN_00632CF0 / FUN_0057A5B0: Retreat needs a hero of the side (else no_heroes.misc) and a town to go to (else
        // no_town_after_retreat.combat), then asks wish_to_retreat.combat with %town_name. 🟡 The other refusals (a town
        // under siege, too close, a script's override) come from the map's battle record and are not built yet.
        const auto askRetreat = [&]() {
            const Game::CombatArmy & side = scene.armies.sides[0];
            const bool hero = std::any_of( scene.armies.figures.begin(), scene.armies.figures.end(),
                                           []( const CombatArmies::Figure & f ) { return f.side == 0 && f.stack.hero; } );
            std::string refusal;
            if ( !hero )
                refusal = Game::Town::stringsText( "no_heroes.misc" );
            else if ( side.retreatTown.empty() )
                refusal = Game::Town::stringsText( "no_town_after_retreat.combat" );
            if ( !refusal.empty() ) {
                std::cout << "  cannot retreat: " << refusal << std::endl;
                if ( std::getenv( "H4_AUTO_YES" ) == nullptr )
                    Game::showAdventureMessage( "", refusal, {} );
                return false;
            }
            const std::string question = replaceAll( Game::Town::stringsText( "wish_to_retreat.combat" ), "%town_name", side.retreatTown );
            std::cout << "  Question: " << question << std::endl;
            const bool yes = std::getenv( "H4_AUTO_YES" ) != nullptr || Game::askAdventureQuestion( "", question );
            std::cout << "  retreat to " << side.retreatTown << ( yes ? ": yes" : ": no" ) << std::endl;
            return yes;
        };
        // FUN_00632E80 / FUN_0057B1F0: Surrender is refused against neutral creatures and without a town to go to, and when
        // the cost (FUN_005798C0) is more than the player's gold (insufficient_gold.combat); otherwise wish_to_surrender.combat
        // with %surrender_cost and %town_name.
        const auto askSurrender = [&]() {
            const Game::CombatArmy & side = scene.armies.sides[0];
            const int32_t cost = surrenderCost( scene.armies, 0 );
            std::string refusal;
            if ( scene.armies.sides[1].player >= 6 )
                refusal = Game::Town::stringsText( "no_surrender_to_neutral.combat" );
            else if ( side.retreatTown.empty() )
                refusal = Game::Town::stringsText( "no_town_after_surrender.combat" );
            else if ( cost > side.gold )
                refusal = Game::Town::stringsText( "insufficient_gold.combat" );
            if ( !refusal.empty() ) {
                std::cout << "  cannot surrender (cost " << cost << ", gold " << side.gold << "): " << refusal << std::endl;
                if ( std::getenv( "H4_AUTO_YES" ) == nullptr )
                    Game::showAdventureMessage( "", refusal, {} );
                return false;
            }
            const std::string question = replaceAll( replaceAll( Game::Town::stringsText( "wish_to_surrender.combat" ), "%surrender_cost", std::to_string( cost ) ),
                                                     "%town_name", side.retreatTown );
            std::cout << "  Question: " << question << std::endl;
            const bool yes = std::getenv( "H4_AUTO_YES" ) != nullptr || Game::askAdventureQuestion( "", question );
            std::cout << "  surrender for " << cost << " gold to " << side.retreatTown << ( yes ? ": yes" : ": no" ) << std::endl;
            return yes;
        };
        // The figures' animations run on the battle's clock (heroes4.exe: timeGetTime()).
        const auto start = std::chrono::steady_clock::now();
        const auto clock = [&start]() {
            return static_cast<uint32_t>( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - start ).count() );
        };

        // C5: whose turn it is (COMBAT.md 11a). The played side is the attacker; the computer's stacks pass
        // their turn until the battle AI (C13).
        int32_t lastSide = 1; // FUN_00561150
        int32_t round = 1;
        int32_t acting = -1;
        uint32_t computerUntil = 0;
        CombatTurns::Walk walk;
        // C6: a blow - the enemy stack the walk ends at (-1: none) and the exchange playing.
        int32_t attackTarget = -1;
        CombatMelee::Exchange exchange;
        size_t exchangeLogged = 0;
        size_t numbersShown = 0; // C8d / C10a: how many of the exchange's losses have their floating numbers up
        std::vector<CombatMelee::Place> attackPlaces; // where the acting stack can strike `attackPlacesFor` from
        int32_t attackPlacesFor = -1;
        // C9: the morale messages to show (figure, strings.text key), and a stack frozen in bad morale playing its fidget
        // until `moralePauseUntil` before the next stack is picked (FUN_005F3710 / FUN_005F32A0; 🟡 1 s here). Headless
        // checks skip the pause.
        std::vector<std::pair<int32_t, std::string>> moraleEvents;
        uint32_t moralePauseUntil = 0;
        int32_t frozenFigure = -1;
        const bool instantMorale = std::getenv( "H4_COMBAT_SHOT" ) != nullptr;
        // Headless check: H4_COMBAT_MORALE=<attacker morale>,<attacker luck>,<defender morale>,<defender luck> gives every stack
        // of each side those values (C9).
        if ( const char * values = std::getenv( "H4_COMBAT_MORALE" ) ) {
            std::array<int32_t, 4> v{};
            std::sscanf( values, "%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3] );
            for ( CombatArmies::Figure & figure : scene.armies.figures ) {
                figure.stack.morale = v[static_cast<size_t>( figure.side * 2 )];
                figure.stack.luck = v[static_cast<size_t>( figure.side * 2 + 1 )];
            }
        }
        // FUN_005ED400 at the start: the first round's morale rolls.
        CombatTurns::newRound( scene.armies, scene.blows );
        // C10c (COMBAT.md 18f): an exchange that is the acting stack's poison at the start of its turn, and a lost turn's pause
        // (its spell's name on the panel) before the next stack.
        bool poisonTick = false;
        uint32_t lostTurnUntil = 0;
        std::function<void( uint32_t, bool )> beginTurn;
        std::function<void( uint32_t )> startTurn;
        startTurn = [&]( const uint32_t now ) {
            for ( CombatArmies::Figure & figure : scene.armies.figures )
                figure.active = false;
            scene.reach = CombatTurns::Reach{};
            attackPlacesFor = -1;
            for ( ;; ) {
                acting = CombatTurns::nextFigure( scene.armies, lastSide );
                if ( acting < 0 ) {
                    CombatTurns::newRound( scene.armies, scene.blows );
                    ++round;
                    acting = CombatTurns::nextFigure( scene.armies, lastSide );
                }
                if ( acting < 0 )
                    return;
                // FUN_005F3710: the stack's morale is checked once a round as it comes to act.
                CombatArmies::Figure & candidate = scene.armies.figures[static_cast<size_t>( acting )];
                const int32_t result = CombatTurns::checkMorale( candidate );
                if ( result == 2 ) {
                    std::cout << "Round " << round << ": " << ( candidate.side == 0 ? "attacker" : "defender" ) << " slot " << candidate.slot
                              << ": good morale (roll " << candidate.moraleRoll << ")" << std::endl;
                    moraleEvents.emplace_back( acting, "combat_action.good_morale" );
                }
                if ( result != 1 )
                    break;
                // Bad morale: "Bad Morale", the fidget, and the stack acts later this round (its key without the 1000).
                std::cout << "Round " << round << ": " << ( candidate.side == 0 ? "attacker" : "defender" ) << " slot " << candidate.slot
                          << ": bad morale (roll " << candidate.moraleRoll << "), it waits" << std::endl;
                moraleEvents.emplace_back( acting, "combat_action.bad_morale" );
                if ( !instantMorale ) {
                    candidate.action = "fidget";
                    candidate.frame = -1;
                    frozenFigure = acting;
                    moralePauseUntil = std::max<uint32_t>( now + 1000, 1 );
                    return;
                }
            }
            CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
            figure.active = true;
            lastSide = figure.side;
            CombatTurns::activate( scene.armies, static_cast<size_t>( acting ) );
            std::cout << "Round " << round << ": " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << " acts (speed "
                      << figure.stack.speed << ", movement " << figure.stack.movement << ( figure.stack.flying ? ", flies" : "" ) << ")" << std::endl;
            beginTurn( now, true );
        };
        // FUN_00567EF0 after the activation: the poison (once a round), then a lost turn (Blind, Stun, Terror, Confusion, Wasp
        // Swarm with their name; Frozen silently) - marked as acted, its effects counted down - else the stack's turn.
        beginTurn = [&]( const uint32_t now, const bool poisonFirst ) {
            if ( acting < 0 )
                return;
            CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
            if ( poisonFirst && figure.hasEffect( CombatEffects::POISON ) && !figure.poisonedThisRound && figure.poison > 0 ) {
                figure.poisonedThisRound = true;
                exchange = CombatMelee::Exchange( scene.armies, static_cast<size_t>( acting ), CombatEffects::POISON, figure.poison, scene.blows, now );
                poisonTick = true;
                numbersShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                return;
            }
            if ( CombatEffects::skipsTurn( figure ) ) {
                const int32_t lost = CombatEffects::lostTurn( figure );
                std::cout << "  it loses its turn (" << ( lost >= 0 ? Game::Spells::info( lost ).name : std::string( "Frozen" ) ) << ")" << std::endl;
                if ( lost >= 0 )
                    moraleEvents.emplace_back( acting, "=" + Game::Spells::info( lost ).name );
                figure.acted = true;
                figure.active = false;
                CombatEffects::countDown( figure );
                scene.reach = CombatTurns::Reach{};
                if ( instantMorale )
                    startTurn( now );
                else
                    lostTurnUntil = std::max<uint32_t>( now + ( lost >= 0 ? 1000 : 300 ), 1 );
                return;
            }
            if ( scene.armies.sides[static_cast<size_t>( figure.side )].computer ) {
                computerUntil = now + 700;
                return;
            }
            scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
        };
        const auto endTurn = [&]( const uint32_t now ) {
            if ( acting >= 0 ) {
                scene.armies.figures[static_cast<size_t>( acting )].acted = true;
                // FUN_0056B310 -> FUN_005F2730: its timed effects lose a turn.
                CombatEffects::countDown( scene.armies.figures[static_cast<size_t>( acting )] );
            }
            startTurn( now );
        };
        startTurn( 0 );

        const auto renderStart = std::chrono::steady_clock::now();
        engine4heroes::Image ground = scene.render( 0 );
        std::cout << "Battlefield drawn in "
                  << std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - renderStart ).count() << " ms" << std::endl;
        std::vector<int32_t> shownFrames = scene.frames( 0 );
        // C8d, FUN_005655E0: the mode the acting stack's button shows - its chosen one (+0xB6C), but spell without spell points
        // (🟡 none until C15) and ranged when it cannot shoot (no shots, an enemy engaging it) fall back: spell to ranged, ranged
        // to melee.
        const auto shownMode = [&]() -> int32_t {
            if ( acting < 0 )
                return 2;
            int32_t mode = scene.armies.figures[static_cast<size_t>( acting )].mode;
            if ( mode == 3 )
                mode = 0;
            if ( mode == 0 && !CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) )
                mode = 2;
            return mode;
        };
        // C7: the acting stack shoots when its mode is ranged.
        const auto shootMode = [&]() { return acting >= 0 && !walk.active() && !exchange.active() && shownMode() == 0; };
        // C8d: the floating numbers in flight (FUN_005661F0), each 300000 / combat speed % ms (🟡 100 %).
        std::vector<FloatingNumber> floats;
        // FUN_005EF290 -> FUN_005661F0: a stack that took damage gets "-damage" (Show Damage Numbers) and, when any died,
        // "-deaths" after it (Show Death Numbers), at its centre raised by its height, in its player's colour.
        // C10a: each phase of an exchange shows its numbers when its losses are counted; `numbersShown` of the exchange's
        // losses are up already.
        const auto spawnNumbers = [&]( const CombatMelee::Exchange & ended, const uint32_t now ) {
            const std::vector<CombatMelee::Exchange::Loss> & losses = ended.losses();
            for ( size_t lossIndex = numbersShown; lossIndex < losses.size(); ++lossIndex ) {
                const CombatMelee::Exchange::Loss & loss = losses[lossIndex];
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( loss.figure )];
                const int32_t cx = figure.positionX() + figure.size * 8, cy = figure.positionY() + figure.size * 8;
                const int32_t z = CombatObstacles::heightAt( scene.field, cx, cy ) + figure.height;
                const int32_t fieldX = cy - cx + Battlefield::fieldWidth / 2;
                const int32_t fieldY = ( cx + cy ) / 2 - ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - z + scene.field.viewRaise;
                const double scaleX = static_cast<double>( ground.width() ) / Battlefield::fieldWidth;
                const double scaleY = static_cast<double>( ground.height() ) / Battlefield::fieldHeight;
                FloatingNumber number;
                number.colour = playerNumberColour( scene.armies.sides[static_cast<size_t>( figure.side )].player );
                number.x = layout.battlefield.x + static_cast<int32_t>( std::lround( fieldX * scaleX ) );
                number.y = layout.battlefield.y + static_cast<int32_t>( std::lround( fieldY * scaleY ) );
                number.start = now;
                // C10f: a vampire's heal (FUN_005F38F0 -> FUN_00566B60) - "+hit points" (🟡 its icon not looked up).
                if ( loss.healed > 0 && combatOptions.otherNumbers ) {
                    number.text = "+" + std::to_string( loss.healed );
                    number.icon.clear();
                    floats.push_back( number );
                    std::cout << "  numbers over " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": +" << loss.healed << std::endl;
                    continue;
                }
                if ( combatOptions.damageNumbers && loss.damage > 0 ) {
                    number.text = "-" + std::to_string( loss.damage );
                    // FUN_005661F0: a lucky blow's number shows good_luck, an unlucky one's bad_luck (icons 6 / 7).
                    number.icon = loss.luck == 1 ? "good_luck" : loss.luck == 2 ? "bad_luck" : "damage";
                    floats.push_back( number );
                    // The deaths follow on the same line, after the damage text and its icon (FUN_005661F0 / FUN_005666B0).
                    static const std::vector<std::pair<std::string, engine4heroes::Sprite>> icons = loadNamedLayers( "layers.icons.combat_messages.h4d" );
                    int32_t iconWidth = 0;
                    for ( const auto & [name, icon] : icons )
                        if ( name == number.icon )
                            iconWidth = icon.x() + icon.width();
                    number.x += engine4heroes::Text{ number.text, { engine4heroes::fontForBoxHeight( layout.battlefield.width * 40 / Battlefield::fieldWidth ),
                                                                     engine4heroes::FontColor::WHITE } }.width() + 2 + iconWidth;
                }
                if ( combatOptions.deathNumbers && loss.deaths > 0 ) {
                    number.text = "-" + std::to_string( loss.deaths );
                    number.icon = "death";
                    floats.push_back( number );
                }
                std::cout << "  numbers over " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": -" << loss.damage << " damage, -"
                          << loss.deaths << " dead" << std::endl;
            }
        };
        // C8: the action message the creature panel shows (COMBAT.md 14b) - a blow's while its animation plays, Wait's and
        // Defend's for 1500 x 100 / combat speed % ms (FUN_006065B0; 🟡 at 100% until the speed option is traced).
        struct TimedMessage
        {
            int32_t figure{ -1 };
            std::string key;
            uint32_t until{ 0 };
        } timedMessage;
        const auto panelMessage = [&]( const uint32_t timeMs, int32_t & figure, std::string & key ) {
            if ( exchange.active() && exchange.message( timeMs, figure, key ) )
                return true;
            if ( timedMessage.figure >= 0 && timeMs < timedMessage.until ) {
                figure = timedMessage.figure;
                key = timedMessage.key;
                return true;
            }
            return false;
        };
        const auto postMessage = [&]( const int32_t figure, const std::string & key, const uint32_t now ) { timedMessage = { figure, key, now + 1500 }; };
        // What the panel shows, to tell when it changes.
        const auto panelState = [&]( const uint32_t timeMs ) {
            int32_t figure = -1;
            std::string key;
            const bool message = panelMessage( timeMs, figure, key );
            std::string state = message ? key + "@" + std::to_string( figure ) : "active@" + std::to_string( acting );
            if ( !message && acting >= 0 ) {
                const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                state += "/" + std::to_string( self.wounds ) + "/" + std::to_string( self.shots ) + "/" + std::to_string( self.stack.count ) + "/m"
                         + std::to_string( shownMode() ) + ( self.waited ? "w" : "" );
            }
            // C8d: the floating numbers move every 100 ms.
            for ( const FloatingNumber & number : floats )
                if ( timeMs >= number.start && timeMs - number.start < 3000 )
                    state += "#" + std::to_string( ( timeMs - number.start ) / 100 );
            return state;
        };
        // The panel's texts (FUN_006307B0): font 14 (prose_antique.14), black, centred in their boxes (+0xC4 = 1).
        const auto writeInBox = [&]( const std::string & box, const std::string & text ) {
            const auto place = layout.places.find( box );
            if ( place == layout.places.end() || text.empty() )
                return;
            const engine4heroes::Rect & r = place->second;
            const engine4heroes::Text line{ text, { engine4heroes::FontSize::DIALOG_CAPTION, engine4heroes::FontColor::GRAY } };
            const int32_t height = line.height( r.width );
            // 🟡 Centred down the box too (the text window's vertical placement is not traced).
            line.draw( r.x, r.y + std::max( 0, ( r.height - height ) / 2 ), r.width, display );
        };
        // FUN_00631940 / FUN_00631A70: with a message, its figure's picture and the action's name, the stat icons and texts
        // hidden; otherwise the acting stack's picture, the icons, and its hit points left (the top creature's: hit points -
        // wounds, FUN_005F70D0), spell points and shots (" %i " + "Shots", "Inf" when unlimited, "N/A" for a non-shooter).
        const auto drawPanel = [&]( const uint32_t timeMs ) {
            int32_t messageFigure = -1;
            std::string messageKey;
            const bool message = panelMessage( timeMs, messageFigure, messageKey );
            const int32_t pictured = message ? messageFigure : acting;
            if ( pictured >= 0 && !layout.ring.empty() ) {
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( pictured )];
                // 🟡 Centred in the ring (FUN_0064DDB0 places it by a "hero_icon" marker of a layout not found); heroes get
                // their portraits with C11.
                if ( const engine4heroes::Sprite * picture = figure.stack.hero ? nullptr : creaturePicture( figure.stack.creature ) )
                    engine4heroes::Blit( *picture, display, layout.ring.x() + ( layout.ring.width() - picture->width() ) / 2,
                                         layout.ring.y() + ( layout.ring.height() - picture->height() ) / 2 );
            }
            if ( !layout.ring.empty() )
                engine4heroes::Blit( layout.ring, display, layout.ring.x(), layout.ring.y() );
            if ( message ) {
                // C10b: "=<text>" is a spell's name (the fire shield's, the lightning's), shown as it is.
                writeInBox( "action_text", actionText( messageKey ) );
                return;
            }
            for ( const auto & [name, icon] : layout.statIcons )
                engine4heroes::Blit( icon, display, icon.x(), icon.y() );
            if ( acting < 0 )
                return;
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            if ( self.stack.hero )
                return; // 🟡 a hero's hit points and spell points come with C11
            const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( self.stack.creature );
            writeInBox( "health_text", std::to_string( std::max( 0, ( info != nullptr ? info->hitPoints : 0 ) - self.wounds ) ) );
            writeInBox( "spell_points_text", "0" ); // 🟡 creatures' spell points with C15
            writeInBox( "shots_text", !self.stack.ranged ? Game::Town::stringsText( "not_applicable.dialog" )
                                      : CombatMelee::hasAbility( self, "unlimited_shots" ) ? Game::Town::stringsText( "infinity_abbreviation.misc" )
                                      : self.stack.ranged ? " " + std::to_string( self.shots ) + " " + Game::Town::stringsText( "shots.dialog" )
                                                         : Game::Town::stringsText( "not_applicable.dialog" ) );
        };
        // The help balloon resting over a panel element (t_help_balloon, UI.md), drawn over the screen until the mouse moves.
        std::string balloonText;
        engine4heroes::Point balloonAt{ 0, 0 };
        const auto draw = [&]( const uint32_t timeMs ) {
            engine4heroes::Fill( display, 0, 0, display.width(), display.height(), 0xFF000000u );
            engine4heroes::Copy( ground, 0, 0, display, layout.battlefield.x, layout.battlefield.y, ground.width(), ground.height() );
            for ( const engine4heroes::Sprite & piece : layout.art )
                engine4heroes::Blit( piece, display, piece.x(), piece.y() );
            for ( const PanelButton & b : layout.buttons ) {
                const bool hovered = events.isMouseCursorPosInArea( b.area );
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( b.area );
                const bool modeButton = b.marker == "melee" && !b.modeLooks[static_cast<size_t>( shownMode() )].empty();
                const auto & looks = modeButton ? b.modeLooks[static_cast<size_t>( shownMode() )] : b.looks;
                // FUN_005655E0: Wait is disabled once the stack waited (FUN_00633300).
                const bool disabled = b.marker == "wait" && acting >= 0 && scene.armies.figures[static_cast<size_t>( acting )].waited;
                auto look = looks.find( disabled ? "disabled" : pressed ? "pressed" : hovered ? "highlighted" : "released" );
                if ( look == looks.end() )
                    look = looks.find( "released" );
                if ( look != looks.end() )
                    engine4heroes::Blit( look->second, display, b.area.x + look->second.x(), b.area.y + look->second.y() );
            }
            // The floating numbers over the field: 1 px up and left every 100 ms (FUN_0088C930( .., -1, -1, 100 )).
            {
                static const std::vector<std::pair<std::string, engine4heroes::Sprite>> messageIcons = loadNamedLayers( "layers.icons.combat_messages.h4d" );
                const int32_t fontHeight = layout.battlefield.width * 40 / Battlefield::fieldWidth;
                const engine4heroes::FontSize size = engine4heroes::fontForBoxHeight( fontHeight );
                for ( const FloatingNumber & number : floats ) {
                    if ( timeMs < number.start || timeMs - number.start >= 3000 )
                        continue;
                    const int32_t step = static_cast<int32_t>( ( timeMs - number.start ) / 100 );
                    const engine4heroes::Image text = colouredText( number.text, size, number.colour );
                    const int32_t x = number.x - step, y = number.y - step;
                    engine4heroes::Blit( text, display, x, y );
                    for ( const auto & [name, icon] : messageIcons )
                        if ( name == number.icon && !icon.empty() ) {
                            engine4heroes::Blit( icon, display, x + text.width() + icon.x(), y + icon.y() );
                            break;
                        }
                }
            }
            drawPanel( timeMs );
            if ( !balloonText.empty() )
                Game::drawHelpBalloon( balloonText, balloonAt.x, balloonAt.y );
        };
        // The panel's help (FUN_0062EC60 / FUN_006307B0 give each button and stat its table.interface "combat_screen" row):
        // the element under the mouse, or an empty item.
        const auto panelHelpAt = [&]( const engine4heroes::Point & mouse, engine4heroes::Rect & area ) -> std::string {
            for ( const PanelButton & b : layout.buttons ) {
                if ( !( b.area & mouse ) )
                    continue;
                area = b.area;
                if ( b.marker == "melee" ) {
                    static constexpr std::array<const char *, 5> modeHelp{ "ranged_mode", "strike_and_return", "melee_mode", "spell_mode", "cursor_mode" };
                    return modeHelp[static_cast<size_t>( shownMode() )];
                }
                if ( b.marker == "auto_attack" )
                    return "auto_combat";
                if ( b.marker == "combat_options" )
                    return "options";
                return b.marker;
            }
            int32_t figure = -1;
            std::string key;
            if ( panelMessage( clock(), figure, key ) )
                return {};
            for ( const auto & [box, item] : { std::pair<const char *, const char *>{ "health_icon", "hits_left" },
                                               { "spell_points_icon", "spell_points_left" },
                                               { "shots_icon", "shots_left" },
                                               { "health_text", "hits_left" },
                                               { "spell_points_text", "spell_points_left" },
                                               { "shots_text", "shots_left" } } ) {
                const auto place = layout.places.find( box );
                if ( place == layout.places.end() || !( place->second & mouse ) )
                    continue;
                // The texts are shown (and so answer) only while a stack acts.
                if ( std::strstr( box, "_text" ) != nullptr && acting < 0 )
                    continue;
                area = place->second;
                return item;
            }
            return {};
        };

        // The stack's place under the mouse: the footprint centred on the cell there, as the formations
        // place it. (-1, -1) off the field.
        const auto hoveredPlace = [&]( const engine4heroes::Point & mouse ) -> CombatTurns::Cell {
            if ( acting < 0 || !( layout.battlefield & mouse ) )
                return { -1, -1 };
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const CombatTurns::Cell cell = CombatTurns::cellAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                                                 static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( cell.first < 0 )
                return cell;
            const int32_t size = scene.armies.figures[static_cast<size_t>( acting )].size;
            return { cell.first - ( size - 1 ) / 2, cell.second - ( size - 1 ) / 2 };
        };
        // C6: the enemy stack whose footprint is under the mouse (🟡 heroes4.exe picks by the figure's image) and
        // the place to strike it from (FUN_0056F600), or -1 / null.
        const auto enemyAt = [&]( const engine4heroes::Point & mouse, CombatTurns::Cell & point ) -> int32_t {
            point = { -1, -1 };
            if ( acting < 0 || walk.active() || exchange.active() || scene.reach.figure < 0 || !( layout.battlefield & mouse ) )
                return -1;
            if ( shownMode() == 4 )
                return -1; // C8d: Move - a click goes where it points, never strikes
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            if ( !CombatMelee::fights( self ) )
                return -1;
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            point = CombatTurns::pointAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                          static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( point.first < 0 )
                return -1;
            const int32_t row = point.first / 16, col = point.second / 16;
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const CombatArmies::Figure & other = scene.armies.figures[i];
                const int32_t r = row - other.row, c = col - other.col;
                if ( other.side == self.side || !CombatMelee::fights( other ) || r < 0 || c < 0 || r >= other.size || c >= other.size )
                    continue;
                // C10e, FUN_005F5740: a coward cannot attack a stack with at least its total hit points.
                if ( CombatEffects::cowardBlocks( self, other ) )
                    continue;
                if ( CombatObstacles::footprint( other.size )[static_cast<size_t>( r * other.size + c )] )
                    return static_cast<int32_t>( i );
            }
            return -1;
        };
        // C8c: the living stack (either side, heroes too) whose footprint is under the mouse (FUN_0056C800; 🟡 heroes4.exe
        // picks by the figure's image), or -1.
        const auto stackAt = [&]( const engine4heroes::Point & mouse ) -> int32_t {
            if ( !( layout.battlefield & mouse ) )
                return -1;
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const CombatTurns::Cell point = CombatTurns::pointAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                                                  static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( point.first < 0 )
                return -1;
            const int32_t row = point.first / 16, col = point.second / 16;
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const CombatArmies::Figure & other = scene.armies.figures[i];
                const int32_t r = row - other.row, c = col - other.col;
                if ( other.stack.empty() || r < 0 || c < 0 || r >= other.size || c >= other.size )
                    continue;
                if ( CombatObstacles::footprint( other.size )[static_cast<size_t>( r * other.size + c )] )
                    return static_cast<int32_t>( i );
            }
            return -1;
        };
        // C7: the enemy a shooting stack would shoot, or -1.
        const auto shotTarget = [&]( const engine4heroes::Point & mouse ) -> int32_t {
            CombatTurns::Cell point;
            return shootMode() ? enemyAt( mouse, point ) : -1;
        };
        const auto attackPlace = [&]( const engine4heroes::Point & mouse, int32_t & target ) -> const CombatMelee::Place * {
            CombatTurns::Cell point;
            target = shootMode() ? -1 : enemyAt( mouse, point );
            if ( target < 0 )
                return nullptr;
            if ( attackPlacesFor != target ) {
                attackPlaces = CombatMelee::places( scene.armies, scene.reach, static_cast<size_t>( target ) );
                attackPlacesFor = target;
            }
            return CombatMelee::choose( attackPlaces, scene.armies.figures[static_cast<size_t>( target )], point.first, point.second );
        };
        // FUN_0056EF40: the blow begins (the acting stack in its place).
        // C10a: the movement points the attacker spent walking up (battlefield +0x314: charging, first strike) and where it
        // stood before (Strike and Return goes back there, FUN_0056EBC0).
        int32_t attackMoved = 0;
        CombatTurns::Cell attackStart{ -1, -1 };
        const auto startExchange = [&]( const int32_t target, const uint32_t now ) {
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            exchange = CombatMelee::Exchange( scene.armies, static_cast<size_t>( acting ), static_cast<size_t>( target ), CombatTurns::turnKey( self ),
                                              scene.blows, now, attackMoved );
            numbersShown = 0;
            attackMoved = 0;
            for ( const std::string & line : exchange.log() )
                std::cout << "  " << line << std::endl;
            exchangeLogged = exchange.log().size();
            scene.reach = CombatTurns::Reach{};
            attackTarget = -1;
        };
        // FUN_005695B0: the shot begins.
        const auto startShot = [&]( const int32_t target, const uint32_t now ) {
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            exchange = CombatMelee::Exchange( scene.armies, scene.obstacleList, static_cast<size_t>( acting ), static_cast<size_t>( target ),
                                              CombatTurns::turnKey( self ), scene.blows, now );
            numbersShown = 0;
            for ( const std::string & line : exchange.log() )
                std::cout << "  " << line << std::endl;
            exchangeLogged = exchange.log().size();
            scene.reach = CombatTurns::Reach{};
        };
        // An exchange over: the rest of its log and numbers, then - after the turn's poison (C10c) the stack's turn goes on (or
        // ends with it dead); after a blow, FUN_0056EBC0's Strike and Return (a stack in that mode with the ability walks back to
        // where it stood) or the next stack.
        // FUN_0056EBC0's tail: Strike and Return - a stack in that mode with the ability walks back to where it stood - or the next
        // stack. `fleeWalk`: the walk under way is a Fear victim running (C10f), after which this follows.
        bool fleeWalk = false;
        const auto afterBlows = [&]( const uint32_t now ) {
            CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            std::vector<CombatTurns::Cell> back;
            if ( self.mode == 1 && CombatMelee::hasAbility( self, "strike_and_return" ) && CombatTurns::alive( self ) && attackStart.first >= 0
                 && ( self.row != attackStart.first || self.col != attackStart.second ) ) {
                back = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList ).path( attackStart.first, attackStart.second );
                std::cout << "  returns to " << attackStart.first << "," << attackStart.second << " (" << back.size() << " cells)" << std::endl;
            }
            attackStart = { -1, -1 };
            if ( back.size() > 1 ) {
                CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( back ), now );
            }
            else
                endTurn( now );
        };
        const auto finishExchange = [&]( const uint32_t now ) {
            scene.missiles.clear();
            for ( size_t i = exchangeLogged; i < exchange.log().size(); ++i )
                std::cout << "  " << exchange.log()[i] << std::endl;
            spawnNumbers( exchange, now );
            const int32_t fleeing = exchange.fleeing();
            exchange = CombatMelee::Exchange{};
            if ( poisonTick ) {
                poisonTick = false;
                if ( acting >= 0 && CombatTurns::alive( scene.armies.figures[static_cast<size_t>( acting )] ) )
                    beginTurn( now, false );
                else
                    endTurn( now );
                return;
            }
            // C10f, FUN_007D83A0: the bone dragon's Fear - its target runs to the farthest place it reaches below 601 movement
            // points within 20 degrees of straight away from the attacker (one of the ties by draw(target, attacker, 0x1D)),
            // "Panic" on the panel; Strike and Return comes after.
            if ( fleeing >= 0 && acting >= 0 ) {
                CombatArmies::Figure & runner = scene.armies.figures[static_cast<size_t>( fleeing )];
                const CombatArmies::Figure & scarer = scene.armies.figures[static_cast<size_t>( acting )];
                if ( CombatMelee::fights( runner ) && CombatEffects::canAffect( runner, CombatEffects::PANIC ) && !runner.hasEffect( CombatEffects::BIND )
                     && !runner.hasEffect( CombatEffects::FROZEN ) ) {
                    const CombatTurns::Reach away = CombatTurns::search( scene.armies, static_cast<size_t>( fleeing ), scene.obstacleList );
                    const int32_t fromRow = scarer.row * 16 + scarer.size * 8, fromCol = scarer.col * 16 + scarer.size * 8;
                    const int32_t atRow = runner.row * 16 + runner.size * 8, atCol = runner.col * 16 + runner.size * 8;
                    const int32_t direction = CombatMelee::angleOf( atRow - fromRow, atCol - fromCol );
                    std::vector<CombatTurns::Cell> best;
                    uint32_t bestCost = 0;
                    const std::vector<std::pair<int32_t, int32_t>> & rows = CombatObstacles::gridRows();
                    for ( int32_t row = 0; row < static_cast<int32_t>( rows.size() ); ++row )
                        for ( int32_t col = rows[static_cast<size_t>( row )].first; col < rows[static_cast<size_t>( row )].second; ++col ) {
                            if ( !away.reachable( row, col ) || ( row == runner.row && col == runner.col ) )
                                continue;
                            const uint32_t cost = away.cost[static_cast<size_t>( CombatTurns::cellIndex( row, col ) )];
                            if ( cost == 0 || cost >= 0x259 )
                                continue;
                            const int32_t angle = CombatMelee::angleOf( row - runner.row, col - runner.col );
                            const int32_t difference = std::abs( angle - direction ) % 360;
                            if ( std::min( difference, 360 - difference ) >= 21 || cost < bestCost )
                                continue;
                            if ( cost > bestCost )
                                best.clear();
                            bestCost = cost;
                            best.emplace_back( row, col );
                        }
                    if ( !best.empty() ) {
                        const CombatTurns::Cell to = best[static_cast<size_t>( scene.blows( runner.id, scarer.id, 0x1D ) % static_cast<int32_t>( best.size() ) )];
                        std::vector<CombatTurns::Cell> path = away.path( to.first, to.second );
                        std::cout << "  " << ( runner.side == 0 ? "attacker" : "defender" ) << " slot " << runner.slot << " flees to " << to.first << "," << to.second
                                  << " (cost " << bestCost << ", " << best.size() << " places)" << std::endl;
                        if ( path.size() > 1 ) {
                            postMessage( fleeing, "=" + Game::Spells::info( CombatEffects::PANIC ).name, now );
                            CombatEffects::release( scene.armies, static_cast<size_t>( fleeing ) );
                            walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( fleeing ), std::move( path ), now );
                            fleeWalk = true;
                            return;
                        }
                    }
                }
            }
            afterBlows( now );
        };
        // The cursor: walk or fly over a reachable place (layers.cursor.combat.walk / fly, four frames
        // round their hot spot), else the arrow.
        std::string shownCursor;
        const auto updateCursor = [&]( const engine4heroes::Point & mouse, const uint32_t now ) {
            std::string wanted = "normal";
            int32_t target = -1;
            if ( shotTarget( mouse ) >= 0 ) {
                // FUN_0055EB90: the bow.
                wanted = "shoot";
            }
            else if ( const CombatMelee::Place * strike = attackPlace( mouse, target ) ) {
                // FUN_0056F900: the sword pointing the way of the blow.
                wanted = std::string( "melee." ) + CombatMelee::cursorDirection( strike->angle );
            }
            else if ( !walk.active() && !exchange.active() && scene.reach.figure >= 0 ) {
                const CombatTurns::Cell place = hoveredPlace( mouse );
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                if ( place.first >= 0 && scene.reach.reachable( place.first, place.second ) && ( place.first != figure.row || place.second != figure.col ) )
                    wanted = figure.stack.flying ? "fly" : "walk";
            }
            const std::string key = wanted + std::to_string( wanted == "normal" ? 0 : now / 100 % 4 );
            if ( key == shownCursor )
                return;
            shownCursor = key;
            if ( wanted == "normal" ) {
                showCombatPointer();
                return;
            }
            static std::map<std::string, std::vector<std::pair<std::string, engine4heroes::Sprite>>> cursors;
            auto & layers = cursors[wanted];
            if ( layers.empty() )
                layers = loadNamedLayers( "layers.cursor.combat." + wanted + ".h4d" );
            engine4heroes::Point hotSpot{ 0, 0 };
            std::vector<const engine4heroes::Sprite *> frames;
            for ( const auto & [name, sprite] : layers ) {
                if ( name == "hot_spot" )
                    hotSpot = { sprite.x(), sprite.y() };
                else
                    frames.push_back( &sprite );
            }
            if ( frames.empty() ) {
                showCombatPointer();
                return;
            }
            // 🟡 The frames' rate is not traced: 10 a second.
            Cursor::Get().setCustomImage( *frames[( now / 100 ) % frames.size()], hotSpot );
        };

        showCombatPointer();
        draw( 0 );
        display.render();

        // Headless check: H4_COMBAT_SHOT=<file.bmp> saves the screen as it opens and leaves it.
        if ( const char * shot = std::getenv( "H4_COMBAT_SHOT" ) ) {
            engine4heroes::save( display, shot );
            std::cout << "Saved the battle screen to " << shot << std::endl;
            // H4_COMBAT_ASK=retreat,surrender,options (any of them): the questions as text (with H4_AUTO_YES answered), the
            // Options dialog saved as <shot>.options.bmp (C8b).
            if ( const char * ask = std::getenv( "H4_COMBAT_ASK" ) ) {
                std::cout << "Surrender cost: " << surrenderCost( scene.armies, 0 ) << ", gold " << scene.armies.sides[0].gold << ", town \""
                          << scene.armies.sides[0].retreatTown << "\"" << std::endl;
                if ( std::strstr( ask, "retreat" ) != nullptr )
                    std::cout << "Retreat: " << ( askRetreat() ? "leaves" : "stays" ) << std::endl;
                if ( std::strstr( ask, "surrender" ) != nullptr )
                    std::cout << "Surrender: " << ( askSurrender() ? "leaves" : "stays" ) << std::endl;
                if ( std::strstr( ask, "options" ) != nullptr )
                    Game::showCombatOptionsDialog( combatOptions, std::string( shot ) + ".options.bmp" );
                // "menu": the mode menu of the first stack, as <shot>.menu.bmp (C8d).
                if ( std::strstr( ask, "menu" ) != nullptr )
                    if ( const PanelButton * b = buttonAt( "melee" ) ) {
                        draw( 0 );
                        showScrollMenu( { Game::Town::stringsText( "melee.combat" ), Game::Town::stringsText( "move.combat" ), Game::Town::stringsText( "ranged.combat" ) }, b->area,
                                        std::string( shot ) + ".menu.bmp" );
                    }
                // "stack": each side's first creature stack's dialog as <shot>.stack<side>.bmp (C8c).
                if ( std::strstr( ask, "stack" ) != nullptr )
                    for ( int32_t side = 0; side < 2; ++side )
                        for ( const CombatArmies::Figure & figure : scene.armies.figures )
                            if ( figure.side == side && !figure.stack.hero && figure.stack.count > 0 ) {
                                draw( 0 );
                                std::vector<std::pair<std::string, engine4heroes::Rect>> pieces;
                                drawCreatureDialog( display, figure, pieces );
                                engine4heroes::save( display, std::string( shot ) + ".stack" + std::to_string( side ) + ".bmp" );
                                break;
                            }
            }
            // H4_COMBAT_MOVE=<row>,<col>[,grid]: the acting stack walks to that place (its anchor cell); the
            // screen is saved as <shot>.walk.bmp halfway and <shot>.moved.bmp after, with the next turn's reach.
            if ( const char * move = std::getenv( "H4_COMBAT_MOVE" ); move != nullptr && acting >= 0 ) {
                const int32_t row = std::atoi( move );
                const char * comma = std::strchr( move, ',' );
                const int32_t col = comma != nullptr ? std::atoi( comma + 1 ) : -1;
                scene.showGrid = std::strstr( move, "grid" ) != nullptr;
                std::vector<CombatTurns::Cell> path = scene.reach.path( row, col );
                std::cout << "Move to " << row << "," << col << ": " << ( path.empty() ? std::string( "not reachable" ) : std::to_string( path.size() - 1 ) + " steps" )
                          << std::endl;
                if ( path.size() > 1 ) {
                    CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                    walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), 0 );
                    scene.reach = CombatTurns::Reach{};
                    uint32_t t = 0;
                    bool savedHalf = false;
                    while ( walk.update( scene.armies, t ) ) {
                        const CombatArmies::Figure & walker = scene.armies.figures[static_cast<size_t>( walk.figure() )];
                        if ( !savedHalf && t >= 600 ) {
                            savedHalf = true;
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ".walk.bmp" );
                            std::cout << "  at " << t << " ms: " << walker.action << " frame " << walker.frame << " facing " << walker.facing << " at "
                                      << walker.positionX() << "," << walker.positionY() << std::endl;
                        }
                        t += 20;
                    }
                    walk = CombatTurns::Walk{};
                    std::cout << "  arrived after " << t << " ms" << std::endl;
                    endTurn( t );
                    ground = scene.render( t );
                    draw( t );
                    engine4heroes::save( display, std::string( shot ) + ".moved.bmp" );
                }
            }
            // C10c: H4_COMBAT_EFFECT=<side>,<slot>,<spell>[;...] puts that spell effect on the stack first (as if not acting).
            if ( const char * value = std::getenv( "H4_COMBAT_EFFECT" ) ) {
                for ( const char * at = value; at != nullptr && *at != '\0'; ) {
                    int32_t side = -1, slot = -1, spell = -1;
                    std::sscanf( at, "%d,%d,%d", &side, &slot, &spell );
                    for ( CombatArmies::Figure & figure : scene.armies.figures )
                        if ( figure.side == side && figure.slot == slot && spell >= 0 ) {
                            CombatEffects::add( figure, spell, false );
                            std::cout << "  " << ( side == 0 ? "attacker" : "defender" ) << " slot " << slot << " gets " << Game::Spells::info( spell ).name << std::endl;
                        }
                    at = std::strchr( at, ';' );
                    if ( at != nullptr )
                        ++at;
                }
            }
            // C10f: H4_COMBAT_LOSE=<side>,<slot>,<n> takes n creatures off the stack first (its starting count stays).
            if ( const char * value = std::getenv( "H4_COMBAT_LOSE" ) ) {
                int32_t side = -1, slot = -1, lost = 0;
                std::sscanf( value, "%d,%d,%d", &side, &slot, &lost );
                for ( CombatArmies::Figure & figure : scene.armies.figures )
                    if ( figure.side == side && figure.slot == slot )
                        figure.stack.count = std::max( 1, figure.stack.count - lost );
            }
            // C10b: H4_COMBAT_CROWD=1 brings the target's friends round it (beside, behind, before) for the area attacks' checks;
            // =2 also brings one of the attacker's friends behind it; a second number gives them all that creature's numbers.
            const auto crowd = [&]( const int32_t target ) {
                const char * value = std::getenv( "H4_COMBAT_CROWD" );
                if ( value == nullptr || acting < 0 )
                    return;
                const char * creature = std::strchr( value, ',' );
                const CombatArmies::Figure & enemy = scene.armies.figures[static_cast<size_t>( target )];
                const int32_t step = enemy.size + 1;
                const std::array<std::pair<int32_t, int32_t>, 4> offsets{ { { 0, step }, { 0, -step }, { -step, 0 }, { step, -step } } };
                size_t next = 0;
                for ( size_t i = 0; i < scene.armies.figures.size() && next < offsets.size(); ++i ) {
                    CombatArmies::Figure & other = scene.armies.figures[i];
                    if ( static_cast<int32_t>( i ) == target || other.side != enemy.side || !CombatTurns::alive( other ) )
                        continue;
                    other.row = enemy.row + offsets[next].first;
                    other.col = enemy.col + offsets[next].second;
                    if ( creature != nullptr )
                        other.stack.creature = std::atoi( creature + 1 );
                    ++next;
                }
                if ( std::atoi( value ) >= 2 )
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                        CombatArmies::Figure & other = scene.armies.figures[i];
                        if ( static_cast<int32_t>( i ) != target && static_cast<int32_t>( i ) != acting && other.side != enemy.side && CombatMelee::fights( other ) ) {
                            other.row = enemy.row - enemy.size - 2;
                            other.col = enemy.col;
                            if ( creature != nullptr )
                                other.stack.creature = std::atoi( creature + 1 );
                            break;
                        }
                    }
                for ( const CombatArmies::Figure & other : scene.armies.figures )
                    std::cout << "  " << ( other.side == 0 ? "attacker" : "defender" ) << " slot " << other.slot << " (#" << other.stack.creature << ") at "
                              << other.row << "," << other.col << " size " << other.size << std::endl;
            };
            // H4_COMBAT_SHOOT=<enemy slot>: the first stack of the played side that can shoot shoots that enemy where it stands;
            // <shot>.flight.bmp with the missile halfway, <shot>.shot.bmp after.
            if ( const char * shootAt = std::getenv( "H4_COMBAT_SHOOT" ); shootAt != nullptr && acting >= 0 ) {
                for ( int32_t guard = 0; guard < 20 && acting >= 0; ++guard ) {
                    const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                    if ( !scene.armies.sides[static_cast<size_t>( figure.side )].computer && CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) )
                        break;
                    endTurn( 0 );
                }
                int32_t target = -1;
                for ( size_t i = 0; acting >= 0 && i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].side != scene.armies.figures[static_cast<size_t>( acting )].side
                         && scene.armies.figures[i].slot == std::atoi( shootAt ) )
                        target = static_cast<int32_t>( i );
                if ( target >= 0 && CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) ) {
                    // H4_COMBAT_TYPES=<shooter creature>,<target creature>, as for H4_COMBAT_ATTACK.
                    if ( const char * types = std::getenv( "H4_COMBAT_TYPES" ) ) {
                        int32_t mine = -1, theirs = -1;
                        std::sscanf( types, "%d,%d", &mine, &theirs );
                        if ( mine >= 0 )
                            scene.armies.figures[static_cast<size_t>( acting )].stack.creature = mine;
                        if ( theirs >= 0 )
                            scene.armies.figures[static_cast<size_t>( target )].stack.creature = theirs;
                    }
                    crowd( target );
                    // <shot>.aim.bmp: the shooter's turn, its panel (C8).
                    ground = scene.render( 0 );
                    draw( 0 );
                    engine4heroes::save( display, std::string( shot ) + ".aim.bmp" );
                    startShot( target, 0 );
                    uint32_t t = 0;
                    bool savedFlight = false;
                    int32_t inFlight = 0;
                    while ( exchange.update( scene.armies, t ) ) {
                        scene.missiles = exchange.missiles( scene.field, t );
                        if ( !scene.missiles.empty() && ++inFlight == 20 && !savedFlight ) {
                            savedFlight = true;
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ".flight.bmp" );
                            std::cout << "  the missile in flight at " << t << " ms: " << scene.missiles.size() << " sprites, at " << scene.missiles.front().x << "," << scene.missiles.front().y << " frame " << scene.missiles.front().frame << " of " << scene.missiles.front().model->frameCount() << std::endl;
                        }
                        // C10b: <shot>.impact.bmp - an area shot's boulder puff or fireball, 0.9 s after the missile appeared.
                        if ( inFlight == 45 && !scene.missiles.empty() ) {
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ".impact.bmp" );
                        }
                        t += 20;
                    }
                    scene.missiles.clear();
                    for ( size_t i = exchangeLogged; i < exchange.log().size(); ++i )
                        std::cout << "  " << exchange.log()[i] << std::endl;
                    spawnNumbers( exchange, t );
                    exchange = CombatMelee::Exchange{};
                    std::cout << "  the shot took " << t << " ms" << std::endl;
                    endTurn( t );
                    ground = scene.render( t );
                    draw( t );
                    engine4heroes::save( display, std::string( shot ) + ".shot.bmp" );
                }
            }
            // H4_COMBAT_ATTACK=<enemy slot>[,<angle>[,<count>]]: the first stack of the played side that fights strikes that
            // enemy - brought in front of it for the check - from the place nearest the angle (12g); the screen is
            // saved as <shot>.strike.bmp at the blow's key frame and <shot>.struck.bmp after the exchange.
            if ( const char * attack = std::getenv( "H4_COMBAT_ATTACK" ); attack != nullptr && acting >= 0 ) {
                for ( int32_t guard = 0; guard < 20 && acting >= 0; ++guard ) {
                    const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                    if ( !scene.armies.sides[static_cast<size_t>( figure.side )].computer && CombatMelee::fights( figure ) )
                        break;
                    endTurn( 0 );
                }
                const char * comma = std::strchr( attack, ',' );
                const int32_t wantedAngle = comma != nullptr ? std::atoi( comma + 1 ) : -1;
                int32_t target = -1;
                if ( acting >= 0 ) {
                    const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                        if ( scene.armies.figures[i].side != self.side && scene.armies.figures[i].slot == std::atoi( attack ) )
                            target = static_cast<int32_t>( i );
                }
                if ( target >= 0 ) {
                    CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    CombatArmies::Figure & enemy = scene.armies.figures[static_cast<size_t>( target )];
                    enemy.row = self.row - enemy.size - 6;
                    enemy.col = self.col + 2;
                    // H4_COMBAT_TYPES=<attacker creature>,<target creature> gives the two stacks those creatures' numbers and abilities
                    // (their figures stay) - C10a's checks.
                    if ( const char * types = std::getenv( "H4_COMBAT_TYPES" ) ) {
                        int32_t mine = -1, theirs = -1;
                        std::sscanf( types, "%d,%d", &mine, &theirs );
                        if ( mine >= 0 )
                            self.stack.creature = mine;
                        if ( theirs >= 0 )
                            enemy.stack.creature = theirs;
                    }
                    // A third number sets the enemy's count (to see a stack die).
                    if ( const char * third = comma != nullptr ? std::strchr( comma + 1, ',' ) : nullptr )
                        enemy.stack.count = std::max( 1, std::atoi( third + 1 ) );
                    crowd( target );
                    scene.reach =CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
                    const std::vector<CombatMelee::Place> places = CombatMelee::places( scene.armies, scene.reach, static_cast<size_t>( target ) );
                    const CombatMelee::Place * chosen = places.empty() ? nullptr : &places.front();
                    for ( const CombatMelee::Place & place : places ) {
                        std::cout << "  place " << place.row << "," << place.col << " angle " << place.angle << " (" << CombatMelee::cursorDirection( place.angle )
                                  << ") distance " << place.distance << " cost " << place.cost << std::endl;
                        if ( wantedAngle >= 0 && std::abs( place.angle - wantedAngle ) < std::abs( chosen->angle - wantedAngle ) )
                            chosen = &place;
                    }
                    const auto [low, high] = CombatMelee::estimate( self, enemy );
                    std::cout << "Attack on defender slot " << enemy.slot << " (" << places.size() << " places, damage " << low << "-" << high << ")" << std::endl;
                    if ( chosen != nullptr ) {
                        uint32_t t = 0;
                        std::vector<CombatTurns::Cell> path = scene.reach.path( chosen->row, chosen->col );
                        attackMoved = static_cast<int32_t>( chosen->cost );
                        std::cout << "  walks " << chosen->cost << " movement points" << std::endl;
                        if ( path.size() > 1 ) {
                            CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                            walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), 0 );
                            while ( walk.update( scene.armies, t ) )
                                t += 20;
                            walk = CombatTurns::Walk{};
                        }
                        startExchange( target, t );
                        bool savedStrike = false;
                        bool savedEffect = false;
                        uint32_t from = t;
                        while ( exchange.update( scene.armies, t ) ) {
                            const CombatArmies::Figure & victim = scene.armies.figures[static_cast<size_t>( target )];
                            if ( !savedStrike && ( victim.action == "flinch" || victim.action == "die" ) ) {
                                savedStrike = true;
                                ground = scene.render( t );
                                draw( t );
                                engine4heroes::save( display, std::string( shot ) + ".strike.bmp" );
                                std::cout << "  the blow lands after " << t - from << " ms" << std::endl;
                            }
                            // C10c: <shot>.effect.bmp while an effect's message shows ("Inflict Stun", ...).
                            int32_t messageFigure = -1;
                            std::string messageKey;
                            if ( !savedEffect && exchange.message( t, messageFigure, messageKey ) && messageKey.rfind( "cause_effect:", 0 ) == 0 ) {
                                savedEffect = true;
                                ground = scene.render( t );
                                draw( t );
                                engine4heroes::save( display, std::string( shot ) + ".effect.bmp" );
                                std::cout << "  the panel shows \"" << actionText( messageKey ) << "\"" << std::endl;
                            }
                            t += 20;
                        }
                        std::cout << "  the exchange took " << t - from << " ms" << std::endl;
                        // As the battle screen does: a Fear victim's flight (C10f), Strike and Return, then the next stack.
                        finishExchange( t );
                        while ( walk.active() ) {
                            if ( !walk.update( scene.armies, t ) ) {
                                walk = CombatTurns::Walk{};
                                if ( fleeWalk ) {
                                    fleeWalk = false;
                                    ground = scene.render( t );
                                    draw( t );
                                    engine4heroes::save( display, std::string( shot ) + ".fled.bmp" );
                                    afterBlows( t );
                                }
                                else
                                    endTurn( t );
                            }
                            t += 20;
                        }
                        ground = scene.render( t );
                        draw( t );
                        engine4heroes::save( display, std::string( shot ) + ".struck.bmp" );
                    }
                }
            }
            // C10c: H4_COMBAT_TURNS=<n> plays n more turns - an exchange under way (a turn's poison) runs to its end, every stack
            // passes its turn; <shot>.turns.bmp after.
            if ( const char * turns = std::getenv( "H4_COMBAT_TURNS" ) ) {
                uint32_t t = 100000;
                for ( int32_t i = 0, guard = 0; i < std::atoi( turns ) && acting >= 0 && guard < 200; ++guard ) {
                    if ( exchange.active() ) {
                        while ( exchange.update( scene.armies, t ) )
                            t += 20;
                        finishExchange( t );
                        continue;
                    }
                    ++i;
                    endTurn( t );
                    t += 20;
                }
                for ( const CombatArmies::Figure & figure : scene.armies.figures ) {
                    std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": " << figure.stack.count << " left, poison "
                              << figure.poison << ", speed " << CombatEffects::speed( figure ) << ", movement " << CombatEffects::movement( figure ) << ", morale "
                              << CombatTurns::morale( figure ) << ", luck " << CombatTurns::luck( figure ) << ", side " << figure.side << ", effects";
                    for ( const CombatArmies::Figure::SpellEffect & effect : figure.effects )
                        std::cout << " " << Game::Spells::info( effect.spell ).name << "(" << effect.turns << ")";
                    std::cout << std::endl;
                }
                ground = scene.render( t );
                draw( t );
                engine4heroes::save( display, std::string( shot ) + ".turns.bmp" );
            }
            Cursor::Get().SetThemes( Cursor::POINTER, true );
            return CombatOutcome::LEFT;
        }

        bool wasHeld = false;
        bool rightWasHeld = false;
        uint32_t restingSince = 0;
        uint32_t restingShown = UINT32_MAX;
        std::string shownPanel;
        engine4heroes::Point lastMouse = events.getMouseCursorPos();
        while ( events.HandleEvents( true, true ) ) {
            const uint32_t now = clock();
            bool changed = false;
            // Retreat, Surrender and Options (and their hot keys R, S, O): their questions and dialog (C8b, COMBAT.md 15). A
            // battle left by Retreat or Surrender ends with that outcome; what it costs comes with C12.
            std::string action;
            for ( const char * marker : { "retreat", "surrender", "combat_options" } )
                if ( const PanelButton * b = buttonAt( marker ); b != nullptr && events.MouseClickLeft( b->area ) ) {
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                    action = marker;
                }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_R ) )
                action = "retreat";
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_S ) )
                action = "surrender";
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_O ) )
                action = "combat_options";
            if ( !action.empty() ) {
                draw( now );
                display.render();
                Cursor::Get().SetThemes( Cursor::POINTER, true );
                shownCursor.clear();
                if ( action == "retreat" && askRetreat() )
                    return CombatOutcome::RETREATED;
                if ( action == "surrender" && askSurrender() )
                    return CombatOutcome::SURRENDERED;
                if ( action == "combat_options" && Game::showCombatOptionsDialog( combatOptions ) ) {
                    scene.showShading = combatOptions.movementShadow;
                    scene.showGrid = combatOptions.grid;
                }
                changed = true;
            }
            const bool playersTurn = acting >= 0 && !walk.active() && scene.reach.figure >= 0;
            std::string pressed;
            for ( const PanelButton & b : layout.buttons ) {
                if ( !events.MouseClickLeft( b.area ) )
                    continue;
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                pressed = b.marker;
            }
            // The hot keys (strings.text "<action>.hot_keys"): W wait, D defend; G the grid (combat_grid_toggle), F10 the
            // movement shadow (table.interface "show_movement_grid").
            if ( events.isKeyPressed( engine4heroes::Key::KEY_W ) )
                pressed = "wait";
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_D ) )
                pressed = "defend";
            if ( playersTurn && pressed == "wait" && !scene.armies.figures[static_cast<size_t>( acting )].waited ) {
                // FUN_00572EA0: "Wait" on the panel, the stack goes to the end of the round (its key negated).
                std::cout << "  waits" << std::endl;
                postMessage( acting, "combat_action.wait", now );
                scene.armies.figures[static_cast<size_t>( acting )].waited = true;
                startTurn( now );
                changed = true;
            }
            else if ( playersTurn && pressed == "defend" ) {
                // FUN_00572CA0: "Defend" on the panel; +0xA38 set - its defense x 1.25 until its next turn - and the turn ends.
                std::cout << "  defends" << std::endl;
                postMessage( acting, "combat_action.defend", now );
                scene.armies.figures[static_cast<size_t>( acting )].defending = true;
                endTurn( now );
                changed = true;
            }
            else if ( playersTurn && pressed == "melee" ) {
                // C8d, FUN_00565D30: the mode menu - Cast Spell with spell points (🟡 none until C15), Melee, Move, Ranged when the
                // stack can shoot now, Strike and Return with the ability; the choice becomes its mode (FUN_005657B0).
                CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                std::vector<std::pair<int32_t, std::string>> choices{ { 2, Game::Town::stringsText( "melee.combat" ) },
                                                                      { 4, Game::Town::stringsText( "move.combat" ) } };
                if ( CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) )
                    choices.emplace_back( 0, Game::Town::stringsText( "ranged.combat" ) );
                const auto & abilities = Game::creatureAbilityKeywords( figure.stack.creature );
                if ( !figure.stack.hero && std::any_of( abilities.begin(), abilities.end(), []( const char * a ) { return std::string( a ) == "strike_and_return"; } ) )
                    choices.emplace_back( 1, Game::Town::stringsText( "strike_and_return.misc" ) );
                std::vector<std::string> labels;
                for ( const auto & [mode, label] : choices )
                    labels.push_back( label );
                draw( now );
                display.render();
                const PanelButton * modeButton = buttonAt( "melee" );
                const int32_t chosen = showScrollMenu( labels, modeButton != nullptr ? modeButton->area : engine4heroes::Rect{ 0, 0, 0, 0 } );
                if ( chosen >= 0 ) {
                    figure.mode = choices[static_cast<size_t>( chosen )].first;
                    std::cout << "  mode " << figure.mode << " (" << labels[static_cast<size_t>( chosen )] << ")" << std::endl;
                    attackPlacesFor = -1;
                }
                shownCursor.clear();
                changed = true;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_G ) ) {
                scene.showGrid = !scene.showGrid;
                combatOptions.grid = scene.showGrid;
                changed = true;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_F10 ) ) {
                scene.showShading = !scene.showShading;
                combatOptions.movementShadow = scene.showShading;
                changed = true;
            }

            // A click on an enemy it can strike: the stack walks to the place the cursor shows and strikes (C6).
            // A click on a place the stack can reach: it walks there.
            if ( playersTurn && events.MouseClickLeft( layout.battlefield ) ) {
                const CombatTurns::Cell place = hoveredPlace( events.getMouseCursorPos() );
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                int32_t target = -1;
                if ( const int32_t shot = shotTarget( events.getMouseCursorPos() ); shot >= 0 ) {
                    startShot( shot, now );
                    changed = true;
                }
                else if ( const CombatMelee::Place * strike = attackPlace( events.getMouseCursorPos(), target ) ) {
                    attackMoved = static_cast<int32_t>( scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( strike->row, strike->col ) )] );
                    attackStart = { figure.row, figure.col };
                    std::vector<CombatTurns::Cell> path = scene.reach.path( strike->row, strike->col );
                    std::cout << "  attacks defender slot " << scene.armies.figures[static_cast<size_t>( target )].slot << " from " << strike->row << ","
                              << strike->col << " (" << CombatMelee::cursorDirection( strike->angle ) << ", " << ( path.size() > 0 ? path.size() - 1 : 0 )
                              << " steps)" << std::endl;
                    if ( path.size() > 1 ) {
                        CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                        walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), now );
                        scene.reach = CombatTurns::Reach{};
                        attackTarget = target;
                    }
                    else {
                        startExchange( target, now );
                    }
                    changed = true;
                }
                else if ( place.first >= 0 && ( place.first != figure.row || place.second != figure.col ) ) {
                    std::vector<CombatTurns::Cell> path = scene.reach.path( place.first, place.second );
                    if ( path.size() > 1 ) {
                        std::cout << "  moves to " << place.first << "," << place.second << " (" << path.size() - 1 << " steps, cost "
                                  << scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( place.first, place.second ) )] << ")" << std::endl;
                        CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                        walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), now );
                        scene.reach = CombatTurns::Reach{};
                        changed = true;
                    }
                }
            }
            if ( walk.active() ) {
                if ( !walk.update( scene.armies, now ) ) {
                    walk = CombatTurns::Walk{};
                    if ( fleeWalk ) {
                        fleeWalk = false;
                        afterBlows( now );
                    }
                    else if ( attackTarget >= 0 )
                        startExchange( attackTarget, now );
                    else
                        endTurn( now );
                }
                changed = true;
            }
            if ( exchange.active() ) {
                scene.missiles = exchange.missiles( scene.field, now );
                const bool going = exchange.update( scene.armies, now );
                spawnNumbers( exchange, now );
                numbersShown = exchange.losses().size();
                if ( !going )
                    finishExchange( now );
                changed = true;
            }
            // C10c: a lost turn's pause over - the next stack.
            if ( lostTurnUntil != 0 && now >= lostTurnUntil ) {
                lostTurnUntil = 0;
                startTurn( now );
                changed = true;
            }
            // C9: a bad-morale freeze over - the next stack's turn; the morale messages on the panel.
            if ( moralePauseUntil != 0 && now >= moralePauseUntil ) {
                moralePauseUntil = 0;
                if ( frozenFigure >= 0 ) {
                    scene.armies.figures[static_cast<size_t>( frozenFigure )].action = "wait";
                    scene.armies.figures[static_cast<size_t>( frozenFigure )].frame = -1;
                    frozenFigure = -1;
                }
                startTurn( now );
                changed = true;
            }
            for ( const auto & [figure, key] : moraleEvents ) {
                postMessage( figure, key, now );
                changed = true;
            }
            moraleEvents.clear();
            if ( acting >= 0 && computerUntil != 0 && now >= computerUntil ) {
                computerUntil = 0;
                std::cout << "  (the computer's stacks pass until C13)" << std::endl;
                endTurn( now );
                changed = true;
            }

            const engine4heroes::Point mouse = events.getMouseCursorPos();
            const bool held = events.isMouseLeftButtonPressed();
            bool redraw = changed;
            if ( std::vector<int32_t> frames = scene.frames( now ); changed || frames != shownFrames ) {
                shownFrames = std::move( frames );
                ground = scene.render( now );
                redraw = true;
            }
            if ( std::string state = panelState( now ); state != shownPanel ) {
                shownPanel = std::move( state );
                redraw = true;
            }
            const bool rightHeld = events.isMouseRightButtonPressed();
            if ( mouse.x != lastMouse.x || mouse.y != lastMouse.y || held != wasHeld || ( rightHeld && !rightWasHeld ) ) {
                lastMouse = mouse;
                wasHeld = held;
                restingSince = now;
                if ( !balloonText.empty() ) {
                    balloonText.clear();
                    redraw = true;
                }
                redraw = true;
            }
            // Help (UI.md): a right press on a panel element shows its right-click text while held; the mouse resting on
            // one for a second shows its balloon.
            // C8c, FUN_0056C9D0: a right press on a stack shows its movement shadow (with the option on) and its dialog while
            // the button is held (COMBAT.md 16).
            if ( rightHeld && !rightWasHeld && !walk.active() && !exchange.active() ) {
                if ( const int32_t shown = stackAt( mouse ); shown >= 0 ) {
                    const CombatTurns::Reach saved = scene.reach;
                    if ( combatOptions.movementShadow )
                        scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( shown ), scene.obstacleList );
                    ground = scene.render( now );
                    draw( now );
                    std::vector<std::pair<std::string, engine4heroes::Rect>> pieces;
                    drawCreatureDialog( display, scene.armies.figures[static_cast<size_t>( shown )], pieces );
                    display.render();
                    while ( events.HandleEvents( true, true ) && events.isMouseRightButtonPressed() ) {
                    }
                    scene.reach = saved;
                    ground = scene.render( clock() );
                    rightWasHeld = false;
                    redraw = true;
                }
            }
            if ( rightHeld && !rightWasHeld ) {
                engine4heroes::Rect area{ 0, 0, 0, 0 };
                if ( const std::string item = panelHelpAt( mouse, area ); !item.empty() ) {
                    draw( now );
                    Game::showRightClickHelp( Game::interfaceHelpTexts( "combat_screen", item ).second, area.x + area.width / 2, area.y + area.height );
                    redraw = true;
                }
            }
            rightWasHeld = rightHeld;
            if ( balloonText.empty() && !held && !rightHeld && now - restingSince >= 1000 && restingSince != restingShown ) {
                restingShown = restingSince;
                engine4heroes::Rect area{ 0, 0, 0, 0 };
                if ( const std::string item = panelHelpAt( mouse, area ); !item.empty() ) {
                    balloonText = Game::interfaceHelpTexts( "combat_screen", item ).first;
                    balloonAt = mouse;
                    redraw = redraw || !balloonText.empty();
                }
            }
            updateCursor( mouse, now );
            if ( redraw ) {
                draw( now );
                display.render();
            }
        }

        Cursor::Get().SetThemes( Cursor::POINTER, true );
        std::cout << "Left the battle (no result yet)" << std::endl;
        return CombatOutcome::LEFT;
    }
}
