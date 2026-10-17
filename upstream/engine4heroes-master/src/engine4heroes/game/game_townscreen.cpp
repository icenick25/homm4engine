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

#include "game_townscreen.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>
#include <cstdint>
#include <vector>

#include "adv_actor_model.h"
#include "audio.h"
#include "audio_manager.h"
#include "cursor.h"
#include "game_assets.h"
#include "game_mainmenu.h"
#include "game_scrollbar.h"
#include "game_scrollmenu.h"
#include "game_spells.h"
#include "game_town.h"
#include "game_window_layer.h"
#include "h4c_map_data.h"
#include "h4d_file.h"
#include "image.h"
#include "image_tool.h"
#include "localevent.h"
#include "resource_id.h"
#include "screen.h"
#include "ui_text.h"

namespace Game
{
    // Saves the screen with a dialog open for a preview (when one is asked for) and restores it.
    bool savedObjectDialogPreview( engine4heroes::Image & display, const engine4heroes::Image & under );
}

namespace
{
    // A click on one of the town screen's buttons (a panel button, a building, a dwelling ring, a
    // dialog's button) sounds the game's button click, "sound.miscellaneous.button", as the menus'
    // buttons do. Without an area: a click anywhere (the building under the pointer).
    bool clickSound( LocalEvent & events, const engine4heroes::Rect & area )
    {
        if ( !events.MouseClickLeft( area ) )
            return false;
        AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
        return true;
    }

    bool clickSound( LocalEvent & events )
    {
        if ( !events.MouseClickLeft() )
            return false;
        AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
        return true;
    }

    // Same rule as the adventure screen's layout: half of a layout's images are not art but thin,
    // entirely black outlines marking the panel's hot areas, and the original never draws them
    // (UI.md, "region markers").
    // The dialog layouts also mark areas with a bare coloured outline (a pink animation frame, a
    // blue dialog box): an image whose only opaque pixels lie on its 2 px rim is such a marker too.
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

    std::string lowerCase( std::string text )
    {
        std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return text;
    }

    bool endsWith( const std::string & text, const std::string & suffix )
    {
        return text.size() >= suffix.size() && text.compare( text.size() - suffix.size(), suffix.size(), suffix ) == 0;
    }

    // One image of a "layers.*" resource with the name the original looks it up by (lower-cased;
    // TOWN_SCREEN.md 5e), and whether it is a region marker rather than art.
    struct Piece
    {
        engine4heroes::Sprite sprite;
        std::string name;
        bool marker{ false };

        engine4heroes::Rect rect() const
        {
            return { sprite.x(), sprite.y(), sprite.width(), sprite.height() };
        }
    };

    std::vector<Piece> loadPieces( const std::string & resource )
    {
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        if ( data.empty() )
            return {};
        std::vector<std::string> names;
        std::vector<engine4heroes::Sprite> images = File::getImages( resource, data, &names );
        std::vector<Piece> pieces;
        pieces.reserve( images.size() );
        for ( size_t i = 0; i < images.size(); ++i ) {
            const bool marker = isRegionMarker( images[i] );
            pieces.push_back( { std::move( images[i] ), i < names.size() ? lowerCase( names[i] ) : std::string{}, marker } );
        }
        return pieces;
    }

    // A clickable piece. Layouts store a button's looks as separate images sharing one rectangle
    // and named <button>_Released / _Highlighted / _Pressed (/ _Disabled); a single image or a
    // region marker whose name says "button" is a button too, drawn the same in every state (a
    // marker's art is part of the background).
    struct Button
    {
        std::string name; // without the state suffix
        engine4heroes::Rect area;
        const engine4heroes::Sprite * released{ nullptr };
        const engine4heroes::Sprite * highlighted{ nullptr };
        const engine4heroes::Sprite * pressed{ nullptr };
    };

    // A layout split into what is drawn as it is and what reacts to the mouse.
    struct Layout
    {
        std::vector<Piece> pieces;
        std::vector<size_t> art; // indices of the pieces drawn as they are, in file order
        std::vector<Button> buttons;

        const Piece * find( const std::string & name ) const
        {
            for ( const Piece & piece : pieces )
                if ( piece.name == name )
                    return &piece;
            return nullptr;
        }

        const Button * button( const std::string & name ) const
        {
            for ( const Button & b : buttons )
                if ( b.name == name )
                    return &b;
            return nullptr;
        }
    };

    Layout makeLayout( std::vector<Piece> pieces, const std::vector<std::string> & skip = {} )
    {
        Layout layout;
        layout.pieces = std::move( pieces );
        std::vector<engine4heroes::Rect> painted;
        const auto buttonFor = [&layout]( const std::string & name, const engine4heroes::Rect & area ) -> Button & {
            for ( Button & b : layout.buttons )
                if ( b.name == name )
                    return b;
            layout.buttons.push_back( { name, area } );
            return layout.buttons.back();
        };
        for ( size_t i = 0; i < layout.pieces.size(); ++i ) {
            const Piece & piece = layout.pieces[i];
            if ( piece.sprite.empty() || piece.name.find( "dont" ) != std::string::npos )
                continue;
            if ( std::any_of( skip.begin(), skip.end(), [&piece]( const std::string & s ) { return piece.name.find( s ) != std::string::npos; } ) )
                continue;
            bool state = false;
            for ( const char * suffix : { "released", "highlighted", "pressed", "disabled" } ) {
                const std::string withUnderscore = std::string( "_" ) + suffix;
                std::string base;
                if ( endsWith( piece.name, withUnderscore ) )
                    base = piece.name.substr( 0, piece.name.size() - withUnderscore.size() );
                else if ( piece.name == suffix )
                    base = ""; // a button resource of its own: "Released", "Highlighted", ...
                else
                    continue;
                state = true;
                Button & b = buttonFor( base, piece.rect() );
                if ( std::string( suffix ) == "released" )
                    b.released = &piece.sprite;
                else if ( std::string( suffix ) == "highlighted" )
                    b.highlighted = &piece.sprite;
                else if ( std::string( suffix ) == "pressed" )
                    b.pressed = &piece.sprite;
                break;
            }
            if ( state )
                continue;
            if ( piece.name.find( "button" ) != std::string::npos ) {
                Button & b = buttonFor( piece.name, piece.rect() );
                if ( !piece.marker )
                    b.released = b.highlighted = b.pressed = &piece.sprite;
                continue;
            }
            if ( piece.marker )
                continue;
            // Alternative looks of one slot share its rectangle (a building row's gold / gray /
            // green / red bar): only the first is the resting one.
            const engine4heroes::Rect rect = piece.rect();
            if ( std::find( painted.begin(), painted.end(), rect ) != painted.end() )
                continue;
            painted.push_back( rect );
            layout.art.push_back( i );
        }
        // The dialog's "Background" goes down first wherever the file keeps it: the recruit dialog
        // lists its Animation_Frame and Abilities_Frame before it, and they are drawn over it.
        std::stable_partition( layout.art.begin(), layout.art.end(), [&layout]( const size_t i ) { return layout.pieces[i].name == "background"; } );
        return layout;
    }

    // How a button looks: pressed while the left button is held on it, highlighted under the
    // pointer, resting otherwise (the resting art stands in for a state the layout lacks).
    void drawButton( const Button & b, engine4heroes::Image & output, const int32_t offsetX, const int32_t offsetY, const bool hovered, const bool pressed )
    {
        const engine4heroes::Sprite * look = pressed && b.pressed != nullptr ? b.pressed : hovered && b.highlighted != nullptr ? b.highlighted : b.released;
        if ( look != nullptr )
            engine4heroes::Blit( *look, output, look->x() + offsetX, look->y() + offsetY );
    }

    // A button a layout only marks (no art of its own) is drawn from its stand-alone resource,
    // "layers.button.<kind>.h4d" (Released / Highlighted / Pressed at 0,0), centred on the marker:
    // heroes4.exe's dialogs load them by name ("button.buy", "button.max", ...).
    // The castle window's Purchase All is "button.max" (gold with two up arrows) and its close button
    // "button.ok" (the check mark), as heroes4.exe shows them; prepareDialog renames that close button
    // "castle_close_button" so the other dialogs keep their "button.close" cross.
    const Piece * findPiece( const std::vector<Piece> & pieces, const std::string & name );

    const std::vector<Piece> * standAloneButton( const std::string & name )
    {
        static std::map<std::string, std::vector<Piece>> cache;
        static const std::map<std::string, std::string> kinds{ { "buy_button", "buy" },     { "cancel_button", "cancel" }, { "close_button", "close" },
                                                               { "ok_button", "ok" },       { "purchase_all_button", "max" }, { "max_button", "max" },
                                                               { "castle_close_button", "ok" }, { "sell_button", "buy" },
                                                               { "guild_close_button", "mage_guild.close" } };
        const auto kind = kinds.find( name );
        if ( kind == kinds.end() )
            return nullptr;
        auto found = cache.find( kind->second );
        if ( found == cache.end() )
            found = cache.emplace( kind->second, loadPieces( "layers.button." + kind->second + ".h4d" ) ).first;
        return found->second.empty() ? nullptr : &found->second;
    }

    void drawLayout( const Layout & layout, engine4heroes::Image & output, const int32_t offsetX, const int32_t offsetY, const LocalEvent * events,
                     const std::string & hiddenButton = {}, const std::string & disabledButton = {} );

    void drawStandAloneButton( const Button & b, engine4heroes::Image & output, const int32_t offsetX, const int32_t offsetY, const bool hovered, const bool pressed,
                               const bool enabled = true )
    {
        const std::vector<Piece> * pieces = standAloneButton( b.name );
        if ( pieces == nullptr )
            return;
        const Piece * look = findPiece( *pieces, !enabled ? "disabled" : pressed ? "pressed" : hovered ? "highlighted" : "released" );
        if ( look == nullptr )
            look = findPiece( *pieces, "released" );
        if ( look == nullptr )
            return;
        engine4heroes::Blit( look->sprite, output, b.area.x + offsetX + ( b.area.width - look->sprite.width() ) / 2,
                             b.area.y + offsetY + ( b.area.height - look->sprite.height() ) / 2 );
    }

    // `hiddenButton`: a button the dialog does not have this time (Purchase <building>'s Buy).
    // `disabledButton`: one it shows greyed (its art's Disabled look), deaf to the pointer.
    void drawLayout( const Layout & layout, engine4heroes::Image & output, const int32_t offsetX, const int32_t offsetY, const LocalEvent * events,
                     const std::string & hiddenButton, const std::string & disabledButton )
    {
        for ( const size_t i : layout.art ) {
            const engine4heroes::Sprite & sprite = layout.pieces[i].sprite;
            engine4heroes::Blit( sprite, output, sprite.x() + offsetX, sprite.y() + offsetY );
        }
        for ( const Button & b : layout.buttons ) {
            if ( !hiddenButton.empty() && b.name == hiddenButton )
                continue;
            const engine4heroes::Rect area{ b.area.x + offsetX, b.area.y + offsetY, b.area.width, b.area.height };
            const bool enabled = disabledButton.empty() || b.name != disabledButton;
            const bool hovered = enabled && events != nullptr && events->isMouseCursorPosInArea( area );
            const bool pressed = enabled && events != nullptr && events->isMouseLeftButtonPressedAndHeldInArea( area );
            if ( b.released == nullptr )
                drawStandAloneButton( b, output, offsetX, offsetY, hovered, pressed, enabled );
            else
                drawButton( b, output, offsetX, offsetY, hovered, pressed );
        }
    }

    // "layers.town.0800/1024/1280.h4d" hold the panel, exactly as the adventure screen's layouts
    // do: the largest one that fits the window is the one to use.
    bool creaturePanelPiece( const std::string & name );

    Layout loadTownLayout( const int32_t width )
    {
        for ( const char * name : { "layers.town.1280.h4d", "layers.town.1024.h4d", "layers.town.0800.h4d" } ) {
            const int32_t layoutWidth = std::atoi( std::string( name ).substr( 12, 4 ).c_str() );
            if ( layoutWidth > width )
                continue;
            std::vector<Piece> pieces = loadPieces( name );
            if ( pieces.empty() )
                continue;
            // The creature scroll's pieces are drawn per view by drawCreaturePanel.
            Layout layout = makeLayout( std::move( pieces ) );
            layout.art.erase( std::remove_if( layout.art.begin(), layout.art.end(),
                                              [&layout]( const size_t i ) { return creaturePanelPiece( layout.pieces[i].name ); } ),
                              layout.art.end() );
            return layout;
        }
        return {};
    }

    // The town's actions: what the town menu lists (the texts are the game's own,
    // "town_*.misc" in strings.text.h4d) and the dialog each opens (TOWN_SCREEN.md 7). Entries
    // without a label are only reached from the panel (a dwelling ring, the split button).
    struct TownAction
    {
        const char * id;
        const char * label; // nullptr: not in the town menu
        const char * dialog; // "layers.dialog.<dialog>.h4d"; "mage_guild" is composed per faction
        const char * faction; // nullptr: every town has it
    };
    // Menu order as the original's town menu (an Asylum with every building, 2026-09-24): the
    // "town_*.misc" order, the three caravan entries apart, Choose Governor after them and
    // Marketplace last. Build Ship has no dialog art of its own (â“); it opens nothing yet.
    constexpr std::array<TownAction, 19> townActions{ {
        { "purchase_building", "Purchase Building", "buy_building", nullptr },
        { "recruit_creatures", "Recruit Creatures", "castle_screen", nullptr },
        { "hire_heroes", "Hire Heroes", "hire_hero", nullptr },
        { "learn_spells", "Learn Spells", "mage_guild", nullptr },
        { "purchase_equipment", "Purchase Equipment", "blacksmith.layout", nullptr },
        { "visit_prisoners", "Visit Prisoners", "prison", nullptr },
        { "undead_transformer", "View Undead Transformer", "skeleton_transformer", "death" },
        { "learn_skills", "Learn Skills", "magic_university", "order" },
        { "seminary", "Learn Skills", "magic_university", "life" },
        { "build_ship", "Build Ship", "", nullptr },
        { "create_caravans", "Create Caravans", "caravan_create", nullptr },
        { "view_caravans", "View Caravans", "caravan_view", nullptr },
        { "manage_caravans", "Manage Caravans", "caravan_arrival", nullptr },
        { "choose_governor", "Choose Governor", "choose_lord", nullptr },
        { "marketplace", "Marketplace", "marketplace", nullptr },
        { "caravans", nullptr, "caravan_initial", nullptr }, // the A hot key: the caravan hub
        { "thieves_guild", nullptr, "thieves_guild", nullptr },
        { "recruit", nullptr, "recruit", nullptr },
        { "split_creatures", nullptr, "split_creatures", nullptr },
    } };

    const TownAction * findAction( const std::string & id )
    {
        for ( const TownAction & action : townActions )
            if ( id == action.id )
                return &action;
        return nullptr;
    }

    // Buttons (or areas) inside a dialog that open another dialog: the caravan hub's three
    // choices, a building row, a creature card of the castle screen.
    struct DialogLink
    {
        const char * dialog;
        const char * piece; // a button's base name, or a piece name prefix
        const char * target; // the dialog it opens
    };
    // (Purchase Building and the castle window are real dialogs now: runBuyBuildingDialog,
    // runCastleWindow.)
    constexpr std::array<DialogLink, 2> dialogLinks{ {
        { "caravan_initial", "create", "caravan_create" },
        { "caravan_initial", "view", "caravan_view" },
    } };

    // Pieces of one dialog that are alternatives to others at nearly the same place: drawing both
    // would pile them up (the castle screen lays out five or six creature cards).
    std::vector<std::string> skippedPieces( const std::string & dialog )
    {
        if ( dialog == "castle_screen" )
            return { "_of_5" };
        // Designers' sample content left in the files: a filled-in prisoner page, an example flag.
        if ( dialog == "prison" )
            return { "layer 1" };
        if ( dialog == "caravan_view" )
            return { "red", "flag_1" };
        // Purchase Building's first cell is a template (frame, picture, the four coloured bars, the
        // name, the "can't build" cross) that runBuyBuildingDialog draws once per cell; the rows
        // only mark where the cells go.
        if ( dialog == "buy_building" )
            return { "cannot build", "frame", "thumbnail", "building_text", " bar", "row " };
        // The detail's picture is the building's thumbnail, drawn by runBuildingDetail.
        if ( dialog == "buy_building_detail" )
            return { "thumbnail" };
        return {};
    }

    const char * closeWords[] = { "close", "ok", "cancel" };

    bool closes( const std::string & buttonName )
    {
        for ( const char * word : closeWords )
            if ( buttonName.rfind( word, 0 ) == 0 || buttonName.find( std::string( "_" ) + word ) != std::string::npos )
                return true;
        return false;
    }

    // One dialog as a shell: its art centred on the screen over what the screen shows, its
    // buttons reacting to the pointer, closed by a close / OK / cancel button, Escape or a right
    // click. A linked button opens the dialog it leads to on top. No game logic yet.
    struct DialogView
    {
        Layout layout;
        int32_t offsetX{ 0 };
        int32_t offsetY{ 0 };
        std::string dialog;
    };

    bool prepareDialog( DialogView & view, const std::string & faction, const std::string & dialog, const int32_t screenWidth, const int32_t screenHeight )
    {
        view.dialog = dialog;
        if ( dialog == "mage_guild" ) {
            // The faction's frame, made for the screen size, around the spell book
            // ("layers.dialog.mage_guild.book.h4d", 800x600) set into its "Book_Pages" opening.
            const std::string suffix = screenWidth >= 1280 ? "_1280" : screenWidth >= 1024 ? "_1024" : "";
            std::vector<Piece> frame = loadPieces( "layers.dialog.mage_guild." + faction + suffix + ".h4d" );
            std::vector<Piece> book = loadPieces( "layers.dialog.mage_guild.book.h4d" );
            if ( book.empty() )
                return false;
            int32_t bookX = ( screenWidth - 800 ) / 2, bookY = ( screenHeight - 600 ) / 2;
            std::vector<Piece> pieces;
            for ( Piece & piece : frame ) {
                if ( piece.name == "book_pages" ) {
                    if ( piece.sprite.width() >= 790 ) {
                        bookX = piece.sprite.x();
                        bookY = piece.sprite.y();
                    }
                    continue; // the book itself replaces the frame's page art
                }
                pieces.push_back( std::move( piece ) );
            }
            // The book's pages and its close button; runMageGuild draws the spreads (the titles, the page
            // arrows, the spell slots).
            for ( Piece & piece : book ) {
                if ( piece.name != "book_pages" && piece.name != "close_button" )
                    continue;
                piece.sprite.setPosition( piece.sprite.x() + bookX, piece.sprite.y() + bookY );
                pieces.push_back( std::move( piece ) );
            }
            view.layout = makeLayout( std::move( pieces ) );
            // The close button (heroes4.exe 0x007606F2: a t_button of "button.mage_guild.close", art cache 0x00ABDFA0, at the marker's top left):
            // its 82x47 art from there, which is also where it takes clicks - not the 36x27 marker.
            for ( Button & b : view.layout.buttons )
                if ( b.name == "close_button" ) {
                    b.name = "guild_close_button";
                    if ( const std::vector<Piece> * art = standAloneButton( b.name ) )
                        for ( const Piece & look : *art ) {
                            b.area.width = std::max( b.area.width, look.sprite.width() );
                            b.area.height = std::max( b.area.height, look.sprite.height() );
                        }
                }
            view.offsetX = 0;
            view.offsetY = 0;
            return true;
        }
        std::vector<Piece> pieces = loadPieces( "layers.dialog." + dialog + ".h4d" );
        if ( pieces.empty() )
            return false;
        int32_t left = INT32_MAX, top = INT32_MAX, right = INT32_MIN, bottom = INT32_MIN;
        for ( const Piece & piece : pieces ) {
            if ( piece.sprite.empty() )
                continue;
            left = std::min( left, piece.sprite.x() );
            top = std::min( top, piece.sprite.y() );
            right = std::max( right, piece.sprite.x() + piece.sprite.width() );
            bottom = std::max( bottom, piece.sprite.y() + piece.sprite.height() );
        }
        view.layout = makeLayout( std::move( pieces ), skippedPieces( dialog ) );
        if ( dialog == "castle_screen" )
            for ( Button & b : view.layout.buttons )
                if ( b.name == "close_button" )
                    b.name = "castle_close_button";
        view.offsetX = ( screenWidth - ( right - left ) ) / 2 - left;
        view.offsetY = ( screenHeight - ( bottom - top ) ) / 2 - top;
        return true;
    }

    void runDialog( const std::string & faction, const std::string & dialog )
    {
        auto & display = engine4heroes::Display::instance();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, dialog, display.width(), display.height() ) )
            return;

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        auto & events = LocalEvent::Get();
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            display.render();
        };
        redraw();

        const auto areaOf = [&view]( const engine4heroes::Rect & r ) {
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            bool done = false;
            for ( const Button & b : view.layout.buttons ) {
                if ( !clickSound( events, areaOf( b.area ) ) )
                    continue;
                if ( closes( b.name ) ) {
                    done = true;
                    break;
                }
                for ( const DialogLink & link : dialogLinks ) {
                    if ( dialog == link.dialog && b.name.rfind( link.piece, 0 ) == 0 ) {
                        runDialog( faction, link.target );
                        break;
                    }
                }
            }
            if ( done )
                break;
            // Linked areas that are not buttons (a building row, a creature card).
            for ( const DialogLink & link : dialogLinks ) {
                if ( dialog != link.dialog )
                    continue;
                for ( const Piece & piece : view.layout.pieces ) {
                    if ( piece.name.rfind( link.piece, 0 ) == 0 && piece.name.find( "button" ) == std::string::npos && clickSound( events, areaOf( piece.rect() ) ) ) {
                        runDialog( faction, link.target );
                        break;
                    }
                }
            }
            redraw();
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    using Game::Town::Mask;
    using Materials = std::array<int32_t, H4Map::MATERIAL_COUNT>;

    // The town's buildings (TOWN_SCREEN.md 5c): "layers.town.<faction>.layout.h4d" holds every
    // building and its "<keyword> shadow", already placed in the 1280x825 town view, named after
    // the building's keyword (matched case-insensitively, heroes4.exe FUN_008AE890).
    // A building's animation (TOWN_SCREEN.md 5c): "animation.town.<faction>.<keyword>.h4d" - image 1
    // the building without its moving parts (empty in a few files), then overlay frames placed in
    // the same canvas, and the trailer's frame order and time. The layout image is the building
    // with one frame already painted in, and trimmed differently from file to file, so the canvas
    // is placed where image 1 matches the layout image (registerAnimation).
    struct BuildingAnimation
    {
        File::Animation animation;
        engine4heroes::Point origin; // the canvas's top left on the town view
        bool hasBase{ false }; // image 1 is drawn in place of the layout image (no baked-in frame)
    };

    // Mean colour difference of `image`'s opaque pixels placed at (dx, dy) on `layout` (a pixel off
    // the layout, or over a transparent one, counts 255); every `step`-th pixel.
    double placementError( const engine4heroes::Sprite & image, const engine4heroes::Sprite & layout, const int32_t dx, const int32_t dy, const int32_t step )
    {
        double sum = 0;
        int64_t count = 0;
        for ( int32_t y = 0; y < image.height(); y += step ) {
            for ( int32_t x = 0; x < image.width(); x += step ) {
                const uint32_t pixel = image.image()[static_cast<size_t>( y ) * static_cast<size_t>( image.width() ) + static_cast<size_t>( x )];
                if ( ( pixel >> 24 ) < 250 )
                    continue;
                ++count;
                const int32_t lx = x + dx;
                const int32_t ly = y + dy;
                if ( lx < 0 || ly < 0 || lx >= layout.width() || ly >= layout.height() ) {
                    sum += 255;
                    continue;
                }
                const uint32_t under = layout.image()[static_cast<size_t>( ly ) * static_cast<size_t>( layout.width() ) + static_cast<size_t>( lx )];
                if ( ( under >> 24 ) < 250 ) {
                    sum += 255;
                    continue;
                }
                int32_t channels = 0;
                for ( uint32_t shift = 0; shift < 24; shift += 8 )
                    channels += std::abs( static_cast<int32_t>( ( pixel >> shift ) & 0xFFu ) - static_cast<int32_t>( ( under >> shift ) & 0xFFu ) );
                sum += channels / 3.0;
            }
        }
        return count == 0 ? 255.0 : sum / static_cast<double>( count );
    }

    // Where image 1 sits on the layout image (its top left, in the layout image's coordinates): the
    // best match within the size difference (+-8), or, when image 1 is not what the layout shows
    // (chaos mana vortex), the canvas's top left on the layout's (true for the files whose image 1
    // is empty). Checked on all 90 animated buildings: the match is within 0-15 (mean colour step)
    // where the layout holds image 1.
    engine4heroes::Point registerAnimation( const engine4heroes::Sprite & base, const engine4heroes::Sprite & layout )
    {
        const engine4heroes::Point fallback{ base.x(), base.y() };
        if ( base.empty() )
            return fallback;
        const int32_t spanX = layout.width() - base.width();
        const int32_t spanY = layout.height() - base.height();
        double best = placementError( base, layout, fallback.x, fallback.y, 3 );
        engine4heroes::Point at = fallback;
        for ( int32_t dy = std::min( 0, spanY ) - 8; dy <= std::max( 0, spanY ) + 8; ++dy )
            for ( int32_t dx = std::min( 0, spanX ) - 8; dx <= std::max( 0, spanX ) + 8; ++dx ) {
                const double error = placementError( base, layout, dx, dy, 3 );
                if ( error < best ) {
                    best = error;
                    at = { dx, dy };
                }
            }
        return best <= 30.0 ? at : fallback;
    }

    struct TownArt
    {
        std::vector<Piece> pieces;
        std::array<int32_t, Game::Town::BUILDING_COUNT> building{};
        std::array<int32_t, Game::Town::BUILDING_COUNT> shadow{};
        std::array<std::optional<BuildingAnimation>, Game::Town::BUILDING_COUNT> animation{};
        // The lit copies made so far (brightened), by the picture they light. Kept with the art: a cache
        // that outlived it handed a reopened town the previous building's copy when a new picture
        // landed at a freed one's address (the village hall shown lit over a new town hall).
        mutable std::map<const engine4heroes::Sprite *, engine4heroes::Sprite> lit;
    };

    TownArt loadTownArt( const std::string & faction )
    {
        TownArt art;
        art.building.fill( -1 );
        art.shadow.fill( -1 );
        art.pieces = loadPieces( "layers.town." + faction + ".layout.h4d" );
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        for ( int32_t b = 0; b < Game::Town::BUILDING_COUNT; ++b ) {
            const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( factionIndex, b );
            if ( info == nullptr )
                continue;
            for ( size_t i = 0; i < art.pieces.size(); ++i ) {
                if ( art.pieces[i].sprite.empty() )
                    continue;
                if ( art.pieces[i].name == info->keyword )
                    art.building[static_cast<size_t>( b )] = static_cast<int32_t>( i );
                else if ( art.pieces[i].name == info->keyword + " shadow" )
                    art.shadow[static_cast<size_t>( b )] = static_cast<int32_t>( i );
            }
            const int32_t index = art.building[static_cast<size_t>( b )];
            if ( index < 0 )
                continue;
            const std::string resource = "animation.town." + faction + "." + lowerCase( info->keyword ) + ".h4d";
            const std::vector<uint8_t> data = Assets::getRawResource( resource );
            BuildingAnimation loaded;
            if ( data.empty() || !File::getAnimation( resource, data, loaded.animation ) || loaded.animation.frames.empty() || loaded.animation.images.size() < 2 )
                continue;
            const engine4heroes::Sprite & base = loaded.animation.images[1];
            const engine4heroes::Sprite & building = art.pieces[static_cast<size_t>( index )].sprite;
            const engine4heroes::Point at = registerAnimation( base, building );
            loaded.origin = { building.x() + at.x - base.x(), building.y() + at.y - base.y() };
            loaded.hasBase = !base.empty();
            loaded.animation.frameMs = std::max( 20, loaded.animation.frameMs );
            art.animation[static_cast<size_t>( b )] = std::move( loaded );
        }
        return art;
    }

    // The frame an animation shows `elapsedMs` after the town screen opened (its frames loop).
    size_t animationFrame( const BuildingAnimation & animation, const int64_t elapsedMs )
    {
        const File::Animation & a = animation.animation;
        return static_cast<size_t>( ( elapsedMs / a.frameMs ) % static_cast<int64_t>( a.frames.size() ) );
    }

    // A building under the pointer is drawn lit up: heroes4.exe keeps a second copy of every
    // faction's building layout (FUN_008AB340) and of every building animation (FUN_008AB800), each
    // made with the factor 0x180 (1.5 in 8.8 fixed point; FUN_00422B80 / FUN_004220C0), and the
    // building button shows that copy while the pointer is over it (hover flag +0xFC, FUN_005A1200).
    // Measured on screenshots of heroes4.exe: x1.5-1.7 on the building, x1.0 around it.
    // ðŸŸ¡ The exact formula (per channel x1.5, clamped) is inferred from the factor.
    const engine4heroes::Sprite & brightened( const TownArt & art, const engine4heroes::Sprite & sprite )
    {
        std::map<const engine4heroes::Sprite *, engine4heroes::Sprite> & cache = art.lit;
        auto found = cache.find( &sprite );
        if ( found != cache.end() )
            return found->second;
        engine4heroes::Sprite bright = sprite;
        uint32_t * pixels = bright.image();
        const size_t count = static_cast<size_t>( bright.width() ) * static_cast<size_t>( bright.height() );
        for ( size_t i = 0; i < count; ++i ) {
            uint32_t pixel = pixels[i] & 0xFF000000u;
            for ( uint32_t shift = 0; shift < 24; shift += 8 )
                pixel |= std::min<uint32_t>( 255, ( ( pixels[i] >> shift ) & 0xFFu ) * 0x180 / 0x100 ) << shift;
            pixels[i] = pixel;
        }
        return cache.emplace( &sprite, std::move( bright ) ).first->second;
    }

    // The visible buildings over the backdrop, in the faction's creation order (later on top).
    // ðŸŸ¡ The shadows go down first, all of them, so no shadow falls across another building; the
    // original gives each building's shadow a window of its own and its order is not traced.
    // A building with an animation plays it over its picture all the time (`elapsedMs` since the
    // screen opened); `hovered` (-1 none) is drawn lit up, its animation too.
    // The town's own picture: the backdrop and the buildings are laid out on 1280x825 (TOWN_SCREEN.md 5b).
    constexpr int32_t townViewWidth = 1280;
    constexpr int32_t townViewHeight = 825;

    // Below 1280 wide heroes4.exe shows the whole town scaled to the screen's width, its bottom on the
    // view area's (the layout's Town_Image marker) and its top cut (800x600: 0.625, 800x516 placed at
    // y = 401 - 516 = -115 - matched to a user screenshot, 2026-10-02). 🟡 1024 is taken to work the same.
    // The scale in 1/65536ths: 1.0 at 1280 and wider.
    int64_t townViewScale( const int32_t screenWidth )
    {
        return screenWidth >= townViewWidth ? 65536 : static_cast<int64_t>( screenWidth ) * 65536 / townViewWidth;
    }

    // The scaled town's top on the screen (0 or above it): its bottom on `viewBottom`.
    int32_t townViewTop( const int32_t screenWidth, const int32_t viewBottom )
    {
        if ( screenWidth >= townViewWidth )
            return 0;
        const int32_t height = static_cast<int32_t>( static_cast<int64_t>( townViewHeight ) * screenWidth / townViewWidth );
        return std::min( 0, viewBottom - height );
    }

    // The same for a panel: the view area is its town_image marker.
    int32_t townViewTopOn( const Layout & panel, const int32_t screenWidth )
    {
        const Piece * area = panel.find( "town_image" );
        const int32_t bottom = area != nullptr ? area->rect().y + area->rect().height
                                               : static_cast<int32_t>( static_cast<int64_t>( townViewHeight ) * screenWidth / townViewWidth );
        return townViewTop( screenWidth, bottom );
    }

    // A screen point in the town's own 1280x825 coordinates (buildingAt).
    engine4heroes::Point townViewPoint( const engine4heroes::Point & screen, const int32_t screenWidth, const int32_t top )
    {
        const int64_t scale = townViewScale( screenWidth );
        return { static_cast<int32_t>( static_cast<int64_t>( screen.x ) * 65536 / scale ),
                 static_cast<int32_t>( static_cast<int64_t>( screen.y - top ) * 65536 / scale ) };
    }

    // Shrinks the full town picture onto the screen, its top at `top`: each screen pixel the average of
    // the source pixels it covers (area weights in 1/256ths, precomputed per column and row).
    void shrinkTownView( const engine4heroes::Image & view, engine4heroes::Image & output, const int32_t top )
    {
        const int32_t outWidth = output.width();
        const int32_t outHeight = static_cast<int32_t>( static_cast<int64_t>( townViewHeight ) * outWidth / townViewWidth );
        struct Tap
        {
            int32_t from;
            std::array<uint32_t, 4> weight; // 1/256ths of the output pixel, for source from .. from + 3
        };
        const auto taps = []( const int32_t outSize, const int32_t inSize ) {
            std::vector<Tap> result( static_cast<size_t>( outSize ) );
            const double step = static_cast<double>( inSize ) / outSize;
            for ( int32_t o = 0; o < outSize; ++o ) {
                const double start = o * step, end = ( o + 1 ) * step;
                Tap & tap = result[static_cast<size_t>( o )];
                tap.from = static_cast<int32_t>( start );
                tap.weight = {};
                uint32_t total = 0;
                for ( int32_t k = 0; k < 4; ++k ) {
                    const int32_t s = tap.from + k;
                    if ( s >= inSize )
                        break;
                    const double cover = std::min<double>( s + 1, end ) - std::max<double>( s, start );
                    if ( cover <= 0 )
                        continue;
                    tap.weight[static_cast<size_t>( k )] = static_cast<uint32_t>( std::lround( cover / step * 256 ) );
                    total += tap.weight[static_cast<size_t>( k )];
                }
                // Rounding: put what is missing (or over) on the biggest share, so a flat colour stays flat.
                auto biggest = std::max_element( tap.weight.begin(), tap.weight.end() );
                *biggest = *biggest + 256 - total;
            }
            return result;
        };
        const std::vector<Tap> columns = taps( outWidth, townViewWidth );
        const std::vector<Tap> rows = taps( outHeight, townViewHeight );
        const uint32_t * in = view.image();
        uint32_t * out = output.image();
        for ( int32_t y = std::max( 0, -top ); y < outHeight && top + y < output.height(); ++y ) {
            const Tap & row = rows[static_cast<size_t>( y )];
            for ( int32_t x = 0; x < outWidth; ++x ) {
                const Tap & column = columns[static_cast<size_t>( x )];
                uint32_t r = 0, g = 0, b = 0;
                for ( int32_t j = 0; j < 4; ++j ) {
                    const uint32_t wy = row.weight[static_cast<size_t>( j )];
                    if ( wy == 0 )
                        continue;
                    const uint32_t * line = in + static_cast<size_t>( row.from + j ) * townViewWidth;
                    for ( int32_t i = 0; i < 4; ++i ) {
                        const uint32_t w = wy * column.weight[static_cast<size_t>( i )];
                        if ( w == 0 )
                            continue;
                        const uint32_t pixel = line[column.from + i];
                        r += ( pixel & 0xFFu ) * w;
                        g += ( ( pixel >> 8 ) & 0xFFu ) * w;
                        b += ( ( pixel >> 16 ) & 0xFFu ) * w;
                    }
                }
                out[static_cast<size_t>( top + y ) * static_cast<size_t>( outWidth ) + static_cast<size_t>( x )]
                    = ( ( r + 32768 ) >> 16 ) | ( ( ( g + 32768 ) >> 16 ) << 8 ) | ( ( ( b + 32768 ) >> 16 ) << 16 ) | 0xFF000000u;
            }
        }
    }

    void drawBuildings( engine4heroes::Image & output, const TownArt & art, const int32_t faction, const Mask visible, const int32_t hovered = -1,
                        const int64_t elapsedMs = 0 )
    {
        for ( const std::array<int32_t, Game::Town::BUILDING_COUNT> * layer : { &art.shadow, &art.building } ) {
            for ( const int32_t b : Game::Town::drawOrder( faction ) ) {
                const int32_t index = ( *layer )[static_cast<size_t>( b )];
                if ( index < 0 || ( visible & Game::Town::bit( b ) ) == 0 )
                    continue;
                const bool lit = layer == &art.building && b == hovered;
                const engine4heroes::Sprite & still = art.pieces[static_cast<size_t>( index )].sprite;
                const std::optional<BuildingAnimation> & animated = art.animation[static_cast<size_t>( b )];
                if ( layer != &art.building || !animated ) {
                    engine4heroes::Blit( lit ? brightened( art, still ) : still, output, still.x(), still.y() );
                    continue;
                }
                const BuildingAnimation & animation = *animated;
                // The layout image has one frame painted in; under the moving frames the building
                // is image 1, so that frame does not stay behind them.
                if ( animation.hasBase ) {
                    const engine4heroes::Sprite & base = animation.animation.images[1];
                    engine4heroes::Blit( lit ? brightened( art, base ) : base, output, animation.origin.x + base.x(), animation.origin.y + base.y() );
                }
                else
                    engine4heroes::Blit( lit ? brightened( art, still ) : still, output, still.x(), still.y() );
                const int32_t image = animation.animation.frames[animationFrame( animation, elapsedMs )];
                if ( image >= 0 && static_cast<size_t>( image ) < animation.animation.images.size() ) {
                    const engine4heroes::Sprite & overlay = animation.animation.images[static_cast<size_t>( image )];
                    engine4heroes::Blit( lit ? brightened( art, overlay ) : overlay, output, animation.origin.x + overlay.x(), animation.origin.y + overlay.y() );
                }
            }
        }
    }

    // The building whose art is under the point (its opaque pixels, the topmost first); -1 if none.
    int32_t buildingAt( const TownArt & art, const int32_t faction, const Mask visible, const engine4heroes::Point & point )
    {
        const std::vector<int32_t> & order = Game::Town::drawOrder( faction );
        for ( auto it = order.rbegin(); it != order.rend(); ++it ) {
            const int32_t index = art.building[static_cast<size_t>( *it )];
            if ( index < 0 || ( visible & Game::Town::bit( *it ) ) == 0 )
                continue;
            const engine4heroes::Sprite & sprite = art.pieces[static_cast<size_t>( index )].sprite;
            const int32_t x = point.x - sprite.x();
            const int32_t y = point.y - sprite.y();
            if ( x < 0 || y < 0 || x >= sprite.width() || y >= sprite.height() )
                continue;
            if ( ( sprite.image()[static_cast<size_t>( y ) * static_cast<size_t>( sprite.width() ) + static_cast<size_t>( x )] >> 24 ) != 0 )
                return *it;
        }
        return -1;
    }

    // A building's picture for the purchase dialogs: "layers.town.<faction>.thumbnails.h4d", 173x63,
    // named after the building ("Village Hall", "Mage Guild 1", ...).
    const engine4heroes::Sprite * thumbnail( const std::vector<Piece> & thumbnails, const int32_t faction, const int32_t building )
    {
        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, building );
        if ( info == nullptr )
            return nullptr;
        for ( const std::string & name : { info->keyword, lowerCase( info->name ) } )
            for ( const Piece & piece : thumbnails )
                if ( piece.name == name && !piece.sprite.empty() )
                    return &piece.sprite;
        return nullptr;
    }

    const Piece * findPiece( const std::vector<Piece> & pieces, const std::string & name )
    {
        for ( const Piece & piece : pieces )
            if ( piece.name == name )
                return &piece;
        return nullptr;
    }

    void drawCentred( const std::string & text, const engine4heroes::Rect & area, const engine4heroes::FontSize size, const engine4heroes::FontColor color,
                      engine4heroes::Image & output )
    {
        const engine4heroes::Text label{ text, { size, color } };
        const int32_t height = label.height( area.width );
        label.draw( area.x, area.y + ( area.height - height ) / 2, area.width, output );
    }

    // The mage guild (t_mage_guild_window, FUN_0075F7C0; TOWN_SCREEN.md "The mage guild's spells"):
    // the book in the faction's frame (none under 1024 wide), two spreads - levels 1 and 2, then 3, 4
    // and 5 - each level's title over its background, and every spell the guild shows
    // (Game::Town::guildSpells) in the level's next slot: the town's school first, then the first
    // library's, then the second's (FUN_007628B0). A click on the page corner (the Next_Page /
    // Previous_Page markers) turns the spread; the close button,
    // Escape or a right click close it.
    void runMageGuild( const std::string & faction, const H4Map::PlacedObject & town, const Game::TownContext * context, engine4heroes::Image * renderTo = nullptr,
                       const int32_t renderSpread = 0 )
    {
        auto & display = engine4heroes::Display::instance();
        engine4heroes::Image & target = renderTo != nullptr ? *renderTo : display;
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "mage_guild", target.width(), target.height() ) )
            return;
        const std::vector<Piece> book = loadPieces( "layers.dialog.mage_guild.book.h4d" );
        const Piece * placed = view.layout.find( "book_pages" );
        const Piece * pages = findPiece( book, "book_pages" );
        if ( placed == nullptr || pages == nullptr )
            return;
        const int32_t bookX = placed->sprite.x() - pages->sprite.x();
        const int32_t bookY = placed->sprite.y() - pages->sprite.y();
        const auto bookRect = [bookX, bookY]( const Piece & piece ) {
            return engine4heroes::Rect{ piece.sprite.x() + bookX, piece.sprite.y() + bookY, piece.sprite.width(), piece.sprite.height() };
        };
        const auto blitBook = [&]( const Piece * piece, const int32_t dx = 0, const int32_t dy = 0 ) {
            if ( piece != nullptr && !piece->sprite.empty() )
                engine4heroes::Blit( piece->sprite, target, piece->sprite.x() + bookX + dx, piece->sprite.y() + bookY + dy );
        };

        // A slot's art (icons.spell_frames: the school's 60x60 frame, the icon 4,4 inside it) and the
        // school's 52 px icons by lower-cased spell name.
        static const std::vector<Piece> frames = loadPieces( "layers.icons.spell_frames.h4d" );
        static constexpr std::array<const char *, 5> schoolNames{ "life", "order", "death", "chaos", "nature" };
        static std::array<std::vector<Piece>, 5> icons;
        const Piece * iconMarker = findPiece( frames, "icon" );
        const auto iconOf = [&]( const Game::Spells::Info & info ) -> const engine4heroes::Sprite * {
            if ( info.school < 0 || info.school >= 5 )
                return nullptr;
            std::vector<Piece> & set = icons[static_cast<size_t>( info.school )];
            if ( set.empty() )
                set = loadPieces( Game::Spells::iconResource( info.school, 52 ) );
            for ( const std::string & name : { lowerCase( info.name ), lowerCase( info.shortName ), lowerCase( info.keyword ) } )
                if ( const Piece * piece = findPiece( set, name ); piece != nullptr && !piece->sprite.empty() )
                    return &piece->sprite;
            return nullptr;
        };
        // The frame drawn round each icon is the spellbook's (icons.spellbook_frames: Life violet, Order
        // blue, Death grey, Chaos orange, Nature green, 67x64 with the icon at its spell_icon marker 7,6),
        // as heroes4.exe's guild shows them (user's screenshots, 2026-10-03), not spell_frames' plain
        // squares; the icon keeps its place.
        static const std::vector<Piece> bookFrames = loadPieces( "layers.icons.spellbook_frames.h4d" );
        const Piece * bookIconMarker = findPiece( bookFrames, "spell_icon" );
        const auto drawFramedIcon = [&]( const Game::Spells::Info & info, const engine4heroes::Rect & at ) {
            const int32_t iconX = at.x + ( iconMarker != nullptr ? iconMarker->sprite.x() : 4 );
            const int32_t iconY = at.y + ( iconMarker != nullptr ? iconMarker->sprite.y() : 4 );
            const Piece * frame = info.school >= 0 && info.school < 5 ? findPiece( bookFrames, schoolNames[static_cast<size_t>( info.school )] ) : nullptr;
            if ( frame == nullptr )
                frame = findPiece( bookFrames, "generic" );
            if ( frame != nullptr )
                engine4heroes::Blit( frame->sprite, target, iconX - ( bookIconMarker != nullptr ? bookIconMarker->sprite.x() : 7 ),
                                     iconY - ( bookIconMarker != nullptr ? bookIconMarker->sprite.y() : 6 ) );
            if ( const engine4heroes::Sprite * icon = iconOf( info ) )
                engine4heroes::Blit( *icon, target, iconX, iconY );
        };

        // Each shown spell's slot: level_L_frame_N, N counted from the group's first slot - the town's
        // school has 3/3/2/2/1 a level, each library school 2/2/2/1/1 (Game::Town::rollGuildSpells).
        struct Slot
        {
            int32_t spell{ -1 };
            int32_t level{ 0 };
            const Piece * frame{ nullptr };
        };
        static constexpr std::array<int32_t, 5> ownSlots{ 3, 3, 2, 2, 1 };
        static constexpr std::array<int32_t, 5> librarySlots{ 2, 2, 2, 1, 1 };
        std::vector<Slot> slots;
        {
            std::array<std::array<int32_t, 3>, 5> used{};
            for ( const Game::Town::GuildSpell & shown : Game::Town::guildSpells( town ) ) {
                const size_t level = static_cast<size_t>( shown.level - 1 );
                const int32_t first = shown.group == 0 ? 0 : shown.group == 1 ? ownSlots[level] : ownSlots[level] + librarySlots[level];
                const int32_t number = first + used[level][static_cast<size_t>( shown.group )]++ + 1;
                const Piece * frame = findPiece( book, "level_" + std::to_string( shown.level ) + "_frame_" + std::to_string( number ) );
                if ( frame != nullptr )
                    slots.push_back( { shown.spell, shown.level, frame } );
            }
        }
        // The slot template: spell_background and the name's box, placed against level_1_frame_1.
        const Piece * templateFrame = findPiece( book, "level_1_frame_1" );
        const Piece * slotBackground = findPiece( book, "spell_background" );
        const Piece * nameBox = findPiece( book, "level_1_name_1" );

        std::string titleText = Game::Town::stringsText( "level_x_spells.mage_guild" );
        if ( titleText.empty() )
            titleText = "Level %level Spells";
        const auto levelTitle = [&titleText]( const int32_t level ) {
            std::string text = titleText;
            const std::string key = "%level";
            for ( size_t at = text.find( key ); at != std::string::npos; at = text.find( key, at ) )
                text.replace( at, key.size(), std::to_string( level ) );
            return text;
        };

        int32_t spread = renderSpread; // 0: levels 1-2, 1: levels 3-5
        const Piece * nextPage = findPiece( book, "next_page" );
        const Piece * previousPage = findPiece( book, "previous_page" );

        // A spell's page (FUN_00763BC0): `shown` is the spell's index in `slots`, -1 on the spreads.
        // (renderSpread 2: a render of the first spell's page.)
        int32_t shown = renderTo != nullptr && renderSpread >= 2 && !slots.empty() ? 0 : -1;
        if ( shown >= 0 )
            spread = 0;
        struct BookButton
        {
            const Piece * marker{ nullptr };
            std::vector<Piece> looks;
        };
        const BookButton lastSpell{ findPiece( book, "last_spell_button" ), loadPieces( "layers.button.mage_guild.last_spell.h4d" ) };
        const BookButton nextSpell{ findPiece( book, "next_spell_button" ), loadPieces( "layers.button.mage_guild.next_spell.h4d" ) };
        const BookButton indexButton{ findPiece( book, "index_button" ), loadPieces( "layers.button.spellbook.index.h4d" ) };
        // The page corners (Next_Page / Previous_Page) show the guild's arrows, as heroes4.exe does (user's
        // screenshot, 2026-10-03): the spreads' next on the first, previous on the second.
        const BookButton nextPageButton{ nextPage, nextSpell.looks };
        const BookButton previousPageButton{ previousPage, lastSpell.looks };
        const BookButton lastHero{ findPiece( book, "last_hero_button" ), loadPieces( "layers.button.spellbook.last_hero.h4d" ) };
        const BookButton nextHero{ findPiece( book, "next_hero_button" ), loadPieces( "layers.button.spellbook.next_hero.h4d" ) };
        // The right page (FUN_00764270): the heroes here who know the shown spell (TownContext::spellKnowers),
        // five rows from `firstKnower`, each made of icons.spellbook_frames' row - Hero_Frame, the 52 px
        // portrait at hero_portrait, the line in hero_text - placed at the book's hero_frame_N.
        static const std::vector<Piece> rowArt = loadPieces( "layers.icons.spellbook_frames.h4d" );
        std::vector<std::pair<int32_t, std::string>> knowers;
        int32_t firstKnower = 0;
        const std::string heroListTitle = Game::Town::stringsText( "hero_list.mage_guild" );
        const std::string noKnowledge = Game::Town::stringsText( "no_knowledge.mage_guild" );
        // The 180 px icons by school, and the one shown faded as on a t_blended_bitmap_window at blend
        // level 4 of 15 (FUN_0059EE20): its alpha x 4/16. 🟡 The blend is taken to be plain alpha.
        static std::array<std::vector<Piece>, 5> largeIcons;
        const auto fadedIcon = [&]( const Game::Spells::Info & info ) {
            engine4heroes::Sprite faded;
            if ( info.school < 0 || info.school >= 5 )
                return faded;
            std::vector<Piece> & set = largeIcons[static_cast<size_t>( info.school )];
            if ( set.empty() )
                set = loadPieces( Game::Spells::iconResource( info.school, 180 ) );
            for ( const std::string & name : { lowerCase( info.name ), lowerCase( info.shortName ), lowerCase( info.keyword ) } )
                if ( const Piece * piece = findPiece( set, name ); piece != nullptr && !piece->sprite.empty() ) {
                    faded = piece->sprite;
                    uint32_t * pixel = faded.image();
                    for ( size_t i = 0; i < static_cast<size_t>( faded.width() ) * static_cast<size_t>( faded.height() ); ++i )
                        pixel[i] = ( pixel[i] & 0x00FFFFFFu ) | ( ( ( pixel[i] >> 24 ) * 4 / 16 ) << 24 );
                    break;
                }
            return faded;
        };
        engine4heroes::Sprite shownIcon;
        const std::string costLabel = []() {
            const std::string label = Game::Town::stringsText( "Cost.mage_guild" );
            return label.empty() ? std::string( "Cost" ) : label;
        }();

        engine4heroes::Image under;
        engine4heroes::Copy( target, under );
        auto & events = LocalEvent::Get();
        const auto buttonArea = [&]( const BookButton & button ) { return button.marker != nullptr ? bookRect( *button.marker ) : engine4heroes::Rect{ 0, 0, 0, 0 }; };
        // A page button: its look (pressed, highlighted or released) on the book's marker. The looks share
        // their top left (all at 0,0 in the art) but not their size - next_spell's Released is 49 wide, the
        // others 37 - so they are placed by one of them (Highlighted, else Released), centred, and the
        // arrow no longer jumps sideways under the pointer (user report, 2026-10-03).
        const auto drawBookButton = [&]( const BookButton & button ) {
            if ( button.marker == nullptr )
                return;
            const engine4heroes::Rect area = buttonArea( button );
            const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( area );
            const bool hovered = events.isMouseCursorPosInArea( area );
            const Piece * look = findPiece( button.looks, pressed ? "pressed" : hovered ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( button.looks, "released" );
            const Piece * anchor = findPiece( button.looks, "highlighted" );
            if ( anchor == nullptr )
                anchor = look;
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, target, area.x + ( area.width - anchor->sprite.width() ) / 2 + look->sprite.x() - anchor->sprite.x(),
                                     area.y + ( area.height - anchor->sprite.height() ) / 2 + look->sprite.y() - anchor->sprite.y() );
        };
        // Text wrapped to `box`'s width, each line from its left edge (the engine's Text centres its lines),
        // paragraphs at '\n', no lower than its bottom. Returns the height used.
        const auto drawLeftWrapped = [&]( const std::string & text, const engine4heroes::FontSize size, const engine4heroes::Rect & box ) {
            const engine4heroes::FontType font{ size, engine4heroes::FontColor::GRAY };
            const int32_t lineHeight = engine4heroes::getFontHeight( size );
            int32_t y = box.y;
            const auto emit = [&]( const std::string & line ) {
                if ( y + lineHeight <= box.y + box.height && !line.empty() )
                    engine4heroes::Text{ line, font }.draw( box.x, y, target );
                y += lineHeight;
            };
            size_t start = 0;
            while ( start <= text.size() ) {
                const size_t end = std::min( text.find( '\n', start ), text.size() );
                const std::string paragraph = text.substr( start, end - start );
                std::string line;
                size_t at = 0;
                while ( at < paragraph.size() ) {
                    size_t space = paragraph.find( ' ', at );
                    if ( space == std::string::npos )
                        space = paragraph.size();
                    const std::string word = paragraph.substr( at, space - at );
                    const std::string candidate = line.empty() ? word : line + " " + word;
                    if ( !line.empty() && engine4heroes::Text{ candidate, font }.width() > box.width ) {
                        emit( line );
                        line = word;
                    }
                    else
                        line = candidate;
                    at = space + 1;
                }
                emit( line );
                start = end + 1;
            }
            return y - box.y;
        };
        // The left page of a spell's page: its name, its framed icon, the large icon faded behind the
        // help text with the cost, and the flavor text under it when it still starts inside the box.
        const auto drawSpellPage = [&]() {
            const Slot & slot = slots[static_cast<size_t>( shown )];
            const Game::Spells::Info & info = Game::Spells::info( slot.spell );
            blitBook( findPiece( book, "spell_name_background" ) );
            if ( const Piece * box = findPiece( book, "spell_name" ) )
                drawCentred( info.name, bookRect( *box ), engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, target );
            if ( const Piece * frameBox = findPiece( book, "spell_frame" ) )
                drawFramedIcon( info, bookRect( *frameBox ) );
            if ( const Piece * silhouette = findPiece( book, "icon_silhouette" ); silhouette != nullptr && !shownIcon.empty() ) {
                const engine4heroes::Rect at = bookRect( *silhouette );
                engine4heroes::Blit( shownIcon, target, at.x, at.y );
            }
            // As heroes4.exe shows it (user's screenshots, 2026-10-03): the help text and cost left-aligned in
            // the normal face, the flavor text under them in the script face (font.script).
            if ( const Piece * description = findPiece( book, "description_text" ) ) {
                const engine4heroes::Rect box = bookRect( *description );
                const int32_t height = std::min( drawLeftWrapped( info.helpText + "\n\n" + costLabel + ": " + std::to_string( info.cost ), engine4heroes::FontSize::NORMAL, box ),
                                                 box.height );
                const int32_t flavorTop = box.y + height + 0x14;
                if ( !info.flavorText.empty() && flavorTop <= box.y + box.height )
                    drawLeftWrapped( info.flavorText, engine4heroes::FontSize::SCRIPT, { box.x, flavorTop, box.width, box.y + box.height - flavorTop } );
            }
            if ( shown > 0 )
                drawBookButton( lastSpell );
            if ( shown + 1 < static_cast<int32_t>( slots.size() ) )
                drawBookButton( nextSpell );
            drawBookButton( indexButton );

            // The right page: the title, then the rows.
            blitBook( findPiece( book, "hero_list_background" ) );
            if ( const Piece * title = findPiece( book, "hero_list" ); title != nullptr && !heroListTitle.empty() )
                drawCentred( heroListTitle, bookRect( *title ), engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, target );
            const Piece * rowMarker = findPiece( rowArt, "hero_frame_1" );
            const Piece * rowFrame = findPiece( rowArt, "hero_frame" );
            const Piece * rowPortrait = findPiece( rowArt, "hero_portrait" );
            const Piece * rowText = findPiece( rowArt, "hero_text" );
            const auto rowOrigin = [&]( const int32_t row ) -> std::optional<engine4heroes::Point> {
                const Piece * place = findPiece( book, "hero_frame_" + std::to_string( row + 1 ) );
                if ( place == nullptr )
                    return std::nullopt;
                const engine4heroes::Rect at = bookRect( *place );
                return engine4heroes::Point{ at.x - ( rowMarker != nullptr ? rowMarker->sprite.x() : 0 ), at.y - ( rowMarker != nullptr ? rowMarker->sprite.y() : 0 ) };
            };
            const auto rowTextBox = [&]( const engine4heroes::Point & origin ) {
                return rowText != nullptr ? engine4heroes::Rect{ origin.x + rowText->sprite.x(), origin.y + rowText->sprite.y(), rowText->sprite.width(), rowText->sprite.height() }
                                          : engine4heroes::Rect{ origin.x + 83, origin.y + 4, 204, 67 };
            };
            if ( knowers.empty() ) {
                // Nobody here knows it: no_knowledge.mage_guild. 🟡 Drawn in the first row's text box (the place
                // read from a screenshot).
                if ( const std::optional<engine4heroes::Point> origin = rowOrigin( 0 ) ) {
                    std::string text = noKnowledge.empty() ? std::string( "No one here knows %spell_name." ) : noKnowledge;
                    for ( size_t at = text.find( "%spell_name" ); at != std::string::npos; at = text.find( "%spell_name" ) )
                        text.replace( at, std::string( "%spell_name" ).size(), info.name );
                    drawLeftWrapped( text, engine4heroes::FontSize::SMALL, rowTextBox( *origin ) ); // left-aligned from the top, as heroes4.exe
                }
            }
            for ( int32_t row = 0; row < 5 && firstKnower + row < static_cast<int32_t>( knowers.size() ); ++row ) {
                const std::optional<engine4heroes::Point> origin = rowOrigin( row );
                if ( !origin )
                    break;
                const auto & [hero, line] = knowers[static_cast<size_t>( firstKnower + row )];
                if ( rowFrame != nullptr )
                    engine4heroes::Blit( rowFrame->sprite, target, origin->x + rowFrame->sprite.x(), origin->y + rowFrame->sprite.y() );
                if ( context != nullptr && context->heroPortrait )
                    if ( const engine4heroes::Sprite * portrait = context->heroPortrait( hero ); portrait != nullptr && !portrait->empty() )
                        engine4heroes::Blit( *portrait, target, origin->x + ( rowPortrait != nullptr ? rowPortrait->sprite.x() : 13 ),
                                             origin->y + ( rowPortrait != nullptr ? rowPortrait->sprite.y() : 12 ) );
                drawCentred( line, rowTextBox( *origin ), engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, target );
            }
            if ( firstKnower > 0 )
                drawBookButton( lastHero );
            if ( firstKnower + 5 < static_cast<int32_t>( knowers.size() ) )
                drawBookButton( nextHero );
        };
        const auto showSpell = [&]( const int32_t index ) {
            shown = index;
            shownIcon = index >= 0 ? fadedIcon( Game::Spells::info( slots[static_cast<size_t>( index )].spell ) ) : engine4heroes::Sprite{};
            firstKnower = 0;
            knowers.clear();
            if ( index >= 0 && context != nullptr && context->spellKnowers )
                knowers = context->spellKnowers( slots[static_cast<size_t>( index )].spell );
        };
        if ( shown >= 0 )
            showSpell( shown );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, target );
            drawLayout( view.layout, target, view.offsetX, view.offsetY, &events );
            if ( shown >= 0 ) {
                drawSpellPage();
                if ( renderTo == nullptr )
                    display.render();
                return;
            }
            // The level titles; 3 and 4 use 1's and 2's background, moved to their own title box.
            static constexpr std::array<std::pair<int32_t, int32_t>, 5> titles{ { { 1, 1 }, { 2, 2 }, { 3, 1 }, { 4, 2 }, { 5, 5 } } };
            for ( const auto & [level, background] : titles ) {
                if ( ( level <= 2 ) != ( spread == 0 ) )
                    continue;
                const Piece * back = findPiece( book, "level_" + std::to_string( background ) + "_spells_background" );
                const Piece * box = findPiece( book, "level_" + std::to_string( level ) + "_spells" );
                const Piece * home = findPiece( book, "level_" + std::to_string( background ) + "_spells" );
                if ( back != nullptr && box != nullptr && home != nullptr )
                    blitBook( back, box->sprite.x() - home->sprite.x(), box->sprite.y() - home->sprite.y() );
                if ( box != nullptr )
                    drawCentred( levelTitle( level ), bookRect( *box ), engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, target );
            }
            drawBookButton( spread == 0 ? nextPageButton : previousPageButton );
            for ( const Slot & slot : slots ) {
                if ( ( slot.level <= 2 ) != ( spread == 0 ) )
                    continue;
                const Game::Spells::Info & info = Game::Spells::info( slot.spell );
                const int32_t dx = templateFrame != nullptr ? slot.frame->sprite.x() - templateFrame->sprite.x() : 0;
                const int32_t dy = templateFrame != nullptr ? slot.frame->sprite.y() - templateFrame->sprite.y() : 0;
                blitBook( slotBackground, dx, dy );
                drawFramedIcon( info, bookRect( *slot.frame ) );
                if ( nameBox != nullptr ) {
                    engine4heroes::Rect box = bookRect( *nameBox );
                    box.x += dx;
                    box.y += dy;
                    drawCentred( info.name, box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, target );
                }
            }
            if ( renderTo == nullptr )
                display.render();
        };
        redraw();
        if ( renderTo != nullptr )
            return;

        const auto areaOf = [&view]( const engine4heroes::Rect & r ) {
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            bool done = false;
            for ( const Button & b : view.layout.buttons )
                if ( clickSound( events, areaOf( b.area ) ) && closes( b.name ) )
                    done = true;
            if ( done )
                break;
            if ( shown >= 0 ) {
                if ( shown > 0 && clickSound( events, buttonArea( lastSpell ) ) )
                    showSpell( shown - 1 );
                else if ( shown + 1 < static_cast<int32_t>( slots.size() ) && clickSound( events, buttonArea( nextSpell ) ) )
                    showSpell( shown + 1 );
                else if ( firstKnower > 0 && clickSound( events, buttonArea( lastHero ) ) )
                    --firstKnower;
                else if ( firstKnower + 5 < static_cast<int32_t>( knowers.size() ) && clickSound( events, buttonArea( nextHero ) ) )
                    ++firstKnower;
                else if ( clickSound( events, buttonArea( indexButton ) ) ) {
                    // Back to the spread the spell is on.
                    spread = slots[static_cast<size_t>( shown )].level <= 2 ? 0 : 1;
                    showSpell( -1 );
                }
                redraw();
                continue;
            }
            const Piece * arrow = spread == 0 ? nextPage : previousPage;
            if ( arrow != nullptr && clickSound( events, bookRect( *arrow ) ) )
                spread = 1 - spread;
            for ( size_t i = 0; i < slots.size(); ++i )
                if ( ( slots[i].level <= 2 ) == ( spread == 0 ) && clickSound( events, bookRect( *slots[i].frame ) ) ) {
                    showSpell( static_cast<int32_t>( i ) );
                    break;
                }
            redraw();
        }
        engine4heroes::Copy( under, target );
        display.render();
    }

    // An amount as the town dialogs write it: thousands split by commas ("15,000").
    std::string withCommas( const int32_t value )
    {
        std::string digits = std::to_string( value < 0 ? -static_cast<int64_t>( value ) : static_cast<int64_t>( value ) );
        for ( int32_t at = static_cast<int32_t>( digits.size() ) - 3; at > 0; at -= 3 )
            digits.insert( static_cast<size_t>( at ), "," );
        return value < 0 ? "-" + digits : digits;
    }

    // An amount for a small tag: as withCommas below a million, then in millions with three digits at most ("1.23M",
    // "12.3M", "123M"), rounded down. A deliberate difference (user request, 2026-10-11): heroes4.exe writes the
    // whole number, which outgrows the town panel's 59 px material tags.
    std::string shortAmount( const int32_t value )
    {
        const int64_t magnitude = value < 0 ? -static_cast<int64_t>( value ) : static_cast<int64_t>( value );
        if ( magnitude < 1000000 )
            return withCommas( value );
        const int64_t millions = magnitude / 1000000;
        const int64_t rest = magnitude % 1000000;
        std::string text = std::to_string( millions );
        const int32_t decimals = millions < 10 ? 2 : millions < 100 ? 1 : 0;
        if ( decimals > 0 ) {
            std::string fraction = std::to_string( rest / ( decimals == 2 ? 10000 : 100000 ) );
            fraction.insert( 0, static_cast<size_t>( decimals ) - fraction.size(), '0' );
            while ( !fraction.empty() && fraction.back() == '0' )
                fraction.pop_back();
            if ( !fraction.empty() )
                text += "." + fraction;
        }
        return ( value < 0 ? "-" : "" ) + text + "M";
    }

    // A creature name as a title ("halflings" -> "Halflings"): the table keeps most in lower case.
    std::string titleCase( std::string text )
    {
        bool wordStart = true;
        for ( char & c : text ) {
            if ( wordStart && std::islower( static_cast<unsigned char>( c ) ) )
                c = static_cast<char>( std::toupper( static_cast<unsigned char>( c ) ) );
            wordStart = c == ' ' || c == '-';
        }
        return text;
    }

    // The seven material icons (layers.icons.materials.32, named after the material).
    const std::array<const engine4heroes::Sprite *, H4Map::MATERIAL_COUNT> & materialIcons()
    {
        static const std::vector<Piece> pieces = loadPieces( "layers.icons.materials.32.h4d" );
        static const std::array<const engine4heroes::Sprite *, H4Map::MATERIAL_COUNT> icons = []() {
            std::array<const engine4heroes::Sprite *, H4Map::MATERIAL_COUNT> result{};
            static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> names{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
            for ( size_t m = 0; m < names.size(); ++m )
                if ( const Piece * piece = findPiece( pieces, names[m] ) )
                    result[m] = &piece->sprite;
            return result;
        }();
        return icons;
    }

    // The town the purchase dialogs work on.
    struct PurchaseContext
    {
        H4Map::PlacedObject * town{ nullptr };
        Materials * materials{ nullptr };
        bool viewerOwns{ false };
        // I4: the recruiting discount of the heroes in the town, percent off the gold (FUN_008B50D0 -> FUN_00641CC0). Empty: none.
        std::function<int32_t()> discount;
    };

    // What Purchase <building>'s "requirements" line says (FUN_005A3620): built - built_building;
    // else not the viewer's town - town.buy_building_not_owner; else prerequisites missing - the
    // "Requires: ..." list; else not affordable - not_enough_resources_to_build; else built here
    // today - already_built_for_day; else the requirement text ("All requirements ... met").
    std::string buildingDetailText( const int32_t faction, const Game::Town::State & state, const int32_t building, const Materials & owned, const bool viewerOwns )
    {
        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, building );
        if ( info == nullptr )
            return {};
        if ( ( state.built & Game::Town::bit( building ) ) != 0 )
            return "The " + info->name + " has already been built."; // built_building.dialog
        if ( !viewerOwns )
            return "You can only build structures in your own towns."; // town.buy_building_not_owner
        if ( Game::Town::requirementsMet( faction, state.built, building ) ) {
            for ( size_t m = 0; m < owned.size() && m < info->cost.size(); ++m )
                if ( owned[m] < info->cost[m] )
                    return "You don't have enough resources to build this structure."; // not_enough_resources_to_build.dialog
            if ( state.builtToday )
                return "You've already built in this town for the day."; // already_built_for_day.dialog
        }
        return Game::Town::missingRequirementsText( faction, state.built, building );
    }

    // Purchase <building>'s page: the dialog's art, the building's picture, name, description, what
    // it still needs and its cost. The Buy button is there only when the building can be bought now
    // (FUN_005A3620 creates it only if it is not built, its prerequisites are met, FUN_00893F90 - the
    // town's owner can pay for it and has not built there today - and the viewer owns the town).
    void drawBuildingDetail( engine4heroes::Image & output, const DialogView & view, const std::vector<Piece> & thumbnails, const int32_t faction,
                             const int32_t building, const std::string & detailText, const bool canBuy, const LocalEvent * events )
    {
        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, building );
        if ( info == nullptr )
            return;
        const auto areaOf = [&view]( const engine4heroes::Rect & r ) {
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        drawLayout( view.layout, output, view.offsetX, view.offsetY, events, canBuy ? std::string{} : std::string( "buy_button" ) );
        if ( const Piece * slot = findPiece( view.layout.pieces, "thumbnail" ) )
            if ( const engine4heroes::Sprite * picture = thumbnail( thumbnails, faction, building ) )
                engine4heroes::Blit( *picture, output, slot->sprite.x() + view.offsetX, slot->sprite.y() + view.offsetY );
        if ( const Piece * title = findPiece( view.layout.pieces, "title" ) )
            drawCentred( "Purchase", areaOf( title->rect() ), engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, output ); // buy_building.title
        if ( const Piece * name = findPiece( view.layout.pieces, "structure_name" ) )
            drawCentred( info->name, areaOf( name->rect() ), engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, output );
        if ( const Piece * description = findPiece( view.layout.pieces, "description" ) )
            drawCentred( info->help, areaOf( description->rect() ), engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
        if ( const Piece * requirements = findPiece( view.layout.pieces, "requirements" ) )
            drawCentred( detailText, areaOf( requirements->rect() ), engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
        // The cost: the materials it takes, in material order, into resource_1..7
        // (FUN_005A4C50 "material_display").
        int32_t slot = 1;
        for ( size_t m = 0; m < info->cost.size(); ++m ) {
            if ( info->cost[m] <= 0 )
                continue;
            const Piece * icon = findPiece( view.layout.pieces, "resource_" + std::to_string( slot ) );
            const Piece * text = findPiece( view.layout.pieces, "resource_" + std::to_string( slot ) + "_text" );
            ++slot;
            if ( icon != nullptr && materialIcons()[m] != nullptr ) {
                const engine4heroes::Sprite & sprite = *materialIcons()[m];
                const engine4heroes::Rect r = areaOf( icon->rect() );
                engine4heroes::Blit( sprite, output, r.x + ( r.width - sprite.width() ) / 2, r.y + ( r.height - sprite.height() ) / 2 );
            }
            if ( text != nullptr )
                drawCentred( withCommas( info->cost[m] ), areaOf( text->rect() ), engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
        }
    }

    // Purchase <building> (heroes4.exe t_buy_building_detail, FUN_005A3620): its picture, name,
    // description, what it still needs and its cost, and Cancel - with Buy only when it can be
    // bought now (drawBuildingDetail). True once it is bought.
    bool runBuildingDetail( const std::string & faction, const PurchaseContext & context, const int32_t building )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "buy_building_detail", display.width(), display.height() ) )
            return false;
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( factionIndex, building );
        if ( info == nullptr )
            return false;
        const std::vector<Piece> thumbnails = loadPieces( "layers.town." + faction + ".thumbnails.h4d" );
        // Nothing changes the town while the page is open: its state is read once.
        const Game::Town::State state = context.town != nullptr ? Game::Town::stateOf( *context.town ) : Game::Town::State{ factionIndex };
        const Materials owned = context.materials != nullptr ? *context.materials : Materials{};
        const bool canBuy = context.town != nullptr && context.materials != nullptr
                            && Game::Town::buildState( state, building, owned, context.viewerOwns ) == Game::Town::BuildState::CanBuild;
        const std::string detailText = buildingDetailText( factionIndex, state, building, owned, context.viewerOwns );

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto areaOf = [&view]( const engine4heroes::Rect & r ) {
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawBuildingDetail( display, view, thumbnails, factionIndex, building, detailText, canBuy, &events );
            display.render();
        };
        redraw();

        bool bought = false;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            const Button * buy = canBuy ? view.layout.button( "buy_button" ) : nullptr;
            const Button * cancel = view.layout.button( "cancel_button" );
            if ( cancel != nullptr && clickSound( events, areaOf( cancel->area ) ) )
                break;
            if ( canBuy && ( ( buy != nullptr && clickSound( events, areaOf( buy->area ) ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) ) {
                Game::Town::buy( *context.town, building, *context.materials );
                // The building goes up with the town's building sound (sound.miscellaneous.town_build).
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_TOWN_BUILD );
                bought = true;
                break;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( ( canBuy || b.name != "buy_button" ) && events.isMouseCursorPosInArea( areaOf( b.area ) ) )
                    hover = b.area;
            if ( !( hover == lastHover ) ) {
                lastHover = hover;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return bought;
    }

    // Purchase Building (heroes4.exe t_buy_building_window, FUN_005A67A0; TOWN_SCREEN.md 4d): a
    // 5 x 4 grid of cells, each with the best of the buildings listed for it - its picture, a bar
    // coloured by what can be done (gold built, gray disabled, red not now, green buildable), the
    // "cannot build" cross when it cannot - and the player's materials along the bottom.
    struct BuyCell
    {
        int32_t building{ -1 };
        Game::Town::BuildState state{ Game::Town::BuildState::None };
    };

    std::array<BuyCell, Game::Town::BUY_CELLS> buyCells( const int32_t faction, const Game::Town::State & town, const Materials & owned, const bool viewerOwns )
    {
        std::array<BuyCell, Game::Town::BUY_CELLS> cells{};
        for ( const auto & [building, cell] : Game::Town::buyDialogCells( faction ) ) {
            const Game::Town::BuildState state = Game::Town::buildState( town, building, owned, viewerOwns );
            if ( state == Game::Town::BuildState::None || cell < 0 || cell >= Game::Town::BUY_CELLS )
                continue;
            // FUN_005A6670: the higher state wins; among built ones the later (the upgrade).
            BuyCell & shown = cells[static_cast<size_t>( cell )];
            if ( state > shown.state || ( state == shown.state && state == Game::Town::BuildState::Built ) ) {
                shown.building = building;
                shown.state = state;
            }
        }
        return cells;
    }

    // Where a cell sits relative to the template cell (the first one, "frame" at 33,31): 183 px a
    // column, the rows where "row 1..5" start.
    engine4heroes::Point buyCellOffset( const int32_t cell )
    {
        static constexpr std::array<int32_t, 5> rowTop{ 31, 132, 233, 334, 436 };
        return { ( cell % 4 ) * 183, rowTop[static_cast<size_t>( cell / 4 )] - rowTop[0] };
    }

    void drawBuyBuildingDialog( engine4heroes::Image & output, const DialogView & view, const std::string & faction, const std::vector<Piece> & thumbnails,
                                const std::array<BuyCell, Game::Town::BUY_CELLS> & cells, const Materials & owned, const LocalEvent * events )
    {
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        drawLayout( view.layout, output, view.offsetX, view.offsetY, events );
        const Piece * frame = findPiece( view.layout.pieces, "frame" );
        const Piece * picture = findPiece( view.layout.pieces, "thumbnail" );
        const Piece * label = findPiece( view.layout.pieces, "building_text" );
        const Piece * cross = findPiece( view.layout.pieces, "cannot build" );
        const auto barFor = [&view]( const Game::Town::BuildState state ) {
            const char * name = state == Game::Town::BuildState::Built        ? "gold bar"
                                : state == Game::Town::BuildState::NotAllowed ? "gray bar"
                                : state == Game::Town::BuildState::CanBuild   ? "green bar"
                                                                              : "red bar";
            return findPiece( view.layout.pieces, name );
        };
        for ( int32_t c = 0; c < Game::Town::BUY_CELLS; ++c ) {
            const BuyCell & cell = cells[static_cast<size_t>( c )];
            if ( cell.building < 0 )
                continue;
            const engine4heroes::Point at = buyCellOffset( c );
            const int32_t dx = at.x + view.offsetX, dy = at.y + view.offsetY;
            if ( picture != nullptr )
                if ( const engine4heroes::Sprite * sprite = thumbnail( thumbnails, factionIndex, cell.building ) )
                    engine4heroes::Blit( *sprite, output, picture->sprite.x() + dx, picture->sprite.y() + dy );
            if ( frame != nullptr )
                engine4heroes::Blit( frame->sprite, output, frame->sprite.x() + dx, frame->sprite.y() + dy );
            if ( const Piece * bar = barFor( cell.state ) )
                engine4heroes::Blit( bar->sprite, output, bar->sprite.x() + dx, bar->sprite.y() + dy );
            // The name in prose_antique.18 - a deliberate difference (user request, 2026-10-11): heroes4.exe (FUN_005A67A0)
            // gives the 32 px building_text box the font for half its height, .16, which reads small on the bars.
            if ( label != nullptr )
                if ( const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( factionIndex, cell.building ) )
                    drawCentred( info->name, { label->sprite.x() + dx, label->sprite.y() + dy, label->sprite.width(), label->sprite.height() },
                                 engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY, output );
            const bool crossed = cell.state == Game::Town::BuildState::NotAllowed || cell.state == Game::Town::BuildState::Requirements
                                 || cell.state == Game::Town::BuildState::CannotAfford;
            if ( crossed && cross != nullptr )
                engine4heroes::Blit( cross->sprite, output, cross->sprite.x() + dx, cross->sprite.y() + dy );
        }
        // The player's materials in the "<Material>_Number" slots.
        static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> numbers{ "gold_number", "wood_number", "ore_number", "crystal_number",
                                                                                 "sulfur_number", "mercury_number", "gems_number" };
        for ( size_t m = 0; m < numbers.size(); ++m )
            if ( const Piece * slot = findPiece( view.layout.pieces, numbers[m] ) )
                drawCentred( withCommas( owned[m] ), { slot->sprite.x() + view.offsetX, slot->sprite.y() + view.offsetY, slot->sprite.width(), slot->sprite.height() },
                             engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
        if ( const Piece * title = findPiece( view.layout.pieces, "title" ) )
            drawCentred( "Town Hall", { title->sprite.x() + view.offsetX, title->sprite.y() + view.offsetY, title->sprite.width(), title->sprite.height() },
                         engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, output ); // town_hall.title
    }

    // A creature's picture: layers.icons.creatures.52 / .82, named by keyword or by name.
    const engine4heroes::Sprite * creaturePicture( const Game::Town::CreatureInfo * creature, const bool large )
    {
        static const std::vector<Piece> small = loadPieces( "layers.icons.creatures.52.h4d" );
        static const std::vector<Piece> big = loadPieces( "layers.icons.creatures.82.h4d" );
        if ( creature == nullptr )
            return nullptr;
        for ( const std::string & name : { creature->keyword, lowerCase( creature->name ) } )
            if ( const Piece * piece = findPiece( large ? big : small, name ) )
                if ( !piece->sprite.empty() )
                    return &piece->sprite;
        return nullptr;
    }

    std::string replaceToken( std::string text, const std::string & token, const std::string & value )
    {
        const size_t at = text.find( token );
        if ( at != std::string::npos )
            text.replace( at, token.size(), value );
        return text;
    }

    // A dwelling ring's right click (FUN_008B7620 binds 0x008B8540 -> FUN_00898930): the
    // t_basic_dialog centred, titled "Weekly %Creature Growth" (town_weekly_growth_title.misc), one
    // line per source of growth - "+%growth Base Growth" (town_base_growth.misc), then "+%growth
    // %capitalize_Building" (town_building_growth.misc) for the breeding pens' +50% of the base - and
    // the creature's 52 px portrait in the creature_rings "drag_border" ring (FUN_0055CA90 ->
    // FUN_0055CB80) captioned "+%growth %capitalize_Creatures Per Week" (town_icon_label.misc, the
    // singular name up to 1). Growth is counted in 1/700ths of a creature: every amount is shown
    // "%.1lf" when a bonus under 5 creatures has a fraction (35..665 / 700), else "%.0lf".
    // The governor's line (town_nobility_growth.misc, K5) comes before the pens'. ❓ Not yet: the Might grail's
    // (+100% in its town, +25% in its owner's other Strongholds) - no grails in play.
    // A creature as an adventure message shows it (FUN_0055CA90 -> FUN_0055CB80): its 52 px portrait
    // at layers.creature_rings' "portrait" marker, the "drag_border" ring over it at its own offset
    // (52x52 at 15,15 and 62x62 at 10,10): a 62 px cell with the portrait 5 px in, over `caption`.
    Game::MessagePicture creatureRingPicture( const Game::Town::CreatureInfo * creature, const std::string & caption )
    {
        static const std::vector<Piece> rings = loadPieces( "layers.creature_rings.h4d" );
        Game::MessagePicture picture;
        const Piece * marker = findPiece( rings, "portrait" );
        const Piece * border = findPiece( rings, "drag_border" );
        const engine4heroes::Rect cell = border != nullptr ? border->rect() : engine4heroes::Rect{ 10, 10, 62, 62 };
        const engine4heroes::Point portraitAt = marker != nullptr ? engine4heroes::Point{ marker->sprite.x() - cell.x, marker->sprite.y() - cell.y } : engine4heroes::Point{ 5, 5 };
        if ( const engine4heroes::Sprite * face = creaturePicture( creature, false ) )
            picture.layers.emplace_back( face, portraitAt );
        if ( border != nullptr )
            picture.layers.emplace_back( &border->sprite, engine4heroes::Point{ 0, 0 } );
        picture.width = cell.width;
        picture.height = cell.height;
        picture.caption = caption;
        return picture;
    }

    void showGrowthPopup( const int32_t factionIndex, const H4Map::PlacedObject & town, const int32_t building )
    {
        const Game::Town::CreatureInfo * creature = Game::Town::buildingCreatureInfo( town, building );
        if ( creature == nullptr )
            return;
        // The creature portal: 490000 / the creature's experience value, no bonus lines.
        const bool portal = building == Game::Town::CREATURE_PORTAL;
        const int32_t base = portal ? Game::Town::portalWeeklyGrowthUnits( town ) : creature->growth * 700;
        // K5: the governor's share, (100 + Nobility %) x base / 100 - base (FUN_00898930), its line only when it is not 0.
        const Game::Town::Governor governor = portal ? Game::Town::Governor{} : Game::Town::governorOf( town );
        const int32_t nobility = governor.hero >= 0 ? ( governor.percent + 100 ) * base / 100 - base : 0;
        const int32_t breeding = !portal && ( town.townBuilt & Game::Town::bit( Game::Town::BREEDING_PIT ) ) != 0 ? base / 2 : 0;
        const int32_t total = base + nobility + breeding;
        const auto fractional = []( const int32_t units ) { return units != 0 && units < 3501 && units % 700 > 34 && units % 700 < 666; };
        const bool decimals = fractional( nobility ) || fractional( breeding );
        const auto amount = [decimals]( const int32_t units ) {
            char text[32];
            std::snprintf( text, sizeof( text ), decimals ? "%.1f" : "%.0f", units / 700.0 );
            return std::string( text );
        };
        std::string text = "+" + amount( base ) + " Base Growth";
        if ( nobility != 0 ) {
            // town_nobility_growth.misc "+%growth %capitalize_Skill_name From %Hero_name".
            std::string line = Game::Town::stringsText( "town_nobility_growth.misc" );
            if ( line.empty() )
                line = "+%growth %capitalize_Skill_name From %Hero_name";
            text += "\n" + replaceToken( replaceToken( replaceToken( line, "%growth", amount( nobility ) ), "%capitalize_Skill_name", governor.skill ), "%Hero_name", governor.name );
        }
        if ( breeding != 0 )
            if ( const Game::Town::BuildingInfo * pens = Game::Town::buildingInfo( factionIndex, Game::Town::BREEDING_PIT ) )
                text += "\n+" + amount( breeding ) + " " + pens->name;

        Game::showAdventurePictureMessage( "Weekly " + creature->name + " Growth", text,
                                           { creatureRingPicture( creature, "+" + amount( total ) + " " + ( total <= 700 ? creature->name : creature->plural ) + " Per Week" ) } );
    }

    // A horizontal slider on a layout's "scrollbar" rectangle, as the split dialog draws it:
    // layers.control.horizontal_scroll's left button (52 px), the 95 px track repeated, the right
    // button (56 px) and the 28 px thumb (Game::showSplitDialog).
    struct Slider
    {
        engine4heroes::Rect bar;
        int32_t minimum{ 0 };
        int32_t maximum{ 0 };
        int32_t value{ 0 };
        // The mouse handling (heroes4.exe t_scrollbar): arrows act on press and repeat while held, a page on the
        // track, the thumb dragged.
        Game::ScrollInput input;
        // The arrows grey out at their end of the range. The recruit dialog's never do: heroes4.exe shows
        // both green at 1 of 1 (user screenshot, 2026-10-02).
        bool greyEnds{ true };

        engine4heroes::Rect leftArrow() const
        {
            return { bar.x, bar.y, 52, 41 };
        }
        engine4heroes::Rect rightArrow() const
        {
            return { bar.x + bar.width - 56, bar.y, 56, 41 };
        }
        engine4heroes::Rect track() const
        {
            return { bar.x + 52, bar.y, std::max( 28, bar.width - 52 - 56 ), 40 };
        }
        int32_t thumbX() const
        {
            const engine4heroes::Rect t = track();
            return t.x + ( maximum > minimum ? ( value - minimum ) * ( t.width - 28 ) / ( maximum - minimum ) : 0 );
        }
        // The arrows' looks (horizontal_scroll: Up_ 7 Released, 6 Pressed, 5 Disabled; Down_ 3, 2, 1):
        // pressed while held (`events`), disabled at their end of the range, else resting.
        void draw( engine4heroes::Image & output, const LocalEvent * events = nullptr ) const
        {
            const engine4heroes::Rect t = track();
            const auto held = [this, events]( const int32_t arrow ) { return events != nullptr && input.pressedArrow( *events ) == arrow; };
            const uint32_t leftLook = greyEnds && value <= minimum ? 5 : held( -1 ) ? 6 : 7;
            const uint32_t rightLook = greyEnds && value >= maximum ? 1 : held( 1 ) ? 2 : 3;
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, leftLook ), output, bar.x, bar.y );
            for ( int32_t tx = t.x; tx < t.x + t.width; tx += 95 ) {
                const engine4heroes::Sprite & piece = Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 0 );
                engine4heroes::Blit( piece, 0, 0, output, tx, t.y, std::min( piece.width(), t.x + t.width - tx ), piece.height() );
            }
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, rightLook ), output, rightArrow().x, rightArrow().y );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 4 ), output, thumbX(), t.y + 2 );
        }
        // True when the value changed.
        bool dragging() const
        {
            return input.dragging();
        }
        // True when the value changed; `looksChanged` (when given) is set when an arrow's pressed look changes.
        bool handle( LocalEvent & events, bool * looksChanged = nullptr )
        {
            input.setGeometry( leftArrow(), rightArrow(), track(), 28, false );
            input.setRange( minimum, maximum );
            input.setValue( value );
            const bool changed = input.handle( events, looksChanged );
            value = input.value();
            return changed;
        }
    };

    // Recruit <creatures> (heroes4.exe t_recruit_dialog, FUN_007F5B00 / FUN_007F9C30 / FUN_007FA510;
    // TOWN_SCREEN.md 4g): the creature and its statistics, the player's materials, the cost of one
    // and of all, how many are available and how many to hire - a slider that starts at the most the
    // player can have - and Buy / Cancel.
    // The creature ability icons (layers.icons.skills.creature.52, named by ability keyword).
    const engine4heroes::Sprite * abilityIcon( const std::string & keyword )
    {
        static const std::vector<Piece> icons = loadPieces( "layers.icons.skills.creature.52.h4d" );
        const Piece * piece = findPiece( icons, lowerCase( keyword ) );
        return piece != nullptr && !piece->sprite.empty() ? &piece->sprite : nullptr;
    }

    // `preview` (when given) paints the animated figures into Creature_Box (box 0); without it, or
    // before it has art, the 82 px portrait stands in.
    void drawRecruitDialog( engine4heroes::Image & output, const DialogView & view, const Game::Town::CreatureInfo & creature, const int32_t availableCount,
                            const int32_t count, const Game::Town::Materials & unit, const Game::Town::Materials & owned, const Slider & slider,
                            const LocalEvent * events, const Game::CreatureBoxPainter * preview = nullptr )
    {
        const auto areaOf = [&view]( const char * name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto text = [&]( const char * name, const std::string & value, const engine4heroes::FontSize size = engine4heroes::FontSize::SMALL ) {
            if ( const auto area = areaOf( name ) )
                drawCentred( value, *area, size, engine4heroes::FontColor::GRAY, output );
        };
        // Buy is greyed while not one can be hired - too few ready or the materials short
        // (FUN_007FAE00 enables it for a count of at least 1).
        drawLayout( view.layout, output, view.offsetX, view.offsetY, events, {}, slider.maximum > 0 ? std::string() : std::string( "buy_button" ) );
        // The title in the large font, the creature's name capitalised as the original shows it.
        text( "title", replaceToken( "Recruit %creatures", "%creatures", titleCase( creature.plural ) ), engine4heroes::FontSize::LARGE ); // recruit_creatures.recruit
        // The creature standing on its alignment's ground, animated (the creature model window,
        // as the army screen's creature_box), inside the Animation_Frame.
        if ( const auto box = areaOf( "creature_box" ) ) {
            if ( preview == nullptr || !*preview || !( *preview )( 0, *box, true ) )
                if ( const engine4heroes::Sprite * picture = creaturePicture( &creature, true ) )
                    engine4heroes::Blit( *picture, output, box->x + ( box->width - picture->width() ) / 2, box->y + ( box->height - picture->height() ) / 2 );
        }
        // Its abilities (ability_1..4 inside the Abilities_Frame), in the army screen's order.
        const std::vector<const char *> & abilities = Game::creatureAbilityKeywords( creature.id );
        for ( size_t i = 0; i < abilities.size() && i < 4; ++i )
            if ( const auto cell = areaOf( ( "ability_" + std::to_string( i + 1 ) ).c_str() ) )
                if ( const engine4heroes::Sprite * icon = abilityIcon( abilities[i] ) )
                    engine4heroes::Blit( *icon, output, cell->x + ( cell->width - icon->width() ) / 2, cell->y + ( cell->height - icon->height() ) / 2 );
        text( "damage_text", std::to_string( creature.damageLow ) + "-" + std::to_string( creature.damageHigh ) );
        text( "hit_points_text", std::to_string( creature.hitPoints ) );
        text( "melee_attack_text", std::to_string( creature.attack ) );
        text( "melee_defense_text", std::to_string( creature.defense ) );
        text( "movement_text", std::to_string( creature.move ) );
        text( "speed_text", std::to_string( creature.speed ) );
        // The player's seven materials around the left.
        static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> ownedTexts{ "gold_text", "wood_text", "ore_text", "crystal_text",
                                                                                    "sulfur_text", "mercury_text", "gems_text" };
        for ( size_t m = 0; m < ownedTexts.size(); ++m )
            text( ownedTexts[m], withCommas( owned[m] ) );
        // The cost of one (individual_resource_1..3) and of them all (resource_1..3), in material
        // order, each an icon over its amount. The original writes no caption over the first row.
        int32_t slot = 1;
        for ( size_t m = 0; m < unit.size() && slot <= 3; ++m ) {
            if ( unit[m] <= 0 )
                continue;
            const std::string n = std::to_string( slot++ );
            for ( const auto & [icon, label, amount] : { std::tuple<std::string, std::string, int32_t>{ "individual_resource_" + n, "individual_resource_text_" + n, unit[m] },
                                                         { "resource_" + n, "resource_text_" + n, unit[m] * count } } ) {
                if ( const auto area = areaOf( icon.c_str() ) )
                    if ( const engine4heroes::Sprite * sprite = materialIcons()[m] )
                        engine4heroes::Blit( *sprite, output, area->x + ( area->width - sprite->width() ) / 2, area->y + ( area->height - sprite->height() ) / 2 );
                text( label.c_str(), std::to_string( amount ) ); // "%d" (DAT_00A49644, FUN_007FA510): no thousands commas
            }
        }
        text( "total_cost_text", "Total Cost", engine4heroes::FontSize::NORMAL ); // total_cost.recruit
        // "Available" / "Recruit" over their numbers (available.recruit, recruit.recruit), both in
        // the dialog's normal font as the original's.
        for ( const auto & [box, label, value] : { std::tuple<const char *, const char *, int32_t>{ "available_number", "Available", availableCount },
                                                   { "recruit_number", "Recruit", count } } ) {
            if ( const auto area = areaOf( box ) ) {
                // ðŸŸ¡ The label and the number share the box, one over the other.
                drawCentred( label, { area->x, area->y + 1, area->width, area->height / 2 }, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, output );
                drawCentred( std::to_string( value ), { area->x, area->y + area->height / 2 - 1, area->width, area->height / 2 }, engine4heroes::FontSize::NORMAL,
                             engine4heroes::FontColor::GRAY, output );
            }
        }
        // FUN_007FA510 shows the slider only when at least one can be hired (FUN_0071F490).
        if ( slider.maximum > 0 )
            slider.draw( output, events );
    }

    // The recruit dialog itself (t_recruit_dialog, FUN_007F5B00): `creature`, `availableCount` of
    // them ready, the slider from 1 to `maximum` (starting there, FUN_007FA510), `unit` a creature's
    // cost against `owned`. Returns how many the player chose to buy (0 for Cancel); buys nothing.
    // With `portalTown` it is the creature portal's dialog (t_creature_portal_dialog, FUN_006AD310;
    // layers.dialog.creature_portal): the same, with the portal's creatures (Game::Town::portalCreatures,
    // FUN_0059F950) in ring_1..8 as 52 px portraits, the town's current one pressed. A click on one
    // (0x006ADC30) makes it the portal's creature at once (t_town +0x154) - kept after Cancel, as the
    // town panel's portal ring is refreshed either way (FUN_008B7620) - and the stats, the number
    // ready and the slider follow it.

    int32_t runRecruitCount( const Game::Town::CreatureInfo & firstCreature, const int32_t availableCount, const int32_t maximum, const Game::Town::Materials & unit,
                             const Game::Town::Materials & owned, H4Map::PlacedObject * portalTown = nullptr )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", portalTown != nullptr ? "creature_portal" : "recruit", display.width(), display.height() ) )
            return 0;
        // The portal's rings are markers the dialog fills itself.
        std::vector<std::pair<engine4heroes::Rect, int32_t>> portalRings;
        if ( portalTown != nullptr ) {
            const std::array<int32_t, 8> & creatures = Game::Town::portalCreatures();
            for ( size_t i = 0; i < creatures.size(); ++i )
                if ( const Piece * ring = findPiece( view.layout.pieces, "ring_" + std::to_string( i + 1 ) ) )
                    portalRings.push_back( { { ring->sprite.x() + view.offsetX, ring->sprite.y() + view.offsetY, ring->sprite.width(), ring->sprite.height() }, creatures[i] } );
            view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                                   [&view]( const size_t i ) { return view.layout.pieces[i].name.rfind( "ring_", 0 ) == 0; } ),
                                   view.layout.art.end() );
        }
        const Game::Town::CreatureInfo * creature = &firstCreature;
        int32_t ready = availableCount;
        Game::Town::Materials cost = unit;
        Slider slider;
        if ( const Piece * bar = findPiece( view.layout.pieces, "scrollbar" ) )
            slider.bar = { bar->sprite.x() + view.offsetX, bar->sprite.y() + view.offsetY, bar->sprite.width(), bar->sprite.height() };
        slider.maximum = std::max( 0, maximum );
        // FUN_007FA510: the range is 1 .. the most there can be (0 .. 0 when none), starting at the most.
        slider.minimum = std::min( 1, slider.maximum );
        slider.greyEnds = false;
        slider.value = slider.maximum;

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        Game::CreatureBoxPainter preview = Game::creaturePreviewPainter( creature->id );
        // Each ring is a portrait toggle (FUN_0088CEB0 -> FUN_0063C620): layers.control.creature_select's
        // Ring_Released / Ring_Pressed (82x80) with the 52 px portrait at its hero_icon place (15,14 in);
        // pressed (FUN_0088D2A0) for the portal's current creature. ðŸŸ¡ The ring is centred on the
        // layout's 70x71 ring_N marker.
        static const std::vector<Piece> ringArt = loadPieces( "layers.control.creature_select.h4d" );
        const Piece * ringReleased = findPiece( ringArt, "ring_released" );
        const Piece * ringPressed = findPiece( ringArt, "ring_pressed" );
        const Piece * heroIcon = findPiece( ringArt, "hero_icon" );
        const auto drawPortalRings = [&]() {
            for ( const auto & [area, id] : portalRings ) {
                const bool current = portalTown != nullptr && id == portalTown->townPortalCreature;
                const Piece * ring = current && ringPressed != nullptr ? ringPressed : ringReleased;
                const int32_t ringX = area.x + ( area.width - ( ring != nullptr ? ring->sprite.width() : 52 ) ) / 2;
                const int32_t ringY = area.y + ( area.height - ( ring != nullptr ? ring->sprite.height() : 52 ) ) / 2;
                if ( const engine4heroes::Sprite * face = creaturePicture( Game::Town::creatureInfoById( id ), false ) ) {
                    const engine4heroes::Point at = ring != nullptr && heroIcon != nullptr
                                                        ? engine4heroes::Point{ ringX + heroIcon->sprite.x() - ring->sprite.x(), ringY + heroIcon->sprite.y() - ring->sprite.y() }
                                                        : engine4heroes::Point{ area.x + ( area.width - face->width() ) / 2, area.y + ( area.height - face->height() ) / 2 };
                    engine4heroes::Blit( *face, display, at.x, at.y );
                }
                if ( ring != nullptr )
                    engine4heroes::Blit( ring->sprite, 0, 0, display, ringX, ringY, ring->sprite.width(), ring->sprite.height() );
            }
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawRecruitDialog( display, view, *creature, ready, slider.value, cost, owned, slider, &events, &preview );
            drawPortalRings();
            display.render();
        };
        redraw();
        if ( Game::savedObjectDialogPreview( display, under ) )
            return 0;
        const auto areaOf = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        std::optional<engine4heroes::Rect> creatureBox;
        if ( const Piece * box = findPiece( view.layout.pieces, "creature_box" ) )
            creatureBox = engine4heroes::Rect{ box->sprite.x() + view.offsetX, box->sprite.y() + view.offsetY, box->sprite.width(), box->sprite.height() };
        int32_t chosen = 0;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            // The figures move on: only the box is repainted when their picture changed.
            if ( creatureBox && preview && preview( 0, *creatureBox, false ) )
                display.render( *creatureBox );
            const Button * buy = view.layout.button( "buy_button" );
            const Button * cancel = view.layout.button( "cancel_button" );
            if ( cancel != nullptr && clickSound( events, areaOf( *cancel ) ) )
                break;
            // Buy works only with something to hire (FUN_007FAE00 enables it for count >= 1); greyed,
            // it does not even click.
            if ( slider.value > 0 && ( ( buy != nullptr && clickSound( events, areaOf( *buy ) ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) ) {
                chosen = slider.value;
                break;
            }
            bool changed = false; // also when an arrow's pressed look changes
            if ( slider.handle( events, &changed ) )
                changed = true;
            for ( const auto & [area, id] : portalRings ) {
                if ( id == portalTown->townPortalCreature || !clickSound( events, area ) )
                    continue;
                const Game::Town::CreatureInfo * picked = Game::Town::creatureInfoById( id );
                if ( picked == nullptr )
                    continue;
                portalTown->townPortalCreature = id;
                creature = picked;
                ready = Game::Town::available( *portalTown, Game::Town::CREATURE_PORTAL );
                cost = Game::Town::unitCost( *creature );
                slider.maximum = std::max( 0, Game::Town::maxRecruit( *portalTown, Game::Town::CREATURE_PORTAL, owned ) );
                slider.minimum = std::min( 1, slider.maximum );
                slider.value = slider.maximum;
                preview = Game::creaturePreviewPainter( creature->id );
                changed = true;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( areaOf( b ) ) )
                    hover = b.area;
            if ( !( hover == lastHover ) ) {
                lastHover = hover;
                changed = true;
            }
            if ( changed )
                redraw();
        }
        engine4heroes::Copy( under, display );
        display.render();
        return chosen;
    }

    // Returns how many were hired.
    int32_t runRecruitDialog( const std::string & /*faction*/, const PurchaseContext & context, const int32_t building )
    {
        if ( context.town == nullptr || context.materials == nullptr )
            return 0;
        const Game::Town::CreatureInfo * creature = Game::Town::buildingCreatureInfo( *context.town, building );
        if ( creature == nullptr )
            return 0;
        // FUN_008B50D0 / FUN_008B13B0 (the creature portal): only the owner hires, and only with room in
        // the garrison (FUN_008B1160).
        if ( !context.viewerOwns ) {
            Game::showAdventureMessage( "", "You can only buy creatures in your own towns.", {} ); // town.buy_creatures_not_owner
            return 0;
        }
        const auto noRoom = [&]( const Game::Town::CreatureInfo & what ) {
            if ( Game::Town::garrisonHasRoom( *context.town, what.id ) )
                return false;
            Game::showAdventureMessage( "", replaceToken( "There is no room in your garrison to hire %creatures.", "%creatures", what.plural ), {} ); // no_room.town
            return true;
        };
        if ( noRoom( *creature ) )
            return 0;
        const bool portal = building == Game::Town::CREATURE_PORTAL;
        const int32_t discount = context.discount ? context.discount() : 0;
        const int32_t count = runRecruitCount( *creature, Game::Town::available( *context.town, building ),
                                               Game::Town::maxRecruit( *context.town, building, *context.materials, discount ), Game::Town::unitCost( *creature, discount ),
                                               *context.materials, portal ? context.town : nullptr );
        if ( count <= 0 )
            return 0;
        // The portal's creature may have changed in its dialog: FUN_008B13B0 checks the room again.
        if ( portal ) {
            const Game::Town::CreatureInfo * picked = Game::Town::buildingCreatureInfo( *context.town, building );
            if ( picked == nullptr || noRoom( *picked ) )
                return 0;
        }
        return Game::Town::recruit( *context.town, building, count, *context.materials, discount );
    }

    // The castle window (heroes4.exe t_castle_window, FUN_005C1A90; TOWN_SCREEN.md 4g). Every card
    // place is filled: the dwellings built, in building order, on monster_1, _2, _3 and then
    // monster_4 / _5 "_of_5" (or "_of_6" with the creature portal built), and "blank_background"
    // (the empty card with its greyed icons) on the places left up to the fifth. The creature
    // portal's card is monster_6_of_6. A creature's card opens its recruit dialog; Purchase All hires
    // as many as possible of each, the highest level first (FUN_005C6D00).
    struct CastleCard
    {
        int32_t building{ -1 }; // -1: a blank card
        engine4heroes::Point offset; // from the template card, "monster_1"
    };

    std::vector<CastleCard> castleCards( const DialogView & view, const H4Map::PlacedObject & town )
    {
        std::vector<CastleCard> cards;
        const Piece * first = findPiece( view.layout.pieces, "monster_1" );
        if ( first == nullptr )
            return cards;
        const bool portal = ( town.townBuilt & Game::Town::bit( Game::Town::CREATURE_PORTAL ) ) != 0;
        const auto place = [&]( const std::string & name, const int32_t building ) {
            if ( const Piece * at = findPiece( view.layout.pieces, name ) )
                cards.push_back( { building, { at->sprite.x() - first->sprite.x(), at->sprite.y() - first->sprite.y() } } );
        };
        const auto nameOf = [portal]( const size_t i ) {
            std::string name = "monster_" + std::to_string( i + 1 );
            if ( i >= 3 )
                name += portal ? "_of_6" : "_of_5";
            return name;
        };
        const std::vector<int32_t> dwellings = Game::Town::builtDwellings( town );
        size_t i = 0;
        for ( ; i < dwellings.size() && i < 5; ++i )
            place( nameOf( i ), dwellings[i] );
        for ( ; i < 5; ++i )
            place( nameOf( i ), -1 );
        // The creature portal's card: its current creature (t_town +0x154).
        if ( portal )
            place( "monster_6_of_6", Game::Town::CREATURE_PORTAL );
        return cards;
    }

    // A card's art: the pieces lying inside the template card ("monster_1"), which the layout holds
    // only once - the creature card's, and apart from them the blank card's "blank_background".
    std::vector<size_t> castleCardPieces( const DialogView & view )
    {
        std::vector<size_t> result;
        const Piece * first = findPiece( view.layout.pieces, "monster_1" );
        if ( first == nullptr )
            return result;
        const engine4heroes::Rect card = first->rect();
        for ( const size_t i : view.layout.art ) {
            const engine4heroes::Rect r = view.layout.pieces[i].rect();
            // A few pixels of slack: the card background (263x258 at 7,5) overhangs the 262x269 marker.
            constexpr int32_t slack = 4;
            if ( r.x >= card.x - slack && r.y >= card.y - slack && r.x + r.width <= card.x + card.width + slack && r.y + r.height <= card.y + card.height + slack )
                result.push_back( i );
        }
        return result;
    }

    // The template card's "animation" box moved to a card.
    std::optional<engine4heroes::Rect> castleCardBox( const DialogView & view, const CastleCard & card )
    {
        const Piece * piece = findPiece( view.layout.pieces, "animation" );
        if ( piece == nullptr )
            return std::nullopt;
        const engine4heroes::Rect r = piece->rect();
        return engine4heroes::Rect{ r.x + view.offsetX + card.offset.x, r.y + view.offsetY + card.offset.y, r.width, r.height };
    }

    // `previews` (when given, one per card) paint each creature's animated figures into its
    // "animation" box; without them the 82 px portrait stands in.
    void drawCastleWindow( engine4heroes::Image & output, const DialogView & view, const std::string & /*faction*/, const H4Map::PlacedObject & town,
                           const Game::Town::Materials & owned, const LocalEvent * events, const std::vector<Game::CreatureBoxPainter> * previews = nullptr )
    {
        const std::vector<size_t> cardArt = castleCardPieces( view );
        // Everything but the template card's art as it is, the cards over it.
        DialogView frame = view;
        frame.layout.art.clear();
        for ( const size_t i : view.layout.art )
            if ( std::find( cardArt.begin(), cardArt.end(), i ) == cardArt.end() )
                frame.layout.art.push_back( i );
        drawLayout( frame.layout, output, view.offsetX, view.offsetY, events );
        const auto areaOf = [&view]( const char * name, const engine4heroes::Point & offset ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX + offset.x, r.y + view.offsetY + offset.y, r.width, r.height };
        };
        const auto text = [&]( const char * name, const engine4heroes::Point & offset, const std::string & value ) {
            if ( const auto area = areaOf( name, offset ) )
                drawCentred( value, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
        };
        const std::vector<CastleCard> cards = castleCards( view, town );
        for ( size_t c = 0; c < cards.size(); ++c ) {
            const CastleCard & card = cards[c];
            const Game::Town::CreatureInfo * creature = card.building >= 0 ? Game::Town::buildingCreatureInfo( town, card.building ) : nullptr;
            for ( const size_t i : cardArt ) {
                // The blank card is its one picture; a creature's card is everything else.
                if ( ( view.layout.pieces[i].name == "blank_background" ) != ( creature == nullptr ) )
                    continue;
                const engine4heroes::Sprite & sprite = view.layout.pieces[i].sprite;
                engine4heroes::Blit( sprite, output, sprite.x() + view.offsetX + card.offset.x, sprite.y() + view.offsetY + card.offset.y );
            }
            if ( creature == nullptr )
                continue;
            // The creature standing on its ground, animated (FUN_00604D10, the army screen's model).
            if ( const auto box = castleCardBox( view, card ) ) {
                const bool animated = previews != nullptr && c < previews->size() && ( *previews )[c] && ( *previews )[c]( 0, *box, true );
                if ( !animated )
                    if ( const engine4heroes::Sprite * picture = creaturePicture( creature, true ) )
                        engine4heroes::Blit( *picture, output, box->x + ( box->width - picture->width() ) / 2, box->y + ( box->height - picture->height() ) / 2 );
            }
            // Its abilities (ability_1..4 inside the Abilities_Frame, the first four; FUN_00851C90).
            const std::vector<const char *> & abilities = Game::creatureAbilityKeywords( creature->id );
            for ( size_t i = 0; i < abilities.size() && i < 4; ++i )
                if ( const auto cell = areaOf( ( "ability_" + std::to_string( i + 1 ) ).c_str(), card.offset ) )
                    if ( const engine4heroes::Sprite * icon = abilityIcon( abilities[i] ) )
                        engine4heroes::Blit( *icon, output, cell->x + ( cell->width - icon->width() ) / 2, cell->y + ( cell->height - icon->height() ) / 2 );
            // FUN_005C3120 / FUN_005C5C00: "%d %s" with the name as the creature table has it
            // ("19 berserkers" on heroes4.exe's screen), then the statistics.
            const int32_t ready = Game::Town::available( town, card.building );
            text( "creature_name", card.offset, std::to_string( ready ) + " " + ( ready == 1 ? creature->name : creature->plural ) );
            text( "creature_growth", card.offset, "Growth: " + std::to_string( Game::Town::dwellingWeeklyGrowth( town, card.building ) ) ); // weekly_growth.castle_window
            text( "damage_text", card.offset, std::to_string( creature->damageLow ) + "-" + std::to_string( creature->damageHigh ) ); // "%i-%i"
            text( "melee_attack_text", card.offset, std::to_string( creature->attack ) );
            text( "melee_defense_text", card.offset, std::to_string( creature->defense ) );
            text( "hit_points_text", card.offset, std::to_string( creature->hitPoints ) );
            // The ranged attack and defense are shown for every creature (12 / 8 for berserkers).
            text( "ranged_attack_text", card.offset, std::to_string( creature->attack ) );
            text( "ranged_defense_text", card.offset, std::to_string( creature->defense ) );
            // Shots: the number for a creature that shoots (ability 0x33), else a stock string - "N/A"
            // on heroes4.exe's screen. ðŸŸ¡ Ability 0x4F (unlimited shots) has a string of its own.
            text( "shots_text", card.offset, creature->shots > 0 ? std::to_string( creature->shots ) : "N/A" );
            text( "speed_text", card.offset, std::to_string( creature->speed ) );
            text( "movement_text", card.offset, std::to_string( creature->move ) );
            // The cost of one: its materials in order, up to three (resource_1..3).
            int32_t slot = 1;
            const Game::Town::Materials unit = Game::Town::unitCost( *creature );
            for ( size_t m = 0; m < unit.size() && slot <= 3; ++m ) {
                if ( unit[m] <= 0 )
                    continue;
                const std::string n = std::to_string( slot++ );
                if ( const auto area = areaOf( ( "resource_" + n ).c_str(), card.offset ) )
                    if ( const engine4heroes::Sprite * sprite = materialIcons()[m] )
                        engine4heroes::Blit( *sprite, output, area->x + ( area->width - sprite->width() ) / 2, area->y + ( area->height - sprite->height() ) / 2 );
                text( ( "resource_" + n + "_text" ).c_str(), card.offset, withCommas( unit[m] ) );
            }
        }
        static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> ownedTexts{ "text_gold", "text_wood", "text_ore", "text_crystal",
                                                                                    "text_sulfur", "text_mercury", "text_gems" };
        for ( size_t m = 0; m < ownedTexts.size(); ++m )
            text( ownedTexts[m], { 0, 0 }, withCommas( owned[m] ) );
    }

    void runCastleWindow( const std::string & faction, const PurchaseContext & context )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        if ( context.town == nullptr || context.materials == nullptr )
            return;
        // The cards' buildings in order: the dwellings, then the creature portal's card (the last, so
        // Purchase All hires from it first).
        std::vector<int32_t> dwellings = Game::Town::builtDwellings( *context.town );
        if ( ( context.town->townBuilt & Game::Town::bit( Game::Town::CREATURE_PORTAL ) ) != 0 )
            dwellings.push_back( Game::Town::CREATURE_PORTAL );
        if ( dwellings.empty() ) {
            Game::showAdventureMessage( "", "You must build a creature dwelling before you can recruit creatures.", {} ); // town.castle_no_dwellings
            return;
        }
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "castle_screen", display.width(), display.height() ) )
            return;
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        // Each creature's card shows its figures moving (one preview per card, blank ones none).
        const std::vector<CastleCard> cards = castleCards( view, *context.town );
        std::vector<Game::CreatureBoxPainter> previews( cards.size() );
        for ( size_t c = 0; c < cards.size(); ++c ) {
            const Game::Town::CreatureInfo * creature = cards[c].building >= 0 ? Game::Town::buildingCreatureInfo( *context.town, cards[c].building ) : nullptr;
            previews[c] = creature != nullptr ? Game::creaturePreviewPainter( creature->id ) : Game::CreatureBoxPainter{};
        }
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawCastleWindow( display, view, faction, *context.town, *context.materials, &events, &previews );
            display.render();
        };
        redraw();
        const auto areaOf = [&view]( const engine4heroes::Rect & r ) {
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const Piece * templateCard = findPiece( view.layout.pieces, "monster_1" );
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            // The figures move on: only a box whose picture changed is repainted.
            for ( size_t c = 0; c < cards.size() && c < previews.size(); ++c )
                if ( previews[c] )
                    if ( const auto box = castleCardBox( view, cards[c] ) )
                        if ( previews[c]( 0, *box, false ) )
                            display.render( *box );
            const Button * close = view.layout.button( "castle_close_button" );
            if ( close != nullptr && clickSound( events, areaOf( close->area ) ) )
                break;
            const Button * purchaseAll = view.layout.button( "purchase_all_button" );
            if ( purchaseAll != nullptr && clickSound( events, areaOf( purchaseAll->area ) ) ) {
                if ( !context.viewerOwns ) {
                    Game::showAdventureMessage( "", "You can only buy creatures in your own towns.", {} ); // town.buy_creatures_not_owner
                    redraw();
                    continue;
                }
                // FUN_005C6D00: the dwellings' cards from the last (the highest level) to the first,
                // then the creature portal's.
                std::vector<int32_t> order( dwellings.rbegin(), dwellings.rend() );
                const auto portal = std::find( order.begin(), order.end(), Game::Town::CREATURE_PORTAL );
                if ( portal != order.end() )
                    std::rotate( portal, portal + 1, order.end() );
                bool anyAvailable = false;
                bool anyRoom = false;
                std::vector<Game::MessagePicture> hired;
                for ( const int32_t building : order ) {
                    const Game::Town::CreatureInfo * creature = Game::Town::buildingCreatureInfo( *context.town, building );
                    if ( creature == nullptr || Game::Town::available( *context.town, building ) <= 0 )
                        continue;
                    anyAvailable = true;
                    if ( !Game::Town::garrisonHasRoom( *context.town, creature->id ) )
                        continue;
                    anyRoom = true;
                    const int32_t count = Game::Town::recruit( *context.town, building, Game::Town::available( *context.town, building ), *context.materials,
                                                               context.discount ? context.discount() : 0 );
                    // Each one bought: the creature in its ring over the number (FUN_0055D220(creature, count, 0)).
                    if ( count > 0 )
                        hired.push_back( creatureRingPicture( creature, std::to_string( count ) ) );
                }
                if ( !hired.empty() )
                    Game::showAdventurePictureMessage( "", "Here are the creatures you recruited:", hired ); // creatures_recruited.castle_window
                else if ( !anyAvailable )
                    Game::showAdventureMessage( "", "There aren't enough creatures for hire.", {} ); // not_enough_creatures.castle_window
                else if ( !anyRoom )
                    Game::showAdventureMessage( "", "You don't have enough room to hire more creatures.", {} ); // not_enough_slots.castle_window
                else
                    Game::showAdventureMessage( "", "You don't have enough resources to hire more creatures.", {} ); // not_enough_resources.castle_window
                redraw();
                continue;
            }
            bool opened = false;
            if ( templateCard != nullptr ) {
                for ( const CastleCard & card : cards ) {
                    const engine4heroes::Rect r = templateCard->rect();
                    if ( card.building >= 0 && clickSound( events, areaOf( { r.x + card.offset.x, r.y + card.offset.y, r.width, r.height } ) ) ) {
                        runRecruitDialog( faction, context, card.building );
                        opened = true;
                        break;
                    }
                }
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( areaOf( b.area ) ) )
                    hover = b.area;
            if ( opened || !( hover == lastHover ) ) {
                lastHover = hover;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    // The panel's creatures (town_window.cpp): the six dwelling rings ("dwelling_1..6", FUN_008B6D90)
    // show the creatures of the dwellings built with the number ready in an inset; the army display
    // holds the garrison's seven rings on top (creature-array style 1: top_left, top x5, top_right)
    // and the visiting army's below (style 2, the bottom pieces). A style's pieces are packed left
    // to right, each moving the next by its own width, the portrait at the "portrait" marker
    // relative to the piece (FUN_006439C0, table 0x00984B50; TOWN_SCREEN.md 4h).
    struct RingArt
    {
        std::vector<Piece> pieces;
        const Piece * find( const std::string & name ) const
        {
            return findPiece( pieces, name );
        }
    };

    const RingArt & townRingArt()
    {
        static const RingArt art{ loadPieces( "layers.town.creature_rings.h4d" ) };
        return art;
    }

    // The count in a ring's inset, the inset placed relative to the portrait at `portrait`.
    void drawCountInset( engine4heroes::Image & output, const engine4heroes::Point & portrait, const int32_t count )
    {
        const RingArt & art = townRingArt();
        const Piece * marker = art.find( "portrait" );
        const Piece * inset = art.find( "inset" );
        const Piece * insetText = art.find( "inset_text" );
        if ( marker == nullptr || inset == nullptr )
            return;
        const int32_t dx = portrait.x - marker->sprite.x(), dy = portrait.y - marker->sprite.y();
        engine4heroes::Blit( inset->sprite, output, inset->sprite.x() + dx, inset->sprite.y() + dy );
        if ( insetText != nullptr ) {
            // Dark, 3 px above the centre of inset_text: the adventure strip's 1 px, and 2 px more the user
            // asked for on the town panel (2026-09-27).
            const engine4heroes::Text text{ std::to_string( count ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
            text.draw( insetText->sprite.x() + dx + ( insetText->sprite.width() - text.width() ) / 2,
                       insetText->sprite.y() + dy + ( insetText->sprite.height() - text.height() ) / 2 - 3, output );
        }
    }

    // Where each of a row's seven portraits goes, and the row's ring art drawn.
    std::array<engine4heroes::Rect, 7> drawRingRow( engine4heroes::Image & output, const int32_t style, const engine4heroes::Point & origin, const bool drawArt,
                                                    const int32_t highlighted = -1, const std::array<uint8_t, 7> * looks = nullptr, const RingArt * ringArt = nullptr,
                                                    const size_t count = 7 )
    {
        // `count`: rings in the row, up to 7 (the Kingdom Overview's six for-hire rings).
        // `looks`: per slot 0 plain, 1 "_highlight", 2 "_disabled" (the Undead Transformer's rows).
        // Style 0 one row (left, middle x5, right), 1 the top row, 2 the bottom row (FUN_006439C0's
        // table at 0x00984B50). The selected slot shows its piece's "_highlight" look (FUN_00645960).
        static constexpr std::array<std::array<const char *, 3>, 3> names{
            { { "left", "middle", "right" }, { "top_left", "top", "top_right" }, { "bottom_left", "bottom", "bottom_right" } } };
        const RingArt & art = ringArt != nullptr ? *ringArt : townRingArt(); // `ringArt`: another ring set (layers.icons.creature_rings)
        const Piece * marker = art.find( "portrait" );
        std::array<engine4heroes::Rect, 7> portraits{};
        int32_t x = origin.x;
        for ( size_t i = 0; i < std::min<size_t>( count, 7 ); ++i ) {
            const std::string name = names[static_cast<size_t>( style )][i == 0 ? 0 : i + 1 == count ? 2 : 1];
            const Piece * piece = art.find( name );
            if ( piece == nullptr || marker == nullptr )
                return portraits;
            if ( drawArt ) {
                const uint8_t look = looks != nullptr ? ( *looks )[i] : static_cast<int32_t>( i ) == highlighted ? 1 : 0;
                const Piece * lit = look == 1 ? art.find( name + "_highlight" ) : look == 2 ? art.find( name + "_disabled" ) : nullptr;
                engine4heroes::Blit( ( lit != nullptr ? lit : piece )->sprite, output, x, origin.y );
            }
            portraits[i] = { x + marker->sprite.x() - piece->sprite.x(), origin.y + marker->sprite.y() - piece->sprite.y(), marker->sprite.width(),
                             marker->sprite.height() };
            x += piece->sprite.width();
        }
        return portraits;
    }

    // The rows' origins (heroes4.exe FUN_008B0210, TOWN_SCREEN.md 4h): with an army at the gate, the
    // garrison (style 1) at army_display's top left and the visitors (style 2) one window height
    // below it (FUN_00644CB0: the top pieces' 72); without one, the garrison alone (style 0) at
    // army_display's left, centred in its height. `single`: the one-row panel.
    std::array<engine4heroes::Point, 2> armyRowOrigins( const Layout & panel, const bool single )
    {
        const Piece * display = panel.find( "army_display" );
        const RingArt & art = townRingArt();
        const Piece * top = art.find( "top_left" );
        const Piece * left = art.find( "left" );
        if ( display == nullptr || top == nullptr || left == nullptr )
            return { engine4heroes::Point{ -1000, -1000 }, engine4heroes::Point{ -1000, -1000 } };
        const engine4heroes::Rect r = display->rect();
        if ( single )
            return { engine4heroes::Point{ r.x, r.y + ( r.height - left->sprite.height() ) / 2 }, engine4heroes::Point{ -1000, -1000 } };
        return { engine4heroes::Point{ r.x, r.y }, engine4heroes::Point{ r.x, r.y + top->sprite.height() } };
    }

    // The dwelling rings' areas, in the order builtDwellings lists the dwellings.
    std::vector<std::pair<engine4heroes::Rect, int32_t>> dwellingRings( const Layout & panel, const H4Map::PlacedObject & town )
    {
        std::vector<std::pair<engine4heroes::Rect, int32_t>> rings;
        const std::vector<int32_t> dwellings = Game::Town::builtDwellings( town );
        for ( size_t i = 0; i < dwellings.size() && i < 5; ++i )
            if ( const Piece * ring = panel.find( "dwelling_" + std::to_string( i + 1 ) ) )
                rings.push_back( { ring->rect(), dwellings[i] } );
        // FUN_008B7620: the creature portal always has the sixth ring (window +0x544), its creature
        // the portal's current one; left click FUN_008B13B0, right click the growth popup.
        if ( ( town.townBuilt & Game::Town::bit( Game::Town::CREATURE_PORTAL ) ) != 0 )
            if ( const Piece * ring = panel.find( "dwelling_6" ) )
                rings.push_back( { ring->rect(), Game::Town::CREATURE_PORTAL } );
        return rings;
    }

    // The garrison as army slots: creature stacks, and each garrisoned hero in its slot.
    Game::TownArmy garrisonArmy( const H4Map::PlacedObject & town )
    {
        Game::TownArmy army{};
        for ( size_t i = 0; i < army.size(); ++i ) {
            const auto & [creature, count] = town.townGarrison[i];
            if ( creature == H4Map::PlacedObject::TOWN_GARRISON_HERO && count >= 0 )
                army[i] = { true, -1, 0, count };
            else if ( creature >= 0 && count > 0 ) {
                army[i] = { false, creature, count, -1, town.townGarrisonArtifacts[i] };
                army[i].spellEffects = town.townGarrisonSpellEffects[i];
                army[i].bonuses = town.townGarrisonBonuses[i];
            }
        }
        return army;
    }

    void storeGarrison( H4Map::PlacedObject & town, const Game::TownArmy & army )
    {
        for ( size_t i = 0; i < army.size(); ++i ) {
            if ( army[i].hero )
                town.townGarrison[i] = { H4Map::PlacedObject::TOWN_GARRISON_HERO, army[i].heroIndex };
            else
                town.townGarrison[i] = army[i].empty() ? std::pair<int32_t, int32_t>{ -1, 0 } : std::pair<int32_t, int32_t>{ army[i].creature, army[i].count };
            town.townGarrisonArtifacts[i] = army[i].empty() || army[i].hero ? std::vector<std::string>{} : army[i].artifacts;
            town.townGarrisonSpellEffects[i] = army[i].empty() || army[i].hero ? std::vector<int32_t>{} : army[i].spellEffects;
            town.townGarrisonBonuses[i] = army[i].empty() || army[i].hero ? std::vector<H4Map::StackBonus>{} : army[i].bonuses;
        }
    }

    int32_t stackCount( const Game::TownArmy & army )
    {
        return static_cast<int32_t>( std::count_if( army.begin(), army.end(), []( const Game::TownArmySlot & s ) { return !s.empty(); } ) );
    }

    int32_t heroCount( const Game::TownArmy & army )
    {
        return static_cast<int32_t>( std::count_if( army.begin(), army.end(), []( const Game::TownArmySlot & s ) { return s.hero; } ) );
    }

    bool hasHero( const Game::TownArmy & army )
    {
        return heroCount( army ) > 0;
    }

    // A slot takes a stack when it is empty or holds the same creature (FUN_0063FC50 / slot vt +0x2C).
    bool accepts( const Game::TownArmySlot & slot, const Game::TownArmySlot & stack )
    {
        return slot.empty() || ( !slot.hero && !stack.hero && slot.creature == stack.creature );
    }

    void putInto( Game::TownArmySlot & slot, Game::TownArmySlot & stack )
    {
        if ( slot.empty() )
            slot = stack;
        else
            Game::mergeCreatureStack( slot, stack ); // FUN_0063D300: K3d's lower rest, the pack appended, only the shared bonuses and spell effects
        stack = {};
    }

    // A row takes any number of heroes, as in heroes4.exe: an army carries several (one leads it
    // on the map, the others ride along), and so does a garrison.
    constexpr int32_t maxHeroesPerRow = 7;

    // Move Up / Move Down (FUN_008B0FF0 / FUN_008B0F80 -> FUN_00647280; TOWN_SCREEN.md 4h): every
    // stack of `from` goes to the same slot of `to` if that takes it, else to the first slot that
    // does; one that fits nowhere stays. Heroes go only when `heroesMove` (and `to` has room for a
    // hero). With `keepLast`, `from` keeps its last stack (the player's last army on the map).
    // â“ Not yet: the movement points a stack needs to change rows.
    void moveAll( Game::TownArmy & from, Game::TownArmy & to, const bool heroesMove, const bool keepLast )
    {
        for ( size_t i = 0; i < from.size(); ++i ) {
            Game::TownArmySlot & stack = from[i];
            if ( stack.empty() || ( stack.hero && ( !heroesMove || heroCount( to ) >= maxHeroesPerRow ) ) )
                continue;
            if ( keepLast && stackCount( from ) <= 1 )
                break;
            size_t target = i;
            if ( !accepts( to[target], stack ) ) {
                target = to.size();
                for ( size_t j = 0; j < to.size(); ++j )
                    if ( accepts( to[j], stack ) ) {
                        target = j;
                        break;
                    }
            }
            if ( target < to.size() )
                putInto( to[target], stack );
        }
    }

    // A stack dragged onto a slot: into an empty one it moves, onto the same creature it merges,
    // onto another stack the two swap - unless that leaves `from` (with
    // `keepLastInFrom`) with nothing. False when refused.
    bool dropStack( Game::TownArmy & from, const size_t fromSlot, Game::TownArmy & to, const size_t toSlot, const bool sameArmy, const bool keepLastInFrom )
    {
        if ( from[fromSlot].empty() || ( sameArmy && fromSlot == toSlot ) )
            return false;
        if ( sameArmy ) {
            if ( accepts( to[toSlot], from[fromSlot] ) )
                putInto( to[toSlot], from[fromSlot] );
            else
                std::swap( from[fromSlot], to[toSlot] );
            return true;
        }
        Game::TownArmy source = from, target = to;
        if ( accepts( target[toSlot], source[fromSlot] ) )
            putInto( target[toSlot], source[fromSlot] );
        else
            std::swap( source[fromSlot], target[toSlot] );
        if ( heroCount( source ) > maxHeroesPerRow || heroCount( target ) > maxHeroesPerRow || ( keepLastInFrom && stackCount( source ) == 0 ) )
            return false;
        from = source;
        to = target;
        return true;
    }

    // Where the army rows' portraits are (garrison row 0, visitors row 1; `single`: the garrison alone,
    // row 1 all empty rectangles).
    std::array<std::array<engine4heroes::Rect, 7>, 2> armyPortraits( engine4heroes::Image & scratch, const Layout & panel, const bool single )
    {
        const std::array<engine4heroes::Point, 2> origins = armyRowOrigins( panel, single );
        if ( single )
            return { drawRingRow( scratch, 0, origins[0], false ), std::array<engine4heroes::Rect, 7>{} };
        return { drawRingRow( scratch, 1, origins[0], false ), drawRingRow( scratch, 2, origins[1], false ) };
    }

    // A hero's ring has no count: its inset carries the health and mana bars (as the adventure strip).
    void drawHeroInset( engine4heroes::Image & output, const engine4heroes::Point & portrait )
    {
        const RingArt & art = townRingArt();
        const Piece * marker = art.find( "portrait" );
        if ( marker == nullptr )
            return;
        const int32_t dx = portrait.x - marker->sprite.x(), dy = portrait.y - marker->sprite.y();
        for ( const char * name : { "inset", "health_bar_border", "health_bar", "mana_bar_border", "mana_bar" } )
            if ( const Piece * piece = art.find( name ) )
                engine4heroes::Blit( piece->sprite, output, piece->sprite.x() + dx, piece->sprite.y() + dy );
    }

    // What the army rows show: the visiting army (or none: the one-row panel), its hero's portrait, a
    // slot left empty because its stack is being dragged, the selected slot (row, slot; -1 for none)
    // and whether split mode is on.
    struct ArmyRows
    {
        const Game::TownArmy * visitors{ nullptr };
        const std::function<const engine4heroes::Sprite *( int32_t )> * heroPortrait{ nullptr };
        int32_t draggedRow{ -1 };
        int32_t draggedSlot{ -1 };
        int32_t selectedRow{ -1 };
        int32_t selectedSlot{ -1 };
        bool splitMode{ false };
        // The 1280 panel's creature scroll (TOWN_SCREEN.md 5f): its contents for a stack, and which view
        // is up - Stats (town window +0x6A8 = 1, the start) or Skills.
        const std::function<Game::ArmyInfoView( const Game::TownArmySlot & )> * armyInfo{ nullptr };
        bool statsView{ true };
    };

    // The pieces the creature scroll draws itself, per view (loadTownLayout keeps them out of the art).
    bool creaturePanelPiece( const std::string & name )
    {
        static const std::set<std::string> pieces{ "statistics_scroll", "skill_icon_background", "health_icon", "damage_icon", "move_icon", "mana_icon",
                                                   "creature_name", "hero_class", "creature_health", "creature_damage", "creature_move", "creature_mana",
                                                   "luck", "morale", "creature icon holders" };
        return pieces.count( name ) != 0 || name.rfind( "creature_skill_", 0 ) == 0;
    }

    // The right-hand creature scroll (FUN_008AF750 + FUN_0064C470 / FUN_0064CC00): the Stats view is the
    // statistics_scroll with, for the stack shown, its name, a hero's class line, the four statistic
    // icons over their values, morale and luck; the Skills view is the skill_icon_background with the
    // eight holders (a hero's skills, a creature's abilities). The stack is the selected one, else the
    // garrison's first, else the visitors' first; with none, the scroll alone.
    // ðŸŸ¡ Which pieces the original hides in each view is read from two heroes4.exe screenshots of the
    // Stats view (user, 2026-10-02); the Skills view is inferred.
    void drawCreaturePanel( engine4heroes::Image & output, const Layout & panel, const H4Map::PlacedObject & town, const ArmyRows & rows,
                            const Game::TownArmy & garrison )
    {
        const auto blitPiece = [&]( const char * name ) {
            if ( const Piece * piece = panel.find( name ); piece != nullptr && !piece->marker )
                engine4heroes::Blit( piece->sprite, output, piece->sprite.x(), piece->sprite.y() );
        };
        if ( panel.find( "statistics_scroll" ) == nullptr )
            return; // the 1024 and 800 layouts have no creature panel
        static_cast<void>( town );
        const Game::TownArmySlot * shown = nullptr;
        const Game::TownArmy * selectedArmy = rows.selectedRow == 0 ? &garrison : rows.selectedRow == 1 ? rows.visitors : nullptr;
        if ( selectedArmy != nullptr && rows.selectedSlot >= 0 && rows.selectedSlot < 7 && !( *selectedArmy )[static_cast<size_t>( rows.selectedSlot )].empty() )
            shown = &( *selectedArmy )[static_cast<size_t>( rows.selectedSlot )];
        for ( const Game::TownArmy * army : { &garrison, rows.visitors } )
            for ( size_t i = 0; army != nullptr && shown == nullptr && i < army->size(); ++i )
                if ( !( *army )[i].empty() )
                    shown = &( *army )[i];
        const Game::ArmyInfoView info = shown != nullptr && rows.armyInfo != nullptr && *rows.armyInfo ? ( *rows.armyInfo )( *shown ) : Game::ArmyInfoView{};
        const bool any = shown != nullptr && rows.armyInfo != nullptr && *rows.armyInfo;
        // The name and class lines start at their box's left edge (heroes4.exe screenshots); the values
        // are centred under their icons.
        const auto write = [&]( const char * marker, const std::string & text, const engine4heroes::FontSize size, const bool left = false ) {
            const Piece * piece = panel.find( marker );
            if ( piece == nullptr || text.empty() )
                return;
            engine4heroes::Text line{ text, { size, engine4heroes::FontColor::GRAY } };
            if ( line.width() > piece->sprite.width() && size != engine4heroes::FontSize::SMALL )
                line = engine4heroes::Text{ text, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
            const int32_t x = left ? piece->sprite.x() : piece->sprite.x() + ( piece->sprite.width() - line.width() ) / 2;
            line.draw( x, piece->sprite.y() + ( piece->sprite.height() - line.height() ) / 2 + 1, output );
        };
        const auto centreIn = [&]( const char * marker, const engine4heroes::Sprite * icon ) {
            const Piece * piece = panel.find( marker );
            if ( piece != nullptr && icon != nullptr )
                engine4heroes::Blit( *icon, output, piece->sprite.x() + ( piece->sprite.width() - icon->width() ) / 2,
                                     piece->sprite.y() + ( piece->sprite.height() - icon->height() ) / 2 );
        };
        if ( rows.statsView ) {
            blitPiece( "statistics_scroll" );
            if ( !any )
                return;
            for ( const char * icon : { "health_icon", "damage_icon", "move_icon", "mana_icon" } )
                blitPiece( icon );
            write( "creature_name", info.name, engine4heroes::FontSize::NORMAL, true );
            write( "hero_class", info.classLine, engine4heroes::FontSize::NORMAL, true );
            write( "creature_health", info.health, engine4heroes::FontSize::SMALL );
            write( "creature_damage", info.damage, engine4heroes::FontSize::SMALL );
            write( "creature_move", info.move, engine4heroes::FontSize::SMALL );
            write( "creature_mana", info.mana, engine4heroes::FontSize::SMALL );
            centreIn( "morale", info.morale );
            centreIn( "luck", info.luck );
            return;
        }
        // The holders' grid shows also with no stack to describe (an empty town; user's heroes4.exe
        // comparison, 2026-10-03), only empty.
        blitPiece( "skill_icon_background" );
        blitPiece( "creature icon holders" );
        if ( !any )
            return;
        for ( size_t i = 0; i < info.holders.size() && i < 8; ++i ) {
            const Piece * holder = panel.find( "creature_skill_" + std::to_string( i + 1 ) );
            if ( holder == nullptr )
                continue;
            // Each image at its own offset in the 53 px holder (the 52 px icon sets).
            for ( const engine4heroes::Sprite * image : info.holders[i] )
                if ( image != nullptr )
                    engine4heroes::Blit( *image, output, holder->sprite.x() + image->x(), holder->sprite.y() + image->y() );
        }
    }

    // The red ring round a stack being dragged to another slot: the ring art's "drag_border"
    // (62x62 at 10,9), kept at its offset from the "portrait" marker (16,15). A stack the pointer
    // merely rests on has no ring (heroes4.exe, 2026-09-26).
    void drawStackBorder( engine4heroes::Image & output, const engine4heroes::Point & portrait )
    {
        const RingArt & art = townRingArt();
        const Piece * marker = art.find( "portrait" );
        const Piece * border = art.find( "drag_border" );
        if ( marker != nullptr && border != nullptr )
            engine4heroes::Blit( border->sprite, output, portrait.x + border->sprite.x() - marker->sprite.x(), portrait.y + border->sprite.y() - marker->sprite.y() );
    }

    void drawStack( engine4heroes::Image & output, const Game::TownArmySlot & stack, const engine4heroes::Rect & portrait,
                    const std::function<const engine4heroes::Sprite *( int32_t )> * heroPortrait, const bool border = false )
    {
        const engine4heroes::Sprite * picture = stack.hero ? ( heroPortrait != nullptr && *heroPortrait ? ( *heroPortrait )( stack.heroIndex ) : nullptr )
                                                          : creaturePicture( Game::Town::creatureInfoById( stack.creature ), false );
        if ( picture != nullptr )
            engine4heroes::Blit( *picture, output, portrait.x + ( portrait.width - picture->width() ) / 2, portrait.y + ( portrait.height - picture->height() ) / 2 );
        if ( border )
            drawStackBorder( output, { portrait.x, portrait.y } );
        if ( stack.hero )
            drawHeroInset( output, { portrait.x, portrait.y } );
        else
            drawCountInset( output, { portrait.x, portrait.y }, stack.count );
    }

    // A row's stacks go down bottom row first: a ring's count inset hangs below its portrait over
    // the ring beneath, and the original shows it on top (the garrison's counts over the visiting
    // army's portraits, each dwelling row's over the next).
    void drawTownCreatures( engine4heroes::Image & output, const Layout & panel, const std::string & /*faction*/, const H4Map::PlacedObject & town,
                            const ArmyRows & rows = {}, const LocalEvent * events = nullptr )
    {
        const std::vector<std::pair<engine4heroes::Rect, int32_t>> dwellings = dwellingRings( panel, town );
        for ( auto it = dwellings.rbegin(); it != dwellings.rend(); ++it ) {
            const auto & [area, building] = *it;
            if ( const engine4heroes::Sprite * picture = creaturePicture( Game::Town::buildingCreatureInfo( town, building ), false ) )
                engine4heroes::Blit( *picture, output, area.x + ( area.width - picture->width() ) / 2, area.y + ( area.height - picture->height() ) / 2 );
            drawCountInset( output, { area.x, area.y }, Game::Town::available( town, building ) );
        }
        // Without an army at the gate (no room for one) the garrison is the one-row panel.
        const bool single = rows.visitors == nullptr;
        const std::array<engine4heroes::Point, 2> origins = armyRowOrigins( panel, single );
        // The visitors' row first: the garrison's rings overlap it from above.
        const std::array<engine4heroes::Rect, 7> visitors
            = single ? std::array<engine4heroes::Rect, 7>{} : drawRingRow( output, 2, origins[1], true, rows.selectedRow == 1 ? rows.selectedSlot : -1 );
        const std::array<engine4heroes::Rect, 7> garrison = drawRingRow( output, single ? 0 : 1, origins[0], true, rows.selectedRow == 0 ? rows.selectedSlot : -1 );
        if ( rows.visitors != nullptr )
            for ( size_t i = 0; i < visitors.size(); ++i )
                if ( !( *rows.visitors )[i].empty() && !( rows.draggedRow == 1 && rows.draggedSlot == static_cast<int32_t>( i ) ) )
                    drawStack( output, ( *rows.visitors )[i], visitors[i], rows.heroPortrait );
        const Game::TownArmy garrisonStacks = garrisonArmy( town );
        for ( size_t i = 0; i < garrison.size(); ++i )
            if ( !garrisonStacks[i].empty() && !( rows.draggedRow == 0 && rows.draggedSlot == static_cast<int32_t>( i ) ) )
                drawStack( output, garrisonStacks[i], garrison[i], rows.heroPortrait );
        drawCreaturePanel( output, panel, town, rows, garrisonStacks );
        // The split button beside the rows (FUN_008B0210): "button.split" at the split_button marker
        // with two rows, "button.split_single" at single_split_button with one. A toggle: pressed
        // while split mode is on.
        static const std::vector<Piece> splitArt = loadPieces( "layers.button.split.h4d" );
        static const std::vector<Piece> splitSingleArt = loadPieces( "layers.button.split_single.h4d" );
        if ( const Button * marker = panel.button( single ? "single_split_button" : "split_button" ) ) {
            const bool hovered = events != nullptr && events->isMouseCursorPosInArea( marker->area );
            const std::vector<Piece> & art = single ? splitSingleArt : splitArt;
            const Piece * look = findPiece( art, rows.splitMode ? "pressed" : hovered ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( art, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, output, marker->area.x + look->sprite.x(), marker->area.y + look->sprite.y() );
        }
    }

    // Returns the building bought, or -1.
    int32_t runBuyBuildingDialog( const std::string & faction, const PurchaseContext & context )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "buy_building", display.width(), display.height() ) )
            return -1;
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        const std::vector<Piece> thumbnails = loadPieces( "layers.town." + faction + ".thumbnails.h4d" );

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto cells = [&]() {
            const Game::Town::State state = context.town != nullptr ? Game::Town::stateOf( *context.town ) : Game::Town::State{ factionIndex };
            return buyCells( factionIndex, state, context.materials != nullptr ? *context.materials : Materials{}, context.viewerOwns );
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawBuyBuildingDialog( display, view, faction, thumbnails, cells(), context.materials != nullptr ? *context.materials : Materials{}, &events );
            display.render();
        };
        redraw();

        const Piece * frame = findPiece( view.layout.pieces, "frame" );
        const auto cellArea = [&]( const int32_t cell ) {
            const engine4heroes::Point at = buyCellOffset( cell );
            const engine4heroes::Rect first = frame != nullptr ? frame->rect() : engine4heroes::Rect{ 33, 31, 183, 67 };
            return engine4heroes::Rect{ first.x + at.x + view.offsetX, first.y + at.y + view.offsetY, 183, 101 };
        };
        int32_t bought = -1;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        while ( bought < 0 && events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) )
                break;
            const Button * ok = view.layout.button( "ok_button" );
            if ( ok != nullptr && clickSound( events, engine4heroes::Rect{ ok->area.x + view.offsetX, ok->area.y + view.offsetY, ok->area.width, ok->area.height } ) )
                break;
            const std::array<BuyCell, Game::Town::BUY_CELLS> shown = cells();
            bool handled = false;
            for ( int32_t c = 0; c < Game::Town::BUY_CELLS && !handled; ++c ) {
                const BuyCell & cell = shown[static_cast<size_t>( c )];
                if ( cell.building < 0 )
                    continue;
                const engine4heroes::Rect area = cellArea( c );
                if ( clickSound( events, area ) ) {
                    handled = true;
                    if ( runBuildingDetail( faction, context, cell.building ) )
                        bought = cell.building;
                    else
                        redraw();
                }
                else if ( events.isMouseRightButtonPressedInArea( area ) ) {
                    handled = true;
                    if ( const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( factionIndex, cell.building ) )
                        Game::showRightClickHelp( info->help, area.x + area.width / 2, area.y + area.height );
                    redraw();
                }
            }
            if ( handled )
                continue;
            if ( events.MouseClickRight() )
                break;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height } ) )
                    hover = b.area;
            if ( !( hover == lastHover ) ) {
                lastHover = hover;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return bought;
    }
}

namespace Game
{
    const char * townName( const std::string & faction )
    {
        if ( faction == "life" )
            return "Haven";
        if ( faction == "order" )
            return "Academy";
        if ( faction == "might" )
            return "Stronghold";
        if ( faction == "nature" )
            return "Preserve";
        if ( faction == "chaos" )
            return "Asylum";
        if ( faction == "death" )
            return "Necropolis";
        return "Town";
    }

    std::string townFaction( const std::string & objectName )
    {
        static const std::array<std::pair<const char *, const char *>, 6> factionOf{
            { { "haven", "life" }, { "academy", "order" }, { "stronghold", "might" }, { "preserve", "nature" }, { "asylum", "chaos" }, { "necropolis", "death" } } };
        const std::string name = lowerCase( objectName );
        if ( name.rfind( "castle.", 0 ) != 0 )
            return {};
        for ( const auto & [key, faction] : factionOf )
            if ( name.find( key ) != std::string::npos )
                return faction;
        return {};
    }

    void assignTownNames( H4Map::MapData & map )
    {
        // "table.random_names.h4d": u32 row count, then per row a u16 column count and that many
        // u16-length strings - [kind, name], e.g. ["Life_Town", "Angel Point"]; a row with an empty
        // kind is a section heading ("Teleporter Names"). heroes4.exe FUN_007F4780 keys the town
        // lists "life_town" .. "might_town" (TOWN_SCREEN.md 1a).
        std::map<std::string, std::vector<std::string>> lists;
        {
            const std::vector<uint8_t> data = Assets::getRawResource( "table.random_names.h4d" );
            size_t at = 0;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            if ( data.size() >= 4 ) {
                const uint32_t rows = static_cast<uint32_t>( data[0] ) | ( static_cast<uint32_t>( data[1] ) << 8 ) | ( static_cast<uint32_t>( data[2] ) << 16 )
                                      | ( static_cast<uint32_t>( data[3] ) << 24 );
                at = 4;
                for ( uint32_t row = 0; row < rows && at < data.size(); ++row ) {
                    const int columns = u16();
                    std::vector<std::string> cells;
                    for ( int column = 0; column < columns; ++column ) {
                        const int length = u16();
                        if ( at + static_cast<size_t>( length ) > data.size() )
                            break;
                        cells.emplace_back( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                        at += static_cast<size_t>( length );
                    }
                    if ( cells.size() >= 2 && !cells[0].empty() && !cells[1].empty() )
                        lists[lowerCase( cells[0] )].push_back( cells[1] );
                }
            }
        }

        // FUN_004D9EF0: per list, a used flag for each name. Count the unused ones (all of them
        // again once the list is used up), draw from the game's LCG (DAT_00AC16F8,
        // state * 0x343FD + 0x269EC3, bits 16-30) modulo that count, and hand out that unused name.
        // The original's generator is shared by every draw of the session, so its exact picks
        // cannot be reproduced; the engine starts it from the game seed, like the army facings.
        // Portals, portal exits and ferries are named the same way when placed (0x007233D0, the +0x38
        // slot of t_gateway, t_adv_ferry and the teleporter classes: an empty name at +0x48 gets one
        // from the type's list - Gateway, Teleporter_Entrance, Teleporter_Exit, Ferry). They draw
        // from a sequence of their own here, so a game's towns keep the names they had.
        std::map<std::string, std::vector<uint8_t>> used;
        uint32_t state = map.gameSeed ^ 0x6E616D65u; // "name": a sequence of its own
        uint32_t portalState = map.gameSeed ^ 0x706F7274u; // "port"
        for ( H4Map::PlacedObject & object : map.objects ) {
            if ( !object.townName.empty() )
                continue;
            const bool portal = object.majorType == "gateway" || object.majorType == "teleporter_entrance" || object.majorType == "teleporter_exit"
                                || object.majorType == "ferry";
            const std::string faction = portal ? std::string() : townFaction( object.name );
            if ( !portal && faction.empty() )
                continue;
            const auto list = lists.find( portal ? object.majorType : faction + "_town" );
            if ( list == lists.end() || list->second.empty() )
                continue;
            std::vector<uint8_t> & flags = used[list->first];
            flags.resize( list->second.size(), uint8_t{ 0 } );
            int32_t free = static_cast<int32_t>( std::count( flags.begin(), flags.end(), uint8_t{ 0 } ) );
            if ( free == 0 ) {
                std::fill( flags.begin(), flags.end(), uint8_t{ 0 } );
                free = static_cast<int32_t>( flags.size() );
            }
            uint32_t & draw = portal ? portalState : state;
            draw = draw * 0x343FDu + 0x269EC3u;
            int32_t pick = static_cast<int32_t>( ( draw >> 16 ) & 0x7FFFu ) % free + 1;
            for ( size_t i = 0; i < flags.size(); ++i ) {
                if ( flags[i] == 0 && --pick == 0 ) {
                    flags[i] = 1;
                    object.townName = list->second[i];
                    break;
                }
            }
        }
    }

    namespace
    {
        // The town list at the panel's bottom left (heroes4.exe t_town_list, FUN_008A3970, in the
        // town layout's "Town_list" region, with "layers.town.list.h4d" - the adventure screen's
        // list uses "town.small_list"; UI.md "The town list"): rows of Frame 150x60, one frame
        // height + 2 apart, as many as fit (three); in each the town's picture in "town" (89x48 at
        // 5,7: layers.town.<faction>.adventure's terrain and tier pieces, cut to the window), the
        // whole map in "map" (48x48 at 97,7) with the town's "marker", and the shown town's frame
        // "Highlighted". With more towns than rows, "Scrollbar" holds a vertical scroll bar.
        struct TownListArt
        {
            std::vector<Piece> pieces;
            const Piece * frame{ nullptr };
            const Piece * highlighted{ nullptr };
            const Piece * town{ nullptr };
            const Piece * map{ nullptr };
            const Piece * marker{ nullptr };
        };

        const TownListArt & townListArt()
        {
            static const TownListArt art = []() {
                TownListArt result;
                result.pieces = loadPieces( "layers.town.list.h4d" );
                result.frame = findPiece( result.pieces, "frame" );
                result.highlighted = findPiece( result.pieces, "highlighted" );
                result.town = findPiece( result.pieces, "town" );
                result.map = findPiece( result.pieces, "map" );
                result.marker = findPiece( result.pieces, "marker" );
                return result;
            }();
            return art;
        }

        // Where the list's rows are: `visible` rows from the region's corner (empty without art).
        std::vector<engine4heroes::Rect> townListRows( const Layout & panel )
        {
            const TownListArt & art = townListArt();
            const Piece * region = panel.find( "town_list" );
            if ( art.frame == nullptr || region == nullptr )
                return {};
            const engine4heroes::Rect box = region->rect();
            const int32_t step = art.frame->sprite.height() + 2;
            std::vector<engine4heroes::Rect> rows;
            for ( int32_t y = box.y; rows.size() < 3 && y + art.frame->sprite.height() <= box.y + box.height; y += step )
                rows.push_back( { box.x, y, art.frame->sprite.x() + art.frame->sprite.width(), art.frame->sprite.y() + art.frame->sprite.height() } );
            return rows;
        }

        // A town's picture for the list: its faction's adventure landscape for the terrain, and the
        // piece for its tier over it ("villagehall" for a village).
        void drawListTownPicture( engine4heroes::Image & output, const TownListEntry & entry, const engine4heroes::Rect & window )
        {
            static std::map<std::string, std::vector<Piece>> landscapes;
            auto found = landscapes.find( entry.faction );
            if ( found == landscapes.end() )
                found = landscapes.emplace( entry.faction, loadPieces( "layers.town." + entry.faction + ".adventure.h4d" ) ).first;
            static constexpr std::array<const char *, 4> tiers{ "villagehall", "fort", "citadel", "castle" };
            const int32_t tier = entry.town != nullptr ? Town::tier( entry.town->townBuilt ) : 0;
            const Piece * ground = findPiece( found->second, lowerCase( entry.terrain ) );
            if ( ground == nullptr )
                ground = findPiece( found->second, "grass" );
            const Piece * building = findPiece( found->second, tiers[static_cast<size_t>( std::clamp( tier, 0, 3 ) )] );
            if ( building == nullptr && tier == 0 )
                building = findPiece( found->second, "village" );
            for ( const Piece * piece : { ground, building } ) {
                if ( piece == nullptr )
                    continue;
                const int32_t x = window.x + piece->sprite.x(), y = window.y + piece->sprite.y();
                const int32_t left = std::max( x, window.x ), top = std::max( y, window.y );
                const int32_t right = std::min( x + piece->sprite.width(), window.x + window.width );
                const int32_t bottom = std::min( y + piece->sprite.height(), window.y + window.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( piece->sprite, left - x, top - y, output, left, top, right - left, bottom - top );
            }
        }

        // The layers.control.vertical_scroll bar in `box`: Up (50 px), the tiled track, Down (56 px)
        // and the thumb placed by `offset` of `maximum`. An arrow held down (`events`) shows its Pressed
        // look (the art has no hover or disabled look).
        void drawTownListScrollbar( engine4heroes::Image & output, const engine4heroes::Rect & box, const size_t offset, const size_t maximum,
                                    const LocalEvent * events = nullptr )
        {
            static const std::vector<Piece> art = loadPieces( "layers.control.vertical_scroll.h4d" );
            const auto held = [&]( const int32_t top, const int32_t height ) {
                return events != nullptr && events->isMouseLeftButtonPressedAndHeldInArea( { box.x, top, box.width, height } );
            };
            const Piece * up = findPiece( art, held( box.y, 50 ) ? "up_pressed" : "up_released" );
            const Piece * down = findPiece( art, held( box.y + box.height - 56, 56 ) ? "down_pressed" : "down_released" );
            const Piece * track = findPiece( art, "background" );
            const Piece * thumb = findPiece( art, "thumb" );
            if ( up == nullptr || down == nullptr || track == nullptr || thumb == nullptr || box.height <= up->sprite.height() + down->sprite.height() )
                return;
            const int32_t x = box.x + ( box.width - up->sprite.width() ) / 2;
            const int32_t trackTop = box.y + up->sprite.height();
            const int32_t trackBottom = box.y + box.height - down->sprite.height();
            for ( int32_t y = trackTop; y < trackBottom; y += track->sprite.height() )
                engine4heroes::Blit( track->sprite, 0, 0, output, x, y, track->sprite.width(), std::min( track->sprite.height(), trackBottom - y ) );
            engine4heroes::Blit( up->sprite, output, x, box.y );
            engine4heroes::Blit( down->sprite, output, x, trackBottom );
            const int32_t travel = std::max( 0, trackBottom - trackTop - thumb->sprite.height() );
            const int32_t thumbY = trackTop + ( maximum > 0 ? static_cast<int32_t>( std::min( offset, maximum ) * static_cast<size_t>( travel ) / maximum ) : 0 );
            engine4heroes::Blit( thumb->sprite, output, x + thumb->sprite.x(), thumbY );
        }

        // The mouse on a vertical_scroll bar in `box`, as drawTownListScrollbar draws it (Up 50 px, Down 56 px, the
        // thumb between), moving `offset` within 0 .. `maximum` (heroes4.exe t_scrollbar, Game::ScrollInput), and the
        // mouse wheel (over `wheelArea` when given, else anywhere). True when the offset moved; `looksChanged` (when
        // given) is set when an arrow's pressed look changes.
        bool handleVerticalScroll( Game::ScrollInput & input, const engine4heroes::Rect & box, size_t & offset, const size_t maximum, LocalEvent & events,
                                   const std::optional<engine4heroes::Rect> & wheelArea = std::nullopt, bool * looksChanged = nullptr )
        {
            static const std::vector<Piece> art = loadPieces( "layers.control.vertical_scroll.h4d" );
            const Piece * thumb = findPiece( art, "thumb" );
            input.setGeometry( { box.x, box.y, box.width, 50 }, { box.x, box.y + box.height - 56, box.width, 56 },
                               { box.x, box.y + 50, box.width, std::max( 0, box.height - 106 ) }, thumb != nullptr ? thumb->sprite.height() : 0, true );
            input.setRange( 0, static_cast<int32_t>( maximum ) );
            input.setValue( static_cast<int32_t>( std::min( offset, maximum ) ) );
            input.handle( events, looksChanged );
            int32_t value = input.value();
            if ( wheelArea ? events.isMouseWheelUpInArea( *wheelArea ) : events.isMouseWheelUp() )
                value = std::max( 0, value - 1 );
            else if ( wheelArea ? events.isMouseWheelDownInArea( *wheelArea ) : events.isMouseWheelDown() )
                value = std::min( static_cast<int32_t>( maximum ), value + 1 );
            const bool moved = static_cast<size_t>( value ) != offset;
            offset = static_cast<size_t>( value );
            return moved;
        }

        struct TownListView
        {
            const TownContext * context{ nullptr };
            size_t offset{ 0 };
        };

        void drawTownList( engine4heroes::Image & output, const Layout & panel, const TownListView & list, const LocalEvent * events = nullptr )
        {
            const TownListArt & art = townListArt();
            const std::vector<engine4heroes::Rect> rows = townListRows( panel );
            const std::vector<TownListEntry> empty;
            const std::vector<TownListEntry> & entries = list.context != nullptr ? list.context->townList : empty;
            for ( size_t slot = 0; slot < rows.size(); ++slot ) {
                const engine4heroes::Rect & row = rows[slot];
                const size_t index = list.offset + slot;
                if ( index < entries.size() ) {
                    const TownListEntry & entry = entries[index];
                    if ( art.town != nullptr ) {
                        const engine4heroes::Rect window{ row.x + art.town->sprite.x(), row.y + art.town->sprite.y(), art.town->sprite.width(), art.town->sprite.height() };
                        drawListTownPicture( output, entry, window );
                    }
                    if ( art.map != nullptr ) {
                        const engine4heroes::Rect window{ row.x + art.map->sprite.x(), row.y + art.map->sprite.y(), art.map->sprite.width(), art.map->sprite.height() };
                        engine4heroes::Fill( output, window.x, window.y, window.width, window.height, 0xFF000000u );
                        const engine4heroes::Sprite & map = list.context->townListMap;
                        if ( !map.empty() ) {
                            const int32_t mapX = window.x + ( window.width - map.width() ) / 2, mapY = window.y + ( window.height - map.height() ) / 2;
                            engine4heroes::Blit( map, 0, 0, output, mapX, mapY, std::min( map.width(), window.width ), std::min( map.height(), window.height ) );
                            if ( art.marker != nullptr && entry.mapMarker.x >= 0 )
                                engine4heroes::Blit( art.marker->sprite, output, mapX + entry.mapMarker.x - art.marker->sprite.width() / 2,
                                                     mapY + entry.mapMarker.y - art.marker->sprite.height() / 2 );
                        }
                    }
                }
                const bool shown = index < entries.size() && static_cast<int32_t>( index ) == list.context->townListCurrent;
                const Piece * frame = shown && art.highlighted != nullptr ? art.highlighted : art.frame;
                engine4heroes::Blit( frame->sprite, output, row.x + frame->sprite.x(), row.y + frame->sprite.y() );
            }
            const size_t maximum = entries.size() > rows.size() ? entries.size() - rows.size() : 0;
            if ( maximum > 0 )
                if ( const Piece * bar = panel.find( "scrollbar" ) )
                    drawTownListScrollbar( output, bar->rect(), list.offset, maximum, events );
        }

        // The backdrop, then the panel's art and buttons (in their resting look unless `events`
        // is given), then the town's name on the title scroll.
        void drawTownScreen( engine4heroes::Image & output, const Layout & panel, const std::string & faction, const std::string & terrain,
                             const std::string & name, const LocalEvent * events, const TownArt * buildings = nullptr, const Mask visible = 0,
                             const H4Map::PlacedObject * town = nullptr, const ArmyRows & rows = {}, const TownListView & list = {},
                             const Materials * materials = nullptr, const int32_t hoveredBuilding = -1, const int64_t elapsedMs = 0 )
        {
            // The backdrop: one image per faction and adventure terrain, always 1280x825
            // ("layers.town.<faction>.<terrain>.h4d", TOWN_SCREEN.md). It is drawn from the top
            // left and the panel covers the rest of the screen.
            // The backdrop, read once per faction and terrain (a redraw follows every dragged pixel).
            static std::map<std::string, std::vector<engine4heroes::Sprite>> backdrops;
            const std::string resource = "layers.town." + faction + "." + terrain + ".h4d";
            auto cached = backdrops.find( resource );
            if ( cached == backdrops.end() ) {
                std::vector<uint8_t> data = Assets::getRawResource( resource );
                if ( data.empty() )
                    data = Assets::getRawResource( "layers.town." + faction + ".grass.h4d" );
                cached = backdrops.emplace( resource, data.empty() ? std::vector<engine4heroes::Sprite>{} : File::getImages( resource, data ) ).first;
            }
            const std::vector<engine4heroes::Sprite> & backdrop = cached->second;
            output.fill( 0xFF000000u );
            // Below 1280 wide the whole 1280x825 town is scaled to the screen's width, its bottom on the view
            // area's and its top cut (townViewScale / townViewTop; heroes4.exe at 800x600, user screenshot
            // 2026-10-02). It is drawn at full size first, then shrunk.
            static engine4heroes::Image fullView( townViewWidth, townViewHeight );
            const bool scaled = output.width() < townViewWidth;
            engine4heroes::Image & view = scaled ? fullView : output;
            if ( scaled )
                view.fill( 0xFF000000u );
            // Image 0 is the terrain itself; the rest are its own decorations, placed by position.
            for ( const engine4heroes::Sprite & piece : backdrop )
                engine4heroes::Blit( piece, view, piece.x(), piece.y() );
            if ( buildings != nullptr )
                drawBuildings( view, *buildings, Town::factionIndex( faction ), visible, hoveredBuilding, elapsedMs );
            if ( scaled )
                shrinkTownView( view, output, townViewTopOn( panel, output.width() ) );
            drawLayout( panel, output, 0, 0, events );
            // The kingdom's materials along the panel's bottom, in the "<Material>_Number" tags.
            if ( materials != nullptr ) {
                static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> numbers{ "gold_number", "wood_number", "ore_number", "crystal_number",
                                                                                         "sulfur_number", "mercury_number", "gems_number" };
                for ( size_t m = 0; m < numbers.size(); ++m )
                    if ( const Piece * tag = panel.find( numbers[m] ) )
                        // 2 px above the tag's centre (user request, 2026-09-27); shortened from a million (shortAmount).
                        drawCentred( shortAmount( ( *materials )[m] ), { tag->rect().x, tag->rect().y - 2, tag->rect().width, tag->rect().height },
                                     engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
            }
            if ( town != nullptr )
                drawTownCreatures( output, panel, faction, *town, rows, events );
            drawTownList( output, panel, list, events );

            if ( const Piece * title = panel.find( "town_name" ) ) {
                // Dark writing on the parchment scroll, like every other scroll's text, in the font heroes4.exe gives
                // the box's height (FUN_008AC0C0 -> FUN_00875BC0: the 23 px Town_Name of the 1280 / 1024 layouts gets
                // prose_antique.22, the 800 layout's 27 px one .26).
                const engine4heroes::Rect r = title->rect();
                const engine4heroes::Text text{ name.empty() ? std::string( townName( faction ) ) : name,
                                                { engine4heroes::fontForBoxHeight( r.height ), engine4heroes::FontColor::GRAY } };
                text.draw( r.x + ( r.width - text.width() ) / 2, r.y + ( r.height - text.height() ) / 2 + 2, output );
            }
        }
    }

    void renderTownScreen( engine4heroes::Image & output, const std::string & faction, const std::string & terrain, const std::string & name,
                           const uint64_t built )
    {
        const TownArt art = loadTownArt( faction );
        // A sample town with those buildings, each dwelling's first week ready, and the first
        // dwelling's creatures hired into the garrison so the row shows something.
        H4Map::PlacedObject town;
        town.name = std::string( "castle." ) + townName( faction );
        town.owner = 0;
        town.townCustomBuildings = true;
        town.townBuilt = built;
        uint32_t lcg = 1;
        Town::initializeTown( town, lcg );
        const std::vector<int32_t> dwellings = Town::builtDwellings( town );
        if ( !dwellings.empty() ) {
            Town::Materials plenty{ 1000000, 1000, 1000, 1000, 1000, 1000, 1000 };
            Town::recruit( town, dwellings.front(), Town::available( town, dwellings.front() ), plenty );
        }
        // The starting materials of a normal game along the bottom, and - for checking the building
        // animations - ENGINE4HEROES_SHOT_HOVER="<building hex>:<frame>" shows that building lit up and the
        // animations at that frame (-1 lights none).
        const Materials materials{ 15000, 15, 15, 7, 7, 7, 7 };
        int32_t hovered = -1;
        size_t frame = 0;
        if ( const char * hover = std::getenv( "ENGINE4HEROES_SHOT_HOVER" ) ) {
            hovered = static_cast<int32_t>( std::strtol( hover, nullptr, 16 ) );
            if ( const char * colon = std::strchr( hover, ':' ) )
                frame = static_cast<size_t>( std::atoi( colon + 1 ) );
        }
        // ENGINE4HEROES_SHOT_VISITORS set: an army at the gate too (the two-row panel, a stack of the
        // garrison's creature in its third slot) and the garrison's first stack selected.
        Layout panel = loadTownLayout( output.width() );
        // As the screen: no governor's ring yet.
        panel.art.erase( std::remove_if( panel.art.begin(), panel.art.end(),
                                         [&panel]( const size_t i ) { return panel.pieces[i].name == "lord_border" || panel.pieces[i].name == "lord_portrait"; } ),
                         panel.art.end() );
        TownArmy visitors{};
        ArmyRows rows;
        if ( std::getenv( "ENGINE4HEROES_SHOT_VISITORS" ) != nullptr ) {
            const TownArmy garrison = garrisonArmy( town );
            visitors[2] = garrison[0].empty() ? TownArmySlot{} : TownArmySlot{ false, garrison[0].creature, 9, -1 };
            rows.visitors = &visitors;
            rows.selectedRow = garrison[0].empty() ? -1 : 0;
            rows.selectedSlot = 0;
            panel.art.erase( std::remove_if( panel.art.begin(), panel.art.end(), [&panel]( const size_t i ) { return panel.pieces[i].name == "single_border"; } ),
                             panel.art.end() );
        }
        // The creature scroll with a creature's name and statistics (no map: no hero art, no icons);
        // ENGINE4HEROES_SHOT_SKILLS set shows the Skills view instead.
        const std::function<ArmyInfoView( const TownArmySlot & )> armyInfo = []( const TownArmySlot & slot ) {
            ArmyInfoView view;
            if ( const Town::CreatureInfo * creature = Town::creatureInfoById( slot.creature ) ) {
                view.name = std::to_string( slot.count ) + " " + ( slot.count == 1 ? creature->name : creature->plural );
                view.health = std::to_string( creature->hitPoints );
                view.damage = std::to_string( creature->damageLow ) + "-" + std::to_string( creature->damageHigh );
                view.move = "15 / 15";
                view.mana = "0 / 0";
            }
            return view;
        };
        rows.armyInfo = &armyInfo;
        rows.statsView = std::getenv( "ENGINE4HEROES_SHOT_SKILLS" ) == nullptr;
        drawTownScreen( output, panel, faction, terrain, name, nullptr, &art, Town::visibleBuildings( town.townBuilt ), &town, rows, {}, &materials, hovered,
                        static_cast<int64_t>( frame ) * 100 );
    }

    void renderBuyBuildingDialog( engine4heroes::Image & output, const std::string & faction, const uint64_t built,
                                  const std::array<int32_t, H4Map::MATERIAL_COUNT> & materials )
    {
        DialogView view;
        if ( !prepareDialog( view, faction, "buy_building", output.width(), output.height() ) )
            return;
        const int32_t factionIndex = Town::factionIndex( faction );
        Town::State state;
        state.faction = factionIndex;
        state.built = built;
        state.allowed = ~uint64_t{ 0 };
        drawBuyBuildingDialog( output, view, faction, loadPieces( "layers.town." + faction + ".thumbnails.h4d" ), buyCells( factionIndex, state, materials, true ),
                               materials, nullptr );
    }

    const char * townBackdropTerrain( const int32_t terrainType )
    {
        // Deliberately better than the original (user decision, 2026-09-24): cursed ground (15)
        // and scorched earth (16) show the volcanic backdrop. heroes4.exe (FUN_008AB0D0) gives them
        // grass like the other magic terrains - confirmed in the game - which does not fit them.
        static constexpr std::array<const char *, 19> backdrop{ "sand",     "grass",    "rough",        "swamp", "volcanic", "snow",  "sand",
                                                                "dirt",     "subterranean", "sand",  "volcanic", "snow",  "grass", "grass",
                                                                "grass",    "volcanic", "volcanic",     "grass", "grass" };
        return terrainType >= 0 && terrainType < static_cast<int32_t>( backdrop.size() ) ? backdrop[static_cast<size_t>( terrainType )] : "grass";
    }

    std::vector<std::string> townTerrains( const std::string & faction )
    {
        // Ask the archive rather than assuming every faction has all eight: a missing backdrop
        // would otherwise show as a black screen.
        const std::vector<std::string> available = Assets::listResources( "layers.town." + faction + "." );

        std::vector<std::string> result;
        for ( const char * terrain : allTownTerrains ) {
            const std::string resource = "layers.town." + faction + "." + terrain + ".h4d";
            if ( std::find( available.begin(), available.end(), resource ) != available.end() )
                result.emplace_back( terrain );
        }
        return result;
    }

    std::vector<std::string> townDialogActions()
    {
        std::vector<std::string> ids;
        for ( const TownAction & action : townActions )
            ids.emplace_back( action.id );
        for ( const DialogLink & link : dialogLinks )
            ids.emplace_back( link.target );
        return ids;
    }

    bool checkTownMoves()
    {
        const auto show = []( const TownArmy & army ) {
            std::string text;
            for ( const TownArmySlot & s : army )
                text += s.hero ? " [hero" + std::to_string( s.heroIndex ) + "]" : s.empty() ? " [ ]" : " [" + std::to_string( s.creature ) + "x" + std::to_string( s.count ) + "]";
            return text;
        };
        bool ok = true;
        const auto expect = [&ok, &show]( const char * what, const TownArmy & army, const std::string & wanted ) {
            const std::string got = show( army );
            std::cout << what << ":" << got << ( got == wanted ? "" : "   <-- expected" + wanted ) << std::endl;
            ok = ok && got == wanted;
        };
        const auto check = [&ok]( const char * what, const bool value ) {
            std::cout << what << ": " << ( value ? "yes" : "NO" ) << std::endl;
            ok = ok && value;
        };
        // Garrison: 10 of creature 5 in slot 0, 3 of creature 7 in slot 2. Army: hero 4 in slot 0,
        // 4 of creature 7 in slot 2, 6 of creature 9 in slot 3.
        TownArmy garrison{};
        garrison[0] = { false, 5, 10, -1 };
        garrison[2] = { false, 7, 3, -1 };
        TownArmy army{};
        army[0] = { true, -1, 0, 4 };
        army[2] = { false, 7, 4, -1 };
        army[3] = { false, 9, 6, -1 };
        // Up with heroes: the hero takes the first free slot (1: slot 0 holds the 5s), 7 merges, 9 keeps slot 3.
        TownArmy g = garrison, a = army;
        moveAll( a, g, true, false );
        expect( "up garrison", g, " [5x10] [hero4] [7x7] [9x6] [ ] [ ] [ ]" );
        expect( "up army", a, " [ ] [ ] [ ] [ ] [ ] [ ] [ ]" );
        // Up without heroes (not the town's owner): the hero stays.
        g = garrison, a = army;
        moveAll( a, g, false, false );
        expect( "up, hero stays", a, " [hero4] [ ] [ ] [ ] [ ] [ ] [ ]" );
        // The player's last army keeps its last stack.
        g = garrison, a = army;
        moveAll( a, g, true, true );
        expect( "last army keeps one", a, " [ ] [ ] [ ] [9x6] [ ] [ ] [ ]" );
        // Down: slot 0 is the hero's, so the 5s take the first free slot (1); the 7s merge.
        g = garrison, a = army;
        moveAll( g, a, true, false );
        expect( "down army", a, " [hero4] [5x10] [7x7] [9x6] [ ] [ ] [ ]" );
        // A row takes any number of heroes: a second one joins the first.
        TownArmy withHero = garrison;
        withHero[4] = { true, -1, 0, 8 };
        a = army;
        moveAll( withHero, a, true, false );
        expect( "second hero joins", a, " [hero4] [5x10] [7x7] [9x6] [hero8] [ ] [ ]" );
        // Drops: onto the same creature merges, onto another swaps; the hero into the garrison.
        g = garrison, a = army;
        dropStack( a, 2, g, 2, false, false );
        expect( "drop merge", g, " [5x10] [ ] [7x7] [ ] [ ] [ ] [ ]" );
        g = garrison, a = army;
        dropStack( a, 3, g, 0, false, false );
        expect( "drop swap garrison", g, " [9x6] [ ] [7x3] [ ] [ ] [ ] [ ]" );
        expect( "drop swap army", a, " [hero4] [ ] [7x4] [5x10] [ ] [ ] [ ]" );
        g = garrison, a = army;
        check( "hero dropped into the garrison", dropStack( a, 0, g, 1, false, false ) );
        expect( "  garrison", g, " [5x10] [hero4] [7x3] [ ] [ ] [ ] [ ]" );
        withHero = garrison;
        withHero[4] = { true, -1, 0, 8 };
        g = withHero, a = army;
        check( "hero dropped where a hero is", dropStack( a, 0, g, 1, false, false ) );
        expect( "  two heroes", g, " [5x10] [hero4] [7x3] [ ] [hero8] [ ] [ ]" );
        a = army;
        TownArmy lone{};
        lone[4] = { false, 9, 2, -1 };
        g = garrison;
        check( "last army's last stack refused", !dropStack( lone, 4, g, 1, false, true ) );
        g = garrison;
        dropStack( g, 0, g, 5, true, false );
        expect( "drop within garrison", g, " [ ] [ ] [7x3] [ ] [ ] [5x10] [ ]" );
        // The garrison keeps its hero through storeGarrison / garrisonArmy.
        H4Map::PlacedObject town;
        g = garrison;
        g[6] = { true, -1, 0, 3 };
        storeGarrison( town, g );
        expect( "stored garrison", garrisonArmy( town ), " [5x10] [ ] [7x3] [ ] [ ] [ ] [hero3]" );
        // ... and every hero in it, each in its own slot.
        g[1] = { true, -1, 0, 0 };
        storeGarrison( town, g );
        expect( "stored two heroes", garrisonArmy( town ), " [5x10] [hero0] [7x3] [ ] [ ] [ ] [hero3]" );
        return ok;
    }

    uint64_t sampleTownBuildings( const std::string & faction, const std::string & which )
    {
        const int32_t factionIndex = Town::factionIndex( faction );
        if ( which == "all" ) {
            uint64_t built = 0;
            for ( int32_t b = 0; b < Town::BUILDING_COUNT; ++b )
                if ( Town::factionHas( factionIndex, b ) || b == Town::PRISON || b == Town::GRAIL )
                    built |= Town::bit( b );
            // One dwelling of each pair at levels 2-4, as a real town can have.
            return built & ~( Town::bit( 0x0F ) | Town::bit( 0x11 ) | Town::bit( 0x13 ) );
        }
        if ( which == "start" || which.empty() ) {
            H4Map::PlacedObject town;
            town.name = std::string( "castle." ) + townName( faction );
            town.owner = 0;
            town.townBuilt = Town::bit( Town::FORT );
            uint32_t lcg = 1;
            Town::initializeTown( town, lcg );
            return town.townBuilt;
        }
        return std::strtoull( which.c_str(), nullptr, 16 );
    }

    bool renderTownDialog( engine4heroes::Image & output, const std::string & faction, const std::string & action )
    {
        if ( action == "learn_spells" || action == "learn_spells_2" || action == "learn_spells_page" ) {
            // The faction's town with every building (guild 5, both libraries), its guild rolled as at
            // game start; learn_spells_2 shows the second spread (levels 3-5), learn_spells_page the first
            // spell's page.
            H4Map::MapData map;
            map.gameSeed = 7;
            H4Map::PlacedObject town;
            town.name = std::string( "castle." ) + townName( faction );
            town.owner = 0;
            town.townCustomBuildings = true;
            town.townBuilt = sampleTownBuildings( faction, "all" );
            map.objects.push_back( town );
            Town::initializeTowns( map );
            // The page's hero list with two sample lines (no portraits).
            TownContext sample;
            sample.spellKnowers = []( const int32_t spell ) {
                const std::string name = Game::Spells::info( spell ).name;
                return std::vector<std::pair<int32_t, std::string>>{ { -1, "Sample Hero knows " + name + "." }, { -1, "Another Hero knows " + name + "." } };
            };
            runMageGuild( faction, map.objects.front(), &sample, &output, action == "learn_spells_2" ? 1 : action == "learn_spells_page" ? 2 : 0 );
            return true;
        }
        if ( action == "purchase_building" ) {
            renderBuyBuildingDialog( output, faction, sampleTownBuildings( faction, "start" ), { 20000, 30, 30, 10, 10, 10, 10 } );
            return true;
        }
        if ( action.rfind( "recruit_dialog", 0 ) == 0 || action == "castle_window" || action == "castle_window_one" ) {
            // The starting town of that faction with every building, its first week ready.
            H4Map::PlacedObject town;
            town.name = std::string( "castle." ) + townName( faction );
            town.owner = 0;
            town.townCustomBuildings = true;
            town.townBuilt = sampleTownBuildings( faction, "all" );
            if ( action == "castle_window_one" ) // the starting buildings and the first dwelling only
                town.townBuilt = sampleTownBuildings( faction, "start" ) | Town::bit( Town::DWELLING_FIRST );
            uint32_t lcg = 1;
            Town::initializeTown( town, lcg );
            const Town::Materials owned{ 20000, 30, 30, 10, 10, 10, 10 };
            DialogView view;
            if ( action == "castle_window" || action == "castle_window_one" ) {
                if ( !prepareDialog( view, faction, "castle_screen", output.width(), output.height() ) )
                    return false;
                drawCastleWindow( output, view, faction, town, owned, nullptr );
                return true;
            }
            if ( !prepareDialog( view, faction, "recruit", output.width(), output.height() ) )
                return false;
            // "recruit_dialog<n>": dwelling n (0..7, two a level); plain "recruit_dialog" is 2.
            const int32_t building = Town::DWELLING_FIRST + ( action.size() > 14 ? std::atoi( action.c_str() + 14 ) : 2 );
            const Town::CreatureInfo * creature = Town::dwellingCreatureInfo( Town::factionIndex( faction ), building );
            if ( creature == nullptr )
                return false;
            Slider slider;
            if ( const Piece * bar = findPiece( view.layout.pieces, "scrollbar" ) )
                slider.bar = { bar->sprite.x() + view.offsetX, bar->sprite.y() + view.offsetY, bar->sprite.width(), bar->sprite.height() };
            slider.maximum = Town::maxRecruit( town, building, owned );
            slider.minimum = std::min( 1, slider.maximum );
            slider.greyEnds = false;
            slider.value = slider.maximum;
            const Game::CreatureBoxPainter figures = Game::creaturePreviewPainterOn( creature->id, output );
            drawRecruitDialog( output, view, *creature, Town::available( town, building ), slider.value, Town::unitCost( *creature ), owned, slider, nullptr, &figures );
            return true;
        }
        if ( action == "building_detail" ) {
            // A level-3 dwelling's page for a town with its starting buildings: missing
            // prerequisites and a cost in several materials.
            DialogView view;
            if ( !prepareDialog( view, faction, "buy_building_detail", output.width(), output.height() ) )
                return false;
            const int32_t factionIndex = Town::factionIndex( faction );
            Town::State state{ factionIndex, sampleTownBuildings( faction, "start" ), ~uint64_t{ 0 }, false };
            const Materials owned{ 20000, 30, 30, 10, 10, 10, 10 };
            const bool canBuy = Town::buildState( state, 0x11, owned, true ) == Town::BuildState::CanBuild;
            drawBuildingDetail( output, view, loadPieces( "layers.town." + faction + ".thumbnails.h4d" ), factionIndex, 0x11,
                                buildingDetailText( factionIndex, state, 0x11, owned, true ), canBuy, nullptr );
            return true;
        }
        const TownAction * known = findAction( action );
        DialogView view;
        if ( !prepareDialog( view, faction, known != nullptr ? known->dialog : action, output.width(), output.height() ) )
            return false;
        drawLayout( view.layout, output, view.offsetX, view.offsetY, nullptr );
        return true;
    }

    int32_t showRecruitDialog( const int32_t creatureId, const int32_t available, std::array<int32_t, H4Map::MATERIAL_COUNT> & owned, const int32_t discount )
    {
        const Town::CreatureInfo * creature = Town::creatureInfoById( creatureId );
        if ( creature == nullptr || available <= 0 )
            return 0;
        // The most the materials pay for, of those ready.
        const Town::Materials unit = Town::unitCost( *creature, discount );
        int32_t most = available;
        for ( size_t m = 0; m < unit.size(); ++m )
            if ( unit[m] > 0 )
                most = std::min( most, owned[m] / unit[m] );
        const int32_t count = runRecruitCount( *creature, available, most, unit, owned );
        if ( count <= 0 )
            return 0;
        // FUN_0043DEE0: the cost of one times the number bought (FUN_007E3DA0).
        for ( size_t m = 0; m < unit.size(); ++m )
            owned[m] -= unit[m] * count;
        return count;
    }

    // The Undead Transformer (heroes4.exe t_skeleton_transformer_window, FUN_008B8560 -> FUN_0084BAB0;
    // layers.dialog.skeleton_transformer; TOWN_SCREEN.md): the garrison's rings at Garrison_Rings
    // (style 0 alone, 1 over the army at the gate in style 2 one top piece lower; Background.Killer over
    // the second row's place without one). A stack can be picked (lit) unless it is a hero, undead,
    // mechanical or elemental, or not the viewer's (FUN_0084AC40: grey). Select All picks every one that
    // can be (FUN_0084CF30); Transform to Undead (FUN_0084CE80 -> FUN_0084CA70) turns each picked stack
    // into skeletons (level 1-2), ghosts (3) or vampires (4) - black and faerie dragons into bone
    // dragons - as many as its experience value buys (count x experience / the new creature's, at most
    // the count), keeping its pack, and greys it, with the old creature's death sound; when that is
    // none the text reads skeleton_transformer_transform_denied.misc. ðŸŸ¡ The stack's experience total
    // (its vtable +0x2C) is read as count x the creature's experience value.
    bool savedObjectDialogPreview( engine4heroes::Image & display, const engine4heroes::Image & under );

    int32_t recruitFromCreaturePortal( H4Map::PlacedObject & town, std::array<int32_t, H4Map::MATERIAL_COUNT> & owned )
    {
        return runRecruitDialog( "", { &town, &owned, true }, Town::CREATURE_PORTAL );
    }

    // The caravan hub (heroes4.exe t_dialog_caravan_initial, ctor FUN_00693A90, layers.dialog.caravan_initial;
    // TOWN_SCREEN.md "Caravans"): caravan_initial.title over caravan_initial.text, the Create / View /
    // Arrived buttons over caravan_initial.create_text / view_text / arrived_text ("Manage Arrivals"), and Close.
    // Returns what the caravan building's handler FUN_008BC390 acts on: 1 Create, 2 View, 3 Manage Arrivals,
    // 0 closed.
    int32_t showCaravanHub( const std::string & faction )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "caravan_initial", display.width(), display.height() ) )
            return 0;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                               [&view]( const size_t i ) {
                                                   const std::string & name = view.layout.pieces[i].name;
                                                   return name == "title" || name == "text" || name.find( "_text" ) != std::string::npos;
                                               } ),
                               view.layout.art.end() );
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( Town::stringsText( "caravan_initial.title" ), *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( Town::stringsText( "caravan_initial.text" ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            for ( const auto & [piece, key] : { std::pair<const char *, const char *>{ "create_text", "caravan_initial.create_text" },
                                                { "view_text", "caravan_initial.view_text" },
                                                { "arrived_text", "caravan_initial.arrived_text" } } )
                if ( const auto area = areaOf( piece ) )
                    drawCentred( Town::stringsText( key ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            display.render();
        };
        redraw();
        if ( Game::savedObjectDialogPreview( display, under ) )
            return 0;
        int32_t chosen = 0;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) && chosen == 0 ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            bool closed = false;
            for ( const Button & b : view.layout.buttons ) {
                if ( !clickSound( events, buttonArea( b ) ) )
                    continue;
                if ( b.name == "create" )
                    chosen = 1;
                else if ( b.name == "view" )
                    chosen = 2;
                else if ( b.name == "arrived" )
                    chosen = 3;
                else if ( closes( b.name ) )
                    closed = true;
            }
            if ( closed )
                break;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return chosen;
    }

    // Create Caravan (heroes4.exe t_dialog_caravan_creation, ctor FUN_00688220, layers.dialog.caravan_create;
    // TOWN_SCREEN.md 9, TOWN_UI_PLAN.md B11a). Two lists (FUN_00688220): list 0 the places a caravan can come
    // from to this town - the player's other towns with a caravan, then their map dwellings - and list 1 the
    // places it can go to from here - the other towns with a caravan. To_Town (FUN_0068DE30) shows list 0
    // ("to this town"), From_Town (FUN_0068CFD0) list 1; the dialog opens on list 0 unless it is empty
    // (FUN_00690E20 -> FUN_0068E7D0), and with both empty it is caravan.no_other_locations. Target_Town_* is
    // always this town. The troops: from here (list 1) the garrison and the army at the gate (the Double rows
    // and Move_To_Caravan_Double_1 / _2), or the garrison alone (Single, Move_To_Caravan_Single); from a town
    // of list 0 that town's garrison; a dwelling of list 0 shows the buy part instead (Buy_Portrait, Buy_Text,
    // Buy - FUN_0068C8D0 sends at once). Move_Back takes caravan stacks back to the garrison (then the gate
    // army). Transport (FUN_0068DB10 -> FUN_0068E5B0) sends a caravan that holds troops and stays open; OK
    // (FUN_0068DA50) sends it and closes; Cancel (FUN_0068CF20) asks caravan.cancel_without_sending_text when
    // it holds troops and puts them back; another place or list asks caravan.change_without_sending_text
    // first (FUN_0068EB80). The split buttons (FUN_0068DC60) toggle split mode on the rows. The text scroll:
    // caravan.reachable_*_text, or caravan.no_owned_troops for an origin without troops (FUN_0068F1F0).
    // 🟡 Engine: a click picks a stack and a click on another slot moves it there (split mode: part of it) -
    // no dragging yet; the arrows move the picked stack, else the whole row. Heroes ride along
    // (TOWN_UI_PLAN.md B11e). The troops leave their rows only when the caravan is sent, so putting them
    // back never fails.
    void showCaravanCreate( const std::string & faction, const std::string & townName, const TownContext & context )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        std::array<std::vector<CaravanSource>, 2> lists{ context.caravanSources ? context.caravanSources() : std::vector<CaravanSource>{},
                                                         context.caravanDestinations ? context.caravanDestinations() : std::vector<CaravanSource>{} };
        if ( lists[0].empty() && lists[1].empty() ) {
            showInformationMessage( Town::stringsText( "caravan.no_other_locations" ) );
            return;
        }
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "caravan_create", display.width(), display.height() ) )
            return;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto drawPiece = [&]( const std::string & name ) {
            if ( const Piece * piece = findPiece( view.layout.pieces, name ) )
                engine4heroes::Blit( piece->sprite, display, piece->sprite.x() + view.offsetX, piece->sprite.y() + view.offsetY );
        };
        const auto replaceAll = []( std::string text, const std::string & token, const std::string & value ) {
            for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                text.replace( at, token.size(), value );
            return text;
        };
        // Drawn here by mode, or not at all (the markers): everything but the background.
        const auto own = []( const std::string & name ) {
            static const std::array<const char *, 18> prefixes{ "location", "garrison", "caravan", "double", "single", "move_",   "transport",
                                                               "pressed",  "text",     "buy",     "from_town", "to_town", "target", "title",
                                                               "split",    "mini_mini_map", "ok_button", "cancel_button" };
            for ( const char * prefix : prefixes )
                if ( name.rfind( prefix, 0 ) == 0 )
                    return true;
            return false;
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        // OK, Cancel and Buy stay with drawLayout; the toggles, arrows, Transport and split are drawn below.
        std::optional<Button> splitDouble, splitSingle;
        for ( const Button & b : view.layout.buttons ) {
            if ( b.name == "double_split_button" )
                splitDouble = b;
            else if ( b.name == "single_split_button" )
                splitSingle = b;
        }
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(),
                                                   []( const Button & b ) { return b.name != "ok_button" && b.name != "cancel_button" && b.name != "buy_button"; } ),
                                   view.layout.buttons.end() );
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        // A button of the dialog's own art ("<name>_released / _highlighted / _pressed / _disabled").
        const auto stateArea = [&]( const std::string & name ) { return areaOf( name + "_released" ).value_or( engine4heroes::Rect{ -1, -1, 0, 0 } ); };
        const auto drawState = [&]( const std::string & name, const bool enabled, const bool down ) {
            const engine4heroes::Rect area = stateArea( name );
            const bool held = enabled && events.isMouseLeftButtonPressedAndHeldInArea( area );
            const char * look = !enabled ? "_disabled" : down || held ? "_pressed" : events.isMouseCursorPosInArea( area ) ? "_highlighted" : "_released";
            const Piece * piece = findPiece( view.layout.pieces, name + look );
            if ( piece == nullptr )
                piece = findPiece( view.layout.pieces, name + "_released" );
            if ( piece != nullptr )
                engine4heroes::Blit( piece->sprite, display, piece->sprite.x() + view.offsetX, piece->sprite.y() + view.offsetY );
        };

        // The four location places: Location_N's offset from Location_1 moves the template pieces.
        const Piece * first = findPiece( view.layout.pieces, "location_1" );
        std::vector<engine4heroes::Point> placeOffsets;
        for ( int32_t i = 1; i <= 4 && first != nullptr; ++i )
            if ( const Piece * place = findPiece( view.layout.pieces, "location_" + std::to_string( i ) ) )
                placeOffsets.push_back( { place->sprite.x() - first->sprite.x(), place->sprite.y() - first->sprite.y() } );
        const auto movedArea = [&]( const std::string & name, const engine4heroes::Point & offset ) -> std::optional<engine4heroes::Rect> {
            auto area = areaOf( name );
            if ( area ) {
                area->x += offset.x;
                area->y += offset.y;
            }
            return area;
        };
        const auto drawMoved = [&]( const std::string & name, const engine4heroes::Point & offset ) {
            if ( const Piece * piece = findPiece( view.layout.pieces, name ) )
                engine4heroes::Blit( piece->sprite, display, piece->sprite.x() + view.offsetX + offset.x, piece->sprite.y() + view.offsetY + offset.y );
        };
        const int32_t visible = static_cast<int32_t>( placeOffsets.size() );
        const std::optional<engine4heroes::Rect> listArea = [&]() -> std::optional<engine4heroes::Rect> {
            const auto top = areaOf( "location_1" );
            const auto bottom = areaOf( "location_" + std::to_string( visible ) );
            if ( !top || !bottom )
                return std::nullopt;
            return engine4heroes::Rect{ top->x, top->y, top->width, bottom->y + bottom->height - top->y };
        }();

        // The state: the list shown (0 to this town, 1 from it), each list's chosen place and scroll position,
        // the caravan being put together and the rows it is taken from (copies, written back when it leaves).
        int32_t mode = lists[0].empty() ? 1 : 0;
        std::array<int32_t, 2> selected{ 0, 0 };
        std::array<int32_t, 2> offsets{ 0, 0 };
        Game::ScrollInput scrollInput; // the location list's scrollbar (heroes4.exe t_scrollbar)
        TownArmy caravan{};
        std::array<TownArmy, 2> rows{};
        bool twoRows = false;
        int32_t pickedRow = -1; // 0 / 1 the origin's rows, 2 the caravan
        int32_t pickedSlot = -1;
        bool splitMode = false;
        const auto chosen = [&]() -> const CaravanSource & { return lists[static_cast<size_t>( mode )][static_cast<size_t>( selected[static_cast<size_t>( mode )] )]; };
        const auto dwellingChosen = [&]() { return mode == 0 && !chosen().town; };
        // The origin's troops: this town's garrison (and the army at its gate) when sending from here, else the
        // chosen town's garrison.
        const auto originTown = [&]() -> H4Map::PlacedObject * { return mode == 1 ? context.town : chosen().place; };
        const auto loadRows = [&]() {
            caravan = {};
            rows = {};
            pickedRow = pickedSlot = -1;
            twoRows = false;
            if ( dwellingChosen() )
                return;
            if ( H4Map::PlacedObject * town = originTown() )
                rows[0] = garrisonArmy( *town );
            if ( mode == 1 && context.visitors != nullptr && context.visitorsOwned && stackCount( *context.visitors ) > 0 ) {
                rows[1] = *context.visitors;
                twoRows = true;
            }
        };
        loadRows();
        const auto maximumOffset = [&]() { return std::max( 0, static_cast<int32_t>( lists[static_cast<size_t>( mode )].size() ) - visible ); };
        const auto daysText = [&]( const int32_t days ) {
            return std::to_string( days ) + " " + Town::stringsText( days == 1 ? "caravan_view.day_subtext" : "caravan_view.days_subtext" );
        };
        const auto buyText = [&]( const CaravanSource & source ) {
            const Town::CreatureInfo * creature = Town::creatureInfoById( source.creature );
            const std::string singular = creature != nullptr ? creature->name : std::string();
            const std::string plural = creature != nullptr ? creature->plural : std::string();
            const char * kind = source.ready <= 0 ? "none" : source.ready == 1 ? "one" : "multiple";
            // FUN_0068F1F0: the route picks the ending - the days, or no known route / blocked by the enemy.
            const std::string ending = source.route == 2 ? "_permenantly_blocked" : source.route == 1 ? "_blocked_by_enemy" : source.days == 1 ? "_1_day" : "_multiple_days";
            std::string text = Town::stringsText( std::string( "caravan.buy_" ) + kind + ending );
            text = replaceAll( text, "%creature_name", plural );
            text = replaceAll( text, "%the_creatures", "1 " + singular );
            text = replaceAll( text, "%creatures", std::to_string( source.ready ) + " " + plural );
            text = replaceAll( text, "%origin", source.name );
            text = replaceAll( text, "%destination", townName );
            return replaceAll( text, "%days", std::to_string( source.days ) );
        };
        // Troops a caravan can take: every stack, heroes too (they ride along, TOWN_UI_PLAN.md B11e).
        const auto creatureStacks = []( const TownArmy & army ) { return stackCount( army ); };
        // The text scroll (FUN_0068F1F0): no known route, blocked by the enemy, the origin without troops, or
        // what the caravan would do. 🟡 The order of the first three is not traced.
        const auto statusText = [&]() {
            const CaravanSource & place = chosen();
            const char * key = place.route == 2                                                                                   ? "caravan.permenantly_blocked_text"
                               : place.route == 1                                                                                 ? "caravan.blocked_by_enemy_text"
                               : creatureStacks( rows[0] ) + creatureStacks( rows[1] ) + creatureStacks( caravan ) == 0 ? "caravan.no_owned_troops"
                               : place.days == 1                                                                                  ? "caravan.reachable_1_day_text"
                                                                                                                                  : "caravan.reachable_multiple_days_text";
            std::string text = Town::stringsText( key );
            text = replaceAll( text, "%origin", mode == 1 ? townName : place.name );
            text = replaceAll( text, "%destination", mode == 1 ? place.name : townName );
            return replaceAll( text, "%days", std::to_string( place.days ) );
        };
        // A place's picture or mini-map, centred in its box.
        const auto drawCentredSprite = [&]( const engine4heroes::Sprite & sprite, const engine4heroes::Rect & area ) {
            if ( !sprite.empty() )
                engine4heroes::Blit( sprite, display, area.x + ( area.width - sprite.width() ) / 2, area.y + ( area.height - sprite.height() ) / 2 );
        };
        const CaravanSource target = context.caravanTarget ? context.caravanTarget() : CaravanSource{ townName };
        // The dialog's Background, for the caption plates painted into it.
        const Piece * background = findPiece( view.layout.pieces, "background" );

        // The rows (creature-array windows as the town panel's, layers.town.creature_rings): the origin's at
        // Double_Ring_Background (garrison style 1 over the gate army style 2) or Single_Ring_Background (style 0),
        // the caravan's (style 0) on Caravan_Ring_Background, each row centred in its background's height.
        const RingArt & ringArt = townRingArt();
        const Piece * topPiece = ringArt.find( "top_left" );
        const Piece * leftPiece = ringArt.find( "left" );
        const auto rowOrigin = [&]( const std::string & backgroundName, const int32_t rowsHeight ) {
            const auto box = areaOf( backgroundName );
            if ( !box )
                return engine4heroes::Point{ -1000, -1000 };
            return engine4heroes::Point{ box->x, box->y + ( box->height - rowsHeight ) / 2 };
        };
        const int32_t topHeight = topPiece != nullptr ? topPiece->sprite.height() : 72;
        const int32_t singleHeight = leftPiece != nullptr ? leftPiece->sprite.height() : 77;
        // Each row's style, origin and portrait places (index 0 / 1 the origin's rows, 2 the caravan's).
        const auto rowLayout = [&]( const int32_t row ) -> std::pair<int32_t, engine4heroes::Point> {
            if ( row == 2 )
                return { 0, rowOrigin( "caravan_ring_background", singleHeight ) };
            if ( !twoRows )
                return { 0, rowOrigin( "single_ring_background", singleHeight ) };
            const engine4heroes::Point top = rowOrigin( "double_ring_background", topHeight * 2 );
            return row == 0 ? std::pair<int32_t, engine4heroes::Point>{ 1, top } : std::pair<int32_t, engine4heroes::Point>{ 2, { top.x, top.y + topHeight } };
        };
        const auto portraitsOf = [&]( const int32_t row ) {
            engine4heroes::Image scratch( 1, 1 );
            const auto [style, origin] = rowLayout( row );
            return drawRingRow( scratch, style, origin, false );
        };
        const auto armyOf = [&]( const int32_t row ) -> TownArmy & { return row == 2 ? caravan : rows[static_cast<size_t>( row )]; };
        const auto rowShown = [&]( const int32_t row ) { return !dwellingChosen() && ( row != 1 || twoRows ); };
        // The arrows: into the caravan from the garrison (Double_1 / Single) and the gate army (Double_2), back.
        const auto arrowName = [&]( const int32_t row ) -> std::string {
            if ( row == 2 )
                return "move_back";
            return twoRows ? ( row == 0 ? "move_to_caravan_double_1" : "move_to_caravan_double_2" ) : "move_to_caravan_single";
        };
        // A row keeps a stack the gate army needs: the player's last army on the map keeps one.
        const auto mustKeep = [&]( const int32_t row ) { return row == 1 && context.visitorsMustRemain; };
        // Moves stack `slot` of row `from` (all of the row's creature stacks with -1) into row `to`: onto the same
        // creature, else into the same slot when empty, else the first empty one. A hero only into an empty slot (heroes ride along, TOWN_UI_PLAN.md B11e).
        const auto moveStacks = [&]( const int32_t from, const int32_t slot, const int32_t to ) {
            bool moved = false;
            for ( size_t i = 0; i < 7; ++i ) {
                if ( slot >= 0 && static_cast<size_t>( slot ) != i )
                    continue;
                TownArmySlot & stack = armyOf( from )[i];
                if ( stack.empty() || ( mustKeep( from ) && stackCount( armyOf( from ) ) <= 1 ) )
                    continue;
                TownArmy & into = armyOf( to );
                size_t place = into.size();
                for ( size_t j = 0; j < into.size() && place == into.size(); ++j )
                    if ( !into[j].empty() && accepts( into[j], stack ) )
                        place = j;
                if ( place == into.size() && into[i].empty() )
                    place = i;
                for ( size_t j = 0; j < into.size() && place == into.size(); ++j )
                    if ( into[j].empty() )
                        place = j;
                if ( place < into.size() ) {
                    putInto( into[place], stack );
                    moved = true;
                }
            }
            return moved;
        };
        // Move_Back: into the garrison, what does not fit into the gate army.
        const auto moveBack = [&]( const int32_t slot ) {
            bool moved = moveStacks( 2, slot, 0 );
            if ( twoRows )
                moved = moveStacks( 2, slot, 1 ) || moved;
            return moved;
        };
        const auto arrowEnabled = [&]( const int32_t row ) {
            if ( row == 2 )
                return creatureStacks( caravan ) > 0;
            if ( mustKeep( row ) && stackCount( rows[1] ) <= 1 )
                return false;
            return creatureStacks( armyOf( row ) ) > 0;
        };
        // Sends the caravan (FUN_0068E5B0): the rows written back without its troops, then it leaves.
        const auto send = [&]() {
            // FUN_0068E5B0 sends only over an open route; otherwise the troops stay in the caravan row.
            if ( creatureStacks( caravan ) == 0 || !context.sendTroops || chosen().route != 0 )
                return false;
            if ( H4Map::PlacedObject * town = originTown() )
                storeGarrison( *town, rows[0] );
            if ( twoRows && context.visitors != nullptr )
                *context.visitors = rows[1];
            context.sendTroops( mode == 0, static_cast<size_t>( selected[static_cast<size_t>( mode )] ), caravan );
            caravan = {};
            loadRows();
            return true;
        };
        // Leaving the caravan as it is (another place, the other list, Cancel): with troops in it, the question,
        // then they go back (FUN_0068EB80 / FUN_0068CF20).
        const auto letGo = [&]( const char * question ) {
            if ( creatureStacks( caravan ) == 0 )
                return true;
            return askAdventureQuestion( "", Town::stringsText( question ) );
        };

        // The location list's scrollbar (the layout's Scrollbar, layers.control.vertical_scroll): Up and Down
        // (Pressed while held), the Background repeated between them, the Thumb along it - dragged, or the
        // track clicked to page.
        static const std::vector<Piece> scrollArt = loadPieces( "layers.control.vertical_scroll.h4d" );
        const Piece * upReleased = findPiece( scrollArt, "up_released" );
        const Piece * upPressed = findPiece( scrollArt, "up_pressed" );
        const Piece * downReleased = findPiece( scrollArt, "down_released" );
        const Piece * downPressed = findPiece( scrollArt, "down_pressed" );
        const Piece * track = findPiece( scrollArt, "background" );
        const Piece * thumb = findPiece( scrollArt, "thumb" );
        const std::optional<engine4heroes::Rect> scrollBox = areaOf( "scrollbar" );
        const bool scrollable = scrollBox && upReleased != nullptr && downReleased != nullptr && track != nullptr && thumb != nullptr;
        const int32_t scrollX = scrollable ? scrollBox->x + ( scrollBox->width - upReleased->sprite.width() ) / 2 : 0;
        const engine4heroes::Rect upArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y, upReleased->sprite.width(), upReleased->sprite.height() } : engine4heroes::Rect{ -1, -1, 0, 0 };
        const engine4heroes::Rect downArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y + scrollBox->height - downReleased->sprite.height(), downReleased->sprite.width(),
                                                                                downReleased->sprite.height() }
                                                        : engine4heroes::Rect{ -1, -1, 0, 0 };
        const int32_t trackTop = upArea.y + upArea.height;
        const int32_t trackBottom = downArea.y;
        const int32_t thumbTravel = scrollable ? std::max( 0, trackBottom - trackTop - thumb->sprite.height() ) : 0;
        const auto currentOffset = [&]() -> int32_t & { return offsets[static_cast<size_t>( mode )]; };
        const auto thumbY = [&]() { return trackTop + ( maximumOffset() > 0 ? currentOffset() * thumbTravel / maximumOffset() : 0 ); };
        const auto drawScrollbar = [&]() {
            if ( !scrollable || maximumOffset() <= 0 )
                return;
            for ( int32_t y = trackTop; y < trackBottom; y += track->sprite.height() )
                engine4heroes::Blit( track->sprite, 0, 0, display, scrollX, y, track->sprite.width(), std::min( track->sprite.height(), trackBottom - y ) );
            const bool upHeld = events.isMouseLeftButtonPressedAndHeldInArea( upArea ) && currentOffset() > 0;
            const bool downHeld = events.isMouseLeftButtonPressedAndHeldInArea( downArea ) && currentOffset() < maximumOffset();
            engine4heroes::Blit( ( upHeld && upPressed != nullptr ? upPressed : upReleased )->sprite, display, upArea.x, upArea.y );
            engine4heroes::Blit( ( downHeld && downPressed != nullptr ? downPressed : downReleased )->sprite, display, downArea.x, downArea.y );
            engine4heroes::Blit( thumb->sprite, display, scrollX + thumb->sprite.x(), thumbY() );
        };
        static const std::vector<Piece> splitArt = loadPieces( "layers.button.split.h4d" );
        static const std::vector<Piece> splitSingleArt = loadPieces( "layers.button.split_single.h4d" );
        const auto splitButton = [&]() -> std::optional<engine4heroes::Rect> {
            const std::optional<Button> & b = twoRows ? splitDouble : splitSingle;
            if ( !b )
                return std::nullopt;
            return buttonArea( *b );
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            const bool dwelling = dwellingChosen();
            const CaravanSource & place = chosen();
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events, dwelling ? std::string() : std::string( "buy_button" ),
                        dwelling && place.ready <= 0 ? std::string( "buy_button" ) : std::string() );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( Town::stringsText( "caravan.title" ), *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            // The toggles: the list shown keeps its button down (FUN_005A1360).
            drawState( "from_town", true, mode == 1 );
            drawState( "to_town", true, mode == 0 );
            if ( const auto area = areaOf( "from_town_text" ) )
                drawCentred( Town::stringsText( "caravan.from_town_text" ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "to_town_text" ) )
                drawCentred( Town::stringsText( "caravan.to_town_text" ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            // This town.
            drawPiece( "target_town_frame" );
            if ( const auto area = areaOf( "target_town_name" ) )
                drawCentred( townName, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "target_town_picture" ) )
                drawCentredSprite( target.picture, *area );
            if ( const auto area = areaOf( "target_town_map" ) )
                drawCentredSprite( target.map, *area );
            // The locations.
            const std::vector<CaravanSource> & list = lists[static_cast<size_t>( mode )];
            for ( int32_t i = 0; i < visible; ++i ) {
                const int32_t index = currentOffset() + i;
                if ( index >= static_cast<int32_t>( list.size() ) )
                    break;
                const CaravanSource & source = list[static_cast<size_t>( index )];
                const engine4heroes::Point & at = placeOffsets[static_cast<size_t>( i )];
                drawMoved( "location_1_name_background", at );
                if ( const auto area = movedArea( "location_1_name", at ) )
                    drawCentred( source.route != 0 ? replaceAll( Town::stringsText( "caravan.unreachable_location_title" ), "%name", source.name )
                                                   : replaceAll( replaceAll( Town::stringsText( "caravan.location_title" ), "%name", source.name ), "%days", daysText( source.days ) ),
                                 *area,
                                 engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                if ( const auto area = movedArea( "location_1_picture", at ) )
                    drawCentredSprite( source.picture, *area );
                if ( const auto area = movedArea( "location_1_map", at ) )
                    drawCentredSprite( source.map, *area );
                drawMoved( index == selected[static_cast<size_t>( mode )] ? "location_1_frame_highlighted" : "location_1_frame", at );
            }
            drawScrollbar();
            if ( dwelling ) {
                // The dwelling: its creature in its ring, what it offers, Buy. Beside the ring, on copies of the
                // caption plates painted into the Background (88x34 at 350,70), what it has ready and how long its
                // caravan takes (engine addition, user request 2026-10-03).
                drawPiece( "buy_text_scroll" );
                if ( const auto area = areaOf( "buy_text" ) )
                    drawCentred( buyText( place ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                if ( const auto area = areaOf( "buy_portrait" ) ) {
                    const Game::MessagePicture ring = creatureRingPicture( Town::creatureInfoById( place.creature ), {} );
                    const int32_t x = area->x + ( area->width - ring.width ) / 2;
                    const int32_t y = area->y + ( area->height - ring.height ) / 2;
                    for ( const auto & [image, at] : ring.layers )
                        if ( image != nullptr )
                            engine4heroes::Blit( *image, display, x + at.x, y + at.y );
                    if ( background != nullptr ) {
                        const engine4heroes::Sprite & art = background->sprite;
                        const int32_t plateY = area->y + ( area->height - 34 ) / 2;
                        const std::array<std::pair<int32_t, std::string>, 2> plates{
                            { { area->x - 8 - 88, "Ready: " + std::to_string( place.ready ) }, { area->x + area->width + 8, place.route == 2 ? std::string( "No route" ) : place.route == 1 ? std::string( "Blocked" ) : daysText( place.days ) } } };
                        for ( const auto & [plateX, caption] : plates ) {
                            engine4heroes::Blit( art, 350, 70, display, plateX, plateY, 88, 34 );
                            drawCentred( caption, { plateX + 10, plateY + 6, 68, 22 }, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                        }
                    }
                }
                display.render();
                return;
            }
            // A town: the status, the origin's rows over the caravan's, the arrows, split and Transport.
            drawPiece( "text scroll" );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( statusText(), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            drawPiece( "garrison_text_background" );
            if ( const auto area = areaOf( "garrison_text" ) )
                drawCentred( Town::stringsText( "caravan.garrison_title" ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            drawPiece( twoRows ? "double_ring_background" : "single_ring_background" );
            drawPiece( "caravan_ring_background" );
            drawPiece( "caravan_text_background" );
            if ( const auto area = areaOf( "caravan_text" ) )
                drawCentred( Town::stringsText( "caravan.new_caravan_title" ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            // The gate army's row under the garrison's first (the garrison's rings overlap it from above).
            for ( const int32_t row : { 1, 0, 2 } ) {
                if ( !rowShown( row ) )
                    continue;
                const auto [style, origin] = rowLayout( row );
                const std::array<engine4heroes::Rect, 7> portraits = drawRingRow( display, style, origin, true, pickedRow == row ? pickedSlot : -1 );
                for ( size_t i = 0; i < portraits.size(); ++i )
                    if ( !armyOf( row )[i].empty() )
                        drawStack( display, armyOf( row )[i], portraits[i], &context.heroPortrait );
            }
            for ( const int32_t row : { 0, 1, 2 } )
                if ( rowShown( row ) )
                    drawState( arrowName( row ), arrowEnabled( row ), false );
            drawState( "transport", creatureStacks( caravan ) > 0, false );
            if ( const auto area = splitButton() ) {
                const std::vector<Piece> & art = twoRows ? splitArt : splitSingleArt;
                const Piece * look = findPiece( art, splitMode ? "pressed" : events.isMouseCursorPosInArea( *area ) ? "highlighted" : "released" );
                if ( look == nullptr )
                    look = findPiece( art, "released" );
                if ( look != nullptr )
                    engine4heroes::Blit( look->sprite, display, area->x + look->sprite.x(), area->y + look->sprite.y() );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        // The slot under the pointer: (row, slot), or (-1, -1).
        const auto slotUnder = [&]( const engine4heroes::Point & mouse ) -> std::pair<int32_t, int32_t> {
            for ( const int32_t row : { 0, 1, 2 } ) {
                if ( !rowShown( row ) )
                    continue;
                const std::array<engine4heroes::Rect, 7> portraits = portraitsOf( row );
                for ( size_t i = 0; i < portraits.size(); ++i ) {
                    const engine4heroes::Rect & r = portraits[i];
                    if ( mouse.x >= r.x && mouse.x < r.x + r.width && mouse.y >= r.y && mouse.y < r.y + r.height )
                        return { row, static_cast<int32_t>( i ) };
                }
            }
            return { -1, -1 };
        };
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            bool changed = false;
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                if ( letGo( "caravan.cancel_without_sending_text" ) )
                    break;
                changed = true;
            }
            bool closed = false;
            for ( const Button & b : view.layout.buttons ) {
                if ( b.name == "buy_button" ) {
                    if ( !dwellingChosen() )
                        continue;
                    const CaravanSource place = chosen();
                    // FUN_0068C8D0 buys only over an open route (FUN_0068DEE0 answering 0).
                    if ( place.ready <= 0 || place.route != 0 || context.materials == nullptr || !clickSound( events, buttonArea( b ) ) )
                        continue;
                    // FUN_0068C8D0: bought, the caravan leaves at once (caravan.dwelling_caravan_sent_*).
                    const int32_t bought = showRecruitDialog( place.creature, place.ready, *context.materials );
                    if ( bought > 0 && context.sendCaravan ) {
                        context.sendCaravan( static_cast<size_t>( selected[0] ), bought );
                        const std::string sent = Town::stringsText( place.days == 1 ? "caravan.dwelling_caravan_sent_1_day" : "caravan.dwelling_caravan_sent_multiple_days" );
                        showInformationMessage( replaceAll( replaceAll( sent, "%destination", townName ), "%days", std::to_string( place.days ) ) );
                        lists[0] = context.caravanSources();
                        selected[0] = std::min( selected[0], static_cast<int32_t>( lists[0].size() ) - 1 );
                    }
                    changed = true;
                    continue;
                }
                if ( !clickSound( events, buttonArea( b ) ) )
                    continue;
                if ( b.name == "ok_button" ) {
                    send();
                    closed = true;
                }
                else if ( letGo( "caravan.cancel_without_sending_text" ) )
                    closed = true;
                changed = true;
            }
            if ( closed )
                break;
            // The toggles: To_Town shows list 0, From_Town list 1 - with a list to show.
            for ( const auto & [name, list] : { std::pair<const char *, int32_t>{ "to_town", 0 }, { "from_town", 1 } } )
                if ( mode != list && !lists[static_cast<size_t>( list )].empty() && clickSound( events, stateArea( name ) ) && letGo( "caravan.change_without_sending_text" ) ) {
                    mode = list;
                    loadRows();
                    changed = true;
                }
            // A place picked.
            const std::vector<CaravanSource> & list = lists[static_cast<size_t>( mode )];
            for ( int32_t i = 0; i < visible; ++i ) {
                const int32_t index = currentOffset() + i;
                if ( index >= static_cast<int32_t>( list.size() ) )
                    break;
                const auto place = movedArea( "location_1", placeOffsets[static_cast<size_t>( i )] );
                if ( place && index != selected[static_cast<size_t>( mode )] && events.MouseClickLeft( *place ) && letGo( "caravan.change_without_sending_text" ) ) {
                    selected[static_cast<size_t>( mode )] = index;
                    loadRows();
                    changed = true;
                }
            }
            if ( !dwellingChosen() ) {
                // The arrows, Transport and split.
                for ( const int32_t row : { 0, 1, 2 } )
                    if ( rowShown( row ) && arrowEnabled( row ) && clickSound( events, stateArea( arrowName( row ) ) ) ) {
                        const int32_t slot = pickedRow == row ? pickedSlot : -1;
                        if ( row == 2 )
                            moveBack( slot );
                        else
                            moveStacks( row, slot, 2 );
                        pickedRow = pickedSlot = -1;
                        changed = true;
                    }
                if ( creatureStacks( caravan ) > 0 && clickSound( events, stateArea( "transport" ) ) ) {
                    send();
                    changed = true;
                }
                if ( const auto area = splitButton(); area && clickSound( events, *area ) ) {
                    splitMode = !splitMode;
                    changed = true;
                }
                // A click on a stack picks it; with one picked, a click on another slot moves it there (onto the
                // same creature it joins, onto another stack the two swap) - in split mode only part of it.
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                const auto [row, slot] = slotUnder( mouse );
                if ( row >= 0 && events.MouseClickLeft() ) {
                    TownArmy & to = armyOf( row );
                    if ( pickedRow < 0 || ( pickedRow == row && pickedSlot == slot ) ) {
                        const bool pickable = !to[static_cast<size_t>( slot )].empty() && pickedRow < 0;
                        pickedRow = pickable ? row : -1;
                        pickedSlot = pickable ? slot : -1;
                    }
                    else {
                        TownArmy & from = armyOf( pickedRow );
                        TownArmySlot & stack = from[static_cast<size_t>( pickedSlot )];
                        TownArmySlot & there = to[static_cast<size_t>( slot )];
                        if ( !stack.empty() ) {
                            if ( splitMode && !stack.hero && stack.count > 1 && accepts( there, stack ) ) {
                                const Town::CreatureInfo * creature = Town::creatureInfoById( stack.creature );
                                const int32_t total = stack.count + ( there.empty() ? 0 : there.count );
                                const int32_t dest = Game::showSplitDialog( "Split " + ( creature != nullptr ? creature->plural : std::string( "creatures" ) ),
                                                                            creaturePicture( creature, true ), stack.count, there.empty() ? 0 : there.count, mouse.x, mouse.y, {},
                                                                            Game::creaturePreviewPainter( stack.creature ) );
                                if ( dest > 0 && !( mustKeep( pickedRow ) && dest >= total && stackCount( from ) <= 1 ) ) {
                                    Game::splitCreatureStack( stack, there, dest ); // FUN_006467F0 (ARTIFACTS.md 4g)
                                }
                            }
                            else
                                dropStack( from, static_cast<size_t>( pickedSlot ), to, static_cast<size_t>( slot ), &from == &to, mustKeep( pickedRow ) );
                        }
                        pickedRow = pickedSlot = -1;
                    }
                    changed = true;
                }
            }
            if ( listArea && events.isMouseWheelUpInArea( *listArea ) && currentOffset() > 0 ) {
                --currentOffset();
                changed = true;
            }
            else if ( listArea && events.isMouseWheelDownInArea( *listArea ) && currentOffset() < maximumOffset() ) {
                ++currentOffset();
                changed = true;
            }
            // The scrollbar: the arrows a row at a time, the track a page (4 rows), the thumb dragged.
            if ( scrollable && maximumOffset() > 0 ) {
                scrollInput.setGeometry( upArea, downArea, { scrollX, trackTop, upArea.width, trackBottom - trackTop }, thumb->sprite.height(), true );
                scrollInput.setRange( 0, maximumOffset() );
                scrollInput.setPage( visible );
                scrollInput.setValue( currentOffset() );
                if ( scrollInput.handle( events, &changed ) ) {
                    currentOffset() = scrollInput.value();
                    changed = true;
                }
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            std::vector<engine4heroes::Rect> hot{ upArea, downArea, stateArea( "from_town" ), stateArea( "to_town" ), stateArea( "transport" ) };
            for ( const int32_t row : { 0, 1, 2 } )
                hot.push_back( stateArea( arrowName( row ) ) );
            if ( const auto area = splitButton() )
                hot.push_back( *area );
            for ( const engine4heroes::Rect & area : hot )
                if ( events.isMouseCursorPosInArea( area ) )
                    hover = area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    // View Caravans (heroes4.exe t_dialog_caravan_view, ctor FUN_00695FA0, run FUN_006962A0, one caravan
    // FUN_006981D0; layers.dialog.caravan_view; TOWN_SCREEN.md 9, TOWN_UI_PLAN.md B10d). With no caravan the
    // message box shows `emptyText` (caravan_view.no_caravans_global / _town) and nothing opens. Else three
    // caravans at a time - Caravan_1..3 move Caravan_1's pieces - each: its owner's flag
    // (layers.icons.flags.55, named by colour as the table at 0x0098EBB8 spells them) at Flag_1, the days
    // left on Days_Background (a number over caravan_view.day_subtext / days_subtext; "Today" at 0,
    // "Arrived" when camped), the creatures on Rings_Background with their counts on Number_background, and
    // on location_scroll caravan_view.location_self "From %origin To %destination" for the viewer's own,
    // else location_other "To %destination". The scrollbar (vertical_scroll) and Close.
    // K5 (SKILLS.md 12), the choose_lord dialog (FUN_0069BE40, layers.dialog.choose_lord): the title "Choose Lord", the question
    // choose_lord.text with the town's name, four rows at Hero_1..4 (Hero_1's pieces moved): on its Text_Background the hero's 52 px
    // portrait in a portrait toggle (FUN_0088CEB0 -> FUN_0063C620: layers.control.creature_select's Ring_Released / Ring_Pressed with
    // the portrait at Hero_Icon, centred on the 76x77 Hero_Portrait marker - pressed for the selected hero), its name, its Nobility
    // ("Advanced Nobility") and its town (none: blank). The scrollbar with more than four, one row a step. The first is selected
    // (+0xD4 = 0); a click on a row's portrait selects it (FUN_0069DE90). OK (Enter) returns the selected hero, Cancel (Escape) -1.
    int32_t showChooseLordDialog( const std::string & faction, const std::string & townName, const std::vector<GovernorCandidate> & candidates,
                                  const std::function<const engine4heroes::Sprite *( int32_t )> & heroPortrait )
    {
        if ( candidates.empty() )
            return -1;
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "choose_lord", display.width(), display.height() ) )
            return -1;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // The background and the buttons stay; the rest is drawn per row or is a marker.
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                               [&]( const size_t i ) {
                                                   const std::string & name = view.layout.pieces[i].name;
                                                   return name != "background" && name.find( "button" ) == std::string::npos;
                                               } ),
                               view.layout.art.end() );
        const Piece * first = findPiece( view.layout.pieces, "hero_1" );
        std::vector<engine4heroes::Point> rowOffsets;
        for ( int32_t i = 1; i <= 4 && first != nullptr; ++i )
            if ( const Piece * place = findPiece( view.layout.pieces, "hero_" + std::to_string( i ) ) )
                rowOffsets.push_back( { place->sprite.x() - first->sprite.x(), place->sprite.y() - first->sprite.y() } );
        if ( rowOffsets.empty() )
            rowOffsets.push_back( { 0, 0 } );
        const int32_t visible = static_cast<int32_t>( rowOffsets.size() );
        const auto movedArea = [&]( const std::string & name, const engine4heroes::Point & at ) -> std::optional<engine4heroes::Rect> {
            auto area = areaOf( name );
            if ( area ) {
                area->x += at.x;
                area->y += at.y;
            }
            return area;
        };
        static const std::vector<Piece> ringArt = loadPieces( "layers.control.creature_select.h4d" );
        const Piece * ringReleased = findPiece( ringArt, "ring_released" );
        const Piece * ringPressed = findPiece( ringArt, "ring_pressed" );
        const Piece * heroIcon = findPiece( ringArt, "hero_icon" );
        const Piece * textBackground = findPiece( view.layout.pieces, "text_background" );
        // A row's portrait button: the ring centred on the Hero_Portrait marker.
        const auto portraitArea = [&]( const engine4heroes::Point & at ) -> std::optional<engine4heroes::Rect> {
            const auto marker = movedArea( "hero_portrait", at );
            if ( !marker || ringReleased == nullptr )
                return marker;
            const int32_t w = ringReleased->sprite.width(), h = ringReleased->sprite.height();
            return engine4heroes::Rect{ marker->x + ( marker->width - w ) / 2, marker->y + ( marker->height - h ) / 2, w, h };
        };
        // The scrollbar (as the caravans' views): Up / Down Pressed while held, the track, the thumb.
        static const std::vector<Piece> scrollArt = loadPieces( "layers.control.vertical_scroll.h4d" );
        const Piece * upReleased = findPiece( scrollArt, "up_released" );
        const Piece * upPressed = findPiece( scrollArt, "up_pressed" );
        const Piece * downReleased = findPiece( scrollArt, "down_released" );
        const Piece * downPressed = findPiece( scrollArt, "down_pressed" );
        const Piece * track = findPiece( scrollArt, "background" );
        const Piece * thumb = findPiece( scrollArt, "thumb" );
        const std::optional<engine4heroes::Rect> scrollBox = areaOf( "scrollbar" );
        const bool scrollable = scrollBox && upReleased != nullptr && downReleased != nullptr && track != nullptr && thumb != nullptr;
        const int32_t scrollX = scrollable ? scrollBox->x + ( scrollBox->width - upReleased->sprite.width() ) / 2 : 0;
        const engine4heroes::Rect upArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y, upReleased->sprite.width(), upReleased->sprite.height() } : engine4heroes::Rect{ -1, -1, 0, 0 };
        const engine4heroes::Rect downArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y + scrollBox->height - downReleased->sprite.height(), downReleased->sprite.width(),
                                                                                downReleased->sprite.height() }
                                                        : engine4heroes::Rect{ -1, -1, 0, 0 };
        const int32_t trackTop = upArea.y + upArea.height;
        const int32_t trackBottom = downArea.y;
        const int32_t thumbTravel = scrollable ? std::max( 0, trackBottom - trackTop - thumb->sprite.height() ) : 0;
        int32_t offset = 0;
        int32_t selected = 0;
        Game::ScrollInput scrollInput; // heroes4.exe t_scrollbar (FUN_0083AC10, the candidates - 4 steps)
        const int32_t maximumOffset = std::max( 0, static_cast<int32_t>( candidates.size() ) - visible );
        const auto thumbY = [&]() { return trackTop + ( maximumOffset > 0 ? offset * thumbTravel / maximumOffset : 0 ); };
        const std::string title = Town::stringsText( "choose_lord.title" ).empty() ? std::string( "Choose Lord" ) : Town::stringsText( "choose_lord.title" );
        const std::string question = replaceToken( Town::stringsText( "choose_lord.text" ), "%town_name", townName );
        const Button * ok = view.layout.button( "ok_button" );
        const Button * cancel = view.layout.button( "cancel_button" );
        const auto buttonArea = [&view]( const Button * b ) {
            return b != nullptr ? engine4heroes::Rect{ b->area.x + view.offsetX, b->area.y + view.offsetY, b->area.width, b->area.height } : engine4heroes::Rect{ -1, -1, 0, 0 };
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( title, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( question, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            for ( int32_t i = 0; i < visible; ++i ) {
                const int32_t index = offset + i;
                if ( index >= static_cast<int32_t>( candidates.size() ) )
                    break;
                const GovernorCandidate & candidate = candidates[static_cast<size_t>( index )];
                const engine4heroes::Point & at = rowOffsets[static_cast<size_t>( i )];
                if ( textBackground != nullptr )
                    engine4heroes::Blit( textBackground->sprite, display, textBackground->sprite.x() + view.offsetX + at.x, textBackground->sprite.y() + view.offsetY + at.y );
                if ( const auto area = portraitArea( at ) ) {
                    const Piece * ring = index == selected && ringPressed != nullptr ? ringPressed : ringReleased;
                    if ( ring != nullptr )
                        engine4heroes::Blit( ring->sprite, display, area->x, area->y );
                    if ( const engine4heroes::Sprite * face = heroPortrait ? heroPortrait( candidate.hero ) : nullptr ) {
                        const engine4heroes::Point faceAt = ring != nullptr && heroIcon != nullptr
                                                                ? engine4heroes::Point{ area->x + heroIcon->sprite.x() - ring->sprite.x(), area->y + heroIcon->sprite.y() - ring->sprite.y() }
                                                                : engine4heroes::Point{ area->x + ( area->width - face->width() ) / 2, area->y + ( area->height - face->height() ) / 2 };
                        engine4heroes::Blit( *face, display, faceAt.x, faceAt.y );
                    }
                }
                if ( const auto area = movedArea( "hero_name", at ) )
                    drawCentred( candidate.name, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                if ( const auto area = movedArea( "nobility_skill", at ) )
                    drawCentred( candidate.skill, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                if ( const auto area = movedArea( "town_name", at ); area && !candidate.town.empty() )
                    drawCentred( candidate.town, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            }
            if ( scrollable && maximumOffset > 0 ) { // shown only with more than four heroes (FUN_0071F490(count > 4))
                for ( int32_t y = trackTop; y < trackBottom; y += track->sprite.height() )
                    engine4heroes::Blit( track->sprite, 0, 0, display, scrollX, y, track->sprite.width(), std::min( track->sprite.height(), trackBottom - y ) );
                const bool upHeld = events.isMouseLeftButtonPressedAndHeldInArea( upArea ) && offset > 0;
                const bool downHeld = events.isMouseLeftButtonPressedAndHeldInArea( downArea ) && offset < maximumOffset;
                engine4heroes::Blit( ( upHeld && upPressed != nullptr ? upPressed : upReleased )->sprite, display, upArea.x, upArea.y );
                engine4heroes::Blit( ( downHeld && downPressed != nullptr ? downPressed : downReleased )->sprite, display, downArea.x, downArea.y );
                engine4heroes::Blit( thumb->sprite, display, scrollX + thumb->sprite.x(), thumbY() );
            }
            display.render();
        };
        redraw();
        if ( const char * shot = std::getenv( "H4_CHOOSE_LORD_SHOT" ) ) {
            // Headless (tests): the dialog saved to that file, the first hero chosen.
            engine4heroes::save( display, shot );
            engine4heroes::Copy( under, display );
            return candidates.front().hero;
        }
        int32_t result = -1;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || ( cancel != nullptr && clickSound( events, buttonArea( cancel ) ) ) )
                break;
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || ( ok != nullptr && clickSound( events, buttonArea( ok ) ) ) ) {
                result = candidates[static_cast<size_t>( selected )].hero;
                break;
            }
            bool changed = false;
            for ( int32_t i = 0; i < visible; ++i ) {
                const int32_t index = offset + i;
                const auto area = portraitArea( rowOffsets[static_cast<size_t>( i )] );
                if ( index < static_cast<int32_t>( candidates.size() ) && area && clickSound( events, *area ) && index != selected ) {
                    selected = index;
                    changed = true;
                }
            }
            const int32_t before = offset;
            if ( events.isMouseWheelUp() && offset > 0 )
                --offset;
            else if ( events.isMouseWheelDown() && offset < maximumOffset )
                ++offset;
            if ( scrollable && maximumOffset > 0 ) {
                scrollInput.setGeometry( upArea, downArea, { scrollX, trackTop, upArea.width, trackBottom - trackTop }, thumb->sprite.height(), true );
                scrollInput.setRange( 0, maximumOffset );
                scrollInput.setPage( visible );
                scrollInput.setValue( offset );
                if ( scrollInput.handle( events, &changed ) )
                    offset = scrollInput.value();
            }
            changed = changed || offset != before;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const engine4heroes::Rect & area : { buttonArea( ok ), buttonArea( cancel ), upArea, downArea } )
                if ( events.isMouseCursorPosInArea( area ) )
                    hover = area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return result;
    }

    void showCaravanView( const std::string & title, const std::string & emptyText, const std::vector<CaravanEntry> & caravans,
                          const std::function<const engine4heroes::Sprite *( int32_t )> & heroPortrait )
    {
        if ( caravans.empty() ) {
            showInformationMessage( emptyText );
            return;
        }
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "caravan_view", display.width(), display.height() ) )
            return;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto replaceAll = []( std::string text, const std::string & token, const std::string & value ) {
            for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                text.replace( at, token.size(), value );
            return text;
        };
        // The caravan pieces are drawn per caravan; the markers not at all.
        const auto own = []( const std::string & name ) {
            static const std::array<const char *, 12> names{ "caravan_", "days_", "flag_1", "red", "rings_background", "number_background", "location", "title",
                                                             "scrollbar", "close_button", "caravan_rings", "days_background" };
            for ( const char * prefix : names )
                if ( name.rfind( prefix, 0 ) == 0 && name != "title scroll" )
                    return true;
            return false;
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        view.layout.buttons.clear();
        const Piece * first = findPiece( view.layout.pieces, "caravan_1" );
        std::vector<engine4heroes::Point> placeOffsets;
        for ( int32_t i = 1; i <= 3 && first != nullptr; ++i )
            if ( const Piece * place = findPiece( view.layout.pieces, "caravan_" + std::to_string( i ) ) )
                placeOffsets.push_back( { place->sprite.x() - first->sprite.x(), place->sprite.y() - first->sprite.y() } );
        const int32_t visible = static_cast<int32_t>( placeOffsets.size() );
        const auto movedArea = [&]( const std::string & name, const engine4heroes::Point & at ) -> std::optional<engine4heroes::Rect> {
            auto area = areaOf( name );
            if ( area ) {
                area->x += at.x;
                area->y += at.y;
            }
            return area;
        };
        const auto drawMoved = [&]( const std::string & name, const engine4heroes::Point & at ) {
            if ( const Piece * piece = findPiece( view.layout.pieces, name ) )
                engine4heroes::Blit( piece->sprite, display, piece->sprite.x() + view.offsetX + at.x, piece->sprite.y() + view.offsetY + at.y );
        };
        static const std::vector<Piece> flags = loadPieces( "layers.icons.flags.55.h4d" );
        static constexpr std::array<const char *, 7> colours{ "red", "blue", "green", "orange", "purple", "teal", "gray" };
        // Close: the marked place drawn from layers.button.ok (the check mark, as heroes4.exe shows it).
        static const std::vector<Piece> closeArt = loadPieces( "layers.button.ok.h4d" );
        static const RingArt iconRings{ loadPieces( "layers.icons.creature_rings.h4d" ) };
        std::optional<engine4heroes::Rect> closeArea = areaOf( "close_button" );
        // The scrollbar (as Create Caravan's): Up / Down Pressed while held, the track, the thumb.
        static const std::vector<Piece> scrollArt = loadPieces( "layers.control.vertical_scroll.h4d" );
        const Piece * upReleased = findPiece( scrollArt, "up_released" );
        const Piece * upPressed = findPiece( scrollArt, "up_pressed" );
        const Piece * downReleased = findPiece( scrollArt, "down_released" );
        const Piece * downPressed = findPiece( scrollArt, "down_pressed" );
        const Piece * track = findPiece( scrollArt, "background" );
        const Piece * thumb = findPiece( scrollArt, "thumb" );
        const std::optional<engine4heroes::Rect> scrollBox = areaOf( "scrollbar" );
        const bool scrollable = scrollBox && upReleased != nullptr && downReleased != nullptr && track != nullptr && thumb != nullptr;
        const int32_t scrollX = scrollable ? scrollBox->x + ( scrollBox->width - upReleased->sprite.width() ) / 2 : 0;
        const engine4heroes::Rect upArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y, upReleased->sprite.width(), upReleased->sprite.height() } : engine4heroes::Rect{ -1, -1, 0, 0 };
        const engine4heroes::Rect downArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y + scrollBox->height - downReleased->sprite.height(), downReleased->sprite.width(),
                                                                                downReleased->sprite.height() }
                                                        : engine4heroes::Rect{ -1, -1, 0, 0 };
        const int32_t trackTop = upArea.y + upArea.height;
        const int32_t trackBottom = downArea.y;
        const int32_t thumbTravel = scrollable ? std::max( 0, trackBottom - trackTop - thumb->sprite.height() ) : 0;
        int32_t offset = 0;
        Game::ScrollInput scrollInput; // the caravans' scrollbar (heroes4.exe t_scrollbar)
        const int32_t maximumOffset = std::max( 0, static_cast<int32_t>( caravans.size() ) - visible );
        const auto thumbY = [&]() { return trackTop + ( maximumOffset > 0 ? offset * thumbTravel / maximumOffset : 0 ); };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( title, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            for ( int32_t i = 0; i < visible; ++i ) {
                const int32_t index = offset + i;
                if ( index >= static_cast<int32_t>( caravans.size() ) )
                    break;
                const CaravanEntry & caravan = caravans[static_cast<size_t>( index )];
                const engine4heroes::Point & at = placeOffsets[static_cast<size_t>( i )];
                drawMoved( "rings_background", at );
                drawMoved( "number_background", at );
                drawMoved( "location_scroll", at );
                // The owner's flag.
                if ( const auto area = movedArea( "flag_1", at ) )
                    if ( caravan.player >= 0 && caravan.player < static_cast<int32_t>( colours.size() ) )
                        if ( const Piece * flag = findPiece( flags, colours[static_cast<size_t>( caravan.player )] ) )
                            engine4heroes::Blit( flag->sprite, display, area->x + ( area->width - flag->sprite.width() ) / 2, area->y + ( area->height - flag->sprite.height() ) / 2 );
                // The days left.
                const std::string days = caravan.camped ? Town::stringsText( "caravan_view.arrived_text" )
                                         : caravan.daysLeft <= 0 ? Town::stringsText( "caravan_view.today_text" )
                                                                 : std::to_string( caravan.daysLeft );
                const bool number = !caravan.camped && caravan.daysLeft > 0;
                // The day scroll (Days_Background, 107x80: the roller its left 28 px, the paper rows 12-66)
                // at the layout's x, its right end under the first ring, and moved down to the rings' middle
                // (user request, 2026-10-03); the text centred on its visible paper rather than at Days_Text /
                // Days_subtext, which put "days" on its lower edge.
                const Piece * daysArt = findPiece( view.layout.pieces, "days_background" );
                const auto ringRow = movedArea( "caravan_rings", at );
                if ( daysArt != nullptr && ringRow ) {
                    const engine4heroes::Sprite & scroll = daysArt->sprite;
                    const Piece * portraitMarker = iconRings.find( "portrait" );
                    const int32_t ringsMiddle = ringRow->y + ( portraitMarker != nullptr ? portraitMarker->sprite.y() + portraitMarker->sprite.height() / 2 : ringRow->height / 2 );
                    // Across as the layout has it, its right end under the first ring; down, its paper's middle
                    // (rows 12-66) on the rings' middle.
                    const int32_t dayScrollX = scroll.x() + view.offsetX + at.x;
                    const int32_t dayScrollY = ringsMiddle - 39;
                    engine4heroes::Blit( scroll, display, dayScrollX, dayScrollY );
                    const int32_t paperRight = std::min( dayScrollX + scroll.width() - 8, ringRow->x + 10 ); // the first ring's art begins there
                    const engine4heroes::Rect paper{ dayScrollX + 28, dayScrollY + 12, paperRight - dayScrollX - 28, 54 };
                    if ( number ) {
                        drawCentred( days, { paper.x, paper.y + 4, paper.width, 30 }, engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY, display );
                        drawCentred( Town::stringsText( caravan.daysLeft == 1 ? "caravan_view.day_subtext" : "caravan_view.days_subtext" ), { paper.x, paper.y + 33, paper.width, 16 },
                                     engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                    }
                    else {
                        // "Today" / "Arrived": the small font when the normal one is wider than the paper.
                        const bool fits = engine4heroes::Text{ days, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } }.width() <= paper.width - 4;
                        drawCentred( days, paper, fits ? engine4heroes::FontSize::NORMAL : engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                    }
                }
                // The creatures: a row of seven rings at Caravan_rings (layers.icons.creature_rings, left /
                // middle x5 / right - the original's creature-array window), the stacks in them from the
                // first, each count at its ring's number_text, under it.
                if ( const auto rings = movedArea( "caravan_rings", at ) ) {
                    const std::array<engine4heroes::Rect, 7> places = drawRingRow( display, 0, { rings->x, rings->y }, true, -1, nullptr, &iconRings );
                    // Each stack in its ring.
                    const Piece * marker = iconRings.find( "portrait" );
                    const Piece * numberText = iconRings.find( "number_text" );
                    size_t ring = 0;
                    for ( const auto & [creature, count] : caravan.troops ) {
                        const bool hero = creature == H4Map::PlacedObject::TOWN_GARRISON_HERO && count >= 0;
                        if ( ( !hero && ( creature < 0 || count <= 0 ) ) || ring >= places.size() )
                            continue;
                        const engine4heroes::Rect & place = places[ring++];
                        // A hero riding along (B11e): its portrait, no count.
                        const engine4heroes::Sprite * face = hero ? ( heroPortrait ? heroPortrait( count ) : nullptr ) : creaturePicture( Town::creatureInfoById( creature ), false );
                        if ( face != nullptr )
                            engine4heroes::Blit( *face, display, place.x + ( place.width - face->width() ) / 2, place.y + ( place.height - face->height() ) / 2 );
                        if ( !hero && marker != nullptr && numberText != nullptr )
                            drawCentred( std::to_string( count ),
                                         { place.x + numberText->sprite.x() - marker->sprite.x(), place.y + numberText->sprite.y() - marker->sprite.y(),
                                           numberText->sprite.width(), numberText->sprite.height() },
                                         engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
                    }
                }
                // Where it goes.
                if ( const auto area = movedArea( "location", at ) ) {
                    std::string text = Town::stringsText( caravan.own ? "caravan_view.location_self" : "caravan_view.location_other" );
                    text = replaceAll( replaceAll( text, "%origin", caravan.origin ), "%destination", caravan.destination );
                    drawCentred( text, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                }
            }
            if ( scrollable && maximumOffset > 0 ) { // only with more than three caravans
                for ( int32_t y = trackTop; y < trackBottom; y += track->sprite.height() )
                    engine4heroes::Blit( track->sprite, 0, 0, display, scrollX, y, track->sprite.width(), std::min( track->sprite.height(), trackBottom - y ) );
                const bool upHeld = events.isMouseLeftButtonPressedAndHeldInArea( upArea ) && offset > 0;
                const bool downHeld = events.isMouseLeftButtonPressedAndHeldInArea( downArea ) && offset < maximumOffset;
                engine4heroes::Blit( ( upHeld && upPressed != nullptr ? upPressed : upReleased )->sprite, display, upArea.x, upArea.y );
                engine4heroes::Blit( ( downHeld && downPressed != nullptr ? downPressed : downReleased )->sprite, display, downArea.x, downArea.y );
                engine4heroes::Blit( thumb->sprite, display, scrollX + thumb->sprite.x(), thumbY() );
            }
            if ( closeArea ) {
                const bool hovered = events.isMouseCursorPosInArea( *closeArea );
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( *closeArea );
                const Piece * look = findPiece( closeArt, pressed ? "pressed" : hovered ? "highlighted" : "released" );
                if ( look == nullptr )
                    look = findPiece( closeArt, "released" );
                if ( look != nullptr )
                    engine4heroes::Blit( look->sprite, display, closeArea->x + ( closeArea->width - look->sprite.width() ) / 2,
                                         closeArea->y + ( closeArea->height - look->sprite.height() ) / 2 );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || events.MouseClickRight() )
                break;
            if ( closeArea && clickSound( events, *closeArea ) )
                break;
            bool changed = false;
            const int32_t before = offset;
            if ( events.isMouseWheelUp() && offset > 0 )
                --offset;
            else if ( events.isMouseWheelDown() && offset < maximumOffset )
                ++offset;
            if ( scrollable && maximumOffset > 0 ) {
                scrollInput.setGeometry( upArea, downArea, { scrollX, trackTop, upArea.width, trackBottom - trackTop }, thumb->sprite.height(), true );
                scrollInput.setRange( 0, maximumOffset );
                scrollInput.setPage( visible );
                scrollInput.setValue( offset );
                if ( scrollInput.handle( events, &changed ) )
                    offset = scrollInput.value();
            }
            changed = changed || offset != before;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const std::optional<engine4heroes::Rect> & area : { closeArea, std::optional<engine4heroes::Rect>( upArea ), std::optional<engine4heroes::Rect>( downArea ) } )
                if ( area && events.isMouseCursorPosInArea( *area ) )
                    hover = *area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    // Manage Arrivals (heroes4.exe t_dialog_caravan_arrivals, ctor FUN_00682B80(window, town, player), run
    // FUN_00682E10(visiting army); layers.dialog.caravan_arrival; TOWN_SCREEN.md 9, TOWN_UI_PLAN.md B11c): with no
    // caravan camped outside the town, caravan_arrivals.no_arrivals in the message box. Else the title and
    // caravan_arrivals.text, three camped caravans a page at Caravan_1..3 (Caravan_1's pieces moved) - each its
    // stacks in a ring row on Caravan_Background, Move_Caravan_To_Garrison at the left and, with room for an army
    // at the gate, Move_Caravan_To_Visiting at the right - the scrollbar past three, the town's rows under them
    // (the garrison, over the army at the gate when there is one) and OK. A move puts every stack of the caravan
    // into the row - onto the same creature, else an empty slot - or none of them: caravan.merge_failure.
    // 🟡 Engine: no dragging between the rows; all or none per caravan (the original's merge rule is not traced).
    void showCaravanArrivals( const std::string & faction, const std::string & townName, const TownContext & context )
    {
        const auto replaceAll = []( std::string text, const std::string & token, const std::string & value ) {
            for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
                text.replace( at, token.size(), value );
            return text;
        };
        std::vector<CaravanEntry> caravans = context.campedCaravans ? context.campedCaravans() : std::vector<CaravanEntry>{};
        if ( caravans.empty() || context.town == nullptr ) {
            showInformationMessage( replaceAll( Town::stringsText( "caravan_arrivals.no_arrivals" ), "%town", townName ) );
            return;
        }
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, faction, "caravan_arrival", display.width(), display.height() ) )
            return;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto drawPiece = [&]( const std::string & name, const engine4heroes::Point & at = { 0, 0 } ) {
            if ( const Piece * piece = findPiece( view.layout.pieces, name ) )
                engine4heroes::Blit( piece->sprite, display, piece->sprite.x() + view.offsetX + at.x, piece->sprite.y() + view.offsetY + at.y );
        };
        // Drawn here (per caravan, by the rows shown) or not at all (the markers).
        const auto own = []( const std::string & name ) {
            static const std::array<const char *, 9> prefixes{ "caravan", "double", "single", "move_", "ok_button", "scrollbar", "text", "title", "garrison" };
            for ( const char * prefix : prefixes )
                if ( name.rfind( prefix, 0 ) == 0 && name != "title scroll" && name != "text scroll" )
                    return true;
            return false;
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), []( const Button & b ) { return b.name != "ok_button"; } ),
                                   view.layout.buttons.end() );
        // OK is the layout's OK_Button, drawn from layers.button.ok.
        static const std::vector<Piece> okArt = loadPieces( "layers.button.ok.h4d" );
        static const std::vector<Piece> toGarrisonArt = loadPieces( "layers.button.move_caravan_to_garrison.h4d" );
        static const std::vector<Piece> toVisitingArt = loadPieces( "layers.button.move_caravan_to_visiting.h4d" );
        const std::optional<engine4heroes::Rect> okArea = areaOf( "ok_button" );
        const auto drawArtButton = [&]( const std::vector<Piece> & art, const engine4heroes::Rect & area ) {
            const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( area );
            const Piece * look = findPiece( art, pressed ? "pressed" : events.isMouseCursorPosInArea( area ) ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( art, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, area.x + ( area.width - look->sprite.width() ) / 2, area.y + ( area.height - look->sprite.height() ) / 2 );
        };
        // Caravan_N places, as offsets from Caravan_1.
        const Piece * first = findPiece( view.layout.pieces, "caravan_1" );
        std::vector<engine4heroes::Point> placeOffsets;
        for ( int32_t i = 1; i <= 3 && first != nullptr; ++i )
            if ( const Piece * place = findPiece( view.layout.pieces, "caravan_" + std::to_string( i ) ) )
                placeOffsets.push_back( { place->sprite.x() - first->sprite.x(), place->sprite.y() - first->sprite.y() } );
        const int32_t visible = static_cast<int32_t>( placeOffsets.size() );
        const auto movedArea = [&]( const std::string & name, const engine4heroes::Point & at ) -> std::optional<engine4heroes::Rect> {
            auto area = areaOf( name );
            if ( area ) {
                area->x += at.x;
                area->y += at.y;
            }
            return area;
        };
        const bool gateRoom = context.visitors != nullptr && context.visitorsOwned;
        const auto twoRows = [&]() { return context.visitors != nullptr && stackCount( *context.visitors ) > 0; };
        const auto troopsOf = []( const CaravanEntry & caravan ) {
            TownArmy army{};
            size_t slot = 0;
            for ( const auto & [creature, count] : caravan.troops ) {
                if ( slot >= army.size() )
                    break;
                if ( creature == H4Map::PlacedObject::TOWN_GARRISON_HERO && count >= 0 ) // a hero riding along (B11e)
                    army[slot++] = { true, -1, 0, count };
                else if ( creature >= 0 && count > 0 )
                    army[slot++] = { false, creature, count, -1 };
            }
            return army;
        };
        // Every stack of `troops` into `row` - onto the same creature, else an empty slot - or none.
        const auto mergeAll = []( TownArmy & row, const TownArmy & troops ) {
            TownArmy trial = row;
            for ( TownArmySlot stack : troops ) {
                if ( stack.empty() )
                    continue;
                size_t place = trial.size();
                for ( size_t j = 0; j < trial.size() && place == trial.size(); ++j )
                    if ( !trial[j].empty() && accepts( trial[j], stack ) )
                        place = j;
                for ( size_t j = 0; j < trial.size() && place == trial.size(); ++j )
                    if ( trial[j].empty() )
                        place = j;
                if ( place == trial.size() )
                    return false;
                putInto( trial[place], stack );
            }
            row = trial;
            return true;
        };
        // The town's rows: the garrison (style 1) over the gate army (style 2) at Double Rings, or the garrison
        // alone (style 0) on Single_Garrison_Background.
        const RingArt & ringArt = townRingArt();
        const Piece * topPiece = ringArt.find( "top_left" );
        const int32_t topHeight = topPiece != nullptr ? topPiece->sprite.height() : 72;
        const auto townRow = [&]( const int32_t row ) -> std::pair<int32_t, engine4heroes::Point> {
            if ( twoRows() ) {
                const auto box = areaOf( "double rings" );
                const engine4heroes::Point top = box ? engine4heroes::Point{ box->x, box->y } : engine4heroes::Point{ -1000, -1000 };
                return row == 0 ? std::pair<int32_t, engine4heroes::Point>{ 1, top } : std::pair<int32_t, engine4heroes::Point>{ 2, { top.x, top.y + topHeight } };
            }
            const auto box = areaOf( "single_garrison_background" );
            const auto rings = areaOf( "double rings" );
            return { 0, box ? engine4heroes::Point{ rings ? rings->x : box->x, box->y } : engine4heroes::Point{ -1000, -1000 } };
        };
        // The scrollbar (vertical_scroll), only with more than three caravans.
        static const std::vector<Piece> scrollArt = loadPieces( "layers.control.vertical_scroll.h4d" );
        const Piece * upReleased = findPiece( scrollArt, "up_released" );
        const Piece * upPressed = findPiece( scrollArt, "up_pressed" );
        const Piece * downReleased = findPiece( scrollArt, "down_released" );
        const Piece * downPressed = findPiece( scrollArt, "down_pressed" );
        const Piece * track = findPiece( scrollArt, "background" );
        const Piece * thumb = findPiece( scrollArt, "thumb" );
        const std::optional<engine4heroes::Rect> scrollBox = areaOf( "scrollbar" );
        const bool scrollable = scrollBox && upReleased != nullptr && downReleased != nullptr && track != nullptr && thumb != nullptr;
        const int32_t scrollX = scrollable ? scrollBox->x + ( scrollBox->width - upReleased->sprite.width() ) / 2 : 0;
        const engine4heroes::Rect upArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y, upReleased->sprite.width(), upReleased->sprite.height() } : engine4heroes::Rect{ -1, -1, 0, 0 };
        const engine4heroes::Rect downArea = scrollable ? engine4heroes::Rect{ scrollX, scrollBox->y + scrollBox->height - downReleased->sprite.height(), downReleased->sprite.width(),
                                                                                downReleased->sprite.height() }
                                                        : engine4heroes::Rect{ -1, -1, 0, 0 };
        const int32_t trackTop = upArea.y + upArea.height;
        const int32_t trackBottom = downArea.y;
        const int32_t thumbTravel = scrollable ? std::max( 0, trackBottom - trackTop - thumb->sprite.height() ) : 0;
        int32_t offset = 0;
        const auto maximumOffset = [&]() { return std::max( 0, static_cast<int32_t>( caravans.size() ) - visible ); };
        const auto thumbY = [&]() { return trackTop + ( maximumOffset() > 0 ? offset * thumbTravel / maximumOffset() : 0 ); };
        const auto buttonFor = [&]( const std::string & name, const engine4heroes::Point & at ) { return movedArea( name, at ).value_or( engine4heroes::Rect{ -1, -1, 0, 0 } ); };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events, "ok_button" );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( Town::stringsText( "caravan_arrivals.title" ), *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( replaceAll( Town::stringsText( "caravan_arrivals.text" ), "%town", townName ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY,
                             display );
            for ( int32_t i = 0; i < visible; ++i ) {
                const int32_t index = offset + i;
                if ( index >= static_cast<int32_t>( caravans.size() ) )
                    break;
                const engine4heroes::Point & at = placeOffsets[static_cast<size_t>( i )];
                drawPiece( "caravan_background", at );
                if ( const auto rings = movedArea( "single rings", at ) ) {
                    const std::array<engine4heroes::Rect, 7> portraits = drawRingRow( display, 0, { rings->x, rings->y }, true );
                    const TownArmy troops = troopsOf( caravans[static_cast<size_t>( index )] );
                    for ( size_t s = 0; s < portraits.size(); ++s )
                        if ( !troops[s].empty() )
                            drawStack( display, troops[s], portraits[s], &context.heroPortrait );
                }
                drawArtButton( toGarrisonArt, buttonFor( "move_caravan_to_garrison_button", at ) );
                if ( gateRoom )
                    drawArtButton( toVisitingArt, buttonFor( "move_caravan_to_visiting_button", at ) );
            }
            if ( scrollable && maximumOffset() > 0 ) {
                for ( int32_t y = trackTop; y < trackBottom; y += track->sprite.height() )
                    engine4heroes::Blit( track->sprite, 0, 0, display, scrollX, y, track->sprite.width(), std::min( track->sprite.height(), trackBottom - y ) );
                const bool upHeld = events.isMouseLeftButtonPressedAndHeldInArea( upArea ) && offset > 0;
                const bool downHeld = events.isMouseLeftButtonPressedAndHeldInArea( downArea ) && offset < maximumOffset();
                engine4heroes::Blit( ( upHeld && upPressed != nullptr ? upPressed : upReleased )->sprite, display, upArea.x, upArea.y );
                engine4heroes::Blit( ( downHeld && downPressed != nullptr ? downPressed : downReleased )->sprite, display, downArea.x, downArea.y );
                engine4heroes::Blit( thumb->sprite, display, scrollX + thumb->sprite.x(), thumbY() );
            }
            // The town's rows: the gate army's first, the garrison's rings overlap it from above.
            drawPiece( twoRows() ? "double_garrison_background" : "single_garrison_background" );
            const TownArmy garrison = garrisonArmy( *context.town );
            for ( const int32_t row : { 1, 0 } ) {
                if ( row == 1 && !twoRows() )
                    continue;
                const auto [style, origin] = townRow( row );
                const std::array<engine4heroes::Rect, 7> portraits = drawRingRow( display, style, origin, true );
                const TownArmy & army = row == 0 ? garrison : *context.visitors;
                for ( size_t s = 0; s < portraits.size(); ++s )
                    if ( !army[s].empty() )
                        drawStack( display, army[s], portraits[s], &context.heroPortrait );
            }
            if ( okArea )
                drawArtButton( okArt, *okArea );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        Game::ScrollInput scrollInput; // the caravans' scrollbar (heroes4.exe t_scrollbar)
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) )
                break;
            if ( okArea && clickSound( events, *okArea ) )
                break;
            bool changed = false;
            for ( int32_t i = 0; i < visible; ++i ) {
                const int32_t index = offset + i;
                if ( index >= static_cast<int32_t>( caravans.size() ) )
                    break;
                const engine4heroes::Point & at = placeOffsets[static_cast<size_t>( i )];
                const bool toGarrison = clickSound( events, buttonFor( "move_caravan_to_garrison_button", at ) );
                const bool toGate = !toGarrison && gateRoom && clickSound( events, buttonFor( "move_caravan_to_visiting_button", at ) );
                if ( !toGarrison && !toGate )
                    continue;
                const TownArmy troops = troopsOf( caravans[static_cast<size_t>( index )] );
                bool moved = false;
                if ( toGarrison ) {
                    TownArmy garrison = garrisonArmy( *context.town );
                    moved = mergeAll( garrison, troops );
                    if ( moved )
                        storeGarrison( *context.town, garrison );
                }
                else
                    moved = mergeAll( *context.visitors, troops );
                if ( !moved ) {
                    showInformationMessage( Town::stringsText( "caravan.merge_failure" ) );
                }
                else {
                    if ( context.clearCampedCaravan )
                        context.clearCampedCaravan( static_cast<size_t>( index ) );
                    caravans = context.campedCaravans();
                    offset = std::min( offset, maximumOffset() );
                }
                changed = true;
                break;
            }
            const int32_t before = offset;
            if ( events.isMouseWheelUp() && offset > 0 )
                --offset;
            else if ( events.isMouseWheelDown() && offset < maximumOffset() )
                ++offset;
            if ( scrollable && maximumOffset() > 0 ) {
                scrollInput.setGeometry( upArea, downArea, { scrollX, trackTop, upArea.width, trackBottom - trackTop }, thumb->sprite.height(), true );
                scrollInput.setRange( 0, maximumOffset() );
                scrollInput.setPage( visible );
                scrollInput.setValue( offset );
                if ( scrollInput.handle( events, &changed ) )
                    offset = scrollInput.value();
            }
            changed = changed || offset != before;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            std::vector<engine4heroes::Rect> hot{ upArea, downArea, okArea.value_or( engine4heroes::Rect{ -1, -1, 0, 0 } ) };
            for ( int32_t i = 0; i < visible; ++i ) {
                hot.push_back( buttonFor( "move_caravan_to_garrison_button", placeOffsets[static_cast<size_t>( i )] ) );
                hot.push_back( buttonFor( "move_caravan_to_visiting_button", placeOffsets[static_cast<size_t>( i )] ) );
            }
            for ( const engine4heroes::Rect & area : hot )
                if ( events.isMouseCursorPosInArea( area ) )
                    hover = area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    // M8 (MAP_SCRIPTING.md 7m): the full-army window. heroes4.exe FUN_006B5DC0 builds the garrison window class (FUN_006B4C30 on
    // layers.dialog.garrison): the Background, its Title ("title.full_army"), its Text ("description.full_army", or
    // "new_army_allowed.full_army"), two creature-array rows at Garrison_Rings (FUN_006B5440 -> FUN_006439C0: the creatures that
    // found no room on top, style 1; the army 72 px below, style 2) and OK. OK (FUN_006B5700) keeps the lower row. 🟡 Engine: a click
    // picks a stack and a click on another slot moves it (onto the same creature it joins, onto another the two swap) - no dragging
    // or splitting yet, as the caravan window; Escape is OK.
    std::vector<MessagePicture> creatureMessagePictures( const std::vector<std::pair<int32_t, int32_t>> & creatures )
    {
        std::vector<MessagePicture> pictures;
        for ( const auto & [creature, count] : creatures )
            pictures.push_back( creatureRingPicture( Town::creatureInfoById( creature ), std::to_string( count ) ) );
        return pictures;
    }

    void showFullArmyDialog( TownArmy & army, TownArmy & extra, const bool newArmyAllowed, const std::function<const engine4heroes::Sprite *( int32_t )> & heroPortrait )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "garrison", display.width(), display.height() ) )
            return;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // Only the Background is art; the rest are markers. OK alone of the buttons (the split and move buttons are the garrison
        // visit's, FUN_006B6C60).
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return view.layout.pieces[i].name != "background"; } ),
                               view.layout.art.end() );
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), []( const Button & b ) { return b.name != "ok_button"; } ),
                                   view.layout.buttons.end() );
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        const std::optional<engine4heroes::Rect> rings = areaOf( "garrison_rings" );
        const RingArt & art = townRingArt();
        const Piece * topPiece = art.find( "top_left" );
        const engine4heroes::Point topOrigin = rings ? engine4heroes::Point{ rings->x, rings->y } : engine4heroes::Point{ -1000, -1000 };
        const engine4heroes::Point bottomOrigin{ topOrigin.x, topOrigin.y + ( topPiece != nullptr ? topPiece->sprite.height() : 72 ) };
        // Row 0 the creatures without room (top), row 1 the army.
        const auto armyOf = [&]( const int32_t row ) -> TownArmy & { return row == 0 ? extra : army; };
        int32_t pickedRow = -1, pickedSlot = -1;
        engine4heroes::Image scratch( display.width(), display.height() );
        const auto portraitsOf = [&]( const int32_t row ) { return drawRingRow( scratch, row == 0 ? 1 : 2, row == 0 ? topOrigin : bottomOrigin, false ); };
        const std::string title = Town::stringsText( "title.full_army" );
        const std::string text = Town::stringsText( newArmyAllowed ? "new_army_allowed.full_army" : "description.full_army" );
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( title.empty() ? std::string( "Full Army" ) : title, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( text, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            for ( const int32_t row : { 1, 0 } ) {
                const std::array<engine4heroes::Rect, 7> portraits
                    = drawRingRow( display, row == 0 ? 1 : 2, row == 0 ? topOrigin : bottomOrigin, true, pickedRow == row ? pickedSlot : -1 );
                for ( size_t i = 0; i < portraits.size(); ++i )
                    if ( !armyOf( row )[i].empty() )
                        drawStack( display, armyOf( row )[i], portraits[i], &heroPortrait );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        const auto slotUnder = [&]( const engine4heroes::Point & mouse ) -> std::pair<int32_t, int32_t> {
            for ( const int32_t row : { 0, 1 } ) {
                const std::array<engine4heroes::Rect, 7> portraits = portraitsOf( row );
                for ( size_t i = 0; i < portraits.size(); ++i ) {
                    const engine4heroes::Rect & r = portraits[i];
                    if ( mouse.x >= r.x && mouse.x < r.x + r.width && mouse.y >= r.y && mouse.y < r.y + r.height )
                        return { row, static_cast<int32_t>( i ) };
                }
            }
            return { -1, -1 };
        };
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            bool changed = false;
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) )
                break;
            bool closed = false;
            for ( const Button & b : view.layout.buttons )
                if ( clickSound( events, buttonArea( b ) ) )
                    closed = true;
            if ( closed )
                break;
            const engine4heroes::Point mouse = events.getMouseCursorPos();
            const auto [row, slot] = slotUnder( mouse );
            if ( row >= 0 && events.MouseClickLeft() ) {
                TownArmy & to = armyOf( row );
                if ( pickedRow < 0 || ( pickedRow == row && pickedSlot == slot ) ) {
                    const bool pickable = !to[static_cast<size_t>( slot )].empty() && pickedRow < 0;
                    pickedRow = pickable ? row : -1;
                    pickedSlot = pickable ? slot : -1;
                }
                else {
                    TownArmy & from = armyOf( pickedRow );
                    const TownArmySlot & stack = from[static_cast<size_t>( pickedSlot )];
                    const TownArmySlot & there = to[static_cast<size_t>( slot )];
                    // A hero may not end up among the creatures that go (unless they may form an army of their own).
                    const bool heroLeaves = row == 0 && pickedRow == 1 && stack.hero;
                    const bool heroComesBack = pickedRow == 0 && row == 1 && there.hero;
                    if ( !( ( heroLeaves || heroComesBack ) && !newArmyAllowed ) )
                        dropStack( from, static_cast<size_t>( pickedSlot ), to, static_cast<size_t>( slot ), &from == &to, pickedRow == 1 );
                    pickedRow = pickedSlot = -1;
                }
                changed = true;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    void showUndeadTransformer( TownArmy & garrison, const bool garrisonOwned, TownArmy * visitors, const bool visitorsOwned,
                                const std::function<const engine4heroes::Sprite *( int32_t )> & portrait52 )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        const std::vector<Piece> pieces = loadPieces( "layers.dialog.skeleton_transformer.h4d" );
        const Piece * background = findPiece( pieces, "background" );
        if ( background == nullptr )
            return;
        const int32_t offsetX = ( display.width() - background->sprite.width() ) / 2 - background->sprite.x();
        const int32_t offsetY = ( display.height() - background->sprite.height() ) / 2 - background->sprite.y();
        const auto areaOf = [&]( const std::string & name ) -> engine4heroes::Rect {
            const Piece * piece = findPiece( pieces, name );
            if ( piece == nullptr )
                return { -1000, -1000, 0, 0 };
            const engine4heroes::Rect r = piece->rect();
            return { r.x + offsetX, r.y + offsetY, r.width, r.height };
        };
        const auto drawPiece = [&]( const std::string & name ) {
            if ( const Piece * piece = findPiece( pieces, name ) )
                engine4heroes::Blit( piece->sprite, display, piece->sprite.x() + offsetX, piece->sprite.y() + offsetY );
        };
        const bool twoRows = visitors != nullptr && stackCount( *visitors ) > 0;
        const RingArt & rings = townRingArt();
        const Piece * topRing = rings.find( "top" );
        const engine4heroes::Rect anchor = areaOf( "garrison_rings" );
        const std::array<TownArmy *, 2> armies{ &garrison, twoRows ? visitors : nullptr };
        const std::array<bool, 2> owned{ garrisonOwned, visitorsOwned };
        const std::array<int32_t, 2> styles{ twoRows ? 1 : 0, 2 };
        const std::array<engine4heroes::Point, 2> origins{ engine4heroes::Point{ anchor.x, anchor.y },
                                                           engine4heroes::Point{ anchor.x, anchor.y + ( topRing != nullptr ? topRing->sprite.height() : 72 ) } };
        std::array<std::array<engine4heroes::Rect, 7>, 2> ringAreas{};
        {
            engine4heroes::Image scratch( 1, 1 );
            for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                ringAreas[r] = drawRingRow( scratch, styles[r], origins[r], false );
        }
        // 0 can be picked, 1 picked, 2 grey.
        std::array<std::array<uint8_t, 7>, 2> looks{};
        for ( size_t r = 0; r < 2; ++r )
            for ( size_t i = 0; i < 7; ++i ) {
                const TownArmy * army = armies[r];
                bool grey = army == nullptr || ( *army )[i].empty() || ( *army )[i].hero || !owned[r];
                if ( !grey )
                    for ( const char * ability : Game::creatureAbilityKeywords( ( *army )[i].creature ) )
                        grey = grey || std::string( ability ) == "undead" || std::string( ability ) == "mechanical" || std::string( ability ) == "elemental";
                looks[r][i] = grey ? 2 : 0;
            }
        const std::string title = Town::stringsText( "skeleton_transformer_title.misc" );
        std::string text = Town::stringsText( "skeleton_transformer_text.misc" );
        static const std::vector<Piece> closeArt = loadPieces( "layers.button.close.h4d" );
        static const std::vector<Piece> maxArt = loadPieces( "layers.button.max.h4d" );
        const engine4heroes::Rect closeMarker = areaOf( "close_button" );
        const engine4heroes::Rect maxMarker = areaOf( "max_button" );
        const engine4heroes::Rect transformArea = areaOf( "transform_button_released" );
        const auto buttonArea = [&]( const std::vector<Piece> & art, const engine4heroes::Rect & marker ) -> engine4heroes::Rect {
            const Piece * released = findPiece( art, "released" );
            return { marker.x, marker.y, released != nullptr ? released->sprite.width() : marker.width, released != nullptr ? released->sprite.height() : marker.height };
        };
        const engine4heroes::Rect closeArea = buttonArea( closeArt, closeMarker );
        const engine4heroes::Rect maxArea = buttonArea( maxArt, maxMarker );
        const auto anyPicked = [&]() {
            for ( const auto & row : looks )
                for ( const uint8_t look : row )
                    if ( look == 1 )
                        return true;
            return false;
        };
        const auto drawButton = [&]( const std::vector<Piece> & art, const engine4heroes::Rect & area, const bool enabled ) {
            const bool hovered = enabled && events.isMouseCursorPosInArea( area );
            const bool pressed = enabled && events.isMouseLeftButtonPressedAndHeldInArea( area );
            const Piece * look = findPiece( art, !enabled ? "disabled" : pressed ? "pressed" : hovered ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( art, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, area.x + look->sprite.x(), area.y + look->sprite.y() );
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawPiece( "background" );
            if ( !twoRows )
                drawPiece( "background.killer" );
            drawCentred( title, areaOf( "title" ), engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            const engine4heroes::Rect textArea = areaOf( "text" );
            engine4heroes::Text{ text, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } }.draw( textArea.x, textArea.y, textArea.width, display );
            for ( size_t r = twoRows ? 2u : 1u; r-- > 0; ) {
                drawRingRow( display, styles[r], origins[r], true, -1, &looks[r] );
                for ( size_t i = 0; i < 7; ++i )
                    if ( !( *armies[r] )[i].empty() )
                        drawStack( display, ( *armies[r] )[i], ringAreas[r][i], &portrait52 );
            }
            const bool picked = anyPicked();
            const std::string transformLook = !picked ? "transform_button_disabled"
                                              : events.isMouseLeftButtonPressedAndHeldInArea( transformArea ) ? "transform_button_pressed"
                                              : events.isMouseCursorPosInArea( transformArea )                ? "transform_button_highlighted"
                                                                                                              : "transform_button_released";
            drawPiece( transformLook );
            drawButton( maxArt, maxArea, true );
            drawButton( closeArt, closeArea, true );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || clickSound( events, closeArea ) )
                break;
            bool changed = false;
            for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                for ( size_t i = 0; i < 7; ++i )
                    if ( looks[r][i] != 2 && events.MouseClickLeft( ringAreas[r][i] ) ) {
                        looks[r][i] = looks[r][i] == 1 ? 0 : 1;
                        changed = true;
                    }
            if ( clickSound( events, maxArea ) ) {
                for ( auto & row : looks )
                    for ( uint8_t & look : row )
                        if ( look == 0 )
                            look = 1;
                changed = true;
            }
            if ( anyPicked() && clickSound( events, transformArea ) ) {
                for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                    for ( size_t i = 0; i < 7; ++i ) {
                        if ( looks[r][i] != 1 )
                            continue;
                        TownArmySlot & stack = ( *armies[r] )[i];
                        const Town::CreatureInfo * from = Town::creatureInfoById( stack.creature );
                        if ( from == nullptr )
                            continue;
                        // 53 skeleton, 25 ghost, 61 vampire; 6 black dragon / 21 faerie dragon -> 7 bone dragon.
                        int32_t into = from->level <= 2 ? 53 : from->level == 3 ? 25 : 61;
                        if ( stack.creature == 21 || stack.creature == 6 )
                            into = 7;
                        const Town::CreatureInfo * to = Town::creatureInfoById( into );
                        const int32_t made = to != nullptr && to->experience > 0
                                                 ? std::min( stack.count, static_cast<int32_t>( static_cast<int64_t>( stack.count ) * from->experience / to->experience ) )
                                                 : 0;
                        if ( made < 1 ) {
                            text = Town::stringsText( "skeleton_transformer_transform_denied.misc" );
                            continue;
                        }
                        std::cout << "Undead Transformer: " << stack.count << " " << from->plural << " -> " << made << " " << to->plural << std::endl;
                        // The old creature's death sound (FUN_00610C00(stack, 2): "<creature>.die", sound.<Creature>.Die).
                        AudioManager::playSoundResource( "sound." + AdvActor::creatureKeyword( stack.creature ) + ".die.h4d" );
                        stack.creature = into;
                        stack.count = made;
                        looks[r][i] = 2;
                    }
                changed = true;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const engine4heroes::Rect & area : { closeArea, maxArea, transformArea } )
                if ( events.isMouseCursorPosInArea( area ) )
                    hover = area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    int32_t showTownScreen( const std::string & faction, const std::string & terrain, const std::string & name, const TownContext & context )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowBackdropPause stillBackdrop; // the town covers the adventure map: its windows lie on it still
        // The one-row panel's border (single_border) is only there without an army at the gate
        // (FUN_008B0210 creates it then). The governor's ring (lord_border, lord_portrait: Choose Governor) is drawn
        // apart, only while the town has a governor with Nobility (FUN_008BB740, K5).
        const Layout panel = [&]() {
            Layout loaded = loadTownLayout( display.width() );
            loaded.art.erase( std::remove_if( loaded.art.begin(), loaded.art.end(),
                                              [&]( const size_t i ) {
                                                  const std::string & piece = loaded.pieces[i].name;
                                                  return ( piece == "single_border" && context.visitors != nullptr ) || piece == "lord_border" || piece == "lord_portrait";
                                              } ),
                              loaded.art.end() );
            loaded.buttons.erase( std::remove_if( loaded.buttons.begin(), loaded.buttons.end(), []( const Button & b ) { return b.name.rfind( "lord_", 0 ) == 0; } ),
                                  loaded.buttons.end() );
            return loaded;
        }();
        const TownArt art = loadTownArt( faction );
        const int32_t factionIndex = Town::factionIndex( faction );
        // The faction's town music plays while the screen is open (the caller brings the map's back).
        if ( factionIndex >= 0 )
            AudioManager::PlayMusicAsync( AudioId::TOWN_LIFE + factionIndex, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE, 0, townMusicCrossfadeMs );

        // Without a town from the map (the main menu's test buttons): a sandbox town of the
        // player's own with its starting buildings (a fort, as most maps give) and plenty to spend.
        H4Map::PlacedObject sandbox;
        Materials sandboxMaterials{ 100000, 500, 500, 200, 200, 200, 200 };
        PurchaseContext purchase{ context.town, context.materials, false };
        if ( purchase.town == nullptr ) {
            sandbox.name = std::string( "castle." ) + townName( faction );
            sandbox.owner = 0;
            sandbox.townBuilt = Town::bit( Town::FORT );
            uint32_t lcg = 1;
            Town::initializeTown( sandbox, lcg );
            purchase.town = &sandbox;
            purchase.materials = &sandboxMaterials;
            purchase.viewerOwns = true;
        }
        else {
            purchase.viewerOwns = context.viewer >= 0 && context.viewer == static_cast<int32_t>( purchase.town->owner );
            // I4: the best hero's discount of the garrison and the army at the gate (FUN_008B50D0 asks FUN_00641CC0 for both).
            if ( context.heroRecruitDiscount )
                purchase.discount = [&context]() {
                    int32_t best = 0;
                    for ( const auto & [creature, count] : context.town->townGarrison )
                        if ( creature == H4Map::PlacedObject::TOWN_GARRISON_HERO && count >= 0 )
                            best = std::max( best, context.heroRecruitDiscount( count ) );
                    if ( context.visitors != nullptr )
                        for ( const TownArmySlot & slot : *context.visitors )
                            if ( slot.hero && slot.heroIndex >= 0 )
                                best = std::max( best, context.heroRecruitDiscount( slot.heroIndex ) );
                    return best;
                };
        }
        const auto visible = [&purchase]() { return Town::visibleBuildings( purchase.town->townBuilt ); };

        // The two army rows (TOWN_SCREEN.md 4h): the garrison on top, the army at the gate below (one row
        // when there is no room at the gate). A click selects a stack - its ring lit (FUN_00645960, one
        // selection for both rows) - and a click on the selected one opens the army screen
        // (context.openArmyScreen). A stack pressed and moved is dragged: dropped on a slot it moves,
        // merges or swaps, and the selection follows it (FUN_00646D40). In split mode (the split
        // button, a toggle - or Shift held) a drop on an empty slot or the same creature asks for the
        // counts, and split mode ends (FUN_008B1A10 / FUN_008B1B40).
        TownArmy * visitors = context.visitors;
        const bool singleRow = visitors == nullptr;
        int32_t dragRow = -1, dragSlot = -1;
        int32_t pressRow = -1, pressSlot = -1;
        engine4heroes::Point pressPoint{ 0, 0 };
        bool wasLeftDown = false;
        bool splitMode = false;
        // The creature scroll's view: Stats to begin with (FUN_008AC0C0 sets +0x6A8 = 1).
        bool statsView = true;
        bool splitCursorShown = false;
        // The split pointer never outlives the screen, whichever way it is left.
        struct PointerBack
        {
            bool & shown;
            ~PointerBack()
            {
                if ( shown )
                    Cursor::Get().SetThemes( Cursor::POINTER, true );
            }
        } pointerBack{ splitCursorShown };
        // On open the garrison's first stack is selected (FUN_008B0210 -> FUN_00645960).
        int32_t selectedRow = -1, selectedSlot = -1;
        {
            const TownArmy garrison = garrisonArmy( *purchase.town );
            for ( size_t i = 0; i < garrison.size() && selectedRow < 0; ++i )
                if ( !garrison[i].empty() ) {
                    selectedRow = 0;
                    selectedSlot = static_cast<int32_t>( i );
                }
        }
        const auto armyOf = [&]( const int32_t row, TownArmy & garrison ) -> TownArmy * { return row == 0 ? &garrison : visitors; };
        const auto slotUnder = [&]( const engine4heroes::Point & point ) -> std::pair<int32_t, int32_t> {
            const auto portraits = armyPortraits( display, panel, singleRow );
            for ( int32_t row = 0; row < 2; ++row ) {
                if ( row == 1 && visitors == nullptr )
                    continue;
                for ( int32_t slot = 0; slot < 7; ++slot )
                    if ( portraits[static_cast<size_t>( row )][static_cast<size_t>( slot )] & point )
                        return { row, slot };
            }
            return { -1, -1 };
        };

        // The town list: scrolled so the shown town is in view.
        const std::vector<engine4heroes::Rect> listRows = townListRows( panel );
        const size_t listMaximum = context.townList.size() > listRows.size() ? context.townList.size() - listRows.size() : 0;
        size_t townListOffset = 0;
        Game::ScrollInput listScroll; // the town list's scroll bar (heroes4.exe t_scrollbar)
        if ( context.townListCurrent >= 0 && !listRows.empty() && static_cast<size_t>( context.townListCurrent ) >= listRows.size() )
            townListOffset = std::min( listMaximum, static_cast<size_t>( context.townListCurrent ) + 1 - listRows.size() );
        // Opened from the list: it stays where it was while the shown town is in view (user request,
        // 2026-10-01: the list must not jump when a town in it is clicked).
        if ( context.townListOffset != nullptr && *context.townListOffset >= 0 ) {
            const size_t kept = std::min( listMaximum, static_cast<size_t>( *context.townListOffset ) );
            if ( context.townListCurrent < 0 || ( static_cast<size_t>( context.townListCurrent ) >= kept && static_cast<size_t>( context.townListCurrent ) < kept + listRows.size() ) )
                townListOffset = kept;
        }

        // The buildings' animations run from when the screen opened, one step per frame time (100 ms
        // in every town animation); the building under the pointer is drawn lit up (drawBuildings).
        int32_t hoveredBuilding = -1;
        const auto screenOpened = std::chrono::steady_clock::now();
        int64_t frameMs = 0;
        for ( const std::optional<BuildingAnimation> & animation : art.animation )
            if ( animation )
                frameMs = frameMs == 0 ? animation->animation.frameMs : std::min<int64_t>( frameMs, animation->animation.frameMs );
        const auto elapsed = [&]() { return static_cast<int64_t>( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - screenOpened ).count() ); };
        int64_t shownTick = 0;

        // K5: the governor shown in the lord ring (FUN_008BB740, after every change of the rows: the rows' heroes join the town
        // first, FUN_006420B0) - a governor with the Nobility skill, else none and the ring is not there.
        const Piece * lordBorder = findPiece( panel.pieces, "lord_border" );
        const Piece * lordPortrait = findPiece( panel.pieces, "lord_portrait" );
        const auto ringGovernor = [&]() {
            if ( context.attachGovernors && context.town != nullptr )
                context.attachGovernors( garrisonArmy( *purchase.town ), visitors );
            const Town::Governor governor = Town::governorOf( *purchase.town );
            return governor.mastery >= 0 ? governor.hero : -1;
        };
        const auto lordArea = [&]() {
            return lordBorder != nullptr ? lordBorder->rect() : lordPortrait != nullptr ? lordPortrait->rect() : engine4heroes::Rect{ -1, -1, 0, 0 };
        };
        const auto drawLordRing = [&]() {
            const int32_t governor = ringGovernor();
            if ( governor < 0 )
                return;
            // The ring (layer 16), then the portrait over it (layer 17).
            if ( lordBorder != nullptr )
                engine4heroes::Blit( lordBorder->sprite, display, lordBorder->sprite.x(), lordBorder->sprite.y() );
            // The 52 px portrait (vtable +0x48, 0x34) is the Lord_Portrait window's bitmap: at its top left, clipped to it - which puts it
            // on the ring's hole (1280: the hole 49x48 from the window's 1,1; 1024: 47x48 from 3,3).
            if ( const engine4heroes::Sprite * face = lordPortrait != nullptr && context.heroPortrait ? context.heroPortrait( governor ) : nullptr ) {
                const engine4heroes::Rect window = lordPortrait->rect();
                const int32_t x = window.x;
                const int32_t y = window.y;
                const int32_t left = std::max( x, window.x ), top = std::max( y, window.y );
                const int32_t right = std::min( x + face->width(), window.x + window.width ), bottom = std::min( y + face->height(), window.y + window.height );
                if ( left < right && top < bottom )
                    engine4heroes::Blit( *face, left - x, top - y, display, left, top, right - left, bottom - top );
            }
        };
        // The whole screen with these buildings shown.
        const auto drawScene = [&]( const Mask shown, const bool live ) {
            const int64_t now = elapsed();
            shownTick = frameMs > 0 ? now / frameMs : 0;
            drawTownScreen( display, panel, faction, terrain, name, &events, &art, shown, purchase.town, ArmyRows{ visitors, &context.heroPortrait, dragRow, dragSlot, selectedRow, selectedSlot, splitMode, &context.armyInfo, statsView },
                            TownListView{ &context, townListOffset }, purchase.materials, live ? hoveredBuilding : -1, now );
            drawLordRing();
        };
        const auto redraw = [&]() {
            drawScene( visible(), true );
            // The dragged stack follows the pointer, in the red ring.
            if ( dragRow >= 0 ) {
                TownArmy garrison = garrisonArmy( *purchase.town );
                if ( const TownArmy * army = armyOf( dragRow, garrison ) ) {
                    const engine4heroes::Point mouse = events.getMouseCursorPos();
                    drawStack( display, ( *army )[static_cast<size_t>( dragSlot )], { mouse.x - 26, mouse.y - 26, 52, 52 }, &context.heroPortrait, true );
                }
            }
            display.render();
        };
        // A building bought (and what it replaces) fades in over the town rather than appearing:
        // the town as it was cross-fades into the town as it is. ðŸŸ¡ heroes4.exe's FUN_008B4C90 can
        // fade a building through 16 translucency levels (FUN_0059F090, 15 = invisible .. 0 =
        // opaque), yet the purchase handler FUN_008B4A80 passes "no fade" in the analysed build;
        // the fade here follows the game as the user sees it, its length (1 s) is a guess.
        const auto fadeBuildings = [&]( const Mask before ) {
            engine4heroes::Image from;
            engine4heroes::Image to;
            drawScene( before, false );
            engine4heroes::Copy( display, from );
            drawScene( visible(), false );
            engine4heroes::Copy( display, to );
            const auto start = std::chrono::steady_clock::now();
            constexpr int64_t durationMs = 1000;
            const size_t count = static_cast<size_t>( display.width() ) * static_cast<size_t>( display.height() );
            while ( events.HandleEvents( true, true ) ) {
                const int64_t elapsed = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - start ).count();
                if ( elapsed >= durationMs )
                    break;
                // 16 steps, as the original's translucency levels.
                const uint32_t level = static_cast<uint32_t>( elapsed * 16 / durationMs );
                const uint32_t * a = from.image();
                const uint32_t * b = to.image();
                uint32_t * out = display.image();
                for ( size_t i = 0; i < count; ++i ) {
                    if ( a[i] == b[i] ) {
                        out[i] = a[i];
                        continue;
                    }
                    uint32_t pixel = 0;
                    for ( uint32_t shift = 0; shift < 32; shift += 8 ) {
                        const uint32_t x = ( a[i] >> shift ) & 0xFFu, y = ( b[i] >> shift ) & 0xFFu;
                        pixel |= ( ( x * ( 16 - level ) + y * level ) / 16 ) << shift;
                    }
                    out[i] = pixel;
                }
                display.render();
            }
            redraw();
        };
        // A selection whose stack is gone moves to the first stack of the garrison, then of the
        // visitors (none when both are empty).
        const auto keepSelection = [&]() {
            TownArmy garrison = garrisonArmy( *purchase.town );
            if ( selectedRow >= 0 ) {
                const TownArmy * army = armyOf( selectedRow, garrison );
                if ( army != nullptr && !( *army )[static_cast<size_t>( selectedSlot )].empty() )
                    return;
            }
            selectedRow = selectedSlot = -1;
            for ( int32_t row = 0; row < 2 && selectedRow < 0; ++row )
                if ( const TownArmy * army = armyOf( row, garrison ) )
                    for ( size_t i = 0; i < army->size() && selectedRow < 0; ++i )
                        if ( !( *army )[i].empty() ) {
                            selectedRow = row;
                            selectedSlot = static_cast<int32_t>( i );
                        }
        };
        // A split drop (split mode or Shift): onto an empty slot or the same creature the split dialog
        // asks how many go there, the rest stays. False when nothing moved (a hero, one creature,
        // another creature, the same slot, Cancel, or the gate army's last stack gone).
        const auto splitStack = [&]( TownArmy & from, const size_t fromSlot, TownArmy & to, const size_t toSlot, const bool sameArmy, const bool keepLast,
                                     const engine4heroes::Point & mouse ) {
            TownArmySlot & source = from[fromSlot];
            TownArmySlot & target = to[toSlot];
            if ( source.hero || source.count < 2 || ( sameArmy && fromSlot == toSlot ) || !( target.empty() || ( !target.hero && target.creature == source.creature ) ) )
                return false;
            const Town::CreatureInfo * creature = Town::creatureInfoById( source.creature );
            const std::string title = "Split " + ( creature != nullptr ? creature->plural : std::string( "creatures" ) );
            const int32_t total = source.count + ( target.empty() ? 0 : target.count );
            const int32_t dest = Game::showSplitDialog( title, creaturePicture( creature, true ), source.count, target.empty() ? 0 : target.count, mouse.x, mouse.y, {},
                                                        Game::creaturePreviewPainter( source.creature ) );
            if ( dest <= 0 || ( keepLast && dest >= total && stackCount( from ) <= 1 ) )
                return false;
            Game::splitCreatureStack( source, target, dest ); // FUN_006467F0 (ARTIFACTS.md 4g)
            return true;
        };
        // Move Up (visitors -> garrison) and Move Down (garrison -> visitors): heroes only change rows
        // for the owner of the side they join (FUN_008B0FF0 / FUN_008B0F80), one per row. The army at
        // the gate keeps its last stack when it is the player's last army on the map.
        const auto moveRows = [&]( const bool up ) {
            if ( visitors == nullptr )
                return;
            TownArmy garrison = garrisonArmy( *purchase.town );
            if ( up )
                moveAll( *visitors, garrison, purchase.viewerOwns, context.visitorsMustRemain );
            else
                moveAll( garrison, *visitors, context.visitorsOwned, false );
            storeGarrison( *purchase.town, garrison );
            keepSelection();
            redraw();
        };
        // Purchase Building: after a purchase the town shows its new building (FUN_008B4A80 then
        // FUN_008B4C90), fading it in (fadeBuildings).
        const auto purchaseBuilding = [&]() {
            const Mask before = visible();
            const Mask builtBefore = purchase.town != nullptr ? purchase.town->townBuilt : 0;
            runBuyBuildingDialog( faction, purchase );
            if ( visible() != before )
                fadeBuildings( before );
            else
                redraw();
            // FUN_008B4A80 -> FUN_008961A0: a new Battle Academy (or the like) works on the heroes here at once.
            if ( purchase.town != nullptr && purchase.town->townBuilt != builtBefore && context.townVisit ) {
                context.townVisit();
                redraw();
            }
        };
        const auto open = [&]( const char * actionId ) {
            if ( std::string( actionId ) == "recruit_creatures" ) {
                runCastleWindow( faction, purchase );
                redraw();
                return;
            }
            if ( std::string( actionId ) == "purchase_building" ) {
                purchaseBuilding();
                return;
            }
            if ( std::string( actionId ) == "learn_spells" ) {
                // 0x008B7DD0: the guild's window, or without a guild no_mage_guild.misc.
                if ( context.town == nullptr || Game::Town::guildLevel( *context.town ) == 0 )
                    Game::showInformationMessage( Town::stringsText( "no_mage_guild.misc" ) );
                else
                    runMageGuild( faction, *context.town, &context );
                redraw();
                return;
            }
            if ( std::string( actionId ) == "marketplace" && purchase.materials != nullptr ) {
                // The town's marketplace trades at factor 3 (FUN_004BFF30 -> FUN_006C3B40), titled
                // market_place.misc over the instructions market_place_intro.misc in the top parchment.
                Game::showMarketplaceDialog( Town::stringsText( "market_place.misc" ), Town::stringsText( "market_place_intro.misc" ), *purchase.materials, 3 );
                redraw();
                return;
            }
            if ( std::string( actionId ) == "build_ship" ) {
                // FUN_008B8F10: not the viewer's town - town_cannot_build_boat_in_enemy; no free water
                // (FUN_0089D790) - town_no_place_for_boat; 1000 gold and 10 wood not affordable -
                // town_no_money_for_boat with the price; else town_buy_boat asked with the price, and
                // on Okay the ship is paid for and launched (FUN_0089DD60), then town_ship_built.
                // ðŸŸ¡ Not here: the message a town's +0x188 object gives instead (FUN_004BBB20).
                const std::vector<std::pair<int32_t, int32_t>> price{ { H4Map::MATERIAL_GOLD, 1000 }, { H4Map::MATERIAL_WOOD, 10 } };
                if ( !purchase.viewerOwns )
                    Game::showInformationMessage( "You cannot build boats in enemy towns." );
                else if ( !context.shipSpotFree || !context.shipSpotFree() || !context.launchShip )
                    Game::showInformationMessage( "There is no place to anchor a new ship." );
                else if ( purchase.materials == nullptr || ( *purchase.materials )[H4Map::MATERIAL_GOLD] < 1000 || ( *purchase.materials )[H4Map::MATERIAL_WOOD] < 10 )
                    Game::showAdventureMessage( "", "You cannot afford a new ship.", price );
                else if ( Game::askAdventureQuestion( "", "Do you wish to purchase a ship?", price ) ) {
                    ( *purchase.materials )[H4Map::MATERIAL_GOLD] -= 1000;
                    ( *purchase.materials )[H4Map::MATERIAL_WOOD] -= 10;
                    context.launchShip();
                    redraw();
                    Game::showInformationMessage( "You have built a new ship." );
                }
                redraw();
                return;
            }
            if ( std::string( actionId ) == "choose_governor" ) {
                // FUN_008BBC60 (K5, SKILLS.md 12): only the owner picks a governor (town.choose_lord_not_owner); the
                // candidates are the living heroes with Nobility in the garrison and in the army at the gate (when it is
                // the owner's), best first (context.governorCandidates). None: town.no_lords. Else the choose_lord dialog
                // (FUN_0069BE40); OK appoints the hero (FUN_0069DEE0) and shows whether the town took it, and the lord
                // ring is refreshed (FUN_008BB740).
                const std::vector<GovernorCandidate> candidates
                    = context.governorCandidates && purchase.town != nullptr ? context.governorCandidates( garrisonArmy( *purchase.town ), context.visitorsOwned ? visitors : nullptr )
                                                                             : std::vector<GovernorCandidate>{};
                if ( !purchase.viewerOwns )
                    Game::showInformationMessage( Town::stringsText( "town.choose_lord_not_owner" ) );
                else if ( candidates.empty() )
                    Game::showInformationMessage( Town::stringsText( "town.no_lords" ) );
                else {
                    const int32_t chosen = showChooseLordDialog( faction, name.empty() ? std::string( "the town" ) : name, candidates, context.heroPortrait );
                    if ( chosen >= 0 && context.appointGovernor ) {
                        const std::string message = context.appointGovernor( chosen );
                        if ( !message.empty() )
                            Game::showInformationMessage( message );
                    }
                }
                redraw();
                return;
            }
            if ( std::string( actionId ) == "hire_heroes" && purchase.town != nullptr && context.hireHero ) {
                // FUN_008B57A0: only the owner hires (town.buy_heroes_not_owner); the tavern sells one
                // hero a week - town +0x18C days left: 1 town_tavern_tomorrow.misc, more
                // town_tavern_empty.misc with %days - all in the plain message box (FUN_00844CE0).
                // Otherwise the hire-hero dialog (FUN_00743F40) with the owner's gold, or none when
                // the garrison has no free slot (FUN_0063FC80); the hero bought joins the garrison
                // (FUN_0063FAA0) and the tavern waits 7 days. ðŸŸ¡ Not here: the message a town's +0x188
                // object gives instead (FUN_004BBB20), as for Build Ship.
                H4Map::PlacedObject & town = *purchase.town;
                if ( !purchase.viewerOwns )
                    Game::showInformationMessage( "You can only recruit heroes in your own towns." );
                else if ( town.townTavernDays == 1 )
                    Game::showInformationMessage( "You can hire another hero from this tavern tomorrow." );
                else if ( town.townTavernDays > 1 )
                    Game::showInformationMessage( "You can hire another hero from this tavern in " + std::to_string( town.townTavernDays ) + " days." );
                else {
                    TownArmy garrison = garrisonArmy( town );
                    TownArmySlot * free = nullptr;
                    for ( TownArmySlot & slot : garrison )
                        if ( free == nullptr && slot.empty() )
                            free = &slot;
                    const int32_t hero = context.hireHero( free != nullptr );
                    if ( hero >= 0 && free != nullptr ) {
                        *free = { true, -1, 0, hero };
                        storeGarrison( town, garrison );
                        town.townTavernDays = 7;
                        keepSelection();
                        // FUN_008B57A0 -> FUN_008961A0: the new hero gets the town's visit buildings.
                        if ( context.townVisit ) {
                            redraw();
                            context.townVisit();
                        }
                    }
                }
                redraw();
                return;
            }
            if ( ( std::string( actionId ) == "learn_skills" || std::string( actionId ) == "seminary" ) && purchase.town != nullptr && context.learnSkills ) {
                // FUN_008B87A0 (seminary, 0x1B) / FUN_008B88B0 (university, 0x1E): the course dialog
                // FUN_0083D7F0, titled with the building's name, over the garrison and the gate.
                const bool seminary = std::string( actionId ) == "seminary";
                const Town::BuildingInfo * info = Town::buildingInfo( factionIndex, seminary ? Town::SEMINARY : Town::UNIVERSITY );
                TownArmy garrison = garrisonArmy( *purchase.town );
                context.learnSkills( info != nullptr ? info->name : std::string( seminary ? "Seminary" : "University" ), seminary, garrison, visitors );
                redraw();
                return;
            }
            if ( std::string( actionId ) == "undead_transformer" && purchase.town != nullptr ) {
                // FUN_008B8560: the transformer over the garrison and the army at the gate; the rows
                // refresh after it (FUN_00644CD0).
                TownArmy garrison = garrisonArmy( *purchase.town );
                showUndeadTransformer( garrison, purchase.viewerOwns, visitors, context.visitorsOwned, context.heroPortrait );
                storeGarrison( *purchase.town, garrison );
                keepSelection();
                redraw();
                return;
            }
            if ( std::string( actionId ) == "purchase_equipment" && purchase.town != nullptr && purchase.materials != nullptr && context.giveArtifacts ) {
                // 0x008B8060: with no stack in the garrison nor at the gate (FUN_0063FCB0 on both) the
                // plain message no_armies_for_blacksmith.text; else the town's shop t_blacksmith_window
                // (FUN_0059ACC0), titled with the faction's blacksmith (traits 0x0A +4), its shelves
                // layers.dialog.blacksmith.<faction> and its fixed stock - the -1 ended artifact id
                // lists at 0x00A5B078 (potions) / 0x00A5B07C (gear), two per faction, by town +0x118.
                // The rows refresh after it (FUN_00644CD0).
                struct Stock
                {
                    const char * shelves;
                    std::vector<std::string> gear;
                    std::vector<std::string> potions;
                };
                static const std::array<Stock, 6> stock{ {
                    { "life", { "artifacts.weapons.LongSword", "artifacts.armor.Plate Mail" },
                      { "artifacts.potions.Potion of Restoration", "artifacts.potions.Holy Water", "artifacts.potions.Potion of Healing", "artifacts.potions.Potion of Mirth",
                        "artifacts.potions.Potion of Precognition" } },
                    { "order", { "artifacts.armor.Chain Mail", "artifacts.staves.Mage Staff", "artifacts.item.Telescope" },
                      { "artifacts.potions.Potion of Restoration", "artifacts.potions.Potion of Precognition", "artifacts.potions.Potion of Cold",
                        "artifacts.potions.Vial of Binding Liquid", "artifacts.potions.Potion of Fire Resistance" } },
                    { "death", { "artifacts.armor.Chain Mail", "artifacts.weapons.LongSword", "artifacts.shields.Shield" },
                      { "artifacts.potions.Potion of Restoration", "artifacts.potions.Vial of Poison", "artifacts.potions.Vial of Cloud of Despair",
                        "artifacts.potions.Vial of Choking Gas", "artifacts.potions.Potion of Precognition" } },
                    { "chaos", { "artifacts.bows.Crossbow", "artifacts.weapons.GreatSword" },
                      { "artifacts.potions.Potion of Restoration", "artifacts.potions.Vial of Kreegan Fire", "artifacts.potions.Vial of Acid",
                        "artifacts.potions.Potion of Precognition", "artifacts.potions.Potion of Mana" } },
                    { "nature", { "artifacts.armor.Leather", "artifacts.bows.Longbow", "artifacts.shields.Shield" },
                      { "artifacts.potions.Potion of Restoration", "artifacts.potions.Potion of Precognition", "artifacts.potions.Potion of Strength",
                        "artifacts.potions.Potion of Health", "artifacts.potions.Potion of Mana" } },
                    { "might", { "artifacts.weapons.Axe", "artifacts.weapons.GreatSword", "artifacts.armor.Leather", "artifacts.shields.Shield" },
                      { "artifacts.potions.Potion of Restoration", "artifacts.miscellaneous.potions.Potion of Resistance", "artifacts.potions.Potion of Endurance",
                        "artifacts.potions.Potion of Quickness", "artifacts.potions.Potion of Precognition" } },
                } };
                TownArmy garrison = garrisonArmy( *purchase.town );
                const auto empty = []( const TownArmy & army ) {
                    for ( const TownArmySlot & slot : army )
                        if ( !slot.empty() )
                            return false;
                    return true;
                };
                const bool gate = visitors != nullptr && !empty( *visitors );
                if ( empty( garrison ) && !gate )
                    Game::showInformationMessage( "There are no armies in town to make a purchase." );
                else if ( factionIndex >= 0 && factionIndex < static_cast<int32_t>( stock.size() ) ) {
                    const Stock & shop = stock[static_cast<size_t>( factionIndex )];
                    const Town::BuildingInfo * info = Town::buildingInfo( factionIndex, Town::BLACKSMITH );
                    int32_t & gold = ( *purchase.materials )[H4Map::MATERIAL_GOLD];
                    const std::function<const engine4heroes::Sprite *( int32_t )> large
                        = context.heroPortraitLarge ? context.heroPortraitLarge : std::function<const engine4heroes::Sprite *( int32_t )>{};
                    Game::showBlacksmithDialog(
                        info != nullptr ? info->name : std::string( "Blacksmith" ), shop.gear, shop.potions, gold, garrison, context.heroPortrait, large,
                        [&]( const int32_t row, const int32_t slot, const std::vector<std::string> & artifacts ) {
                            // A hero: into its pack; a creature stack: into the stack's own.
                            TownArmy & buyers = row == 1 && gate ? *visitors : garrison;
                            if ( slot < 0 || slot >= 7 || buyers[static_cast<size_t>( slot )].empty() )
                                return;
                            TownArmySlot & buyer = buyers[static_cast<size_t>( slot )];
                            if ( buyer.hero )
                                context.giveArtifacts( buyer.heroIndex, artifacts );
                            else {
                                buyer.artifacts.insert( buyer.artifacts.end(), artifacts.begin(), artifacts.end() );
                                if ( &buyers == &garrison )
                                    storeGarrison( *purchase.town, garrison );
                                std::cout << "Bought " << artifacts.size() << " artifacts for a creature stack; " << buyer.artifacts.size() << " in its pack" << std::endl;
                            }
                        },
                        gate ? visitors : nullptr, shop.shelves );
                }
                redraw();
                return;
            }
            if ( std::string( actionId ) == "visit_prisoners" ) {
                // FUN_008A68C0 (t_town_prison_window): with nobody held it shows
                // town_prison_no_prisoners.misc in the message box (FUN_00844CE0) and closes. The
                // engine has no town prisoners yet (heroes are only taken in combat), so the cells are
                // always empty.
                Game::showInformationMessage( "The prison cells are empty." );
                redraw();
                return;
            }
            // View Caravans for this town: those heading for it (caravan_view.title_town "View Caravans for %Town.",
            // or caravan_view.no_caravans_town in the message box).
            const auto viewCaravansHere = [&]() {
                const auto fillTown = [&]( std::string text ) {
                    for ( const char * token : { "%Town", "%town" } )
                        for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + name.size() ) )
                            text.replace( at, std::string( token ).size(), name );
                    return text;
                };
                showCaravanView( fillTown( Town::stringsText( "caravan_view.title_town" ) ), fillTown( Town::stringsText( "caravan_view.no_caravans_town" ) ),
                                 context.caravansToTown ? context.caravansToTown() : std::vector<CaravanEntry>{}, context.heroPortrait );
            };
            // Manage Arrivals (FUN_008BC390 choice 3, the town menu's Manage Caravans): the caravans camped outside
            // (FUN_00682B80 / FUN_00682E10), then the rows refresh (FUN_008B6410).
            const auto manageArrivals = [&]() { showCaravanArrivals( faction, name, context ); };
            if ( std::string( actionId ) == "manage_caravans" ) {
                manageArrivals();
                redraw();
                return;
            }
            if ( std::string( actionId ) == "view_caravans" ) {
                viewCaravansHere();
                redraw();
                return;
            }
            // The town menu's Create Caravans (town_create_caravan.misc; offered only with the building).
            if ( std::string( actionId ) == "create_caravans" ) {
                showCaravanCreate( faction, name, context );
                redraw();
                return;
            }
            if ( std::string( actionId ) == "caravans" ) {
                // FUN_008BC390: without the caravan building caravan.no_caravan_building (the message
                // box); else the hub, whose choice opens Create (FUN_008BC680), View (FUN_00695FA0 /
                // FUN_006962A0) or Manage Arrivals (FUN_00682B80).
                if ( context.town == nullptr || ( context.town->townBuilt & Town::bit( Town::CARAVAN ) ) == 0 ) {
                    Game::showInformationMessage( Town::stringsText( "caravan.no_caravan_building" ) );
                    redraw();
                    return;
                }
                const int32_t choice = Game::showCaravanHub( faction );
                redraw();
                if ( choice == 1 )
                    showCaravanCreate( faction, name, context );
                else if ( choice == 2 )
                    viewCaravansHere();
                else if ( choice == 3 )
                    manageArrivals();
                redraw();
                return;
            }
            if ( const TownAction * action = findAction( actionId ) )
                runDialog( faction, action->dialog );
            redraw();
        };
        // A building's description (FUN_008B9360): the t_basic_dialog centred on the screen, the
        // building's name as its title, its help text and Okay. Every building's right click, and the
        // left click of a building with nothing else to do.
        const auto buildingHelp = [&]( const int32_t building ) {
            if ( const Town::BuildingInfo * info = Town::buildingInfo( factionIndex, building ) )
                Game::showAdventureMessage( info->name, info->help, {} );
            redraw();
        };
        // What clicking a building does (FUN_008AED50's handlers, TOWN_SCREEN.md 5c). The dialogs
        // other than Purchase Building are still shells.
        const auto clickBuilding = [&]( const int32_t building ) {
            if ( building <= Town::CITY_HALL )
                open( "purchase_building" );
            else if ( building <= Town::CASTLE )
                open( "recruit_creatures" );
            else if ( building >= Town::DWELLING_FIRST && building <= Town::DWELLING_LAST )
            {
                runRecruitDialog( faction, purchase, building );
                redraw();
            }
            else if ( ( building >= Town::MAGE_GUILD_1 && building <= Town::MAGE_GUILD_5 ) || building == Town::LIBRARY_1 || building == Town::LIBRARY_2 )
                open( "learn_spells" ); // the libraries share the guild's handler (0x008B7DD0)
            else if ( building == Town::TAVERN )
                open( "hire_heroes" );
            else if ( building == Town::BLACKSMITH )
                open( "purchase_equipment" );
            else if ( building == Town::CARAVAN )
                open( "caravans" );
            else if ( building == Town::PRISON )
                open( "visit_prisoners" );
            else if ( building == Town::SHIPYARD ) // FUN_008AED50 binds FUN_008B8F10 to it
                open( "build_ship" );
            else if ( building == Town::SKELETON_TRANSFORMER )
                open( "undead_transformer" );
            else if ( building == Town::UNIVERSITY )
                open( "learn_skills" );
            else if ( building == Town::SEMINARY )
                open( "seminary" );
            else if ( building == Town::TREASURY && purchase.town != nullptr ) {
                // FUN_008B9550: the t_basic_dialog centred, titled with the treasury's name, the text
                // treasury_left_click.town with %material_list = the last payout (town +0x128 >> 8, in
                // gold; ðŸŸ¡ the list's wording, FUN_007503E0, not traced: "<n> gold" here), Okay, and
                // the gold icon with that amount (FUN_0055A040).
                const int32_t earned = purchase.town->townTreasuryPayout >> 8;
                std::string text = Town::stringsText( "treasury_left_click.town" );
                if ( const size_t at = text.find( "%material_list" ); at != std::string::npos )
                    text.replace( at, 14, std::to_string( earned ) + " gold" );
                const Town::BuildingInfo * info = Town::buildingInfo( factionIndex, building );
                Game::showAdventureMessage( info != nullptr ? info->name : std::string( "Treasury" ), text, { { H4Map::MATERIAL_GOLD, earned } } );
                redraw();
            }
            else if ( building == Town::MANA_VORTEX && purchase.town != nullptr ) {
                // FUN_008B9F40: still recharging (town +0x12C days) - already_used_singular / _plural
                // with %days_remaining; not the viewer's town - not_owner; no stack in the garrison nor
                // at the gate - the building's description (FUN_008B9360); else the heroes' checks and
                // the dialog (context.manaVortex), after which the vortex waits 7 days (FUN_0089E1A0)
                // and the rows refresh. All in the plain message box (FUN_00844CE0). ðŸŸ¡ Not here: the
                // message a town's +0x188 object gives instead (FUN_004BBB20), as for Build Ship.
                H4Map::PlacedObject & town = *purchase.town;
                TownArmy garrison = garrisonArmy( town );
                const bool anyStack = stackCount( garrison ) > 0 || ( visitors != nullptr && stackCount( *visitors ) > 0 );
                if ( town.townVortexDays == 1 )
                    Game::showInformationMessage( Town::stringsText( "mana_vortex.already_used_singular.town" ) );
                else if ( town.townVortexDays > 1 ) {
                    std::string text = Town::stringsText( "mana_vortex.already_used_plural.town" );
                    if ( const size_t at = text.find( "%days_remaining" ); at != std::string::npos )
                        text.replace( at, 15, std::to_string( town.townVortexDays ) );
                    Game::showInformationMessage( text );
                }
                else if ( !purchase.viewerOwns )
                    Game::showInformationMessage( Town::stringsText( "mana_vortex.not_owner.town" ) );
                else if ( !anyStack ) {
                    buildingHelp( building );
                    return;
                }
                else if ( context.manaVortex ) {
                    const Town::BuildingInfo * info = Town::buildingInfo( factionIndex, building );
                    if ( context.manaVortex( info != nullptr ? info->name : std::string( "Mana Vortex" ), garrison, visitors ) ) {
                        town.townVortexDays = 7;
                        keepSelection();
                    }
                }
                redraw();
            }
            // The creature portal: FUN_008AED50 binds FUN_008B13B0, as its panel ring's left click.
            else if ( building == Town::CREATURE_PORTAL ) {
                runRecruitDialog( faction, purchase, building );
                redraw();
            }
            // The rest keep FUN_008B9360 on the left click too.
            else
                buildingHelp( building );
        };

        // The town menu: the panel's menu button unrolls the scroll with every action this town
        // offers, sitting just above the button.
        const auto townMenu = [&]() {
            std::vector<const TownAction *> offered;
            std::vector<ScrollMenuEntry> entries;
            for ( const TownAction & action : townActions ) {
                if ( action.label == nullptr || ( action.faction != nullptr && faction != action.faction ) )
                    continue;
                // FUN_008B2B60 offers an entry only with its building: Hire Heroes the tavern
                // (FUN_00418B90(9)), Learn Spells the first mage guild (0x14), Purchase Equipment the
                // blacksmith (0x0A), Visit Prisoners the prison (+0xA4 bit 8), the Undead Transformer
                // (+0xA8 bit 0 = 0x20), Learn Skills the university (bit 0x1E), Build Ship the shipyard
                // (bit 6), the three caravan entries the caravan building (bit 7). Choose Governor only in
                // the current player's own town (0x008B395D). ðŸŸ¡ Marketplace depends on a global flag
                // (FUN_007C9180, 0x00AC1179) not decoded - always offered here.
                static const std::map<std::string, int32_t> required{ { "hire_heroes", Town::TAVERN },
                                                                      { "learn_spells", Town::MAGE_GUILD_1 },
                                                                      { "purchase_equipment", Town::BLACKSMITH },
                                                                      { "visit_prisoners", Town::PRISON },
                                                                      { "undead_transformer", Town::SKELETON_TRANSFORMER },
                                                                      { "learn_skills", Town::UNIVERSITY },
                                                                      { "seminary", Town::SEMINARY },
                                                                      { "build_ship", Town::SHIPYARD },
                                                                      { "create_caravans", Town::CARAVAN },
                                                                      { "view_caravans", Town::CARAVAN },
                                                                      { "manage_caravans", Town::CARAVAN } };
                if ( const auto need = required.find( action.id );
                     need != required.end() && ( purchase.town == nullptr || ( purchase.town->townBuilt & Town::bit( need->second ) ) == 0 ) )
                    continue;
                if ( std::string( action.id ) == "choose_governor" && !purchase.viewerOwns )
                    continue;
                offered.push_back( &action );
                entries.push_back( { action.label, {} } );
            }
            // As the original places it: just left of the menu button, the rolled end at the
            // bottom of the screen (over the panel). The scroll is its 102 px top bar, the rows,
            // then 66 px of rolled end; the body fits the rows as showScrollMenu lays them out
            // (long entries wrap onto two lines).
            const Button * menu = panel.button( "menu_button" );
            const int32_t bodyHeight = 0;
            int32_t rows = 0;
            for ( const ScrollMenuEntry & entry : entries ) {
                const engine4heroes::Text text{ entry.first, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
                rows += ( text.width() > 128 ? 44 : 28 ) + 3;
            }
            const int32_t height = 102 + ( rows + 9 ) + 66; // body = the rows from y 106, + 8 below the last, - 102
            const int32_t x = menu != nullptr ? std::clamp( menu->area.x - 215, 0, display.width() - 212 ) : 0;
            const int32_t y = std::max( 0, display.height() - height );
            const int32_t choice = showScrollMenu( entries, x, y, bodyHeight );
            if ( choice >= 0 && choice < static_cast<int32_t>( offered.size() ) )
                open( offered[static_cast<size_t>( choice )]->id );
            else
                redraw();
        };

        redraw();
        if ( const char * shot = std::getenv( "H4_TOWN_SCREEN_SHOT" ) ) {
            // Tests: the screen as it opens saved to that file, and the game ends.
            engine4heroes::save( display, shot );
            if ( std::getenv( "H4_TOWN_SCREEN_LEAVE" ) != nullptr )
                return -1; // ... or the screen is left at once, the game going on (K5's leaving test)
            std::_Exit( EXIT_SUCCESS );
        }
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) )
                return -1;

            // The town's hot keys (strings.text.h4d, "Town Hotkeys").
            if ( events.isKeyPressed( engine4heroes::Key::KEY_B ) ) {
                open( "purchase_building" );
                continue;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_C ) ) {
                open( "recruit_creatures" );
                continue;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_H ) ) {
                open( "hire_heroes" );
                continue;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_M ) ) {
                open( "learn_spells" );
                continue;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_S ) ) {
                open( "split_creatures" );
                continue;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_A ) ) {
                open( "caravans" );
                continue;
            }

            const auto clicked = [&]( const std::string & pieceName ) {
                const Piece * piece = panel.find( pieceName );
                if ( piece == nullptr ) {
                    const Button * b = panel.button( pieceName );
                    return b != nullptr && clickSound( events, b->area );
                }
                return clickSound( events, piece->rect() );
            };
            // Split mode's pointer over the rows (cursor.split, as the army screen; ðŸŸ¡ its hot spot the centre).
            {
                static const std::vector<Piece> splitCursor = loadPieces( "layers.cursor.split.h4d" );
                const auto [row, slot] = slotUnder( events.getMouseCursorPos() );
                const bool wanted = splitMode && dragRow < 0 && row >= 0 && !splitCursor.empty() && !splitCursor.front().sprite.empty();
                if ( wanted != splitCursorShown ) {
                    splitCursorShown = wanted;
                    if ( wanted )
                        Cursor::Get().setCustomImage( splitCursor.front().sprite, { splitCursor.front().sprite.width() / 2, splitCursor.front().sprite.height() / 2 } );
                    else
                        Cursor::Get().SetThemes( Cursor::POINTER, true );
                }
            }
            // A right click on a panel button: the help table rows the window ctor (FUN_008AD9D0) and
            // the army panel (FUN_008B0210) give them with FUN_0074BE10 - OK "shared/ok", the menu
            // "town_screen/main_menu", the creature stats and skills buttons "town_screen/stats_button"
            // and "skills_button", move up / down "shared/move_adjacent_to_garrison" and
            // "move_garrison_to_adjacent", the split button "town_screen/split" - shown by the
            // generic right-click help under the button.
            if ( events.isMouseRightButtonPressed() ) {
                struct ButtonHelp
                {
                    const char * piece;
                    const char * window;
                    const char * item;
                };
                static constexpr std::array<ButtonHelp, 8> buttonHelp{ { { "ok_button", "shared", "ok" },
                                                                          { "menu_button", "town_screen", "main_menu" },
                                                                          { "creature_stats_button", "town_screen", "stats_button" },
                                                                          { "creature_skills_button", "town_screen", "skills_button" },
                                                                          { "move_up", "shared", "move_adjacent_to_garrison" },
                                                                          { "move_down", "shared", "move_garrison_to_adjacent" },
                                                                          { "split_button", "town_screen", "split" },
                                                                          { "single_split_button", "town_screen", "split" } } };
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                bool shown = false;
                for ( const ButtonHelp & help : buttonHelp ) {
                    if ( ( std::string( help.piece ) == "split_button" && singleRow ) || ( std::string( help.piece ) == "single_split_button" && !singleRow ) )
                        continue;
                    engine4heroes::Rect area{ 0, 0, 0, 0 };
                    if ( const Button * b = panel.button( help.piece ) )
                        area = b->area;
                    else if ( const Piece * piece = panel.find( help.piece ) )
                        area = piece->rect();
                    if ( area.width <= 0 || !( area & mouse ) )
                        continue;
                    const std::string text = Game::interfaceRightClickText( help.window, help.item );
                    if ( !text.empty() )
                        showRightClickHelp( text, area.x + area.width / 2, area.y + area.height );
                    redraw();
                    shown = true;
                    break;
                }
                if ( shown )
                    continue;
            }
            // A right click on a material's icon or amount: the town's materials row is the shared
            // material display (FUN_008AC0C0 -> FUN_0078FDA0), whose icons and "<material>_number"
            // texts take table.interface's "material_display" rows ("Gold is vital for purchasing
            // both troops and buildings."), shown by the generic right-click help under the piece.
            if ( purchase.materials != nullptr && events.isMouseRightButtonPressed() ) {
                static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> materialKeys{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                const Piece * hit = nullptr;
                const char * key = nullptr;
                for ( const char * material : materialKeys )
                    for ( const std::string & pieceName : { std::string( material ), std::string( material ) + "_number" } )
                        if ( const Piece * piece = panel.find( pieceName ); piece != nullptr && hit == nullptr && ( piece->rect() & mouse ) ) {
                            hit = piece;
                            key = material;
                        }
                if ( hit != nullptr ) {
                    const std::string text = Game::interfaceRightClickText( "material_display", key );
                    if ( !text.empty() ) {
                        showRightClickHelp( text, hit->rect().x + hit->rect().width / 2, hit->rect().y + hit->rect().height );
                        redraw();
                    }
                    continue;
                }
            }
            // A right click on a stack: the slot window's right-click text (window +0x80), which the
            // row's refresh (FUN_00644CD0) takes from the stack (vtable +0x80) - a creature's Long Help
            // Text (FUN_0063E800, record +0xA4), a hero's class description (FUN_0072B5D0) - shown by
            // the generic right-click help (FUN_007200A0) under the ring. An empty slot has none.
            if ( dragRow < 0 && events.isMouseRightButtonPressed() ) {
                const auto [row, slot] = slotUnder( events.getMouseCursorPos() );
                TownArmy garrison = garrisonArmy( *purchase.town );
                const TownArmy * army = row >= 0 ? armyOf( row, garrison ) : nullptr;
                if ( army != nullptr && !( *army )[static_cast<size_t>( slot )].empty() ) {
                    const TownArmySlot & stack = ( *army )[static_cast<size_t>( slot )];
                    std::string text;
                    if ( stack.hero )
                        text = context.heroHelp ? context.heroHelp( stack.heroIndex ) : std::string();
                    else if ( const Town::CreatureInfo * creature = Town::creatureInfoById( stack.creature ) )
                        text = creature->longHelp;
                    if ( !text.empty() ) {
                        const engine4heroes::Rect ring = armyPortraits( display, panel, singleRow )[static_cast<size_t>( row )][static_cast<size_t>( slot )];
                        showRightClickHelp( text, ring.x + ring.width / 2, ring.y + ring.height );
                        redraw();
                    }
                    continue;
                }
            }
            // The army rows: a press on a stack, then either a click (released where it was pressed)
            // or a drag (moved away while held).
            {
                const bool leftDown = events.isMouseLeftButtonPressed();
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                if ( leftDown && !wasLeftDown && dragRow < 0 ) {
                    const auto [row, slot] = slotUnder( mouse );
                    TownArmy garrison = garrisonArmy( *purchase.town );
                    const TownArmy * army = row >= 0 ? armyOf( row, garrison ) : nullptr;
                    if ( army != nullptr && !( *army )[static_cast<size_t>( slot )].empty() ) {
                        pressRow = row;
                        pressSlot = slot;
                        pressPoint = mouse;
                    }
                }
                wasLeftDown = leftDown;
                // Held and moved a few pixels: the stack is lifted.
                if ( pressRow >= 0 && dragRow < 0 && leftDown && ( std::abs( mouse.x - pressPoint.x ) > 3 || std::abs( mouse.y - pressPoint.y ) > 3 ) ) {
                    dragRow = pressRow;
                    dragSlot = pressSlot;
                }
                if ( pressRow >= 0 && dragRow < 0 && !leftDown ) {
                    // A click: on the selected stack it opens the army screen, on another it selects it.
                    const int32_t row = pressRow, slot = pressSlot;
                    pressRow = pressSlot = -1;
                    events.MouseClickLeft(); // the click is the ring's, not the panel's
                    if ( row == selectedRow && slot == selectedSlot ) {
                        if ( context.openArmyScreen ) {
                            TownArmy garrison = garrisonArmy( *purchase.town );
                            context.openArmyScreen( garrison, visitors, row, slot );
                            storeGarrison( *purchase.town, garrison );
                            keepSelection();
                        }
                    }
                    else {
                        selectedRow = row;
                        selectedSlot = slot;
                    }
                    redraw();
                    continue;
                }
                if ( dragRow >= 0 ) {
                    if ( !leftDown ) {
                        const auto [row, slot] = slotUnder( mouse );
                        if ( row >= 0 ) {
                            TownArmy garrison = garrisonArmy( *purchase.town );
                            TownArmy * from = armyOf( dragRow, garrison );
                            TownArmy * to = armyOf( row, garrison );
                            const bool keepLast = dragRow == 1 && context.visitorsMustRemain;
                            const bool split = splitMode || ( LocalEvent::getCurrentKeyModifiers() & engine4heroes::KEY_MODIFIER_SHIFT ) != 0;
                            bool moved = false;
                            if ( from != nullptr && to != nullptr ) {
                                if ( split && splitStack( *from, static_cast<size_t>( dragSlot ), *to, static_cast<size_t>( slot ), row == dragRow, keepLast, mouse ) ) {
                                    moved = true;
                                    splitMode = false; // split mode lasts one split (FUN_008B1B40)
                                }
                                else if ( !split )
                                    moved = dropStack( *from, static_cast<size_t>( dragSlot ), *to, static_cast<size_t>( slot ), row == dragRow, keepLast );
                            }
                            if ( moved ) {
                                storeGarrison( *purchase.town, garrison );
                                // The selection goes with the stack dropped (FUN_00646D40).
                                selectedRow = row;
                                selectedSlot = slot;
                            }
                        }
                        dragRow = dragSlot = -1;
                        pressRow = pressSlot = -1;
                        keepSelection();
                        events.MouseClickLeft(); // the release is the drop, not a click
                    }
                    redraw();
                    continue;
                }
            }
            // The split button toggles split mode (FUN_008B1A10).
            if ( clicked( singleRow ? "single_split_button" : "split_button" ) ) {
                splitMode = !splitMode;
                redraw();
                continue;
            }
            if ( const Button * up = panel.button( "move_up" ); up != nullptr && clickSound( events, up->area ) ) {
                moveRows( true );
                continue;
            }
            if ( const Button * down = panel.button( "move_down" ); down != nullptr && clickSound( events, down->area ) ) {
                moveRows( false );
                continue;
            }
            if ( clicked( "ok_button" ) )
                return -1;
            // The creature scroll's Stats / Skills buttons (FUN_008AFF90 / FUN_008AFF60).
            if ( const Button * stats = panel.button( "creature_stats_button" ); stats != nullptr && clickSound( events, stats->area ) ) {
                statsView = true;
                redraw();
                continue;
            }
            if ( const Button * skills = panel.button( "creature_skills_button" ); skills != nullptr && clickSound( events, skills->area ) ) {
                statsView = false;
                redraw();
                continue;
            }
            // The town list: a click on another town goes there (the caller opens it); the wheel or
            // the scroll bar's arrows scroll it.
            {
                bool handled = false;
                for ( size_t slot = 0; slot < listRows.size() && !handled; ++slot ) {
                    const size_t index = townListOffset + slot;
                    if ( index >= context.townList.size() || !clickSound( events, listRows[slot] ) )
                        continue;
                    if ( static_cast<int32_t>( index ) != context.townListCurrent ) {
                        if ( context.townListOffset != nullptr )
                            *context.townListOffset = static_cast<int32_t>( townListOffset );
                        return static_cast<int32_t>( index );
                    }
                    handled = true;
                }
                if ( listMaximum > 0 && !listRows.empty() ) {
                    const engine4heroes::Rect listArea{ listRows.front().x, listRows.front().y, listRows.front().width,
                                                        listRows.back().y + listRows.back().height - listRows.front().y };
                    const Piece * bar = panel.find( "scrollbar" );
                    const engine4heroes::Rect barArea = bar != nullptr ? bar->rect() : engine4heroes::Rect{ 0, 0, 0, 0 };
                    // The scroll bar as drawTownListScrollbar lays it out (Up 50 px, Down 56 px, the thumb between),
                    // a page the rows shown; the wheel over the list.
                    if ( bar != nullptr ) {
                        listScroll.setPage( static_cast<int32_t>( listRows.size() ) );
                        if ( handleVerticalScroll( listScroll, barArea, townListOffset, listMaximum, events, listArea, &handled ) )
                            handled = true;
                    }
                    else if ( events.isMouseWheelUpInArea( listArea ) && townListOffset > 0 ) {
                        --townListOffset;
                        handled = true;
                    }
                    else if ( events.isMouseWheelDownInArea( listArea ) && townListOffset < listMaximum ) {
                        ++townListOffset;
                        handled = true;
                    }
                }
                if ( handled ) {
                    redraw();
                    continue;
                }
            }
            if ( panel.button( "menu_button" ) != nullptr && clickSound( events, panel.button( "menu_button" )->area ) ) {
                townMenu();
                continue;
            }
            // K5: the lord ring, while it is there - a click opens Choose Governor (FUN_008B0210 binds lord_portrait to FUN_008BBC60);
            // a right click shows its help, town_lord_portrait_help_balloon.misc (🟡 heroes4.exe shows it as the balloon help).
            if ( events.isMouseCursorPosInArea( lordArea() ) && ( events.MouseClickLeft( lordArea() ) || events.isMouseRightButtonPressedInArea( lordArea() ) ) ) {
                const int32_t governor = ringGovernor();
                if ( governor >= 0 ) {
                    if ( events.isMouseRightButtonPressedInArea( lordArea() ) ) {
                        if ( context.governorRingHelp )
                            Game::showInformationMessage( context.governorRingHelp( governor ) );
                        redraw();
                    }
                    else {
                        AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                        open( "choose_governor" );
                    }
                    continue;
                }
            }
            bool opened = false;
            for ( const auto & [ring, building] : dwellingRings( panel, *purchase.town ) ) {
                if ( clickSound( events, ring ) ) {
                    runRecruitDialog( faction, purchase, building );
                    redraw();
                    opened = true;
                    break;
                }
                if ( events.isMouseRightButtonPressedInArea( ring ) ) {
                    showGrowthPopup( factionIndex, *purchase.town, building );
                    redraw();
                    opened = true;
                    break;
                }
            }
            if ( opened )
                continue;
            // The buildings, above the panel's top edge (the panel covers the view's bottom).
            {
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                const Piece * view = panel.find( "town_image" );
                const bool inView = view == nullptr || view->rect() & mouse;
                const int32_t building = inView ? buildingAt( art, factionIndex, visible(), townViewPoint( mouse, display.width(), townViewTopOn( panel, display.width() ) ) ) : -1;
                if ( building >= 0 && clickSound( events ) ) {
                    clickBuilding( building );
                    continue;
                }
                if ( building >= 0 && events.isMouseRightButtonPressed() ) {
                    buildingHelp( building );
                    continue;
                }
            }

            // The building under the pointer (lit up), and the animations' next step.
            bool changed = frameMs > 0 && elapsed() / frameMs != shownTick;
            {
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                const Piece * view = panel.find( "town_image" );
                const bool inView = view == nullptr || view->rect() & mouse;
                const int32_t building = inView && dragRow < 0 ? buildingAt( art, factionIndex, visible(), townViewPoint( mouse, display.width(), townViewTopOn( panel, display.width() ) ) ) : -1;
                if ( building != hoveredBuilding ) {
                    hoveredBuilding = building;
                    changed = true;
                }
            }

            // Button looks follow the pointer: redraw only when what it is over or holds changes.
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : panel.buttons )
                if ( events.isMouseCursorPosInArea( b.area ) )
                    hover = b.area;
            // The town list scroll bar's arrows press like buttons (drawTownListScrollbar).
            if ( const Piece * bar = listMaximum > 0 ? panel.find( "scrollbar" ) : nullptr ) {
                const engine4heroes::Rect r = bar->rect();
                for ( const engine4heroes::Rect arrow : { engine4heroes::Rect{ r.x, r.y, r.width, 50 }, engine4heroes::Rect{ r.x, r.y + r.height - 56, r.width, 56 } } )
                    if ( events.isMouseCursorPosInArea( arrow ) )
                        hover = arrow;
            }
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( !( hover == lastHover ) || held != lastHeld || changed ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        return -1;
    }

    std::string & objectDialogPreviewPath()
    {
        static std::string path;
        return path;
    }

    std::string shortMaterialAmount( const int32_t amount )
    {
        return shortAmount( amount );
    }

    void setObjectDialogPreview( const std::string & path )
    {
        objectDialogPreviewPath() = path;
    }

    // After a dialog's first draw: in preview mode, save it and say so (the dialog then returns).
    bool savedObjectDialogPreview( engine4heroes::Image & display, const engine4heroes::Image & under )
    {
        if ( objectDialogPreviewPath().empty() )
            return false;
        engine4heroes::save( display, objectDialogPreviewPath() );
        objectDialogPreviewPath().clear();
        engine4heroes::Copy( under, display );
        return true;
    }

    // `source` stretched to w x h (each axis on its own): each pixel the average of the source pixels it covers.
    static engine4heroes::Sprite stretchedPicture( const engine4heroes::Sprite & source, const int32_t w, const int32_t h )
    {
        engine4heroes::Sprite out( w, h, 0, 0 );
        const int32_t sw = source.width(), sh = source.height();
        const uint32_t * in = source.image();
        for ( int32_t y = 0; y < h; ++y ) {
            const int32_t top = y * sh / h, bottom = std::max( top + 1, ( y + 1 ) * sh / h );
            for ( int32_t x = 0; x < w; ++x ) {
                const int32_t left = x * sw / w, right = std::max( left + 1, ( x + 1 ) * sw / w );
                std::array<uint32_t, 4> sum{};
                for ( int32_t sy = top; sy < bottom; ++sy )
                    for ( int32_t sx = left; sx < right; ++sx ) {
                        const uint32_t pixel = in[static_cast<size_t>( sy ) * sw + sx];
                        for ( size_t c = 0; c < 4; ++c )
                            sum[c] += ( pixel >> ( 8 * c ) ) & 0xFFu;
                    }
                const uint32_t count = static_cast<uint32_t>( ( bottom - top ) * ( right - left ) );
                uint32_t value = 0;
                for ( size_t c = 0; c < 4; ++c )
                    value |= ( ( sum[c] + count / 2 ) / count ) << ( 8 * c );
                out.image()[static_cast<size_t>( y ) * w + x] = value;
            }
        }
        return out;
    }

    int32_t showTeleporterDialog( const std::string & title, const std::string & text, const std::vector<TeleportDestination> & destinations,
                                  const engine4heroes::Sprite & smallMap )
    {
        // FUN_006F89E0: no destination returns -1 and one returns it at once, with no window.
        if ( destinations.size() <= 1 )
            return destinations.empty() ? -1 : 0;
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "teleporter", display.width(), display.height() ) )
            return destinations.size() == 1 ? 0 : -1;
        // What FUN_006F89E0 builds itself rather than draws as it is: the rows (mini_map_%d, name_%d),
        // the moving selection frame, the marker, the slide bar, the text boxes.
        const auto own = []( const std::string & name ) {
            return name.rfind( "mini_map", 0 ) == 0 || name.rfind( "name_", 0 ) == 0 || name == "marker" || name == "slide_bar" || name == "text" || name == "title";
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const Piece * frame = findPiece( view.layout.pieces, "mini_map_frame" );
        const Piece * nameBackground = findPiece( view.layout.pieces, "name_background" );
        const Piece * marker = findPiece( view.layout.pieces, "marker" );
        std::array<std::optional<engine4heroes::Rect>, 3> maps{ areaOf( "mini_map_1" ), areaOf( "mini_map_2" ), areaOf( "mini_map_3" ) };
        std::array<std::optional<engine4heroes::Rect>, 3> names{ areaOf( "name_1" ), areaOf( "name_2" ), areaOf( "name_3" ) };
        // Two destinations: the two rows centred in the three rows' space (a deliberate difference -
        // FUN_006F89E0 leaves them in the top two places).
        int32_t centring = 0;
        if ( destinations.size() == 2 && maps[0] && maps[1] ) {
            centring = ( maps[1]->y - maps[0]->y ) / 2;
            for ( size_t row = 0; row < 3; ++row ) {
                if ( maps[row] )
                    maps[row]->y += centring;
                if ( names[row] )
                    names[row]->y += centring;
            }
        }
        // The mini-map stretched over the whole window (no black bands); markers scaled with it.
        engine4heroes::Sprite windowMap;
        double markerScaleX = 1.0, markerScaleY = 1.0;
        if ( !smallMap.empty() && maps[0] ) {
            windowMap = stretchedPicture( smallMap, maps[0]->width, maps[0]->height );
            markerScaleX = static_cast<double>( maps[0]->width ) / smallMap.width();
            markerScaleY = static_cast<double>( maps[0]->height ) / smallMap.height();
        }
        // The slide bar only past three destinations (FUN_006F89E0: count > 3).
        const size_t maximumOffset = destinations.size() > 3 ? destinations.size() - 3 : 0;
        const std::optional<engine4heroes::Rect> bar = maximumOffset > 0 ? areaOf( "slide_bar" ) : std::nullopt;
        size_t offset = 0;
        Game::ScrollInput scroll; // the slide bar (heroes4.exe t_scrollbar)
        size_t selected = 0;

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            // FUN_006F89E0's text windows: FUN_00875BC0(22) for the title and the names, (20) for the
            // text, all black (colour 0,0,0); the chosen row is marked by the frame alone.
            if ( const auto area = areaOf( "title" ) )
                drawCentred( title, *area, engine4heroes::fontForBoxHeight( 22 ), engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( text, *area, engine4heroes::fontForBoxHeight( 20 ), engine4heroes::FontColor::GRAY, display );
            for ( size_t row = 0; row < 3; ++row ) {
                const size_t index = offset + row;
                if ( index >= destinations.size() || !maps[row] || !names[row] || !maps[0] || !names[0] )
                    continue;
                const int32_t shift = maps[row]->y - maps[0]->y + centring;
                if ( nameBackground != nullptr )
                    engine4heroes::Blit( nameBackground->sprite, display, nameBackground->sprite.x() + view.offsetX,
                                         nameBackground->sprite.y() + view.offsetY + ( names[row]->y - names[0]->y ) + centring );
                const engine4heroes::Rect & window = *maps[row];
                engine4heroes::Fill( display, window.x, window.y, window.width, window.height, 0xFF000000u );
                if ( !windowMap.empty() ) {
                    engine4heroes::Blit( windowMap, display, window.x, window.y );
                    const engine4heroes::Point at = destinations[index].marker;
                    if ( marker != nullptr && at.x >= 0 ) {
                        const int32_t markerX = window.x + static_cast<int32_t>( std::lround( at.x * markerScaleX ) );
                        const int32_t markerY = window.y + static_cast<int32_t>( std::lround( at.y * markerScaleY ) );
                        engine4heroes::Blit( marker->sprite, display, markerX - marker->sprite.width() / 2, markerY - marker->sprite.height() / 2 );
                    }
                }
                // The frame marks the chosen one.
                if ( index == selected && frame != nullptr )
                    engine4heroes::Blit( frame->sprite, display, frame->sprite.x() + view.offsetX, frame->sprite.y() + view.offsetY + shift );
                // A name too long for one line at .22 ("The Mouth of the Old Gods") steps down to .20,
                // then .18, rather than spill off its plaque (deliberate).
                engine4heroes::FontSize nameFont = engine4heroes::fontForBoxHeight( 22 );
                for ( const engine4heroes::FontSize smaller : { engine4heroes::FontSize::NORMAL, engine4heroes::FontSize::ADVENTURE_MESSAGE } )
                    if ( engine4heroes::Text( destinations[index].name, { nameFont, engine4heroes::FontColor::GRAY } ).rows( names[row]->width ) > 1 )
                        nameFont = smaller;
                drawCentred( destinations[index].name, *names[row], nameFont, engine4heroes::FontColor::GRAY, display );
            }
            if ( bar )
                drawTownListScrollbar( display, *bar, offset, maximumOffset, &events );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return -1;
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        int32_t chosen = -1;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            const Button * ok = view.layout.button( "ok_button" );
            const Button * cancel = view.layout.button( "cancel_button" );
            if ( cancel != nullptr && clickSound( events, buttonArea( *cancel ) ) )
                break;
            if ( ( ok != nullptr && clickSound( events, buttonArea( *ok ) ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                chosen = static_cast<int32_t>( selected );
                break;
            }
            bool changed = false;
            for ( size_t row = 0; row < 3; ++row ) {
                const size_t index = offset + row;
                if ( index >= destinations.size() || !maps[row] || !names[row] )
                    continue;
                const engine4heroes::Rect rowArea{ names[row]->x, maps[row]->y, names[row]->width, names[row]->y + names[row]->height - maps[row]->y };
                if ( events.MouseClickLeft( rowArea ) && selected != index ) {
                    selected = index;
                    changed = true;
                }
            }
            if ( bar && handleVerticalScroll( scroll, *bar, offset, maximumOffset, events, std::nullopt, &changed ) )
                changed = true;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            if ( bar )
                for ( const engine4heroes::Rect arrow : { engine4heroes::Rect{ bar->x, bar->y, bar->width, 50 }, engine4heroes::Rect{ bar->x, bar->y + bar->height - 56, bar->width, 56 } } )
                    if ( events.isMouseCursorPosInArea( arrow ) )
                        hover = arrow;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return chosen;
    }

    int32_t showTeacherDialog( const std::string & dialog, const std::string & title, const std::string & text, const std::vector<TeacherOffer> & offers,
                               const std::string & gold, const std::function<std::string( int32_t )> & statusOf, TeacherHeroes * heroes )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", dialog, display.width(), display.height() ) )
            return offers.size() == 1 ? 0 : -1;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto firstArea = [&]( std::initializer_list<const char *> names ) -> std::optional<engine4heroes::Rect> {
            for ( const char * name : names )
                if ( const auto area = areaOf( name ) )
                    return area;
            return std::nullopt;
        };
        // The offers' places: icon_1..4 (university, schools), else the one skill_icon / icon.
        std::vector<engine4heroes::Rect> iconAreas, captionAreas;
        for ( int32_t i = 1; i <= 4; ++i ) {
            const auto icon = areaOf( "icon_" + std::to_string( i ) );
            if ( !icon )
                break;
            iconAreas.push_back( *icon );
            captionAreas.push_back( areaOf( "text_icon_" + std::to_string( i ) ).value_or( engine4heroes::Rect{ icon->x, icon->y + icon->height, icon->width, 30 } ) );
        }
        if ( iconAreas.empty() ) {
            if ( const auto icon = firstArea( { "skill_icon", "icon" } ) ) {
                iconAreas.push_back( *icon );
                captionAreas.push_back( firstArea( { "skill_text", "icon_text" } ).value_or( engine4heroes::Rect{ icon->x, icon->y + icon->height, icon->width, 30 } ) );
            }
        }
        // What the dialog draws itself: the offers, the texts, the gold and the buttons without art.
        const auto own = []( const std::string & name ) {
            return name.rfind( "icon", 0 ) == 0 || name.rfind( "text_", 0 ) == 0 || name == "text" || name == "title" || name == "skill_icon" || name == "skill_text"
                   || name == "gold_icon" || name.find( "purchase" ) != std::string::npos || name == "hero_portraits" || name == "hero_ring_portraits"
                   || name == "hero_rings";
        };
        // FUN_0083E9F0: two rows over Double_Ring_Background when the second army has stacks, else one
        // over Single_Ring_Background.
        const bool twoRows = heroes != nullptr && heroes->lower != nullptr && stackCount( *heroes->lower ) > 0;
        if ( heroes != nullptr )
            view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                                   [&]( const size_t i ) {
                                                       return view.layout.pieces[i].name == ( twoRows ? "single_ring_background" : "double_ring_background" );
                                                   } ),
                                   view.layout.art.end() );
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        // Buy / Learn / OK: a marked place drawn from the stand-alone button art (layers.button.buy /
        // learn / ok), or a button of the layout's own. The universities' (FUN_0083EEB0) are Learn
        // (the mortarboard) on purchase_button and OK (the check mark) on close_button.
        const bool university = dialog == "magic_university";
        const std::optional<engine4heroes::Rect> buyArea = firstArea( { "purchase_button", "purchase_icon", "learn_button", "ok_button" } );
        const std::string buyArt = university || areaOf( "learn_button" ) ? "learn"
                                   : areaOf( "ok_button" ) && !areaOf( "purchase_button" ) && !areaOf( "purchase_icon" ) ? "ok"
                                                                                                                       : "buy";
        const std::string closeArt = university ? "ok" : "close";
        const std::optional<engine4heroes::Rect> closeArea = firstArea( { "close_button", "cancel_button" } );
        // The universities' courses are toggle buttons (FUN_00840540 -> FUN_0084D7A0): the skill icon at
        // layers.button.skill_frame's "icon" marker (82x82 at 18,17) under its frame - Released, or
        // Pressed for the chosen course (Highlighted under the pointer).
        static const std::vector<Piece> skillFrame = loadPieces( "layers.button.skill_frame.h4d" );
        const Piece * frameIcon = university ? findPiece( skillFrame, "icon" ) : nullptr;
        static std::map<std::string, std::vector<Piece>> buttonArt;
        const auto buttonLooks = [&]( const std::string & kind ) -> const std::vector<Piece> & {
            auto found = buttonArt.find( kind );
            if ( found == buttonArt.end() )
                found = buttonArt.emplace( kind, loadPieces( "layers.button." + kind + ".h4d" ) ).first;
            return found->second;
        };
        const auto drawButtonAt = [&]( const std::string & kind, const engine4heroes::Rect & area, const bool enabled ) {
            const bool hovered = events.isMouseCursorPosInArea( area );
            const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( area );
            const std::vector<Piece> & looks = buttonLooks( kind );
            const Piece * look = findPiece( looks, !enabled ? "disabled" : pressed ? "pressed" : hovered ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( looks, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, area.x + ( area.width - look->sprite.width() ) / 2, area.y + ( area.height - look->sprite.height() ) / 2 );
        };
        const bool buyIsLayoutButton = view.layout.button( "ok_button" ) != nullptr && buyArt == "ok";
        // The rows at hero_ring_portraits' left: the first army (style 1, or 0 alone) and under it the
        // second (style 2) one top piece's height lower; one row is centred in the single ring
        // background's height (ðŸŸ¡ its exact place not traced).
        std::array<const TownArmy *, 2> ringArmies{ heroes != nullptr ? heroes->upper : nullptr, twoRows ? heroes->lower : nullptr };
        std::array<engine4heroes::Point, 2> ringOrigins{ engine4heroes::Point{ -1000, -1000 }, engine4heroes::Point{ -1000, -1000 } };
        std::array<std::array<engine4heroes::Rect, 7>, 2> ringAreas{};
        if ( heroes != nullptr ) {
            const RingArt & ringArt = townRingArt();
            const Piece * topRing = ringArt.find( "top_left" );
            const Piece * leftRing = ringArt.find( "left" );
            const engine4heroes::Rect anchor = areaOf( "hero_ring_portraits" ).value_or( engine4heroes::Rect{ view.offsetX, view.offsetY, 0, 0 } );
            if ( twoRows )
                ringOrigins = { engine4heroes::Point{ anchor.x, anchor.y }, engine4heroes::Point{ anchor.x, anchor.y + ( topRing != nullptr ? topRing->sprite.height() : 72 ) } };
            else {
                const engine4heroes::Rect band = areaOf( "single_ring_background" ).value_or( anchor );
                ringOrigins[0] = { anchor.x, band.y + ( band.height - ( leftRing != nullptr ? leftRing->sprite.height() : 80 ) ) / 2 };
            }
            engine4heroes::Image scratch( 1, 1 );
            for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                ringAreas[r] = drawRingRow( scratch, twoRows ? static_cast<int32_t>( r ) + 1 : 0, ringOrigins[r], false );
        }
        // The universities draw their close_button as OK themselves.
        if ( university )
            view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), []( const Button & b ) { return b.name == "close_button"; } ),
                                       view.layout.buttons.end() );
        const bool closeIsLayoutButton = view.layout.button( "close_button" ) != nullptr || view.layout.button( "cancel_button" ) != nullptr;

        // One offer, or none (a guild's fee alone), is chosen from the start; a town university's first
        // (FUN_0083D7F0 sets +0x1DC to 0), and its text is the status from the start (FUN_0083FA40).
        const bool status = heroes != nullptr && statusOf;
        int32_t selected = offers.size() <= 1 || status ? 0 : -1;
        std::string shownText = status && !offers.empty() ? statusOf( 0 ) : text;
        const auto shownGold = [&]() -> std::string {
            return heroes != nullptr && heroes->feeOf && selected >= 0 ? std::to_string( heroes->feeOf( selected ) ) : gold;
        };
        const auto canBuy = [&]() { return selected >= 0 && ( heroes == nullptr || !heroes->feeOf || heroes->feeOf( selected ) > 0 ); };
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = firstArea( { "text_title", "title" } ) )
                drawCentred( title, *area, engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = firstArea( { "text_dialog", "text" } ) )
                drawCentred( shownText, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            for ( size_t i = 0; i < offers.size() && i < iconAreas.size(); ++i ) {
                const engine4heroes::Rect & box = iconAreas[i];
                const engine4heroes::Sprite & icon = offers[i].icon;
                if ( !icon.empty() )
                    engine4heroes::Blit( icon, display, box.x + ( box.width - icon.width() ) / 2, box.y + ( box.height - icon.height() ) / 2 );
                if ( frameIcon != nullptr ) {
                    // The frame placed so its "icon" marker lies on the icon, centred in icon_N.
                    const int32_t iconX = box.x + ( box.width - frameIcon->sprite.width() ) / 2;
                    const int32_t iconY = box.y + ( box.height - frameIcon->sprite.height() ) / 2;
                    const bool chosen = static_cast<int32_t>( i ) == selected;
                    const char * state = chosen ? "pressed" : events.isMouseCursorPosInArea( box ) ? "highlighted" : "released";
                    const Piece * look = findPiece( skillFrame, state );
                    if ( look == nullptr )
                        look = findPiece( skillFrame, "released" );
                    if ( look != nullptr )
                        engine4heroes::Blit( look->sprite, display, iconX + look->sprite.x() - frameIcon->sprite.x(), iconY + look->sprite.y() - frameIcon->sprite.y() );
                    drawCentred( offers[i].caption, captionAreas[i], engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                    continue;
                }
                // The chosen one framed in yellow.
                if ( static_cast<int32_t>( i ) == selected && offers.size() > 1 ) {
                    const engine4heroes::Rect f{ box.x + ( box.width - icon.width() ) / 2 - 2, box.y + ( box.height - icon.height() ) / 2 - 2, icon.width() + 4, icon.height() + 4 };
                    for ( int32_t t = 0; t < 2; ++t ) {
                        engine4heroes::Fill( display, f.x, f.y + t, f.width, 1, 0xFFFFD700u );
                        engine4heroes::Fill( display, f.x, f.y + f.height - 1 - t, f.width, 1, 0xFFFFD700u );
                        engine4heroes::Fill( display, f.x + t, f.y, 1, f.height, 0xFFFFD700u );
                        engine4heroes::Fill( display, f.x + f.width - 1 - t, f.y, 1, f.height, 0xFFFFD700u );
                    }
                }
                drawCentred( offers[i].caption, captionAreas[i], engine4heroes::FontSize::SMALL,
                             static_cast<int32_t>( i ) == selected && offers.size() > 1 ? engine4heroes::FontColor::YELLOW : engine4heroes::FontColor::GRAY, display );
            }
            if ( !gold.empty() ) {
                if ( const auto area = areaOf( "gold_icon" ) )
                    if ( const engine4heroes::Sprite * icon = materialIcons()[0] )
                        engine4heroes::Blit( *icon, display, area->x + ( area->width - icon->width() ) / 2, area->y + ( area->height - icon->height() ) / 2 );
                if ( const auto area = areaOf( "text_gold" ) )
                    drawCentred( shownGold(), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            }
            if ( heroes != nullptr )
                for ( size_t r = twoRows ? 2u : 1u; r-- > 0; ) {
                    if ( ringArmies[r] == nullptr )
                        continue;
                    drawRingRow( display, twoRows ? static_cast<int32_t>( r ) + 1 : 0, ringOrigins[r], true,
                                 heroes->row == static_cast<int32_t>( r ) ? heroes->slot : -1 );
                    for ( size_t i = 0; i < 7; ++i )
                        if ( !( *ringArmies[r] )[i].empty() )
                            drawStack( display, ( *ringArmies[r] )[i], ringAreas[r][i], &heroes->portrait );
                }
            if ( buyArea && !buyIsLayoutButton )
                drawButtonAt( buyArt, *buyArea, canBuy() );
            if ( closeArea && !closeIsLayoutButton )
                drawButtonAt( closeArt, *closeArea, true );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return -1;
        int32_t chosen = -1;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            if ( closeArea && clickSound( events, *closeArea ) )
                break;
            if ( canBuy() && ( ( buyArea && clickSound( events, *buyArea ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) ) {
                chosen = selected;
                break;
            }
            bool changed = false;
            for ( size_t i = 0; i < offers.size() && i < iconAreas.size(); ++i ) {
                if ( !events.MouseClickLeft( iconAreas[i] ) )
                    continue;
                selected = static_cast<int32_t>( i );
                if ( statusOf )
                    shownText = statusOf( selected );
                changed = true;
            }
            // A hero in the rows becomes the student; the chosen course's text follows it.
            if ( heroes != nullptr )
                for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                    for ( size_t i = 0; i < 7; ++i )
                        if ( ringArmies[r] != nullptr && ( *ringArmies[r] )[i].hero && events.MouseClickLeft( ringAreas[r][i] ) ) {
                            heroes->row = static_cast<int32_t>( r );
                            heroes->slot = static_cast<int32_t>( i );
                            if ( statusOf && selected >= 0 )
                                shownText = statusOf( selected );
                            changed = true;
                        }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const std::optional<engine4heroes::Rect> & area : { buyArea, closeArea } )
                if ( area && events.isMouseCursorPosInArea( *area ) )
                    hover = *area;
            if ( frameIcon != nullptr ) // the course frames light up under the pointer
                for ( const engine4heroes::Rect & area : iconAreas )
                    if ( events.isMouseCursorPosInArea( area ) )
                        hover = area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return chosen;
    }

    int32_t showLevelUpDialog( const LevelUpDialog & dialog )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        const int32_t count = static_cast<int32_t>( std::min<size_t>( dialog.offered.size(), 3 ) );
        if ( !prepareDialog( view, "", "choose_skill", display.width(), display.height() ) )
            return count > 0 ? 0 : -1;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // FUN_0084E780 places these itself: a scroll plate under each offer, the highlight on the chosen skill's cell, the OK button.
        const auto own = []( const std::string & name ) {
            return name == "text_scroll" || name == "skill_location_highlight" || name.rfind( "frame_", 0 ) == 0 || name == "ok_button";
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), [&]( const Button & b ) { return own( b.name ); } ),
                                   view.layout.buttons.end() );
        const Piece * scroll = findPiece( view.layout.pieces, "text_scroll" );
        const Piece * highlight = findPiece( view.layout.pieces, "skill_location_highlight" );
        // The offers: frame_<i>_of_<n> each; the plate and the name box keep their places from frame_1_of_3 (the file's own layout).
        const std::optional<engine4heroes::Rect> sample = areaOf( "frame_1_of_3" );
        const std::optional<engine4heroes::Rect> nameSample = areaOf( "skill_text" );
        std::vector<engine4heroes::Rect> frames, names, plates;
        for ( int32_t i = 1; i <= count; ++i ) {
            const auto frame = areaOf( "frame_" + std::to_string( i ) + "_of_" + std::to_string( count ) );
            if ( !frame )
                break;
            frames.push_back( *frame );
            const int32_t dx = sample ? frame->x - sample->x : 0, dy = sample ? frame->y - sample->y : 0;
            names.push_back( nameSample ? engine4heroes::Rect{ nameSample->x + dx, nameSample->y + dy, nameSample->width, nameSample->height }
                                        : engine4heroes::Rect{ frame->x, frame->y + frame->height, frame->width, 30 } );
            plates.push_back( scroll != nullptr ? engine4heroes::Rect{ scroll->sprite.x() + view.offsetX + dx, scroll->sprite.y() + view.offsetY + dy, scroll->sprite.width(),
                                                                       scroll->sprite.height() }
                                                : engine4heroes::Rect{} );
        }
        // The skills grid's cells (FUN_00850BE0): row 1 at skill_1..skill_4, rows 2-5 that far down as row_<r> lies under skill_1.
        std::array<std::array<engine4heroes::Rect, 4>, 5> cells{};
        const std::optional<engine4heroes::Rect> first = areaOf( "skill_1" );
        for ( size_t column = 0; column < 4; ++column ) {
            const auto cell = areaOf( "skill_" + std::to_string( column + 1 ) );
            for ( size_t row = 0; row < 5; ++row ) {
                const auto rowArea = row == 0 ? first : areaOf( "row_" + std::to_string( row + 1 ) );
                if ( cell && rowArea && first )
                    cells[row][column] = engine4heroes::Rect{ cell->x, cell->y + rowArea->y - first->y, cell->width, cell->height };
            }
        }
        // Where each skill of the grid goes: a row per tree in the order its first skill comes by id, at most five, at most four a row.
        const auto gridOf = []( const std::vector<std::pair<int32_t, int32_t>> & skills ) {
            std::vector<std::pair<std::pair<int32_t, int32_t>, std::pair<size_t, size_t>>> placed;
            std::array<int32_t, 9> rowOfTree;
            rowOfTree.fill( -1 );
            std::array<size_t, 5> used{};
            int32_t rows = 0;
            for ( int32_t skill = 0; skill < 36; ++skill ) {
                const auto found = std::find_if( skills.begin(), skills.end(), [skill]( const auto & s ) { return s.first == skill; } );
                if ( found == skills.end() || found->second < 0 )
                    continue;
                const size_t tree = static_cast<size_t>( skill < 9 ? skill : ( skill - 9 ) / 3 );
                if ( rowOfTree[tree] < 0 ) {
                    if ( rows == 5 )
                        continue;
                    rowOfTree[tree] = rows++;
                }
                const size_t row = static_cast<size_t>( rowOfTree[tree] );
                if ( used[row] < 4 )
                    placed.push_back( { *found, { row, used[row]++ } } );
            }
            return placed;
        };
        static const std::vector<Piece> skillFrame = loadPieces( "layers.button.skill_frame.h4d" );
        static const std::vector<Piece> okArt = loadPieces( "layers.button.ok.h4d" );
        const Piece * frameIcon = findPiece( skillFrame, "icon" );
        const std::optional<engine4heroes::Rect> okArea = areaOf( "ok_button" );
        std::vector<engine4heroes::Sprite> offerIcons;
        for ( int32_t i = 0; i < count; ++i )
            offerIcons.push_back( dialog.skillIcon ? dialog.skillIcon( dialog.offered[static_cast<size_t>( i )].first, dialog.offered[static_cast<size_t>( i )].second, 82 )
                                                   : engine4heroes::Sprite() );
        const std::string title = Town::stringsText( "skill_choice_choose_skill.misc" );

        int32_t chosen = count > 0 ? 0 : -1;
        LevelUpPreview preview = dialog.previewOf ? dialog.previewOf( chosen ) : LevelUpPreview{};
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto drawText = [&display]( const std::string & text, const std::optional<engine4heroes::Rect> & area, const int32_t fontHeight ) {
            if ( area && !text.empty() )
                drawCentred( text, *area, engine4heroes::fontForBoxHeight( fontHeight ), engine4heroes::FontColor::GRAY, display );
        };
        const auto blitCentred = [&display]( const engine4heroes::Sprite & sprite, const engine4heroes::Rect & area ) {
            if ( !sprite.empty() )
                engine4heroes::Blit( sprite, display, area.x + ( area.width - sprite.width() ) / 2, area.y + ( area.height - sprite.height() ) / 2 );
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "hero_portrait" ) )
                blitCentred( dialog.portrait, *area );
            const auto nameArea = areaOf( "hero_name" );
            drawText( dialog.heroName, nameArea, nameArea ? nameArea->height : 20 );
            const auto titleArea = areaOf( "dialog_text" );
            drawText( title, titleArea, titleArea ? titleArea->height : 20 );
            const auto levelArea = areaOf( "new_level_text" );
            drawText( preview.levelText, levelArea, levelArea ? levelArea->height / 2 : 20 );
            drawText( preview.damage, areaOf( "damage_text" ), 20 );
            drawText( preview.hitPoints, areaOf( "hit_point_text" ), 20 );
            for ( const auto & [skill, place] : gridOf( preview.skills ) ) {
                const engine4heroes::Rect & cell = cells[place.first][place.second];
                if ( cell.width == 0 )
                    continue;
                blitCentred( dialog.skillIcon ? dialog.skillIcon( skill.first, skill.second, 52 ) : engine4heroes::Sprite(), cell );
                if ( skill.first == preview.chosenSkill && highlight != nullptr && first )
                    engine4heroes::Blit( highlight->sprite, display, cell.x + highlight->sprite.x() + view.offsetX - first->x,
                                         cell.y + highlight->sprite.y() + view.offsetY - first->y );
            }
            for ( size_t i = 0; i < frames.size(); ++i ) {
                if ( scroll != nullptr )
                    engine4heroes::Blit( scroll->sprite, display, plates[i].x, plates[i].y );
                // The offer's skill-frame button (FUN_0084D7A0, as the universities' courses): Pressed when chosen, Highlighted under the pointer.
                const bool isChosen = static_cast<int32_t>( i ) == chosen;
                const Piece * look = findPiece( skillFrame, isChosen ? "pressed" : events.isMouseCursorPosInArea( frames[i] ) ? "highlighted" : "released" );
                if ( look == nullptr )
                    look = findPiece( skillFrame, "released" );
                if ( look != nullptr )
                    engine4heroes::Blit( look->sprite, display, frames[i].x + look->sprite.x(), frames[i].y + look->sprite.y() );
                if ( frameIcon != nullptr && !offerIcons[i].empty() )
                    engine4heroes::Blit( offerIcons[i], display, frames[i].x + frameIcon->sprite.x(), frames[i].y + frameIcon->sprite.y() );
                const auto & [skill, mastery] = dialog.offered[i];
                drawText( dialog.skillTexts ? dialog.skillTexts( skill, mastery ).first : std::string(), names[i], names[i].height / 2 );
            }
            if ( okArea ) {
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( *okArea );
                const Piece * look = findPiece( okArt, pressed ? "pressed" : events.isMouseCursorPosInArea( *okArea ) ? "highlighted" : "released" );
                if ( look == nullptr )
                    look = findPiece( okArt, "released" );
                if ( look != nullptr )
                    blitCentred( look->sprite, *okArea );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return chosen;
        // A held right click on an offer or a skill of the grid: the skill's help text (table.skills, FUN_008544C0).
        const auto helpAt = [&]( const engine4heroes::Point & point ) -> std::pair<engine4heroes::Rect, std::string> {
            const auto inside = []( const engine4heroes::Rect & r, const engine4heroes::Point & p ) {
                return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
            };
            for ( size_t i = 0; i < frames.size(); ++i )
                if ( inside( frames[i], point ) && dialog.skillTexts )
                    return { frames[i], dialog.skillTexts( dialog.offered[i].first, dialog.offered[i].second ).second };
            for ( const auto & [skill, place] : gridOf( preview.skills ) )
                if ( inside( cells[place.first][place.second], point ) && dialog.skillTexts )
                    return { cells[place.first][place.second], dialog.skillTexts( skill.first, skill.second ).second };
            return {};
        };
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( ( okArea && clickSound( events, *okArea ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) )
                break;
            if ( events.isMouseRightButtonPressed() ) {
                const auto [area, text] = helpAt( events.getMouseCursorPos() );
                if ( !text.empty() ) {
                    showRightClickHelp( text, area.x + area.width / 2, area.y + area.height );
                    redraw();
                }
            }
            bool changed = false;
            for ( size_t i = 0; i < frames.size(); ++i )
                if ( events.MouseClickLeft( frames[i] ) && chosen != static_cast<int32_t>( i ) ) {
                    chosen = static_cast<int32_t>( i );
                    if ( dialog.previewOf )
                        preview = dialog.previewOf( chosen );
                    changed = true;
                }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            if ( okArea && events.isMouseCursorPosInArea( *okArea ) )
                hover = *okArea;
            for ( const engine4heroes::Rect & frame : frames )
                if ( events.isMouseCursorPosInArea( frame ) )
                    hover = frame;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return chosen;
    }

    int32_t showCharmDialog( const CharmDialog & dialog )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        const bool both = !dialog.charmed.empty() && !dialog.bribed.empty();
        const bool charmOnly = dialog.bribed.empty();
        if ( dialog.charmed.empty() && dialog.bribed.empty() )
            return 0;
        DialogView view;
        if ( !prepareDialog( view, "", both ? "charm_and_diplomacy" : "charm_or_diplomacy", display.width(), display.height() ) )
            return 0;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // FUN_00699960 / FUN_0069A9D0 / FUN_0069B400 fill these places themselves; with one skill the other's half is left out.
        const auto own = [&]( const std::string & name ) {
            if ( name == "text" || name == "title" || name == "charm" || name == "diplomacy" || name == "charm_creatures" || name == "diplomacy_creatures"
                 || name == "gold_text" )
                return true;
            if ( charmOnly && ( name == "gold" || name == "gold_background" || name == "buy_button" ) )
                return true;
            return !both && !charmOnly && name == "ok_button";
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), [&]( const Button & b ) { return own( b.name ); } ),
                                   view.layout.buttons.end() );
        const auto buttonArea = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Button * b = view.layout.button( name );
            if ( b == nullptr )
                return std::nullopt;
            return engine4heroes::Rect{ b->area.x + view.offsetX, b->area.y + view.offsetY, b->area.width, b->area.height };
        };
        const std::optional<engine4heroes::Rect> buy = buttonArea( "buy_button" );
        const std::optional<engine4heroes::Rect> ok = buttonArea( "ok_button" );
        const std::optional<engine4heroes::Rect> close = buttonArea( "close_button" );
        const bool canPay = dialog.gold >= dialog.fee;

        // The texts (FUN_0069A530): charm_and_diplomacy with both, else the one skill's - Diplomacy's %material the fee.
        const std::string text = replaceToken( Town::stringsText( both ? "charm_and_diplomacy.charmdialog" : charmOnly ? "charm.charmdialog" : "diplomacy.charmdialog" ),
                                               "%material", dialog.feeText );
        const std::string title = both ? std::string() : Town::stringsText( charmOnly ? "charm_title.charmdialog" : "diplomacy_title.charmdialog" );
        const engine4heroes::Sprite charmIcon = dialog.skillIcon && !dialog.charmed.empty() ? dialog.skillIcon( 26, std::max( dialog.charmMastery, 0 ), 82 ) : engine4heroes::Sprite();
        const engine4heroes::Sprite diplomacyIcon
            = dialog.skillIcon && !dialog.bribed.empty() ? dialog.skillIcon( 20, std::max( dialog.diplomacyMastery, 0 ), 82 ) : engine4heroes::Sprite();

        // The creatures: the army-ring widget (FUN_0064FE00, layers.control.creature_select) at the list's place - its hero_<n>_of_<count>
        // markers arrange up to seven rings (one row up to four, then two staggered rows), each the ring art with the creature's 52 px
        // picture and its count on the inset, all relative to hero_1_of_1.
        static const std::vector<Piece> ringWidget = loadPieces( "layers.control.creature_select.h4d" );
        const Piece * single = findPiece( ringWidget, "hero_1_of_1" );
        const Piece * ringArt = findPiece( ringWidget, "ring_released" );
        const Piece * iconPlace = findPiece( ringWidget, "hero_icon" );
        const Piece * inset = findPiece( ringWidget, "inset" );
        const Piece * insetText = findPiece( ringWidget, "inset_text" );
        const auto drawCreatures = [&]( const std::vector<std::pair<int32_t, int32_t>> & stacks, const std::optional<engine4heroes::Rect> & area ) {
            if ( !area || single == nullptr )
                return;
            const int32_t count = static_cast<int32_t>( std::min<size_t>( stacks.size(), 7 ) );
            for ( int32_t i = 0; i < count; ++i ) {
                const Piece * slot = findPiece( ringWidget, "hero_" + std::to_string( i + 1 ) + "_of_" + std::to_string( count ) );
                if ( slot == nullptr )
                    continue;
                const int32_t dx = area->x + slot->sprite.x() - single->sprite.x(), dy = area->y + slot->sprite.y() - single->sprite.y();
                const auto & [creature, number] = stacks[static_cast<size_t>( i )];
                const engine4heroes::Sprite * picture = dialog.creaturePicture ? dialog.creaturePicture( creature ) : nullptr;
                if ( picture != nullptr && !picture->empty() && iconPlace != nullptr )
                    engine4heroes::Blit( *picture, display, dx + iconPlace->sprite.x() + ( iconPlace->sprite.width() - picture->width() ) / 2,
                                         dy + iconPlace->sprite.y() + ( iconPlace->sprite.height() - picture->height() ) / 2 );
                if ( ringArt != nullptr )
                    engine4heroes::Blit( ringArt->sprite, display, dx + ringArt->sprite.x(), dy + ringArt->sprite.y() );
                if ( inset != nullptr ) {
                    engine4heroes::Blit( inset->sprite, display, dx + inset->sprite.x(), dy + inset->sprite.y() );
                    if ( insetText != nullptr ) {
                        const engine4heroes::Text label{ std::to_string( number ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                        label.draw( dx + insetText->sprite.x() + ( insetText->sprite.width() - label.width() ) / 2,
                                    dy + insetText->sprite.y() + ( insetText->sprite.height() - label.height() ) / 2 - 3, display );
                    }
                }
            }
        };
        const auto blitCentred = [&display]( const engine4heroes::Sprite & sprite, const std::optional<engine4heroes::Rect> & area ) {
            if ( area && !sprite.empty() )
                engine4heroes::Blit( sprite, display, area->x + ( area->width - sprite.width() ) / 2, area->y + ( area->height - sprite.height() ) / 2 );
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events, std::string(), canPay ? std::string() : std::string( "buy_button" ) );
            if ( const auto area = areaOf( "title" ); area && !title.empty() )
                drawCentred( title, *area, engine4heroes::fontForBoxHeight( area->height ), engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( text, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( !dialog.charmed.empty() ) {
                blitCentred( charmIcon, areaOf( "charm" ) );
                drawCreatures( dialog.charmed, areaOf( "charm_creatures" ) );
            }
            if ( !dialog.bribed.empty() ) {
                blitCentred( diplomacyIcon, areaOf( "diplomacy" ) );
                drawCreatures( dialog.bribed, areaOf( "diplomacy_creatures" ) );
                if ( const auto area = areaOf( "gold_text" ) )
                    drawCentred( std::to_string( dialog.fee ), *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return 0;
        // The right-click help (FUN_00699430 .. FUN_0069B310): the fee, the buttons.
        const auto helpAt = [&]( const engine4heroes::Point & point ) -> std::pair<engine4heroes::Rect, std::string> {
            const auto inside = [&point]( const std::optional<engine4heroes::Rect> & r ) {
                return r && point.x >= r->x && point.y >= r->y && point.x < r->x + r->width && point.y < r->y + r->height;
            };
            if ( buy && inside( buy ) )
                return { *buy, Town::stringsText( both ? "diplomacy_and_charm_help.misc" : "diplomacy_button_help.misc" ) };
            if ( ok && inside( ok ) )
                return { *ok, Town::stringsText( both ? "charm_but_not_diplomacy.misc" : "charm_help.misc" ) };
            if ( close && inside( close ) )
                return { *close, Town::stringsText( "close_help.misc" ) };
            for ( const char * place : { "gold_background", "gold" } )
                if ( const auto area = areaOf( place ); !charmOnly && inside( area ) )
                    return { *area, replaceToken( Town::stringsText( "diplomacy_help.misc" ), "%material", dialog.feeText ) };
            return {};
        };
        int32_t answer = 0;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) )
                break;
            if ( close && clickSound( events, *close ) )
                break;
            if ( ok && clickSound( events, *ok ) ) {
                answer = 1;
                break;
            }
            if ( buy && canPay && clickSound( events, *buy ) ) {
                answer = 2;
                break;
            }
            if ( events.isMouseRightButtonPressed() ) {
                const auto [area, help] = helpAt( events.getMouseCursorPos() );
                if ( !help.empty() ) {
                    showRightClickHelp( help, area.x + area.width / 2, area.y + area.height );
                    redraw();
                }
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const auto & area : { buy, ok, close } )
                if ( area && events.isMouseCursorPosInArea( *area ) )
                    hover = *area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return answer;
    }

    bool showManaVortexDialog( const std::string & title, const std::string & text, const TownArmy & upper, const TownArmy * lower,
                               const std::function<const engine4heroes::Sprite *( int32_t heroIndex )> & portrait,
                               const std::function<int32_t( const TownArmySlot & )> & gainOf, int32_t & row, int32_t & slot )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "mana_vortex", display.width(), display.height() ) )
            return false;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // FUN_006C1D90: with an army at the gate Double_Ring_Background and two rows at Hero_Rings_Double -
        // the garrison (style 1) and 72 px under it the gate's (style 2); else Single_Ring_Background and
        // the garrison alone at Hero_Rings_Single (style 0). The rest of the markers are drawn here.
        const bool twoRows = lower != nullptr;
        const auto own = [&]( const std::string & name ) {
            return name == "title" || name == "text" || name == "icon" || name == "icon_text" || name.rfind( "hero_rings", 0 ) == 0 || name == "ok_button"
                   || name == "cancel_button" || name == ( twoRows ? "single_ring_background" : "double_ring_background" );
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), [&]( const Button & b ) { return own( b.name ); } ),
                                   view.layout.buttons.end() );
        const std::array<const TownArmy *, 2> armies{ &upper, lower };
        std::array<engine4heroes::Point, 2> origins{ engine4heroes::Point{ -1000, -1000 }, engine4heroes::Point{ -1000, -1000 } };
        const engine4heroes::Rect anchor
            = areaOf( twoRows ? "hero_rings_double" : "hero_rings_single" ).value_or( engine4heroes::Rect{ view.offsetX + 88, view.offsetY + 319, 0, 0 } );
        origins[0] = { anchor.x, anchor.y };
        origins[1] = { anchor.x, anchor.y + 72 };
        const std::array<int32_t, 2> styles{ twoRows ? 1 : 0, 2 };
        std::array<std::array<engine4heroes::Rect, 7>, 2> ringAreas{};
        {
            engine4heroes::Image scratch( 1, 1 );
            for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                ringAreas[r] = drawRingRow( scratch, styles[r], origins[r], false );
        }
        static const std::vector<Piece> okArt = loadPieces( "layers.button.ok.h4d" );
        static const std::vector<Piece> cancelArt = loadPieces( "layers.button.cancel.h4d" );
        static const std::vector<Piece> statIcons = loadPieces( "layers.icons.stats.82.h4d" );
        const Piece * spellPoints = findPiece( statIcons, "spell_points" );
        const std::optional<engine4heroes::Rect> okArea = areaOf( "ok_button" );
        const std::optional<engine4heroes::Rect> cancelArea = areaOf( "cancel_button" );
        const auto drawButtonAt = [&]( const std::vector<Piece> & looks, const engine4heroes::Rect & area ) {
            const bool hovered = events.isMouseCursorPosInArea( area );
            const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( area );
            const Piece * look = findPiece( looks, pressed ? "pressed" : hovered ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( looks, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, area.x + ( area.width - look->sprite.width() ) / 2, area.y + ( area.height - look->sprite.height() ) / 2 );
        };
        // ðŸŸ¡ The original's first pick is not traced (FUN_00647AB0 only ties the two rows together): the
        // first hero of the garrison, else of the gate's row, is picked to start with.
        row = -1;
        slot = -1;
        for ( int32_t r = 0; r < ( twoRows ? 2 : 1 ) && slot < 0; ++r )
            for ( size_t i = 0; i < 7 && slot < 0; ++i )
                if ( ( *armies[static_cast<size_t>( r )] )[i].hero ) {
                    row = r;
                    slot = static_cast<int32_t>( i );
                }
        // FUN_006C3430: the picked hero's 2 x maximum - current spell points (at least 0) in
        // mana_vortex_dialog.icon_text's %gain; nothing without a hero.
        const auto iconText = [&]() -> std::string {
            if ( row < 0 || slot < 0 )
                return {};
            std::string caption = Town::stringsText( "mana_vortex_dialog.icon_text" );
            if ( const size_t at = caption.find( "%gain" ); at != std::string::npos )
                caption.replace( at, 5, std::to_string( std::max( 0, gainOf( ( *armies[static_cast<size_t>( row )] )[static_cast<size_t>( slot )] ) ) ) );
            return caption;
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( title, *area, engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( text, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "icon" ); area && spellPoints != nullptr )
                engine4heroes::Blit( spellPoints->sprite, display, area->x + ( area->width - spellPoints->sprite.width() ) / 2,
                                     area->y + ( area->height - spellPoints->sprite.height() ) / 2 );
            if ( const auto area = areaOf( "icon_text" ) )
                drawCentred( iconText(), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            for ( size_t r = twoRows ? 2u : 1u; r-- > 0; ) {
                drawRingRow( display, styles[r], origins[r], true, row == static_cast<int32_t>( r ) ? slot : -1 );
                for ( size_t i = 0; i < 7; ++i )
                    if ( !( *armies[r] )[i].empty() )
                        drawStack( display, ( *armies[r] )[i], ringAreas[r][i], &portrait );
            }
            if ( okArea )
                drawButtonAt( okArt, *okArea );
            if ( cancelArea )
                drawButtonAt( cancelArt, *cancelArea );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return false;
        bool accepted = false;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || ( cancelArea && clickSound( events, *cancelArea ) ) )
                break;
            // FUN_006C31B0: OK without a hero picked closes as Cancel does.
            if ( ( okArea && clickSound( events, *okArea ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                accepted = row >= 0 && slot >= 0;
                break;
            }
            bool changed = false;
            for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                for ( size_t i = 0; i < 7; ++i )
                    if ( ( *armies[r] )[i].hero && events.MouseClickLeft( ringAreas[r][i] ) ) {
                        row = static_cast<int32_t>( r );
                        slot = static_cast<int32_t>( i );
                        changed = true;
                    }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const std::optional<engine4heroes::Rect> & area : { okArea, cancelArea } )
                if ( area && events.isMouseCursorPosInArea( *area ) )
                    hover = *area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return accepted;
    }

    bool showSanctuaryDialog( const std::string & title, const std::string & text, const bool canEnter )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "sanctuary", display.width(), display.height() ) )
            return canEnter;
        // FUN_0080C0D0 writes the title, the text and the button's caption itself (enter_text, the
        // text sanctuary_entry.misc); their layers only mark the places.
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                               [&]( const size_t i ) {
                                                   const std::string & name = view.layout.pieces[i].name;
                                                   return name == "text" || name == "title" || name == "enter_text";
                                               } ),
                               view.layout.art.end() );
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        const Button * enter = view.layout.button( "enter" );
        const Button * close = view.layout.button( "close_button" );
        // The button's disabled look while the visitor cannot pay (FUN_0080B120 sets it when its
        // gold is under 200).
        const Piece * enterDisabled = findPiece( view.layout.pieces, "enter_disabled" );

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events, canEnter ? std::string() : std::string( "enter" ) );
            if ( !canEnter && enterDisabled != nullptr )
                engine4heroes::Blit( enterDisabled->sprite, display, enterDisabled->sprite.x() + view.offsetX, enterDisabled->sprite.y() + view.offsetY );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( title, *area, engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( text, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "enter_text" ) )
                drawCentred( "Enter Sanctuary", *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return false;
        bool entered = false;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            if ( close != nullptr && clickSound( events, buttonArea( *close ) ) )
                break;
            if ( canEnter && ( ( enter != nullptr && clickSound( events, buttonArea( *enter ) ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) ) {
                entered = true;
                break;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( ( canEnter || b.name != "enter" ) && events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return entered;
    }

    int32_t showEnemyRunsDialog()
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "enemy_runs", display.width(), display.height() ) )
            return 0;
        // FUN_006AE440 writes the question and the three captions itself; their layers only mark the places.
        static const std::array<std::pair<const char *, const char *>, 4> texts{ { { "text", "enemy_runs_question.misc" },
                                                                                  { "run_text", "enemy_runs_run.misc" },
                                                                                  { "fight_text", "enemy_runs_fight.misc" },
                                                                                  { "quick_combat_text", "enemy_runs_quick_combat.misc" } } };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                               [&]( const size_t i ) {
                                                   return std::any_of( texts.begin(), texts.end(),
                                                                       [&]( const auto & text ) { return view.layout.pieces[i].name == text.first; } );
                                               } ),
                               view.layout.art.end() );
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        // The answers (the handlers 0x006AEDE0 / 0x006AEE00 / 0x006AEE20 set +0xCC run, +0xCD quick).
        static const std::array<std::pair<const char *, int32_t>, 3> answers{ { { "run", 1 }, { "fight", 0 }, { "quick_combat", 2 } } };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            // 🟡 The question centred (its text widget's +0xC4 / +0xD4 set), the captions centred on their scrolls in the font for their
            // height (FUN_00875BC0), a smaller one when that does not fit on one line ("Use Quick Combat" in its 140 px).
            for ( const auto & [place, key] : texts )
                if ( const auto area = areaOf( place ) ) {
                    const std::string text = Town::stringsText( key );
                    engine4heroes::FontSize size = std::string( place ) == "text" ? engine4heroes::FontSize::NORMAL : engine4heroes::fontForBoxHeight( area->height );
                    for ( const engine4heroes::FontSize smaller : { engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontSize::SMALL } )
                        if ( std::string( place ) != "text" && engine4heroes::Text{ text, { size, engine4heroes::FontColor::GRAY } }.width() > area->width )
                            size = smaller;
                    drawCentred( text, *area, size, engine4heroes::FontColor::GRAY, display );
                }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return 0;
        // No close button: only an answer closes it (🟡 Escape not traced).
        int32_t answer = -1;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( answer < 0 && events.HandleEvents( true, true ) ) {
            for ( const auto & [name, value] : answers )
                if ( const Button * b = view.layout.button( name ); b != nullptr && clickSound( events, buttonArea( *b ) ) )
                    answer = value;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return std::max( answer, 0 );
    }

    void showMarketplaceDialog( const std::string & title, const std::string & text, std::array<int32_t, H4Map::MATERIAL_COUNT> & owned, const int32_t factor )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "marketplace", display.width(), display.height() ) )
            return;
        static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> keys{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
        // FUN_006C6280: each material's worth (the dwords at 0x0098C3A0).
        static constexpr std::array<int32_t, H4Map::MATERIAL_COUNT> worth{ 1, 125, 125, 250, 250, 250, 250 };
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // The 64 px material icons (layers.icons.materials.64, named after the material).
        static const std::vector<Piece> bigIcons = loadPieces( "layers.icons.materials.64.h4d" );
        const auto bigIcon = []( const int32_t material ) -> const engine4heroes::Sprite * {
            const Piece * piece = findPiece( bigIcons, keys[static_cast<size_t>( material )] );
            return piece != nullptr && !piece->sprite.empty() ? &piece->sprite : materialIcons()[static_cast<size_t>( material )];
        };
        // What the dialog draws itself.
        const auto own = []( const std::string & name ) {
            return name.find( "_icon" ) != std::string::npos || name.find( "_exchange" ) != std::string::npos || name.rfind( "kingdom_", 0 ) == 0 || name == "frame"
                   || name.rfind( "qty_", 0 ) == 0 || name == "exchange_rate" || name == "scrollbar" || name == "text" || name == "title";
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        // "Trade" (bottom left) is the caravan/kingdom trade of the original: not here.
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), []( const Button & b ) { return b.name == "trade_button"; } ),
                                   view.layout.buttons.end() );
        const Piece * frame = findPiece( view.layout.pieces, "frame" );
        const std::optional<engine4heroes::Rect> woodIcon = areaOf( "wood_icon" );

        int32_t selling = -1, buying = -1;
        // One trade unit: `give` of the sold material for `take` of the bought one (FUN_006C6280: the
        // worths reduced by their greatest common divisor, gold bought in whole coins per unit sold).
        const auto unit = [&]( const int32_t sell, const int32_t buy, int32_t & give, int32_t & take ) {
            int32_t s = worth[static_cast<size_t>( sell )];
            int32_t b = worth[static_cast<size_t>( buy )] * factor;
            int32_t a = s, c = b;
            while ( c != 0 ) {
                const int32_t t = a % c;
                a = c;
                c = t;
            }
            s /= a;
            b /= a;
            if ( buy == 0 ) {
                // Selling for gold: whole coins for one of the material.
                give = 1;
                take = s / b;
            }
            else {
                give = b;
                take = s;
            }
        };
        Slider slider;
        if ( const auto bar = areaOf( "scrollbar" ) )
            slider.bar = *bar;
        const auto resetSlider = [&]() {
            slider.value = 0;
            slider.maximum = 0;
            if ( selling < 0 || buying < 0 || selling == buying )
                return;
            int32_t give = 0, take = 0;
            unit( selling, buying, give, take );
            slider.maximum = give > 0 && take > 0 ? owned[static_cast<size_t>( selling )] / give : 0;
        };
        const auto rateText = [&]( const int32_t sell, const int32_t buy ) -> std::string {
            if ( sell == buy )
                return "n/a";
            int32_t give = 0, take = 0;
            unit( sell, buy, give, take );
            if ( buy == 0 )
                return std::to_string( take );
            return std::to_string( take ) + " / " + std::to_string( give ); // "%d / %d" (0x00A69E5C)
        };
        // Preview: H4_MARKET_TRADE=<sold>,<bought> (material indices) opens with that pair picked.
        if ( const char * pair = std::getenv( "H4_MARKET_TRADE" ); pair != nullptr && std::sscanf( pair, "%d,%d", &selling, &buying ) == 2 ) {
            resetSlider();
            slider.value = slider.maximum;
        }

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( title, *area, engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( text, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            const auto blitIcon = [&]( const int32_t material, const engine4heroes::Rect & box ) {
                if ( const engine4heroes::Sprite * icon = bigIcon( material ) )
                    engine4heroes::Blit( *icon, display, box.x + ( box.width - icon->width() ) / 2, box.y + ( box.height - icon->height() ) / 2 );
            };
            const auto frameAt = [&]( const engine4heroes::Rect & box ) {
                if ( frame != nullptr && woodIcon )
                    engine4heroes::Blit( frame->sprite, display, box.x + ( frame->sprite.x() + view.offsetX - woodIcon->x ), box.y + ( frame->sprite.y() + view.offsetY - woodIcon->y ) );
            };
            for ( int32_t m = 0; m < H4Map::MATERIAL_COUNT; ++m ) {
                const std::string key = keys[static_cast<size_t>( m )];
                if ( const auto box = areaOf( key + "_icon" ) ) {
                    blitIcon( m, *box );
                    if ( m == selling )
                        frameAt( *box );
                }
                if ( const auto box = areaOf( key + "_icon_2" ) ) {
                    blitIcon( m, *box );
                    if ( m == buying )
                        frameAt( *box );
                }
                if ( const auto box = areaOf( "kingdom_" + key ) ) {
                    // The slider shows the kingdom as it will be after the trade (FUN_006C65B0).
                    int32_t count = owned[static_cast<size_t>( m )];
                    if ( selling >= 0 && buying >= 0 && selling != buying ) {
                        int32_t give = 0, take = 0;
                        unit( selling, buying, give, take );
                        if ( m == selling )
                            count -= slider.value * give;
                        else if ( m == buying )
                            count += slider.value * take;
                    }
                    drawCentred( withCommas( count ), *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                }
                if ( const auto box = areaOf( key + "_exchange" ) ) {
                    if ( selling >= 0 )
                        drawCentred( rateText( selling, m ), *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                }
            }
            if ( selling >= 0 )
                if ( const auto box = areaOf( "selling_icon" ) )
                    blitIcon( selling, *box );
            if ( buying >= 0 )
                if ( const auto box = areaOf( "buying_icon" ) )
                    blitIcon( buying, *box );
            if ( selling >= 0 && buying >= 0 && selling != buying ) {
                int32_t give = 0, take = 0;
                unit( selling, buying, give, take );
                // The amounts under the two picked icons; `exchange_rate` is the bought amount. The
                // layout's `qty_trade` (under the slider) is a name heroes4.exe never uses: nothing there.
                if ( const auto box = areaOf( "qty_selling" ) )
                    drawCentred( withCommas( slider.value * give ), *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                if ( const auto box = areaOf( "exchange_rate" ) )
                    drawCentred( withCommas( slider.value * take ), *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                slider.draw( display, &events );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            const Button * close = view.layout.button( "close_button" );
            if ( close != nullptr && clickSound( events, buttonArea( *close ) ) )
                break;
            bool changed = false;
            for ( int32_t m = 0; m < H4Map::MATERIAL_COUNT; ++m ) {
                const std::string key = keys[static_cast<size_t>( m )];
                if ( const auto box = areaOf( key + "_icon" ); box && events.MouseClickLeft( *box ) ) {
                    selling = m;
                    resetSlider();
                    changed = true;
                }
                if ( const auto box = areaOf( key + "_icon_2" ); box && events.MouseClickLeft( *box ) ) {
                    buying = m;
                    resetSlider();
                    changed = true;
                }
            }
            if ( slider.maximum > 0 && slider.handle( events, &changed ) )
                changed = true;
            if ( const Button * max = view.layout.button( "max_button" ); max != nullptr && clickSound( events, buttonArea( *max ) ) ) {
                slider.value = slider.maximum;
                changed = true;
            }
            if ( const Button * sell = view.layout.button( "sell_button" ); sell != nullptr && clickSound( events, buttonArea( *sell ) ) && slider.value > 0 ) {
                int32_t give = 0, take = 0;
                unit( selling, buying, give, take );
                owned[static_cast<size_t>( selling )] -= slider.value * give;
                owned[static_cast<size_t>( buying )] += slider.value * take;
                std::cout << "Traded " << slider.value * give << " " << keys[static_cast<size_t>( selling )] << " for " << slider.value * take << " "
                          << keys[static_cast<size_t>( buying )] << std::endl;
                // A trade clears both picks (FUN_006C6670).
                selling = -1;
                buying = -1;
                resetSlider();
                changed = true;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            const bool held = events.isMouseLeftButtonPressedInArea( hover ) || slider.dragging();
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    KingdomOverviewChoice showKingdomOverview( const KingdomOverview & overview )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "kingdom_overview.layout", display.width(), display.height() ) )
            return {};
        static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> keys{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // The texts and the scroll bar are the dialog's own.
        const auto own = []( const std::string & name ) {
            return name == "title" || name == "scrollbar" || name == "views" || endsWith( name, "_earned" ) || endsWith( name, "_owned" );
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        // The close button is the check mark (button.ok), as heroes4.exe shows it.
        for ( Button & b : view.layout.buttons )
            if ( b.name == "close_button" )
                b.name = "ok_button";
        // The views go in the layout's "Views" area, each a layers.dialog.kingdom_overview.<view> whose rows
        // (Town_1..3, Army_1..5, Hero_1..5) are each laid out as the first: the Town List (FUN_00758BE0 /
        // FUN_00758DB0), the Army List (FUN_00753B20 / FUN_00753DB0) and the Hero List (FUN_00754EE0 /
        // FUN_00756EC0, with the selected hero's panel on the right).
        enum class Shown
        {
            Towns,
            Armies,
            Heroes
        };
        Shown shown = Shown::Towns; // the ctor's FUN_0075A1F0(0)
        if ( std::getenv( "H4_OVERVIEW_ARMIES" ) != nullptr ) // preview: open on the Army List
            shown = Shown::Armies;
        if ( std::getenv( "H4_OVERVIEW_HEROES" ) != nullptr ) // preview: open on the Hero List
            shown = Shown::Heroes;
        const std::vector<Piece> townView = loadPieces( "layers.dialog.kingdom_overview.town_list.h4d" );
        const std::vector<Piece> armyView = loadPieces( "layers.dialog.kingdom_overview.army_list.h4d" );
        const std::vector<Piece> heroView = loadPieces( "layers.dialog.kingdom_overview.hero_list.h4d" );
        const std::optional<engine4heroes::Rect> viewsArea = areaOf( "views" );
        const engine4heroes::Point viewOrigin = viewsArea ? engine4heroes::Point{ viewsArea->x, viewsArea->y } : engine4heroes::Point{ view.offsetX + 56, view.offsetY + 37 };
        const auto piecePlace = [&]( const std::vector<Piece> & pieces, const std::string & rowName, const std::string & name,
                                     const size_t row ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( pieces, name );
            const Piece * rowArea = findPiece( pieces, rowName + "_" + std::to_string( row + 1 ) );
            if ( piece == nullptr || rowArea == nullptr )
                return std::nullopt;
            return engine4heroes::Rect{ viewOrigin.x + piece->sprite.x(), viewOrigin.y + rowArea->sprite.y() + piece->sprite.y(), piece->sprite.width(),
                                        piece->sprite.height() };
        };
        const auto rowPiece = [&]( const std::string & name, const size_t row ) { return piecePlace( townView, "town", name, row ); };
        const auto armyPiece = [&]( const std::string & name, const size_t row ) { return piecePlace( armyView, "army", name, row ); };
        const auto heroPiece = [&]( const std::string & name, const size_t row ) { return piecePlace( heroView, "hero", name, row ); };
        // The hero panel's pieces, where they are (not per row).
        const auto panelPiece = [&]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( heroView, name );
            if ( piece == nullptr )
                return std::nullopt;
            return engine4heroes::Rect{ viewOrigin.x + piece->sprite.x(), viewOrigin.y + piece->sprite.y(), piece->sprite.width(), piece->sprite.height() };
        };
        // Three towns, five armies or five heroes at a time; the scroll bar from one more (FUN_0075A1F0 /
        // FUN_00754CD0 / FUN_007580F0).
        const auto rowsShown = [&]() -> size_t { return shown == Shown::Towns ? 3 : 5; };
        const auto maximumOffset = [&]() -> size_t {
            const size_t count = shown == Shown::Towns ? overview.towns.size() : shown == Shown::Armies ? overview.armies.size() : overview.heroes.size();
            return count > rowsShown() ? count - rowsShown() : 0;
        };
        size_t offset = 0;
        // The army whose row has Army_Frame_Highlight (window +0xE4, the first at the start; FUN_0075A8B0).
        size_t selectedArmy = 0;
        // The hero the panel shows (window +0x190; the ctor selects the first, FUN_0075AB10(0)).
        size_t selectedHero = 0;
        // A town's picture is the town list's (layers.town.list: its town and map windows and frame) at
        // the row's "Town_list".
        const TownListArt & listArt = townListArt();
        const auto pictureArea = [&]( const size_t row ) -> std::optional<engine4heroes::Rect> {
            const std::optional<engine4heroes::Rect> box = rowPiece( "town_list", row );
            if ( !box || listArt.frame == nullptr )
                return std::nullopt;
            return engine4heroes::Rect{ box->x, box->y, listArt.frame->sprite.x() + listArt.frame->sprite.width(), listArt.frame->sprite.y() + listArt.frame->sprite.height() };
        };
        const std::string perDay = Town::stringsText( "day.text" ).empty() ? std::string( "day" ) : Town::stringsText( "day.text" );
        const auto blitViewPiece = [&]( const std::vector<Piece> & pieces, const char * name, const std::optional<engine4heroes::Rect> & at ) {
            const Piece * piece = findPiece( pieces, name );
            if ( piece != nullptr && !piece->marker && at )
                engine4heroes::Blit( piece->sprite, display, at->x, at->y );
        };
        // Seven rings in a row's Garrison_Rings, centred, with the stacks in them (FUN_006439C0).
        const auto drawArmyRings = [&]( const std::optional<engine4heroes::Rect> & box, const TownArmy & slots ) {
            if ( !box )
                return;
            const Piece * left = townRingArt().find( "left" );
            const Piece * middle = townRingArt().find( "middle" );
            const Piece * right = townRingArt().find( "right" );
            if ( left == nullptr || middle == nullptr || right == nullptr )
                return;
            const int32_t width = left->sprite.width() + 5 * middle->sprite.width() + right->sprite.width();
            const std::array<engine4heroes::Rect, 7> portraits
                = drawRingRow( display, 0, { box->x + ( box->width - width ) / 2, box->y + ( box->height - left->sprite.height() ) / 2 }, true );
            for ( size_t i = 0; i < portraits.size(); ++i )
                if ( !slots[i].empty() )
                    drawStack( display, slots[i], portraits[i], &overview.heroPortrait );
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto drawTown = [&]( const KingdomOverviewTown & town, const size_t row ) {
            for ( const char * name : { "ring_background", "garrison_scroll", "hire_scroll", "gold_scroll", "gold" } )
                blitViewPiece( townView, name, rowPiece( name, row ) );
            if ( const std::optional<engine4heroes::Rect> box = pictureArea( row ) ) {
                if ( listArt.town != nullptr )
                    drawListTownPicture( display, town.entry,
                                         { box->x + listArt.town->sprite.x(), box->y + listArt.town->sprite.y(), listArt.town->sprite.width(), listArt.town->sprite.height() } );
                if ( listArt.map != nullptr ) {
                    const engine4heroes::Rect window{ box->x + listArt.map->sprite.x(), box->y + listArt.map->sprite.y(), listArt.map->sprite.width(),
                                                      listArt.map->sprite.height() };
                    engine4heroes::Fill( display, window.x, window.y, window.width, window.height, 0xFF000000u );
                    const engine4heroes::Sprite & map = overview.townListMap;
                    if ( !map.empty() ) {
                        const int32_t mapX = window.x + ( window.width - map.width() ) / 2, mapY = window.y + ( window.height - map.height() ) / 2;
                        engine4heroes::Blit( map, 0, 0, display, mapX, mapY, std::min( map.width(), window.width ), std::min( map.height(), window.height ) );
                        if ( listArt.marker != nullptr && town.entry.mapMarker.x >= 0 )
                            engine4heroes::Blit( listArt.marker->sprite, display, mapX + town.entry.mapMarker.x - listArt.marker->sprite.width() / 2,
                                                 mapY + town.entry.mapMarker.y - listArt.marker->sprite.height() / 2 );
                    }
                }
                if ( listArt.frame != nullptr )
                    engine4heroes::Blit( listArt.frame->sprite, display, box->x + listArt.frame->sprite.x(), box->y + listArt.frame->sprite.y() );
            }
            if ( const auto box = rowPiece( "garrison_text", row ) )
                drawCentred( Town::stringsText( "kingdom_overview_garrison.misc" ), *box, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto box = rowPiece( "hire_text", row ) )
                drawCentred( Town::stringsText( "kingdom_overview_hire.misc" ), *box, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto box = rowPiece( "gold_text", row ) )
                drawCentred( withCommas( town.gold ), *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            // The garrison: the town's army display (FUN_006439C0), one row of seven rings in Garrison_Rings.
            if ( const auto box = rowPiece( "garrison_rings", row ) ) {
                const Piece * left = townRingArt().find( "left" );
                const int32_t y = box->y + ( left != nullptr ? ( box->height - left->sprite.height() ) / 2 : 0 );
                const std::array<engine4heroes::Rect, 7> portraits = drawRingRow( display, 0, { box->x, y }, true );
                for ( size_t i = 0; i < portraits.size(); ++i )
                    if ( !town.garrison[i].empty() )
                        drawStack( display, town.garrison[i], portraits[i], &overview.heroPortrait );
            }
            // For hire: a ring per dwelling built (t_town_creature_window, FUN_00751900), six in Hire_Rings,
            // each with the creatures ready.
            if ( const auto box = rowPiece( "hire_rings", row ) ) {
                // Centred in the area, over Ring_Background's six ring shadows (FUN_00751900 offsets by half a width).
                const Piece * left = townRingArt().find( "left" );
                const Piece * middle = townRingArt().find( "middle" );
                const Piece * right = townRingArt().find( "right" );
                const int32_t width = left != nullptr && middle != nullptr && right != nullptr ? left->sprite.width() + 4 * middle->sprite.width() + right->sprite.width() : 0;
                const int32_t y = box->y + ( left != nullptr ? ( box->height - left->sprite.height() ) / 2 : 0 );
                const std::array<engine4heroes::Rect, 7> portraits = drawRingRow( display, 0, { box->x + ( box->width - width ) / 2, y }, true, -1, nullptr, nullptr, 6 );
                for ( size_t i = 0; i < town.forHire.size() && i < 6; ++i ) {
                    const auto & [creature, ready] = town.forHire[i];
                    if ( creature < 0 )
                        continue; // an empty ring before the creature portal's
                    if ( const engine4heroes::Sprite * picture = creaturePicture( Town::creatureInfoById( creature ), false ) )
                        engine4heroes::Blit( *picture, display, portraits[i].x + ( portraits[i].width - picture->width() ) / 2,
                                             portraits[i].y + ( portraits[i].height - picture->height() ) / 2 );
                    drawCountInset( display, { portraits[i].x, portraits[i].y }, ready );
                }
            }
        };
        // One army's row (FUN_00753DB0): its leader's portrait in Army_Leader's frame (Army_Frame_Highlight
        // on the selected army's row), the movement and strength bars (FUN_00754800), the whole map in Frame
        // with the army's place marked, and its seven slots over Ring_Background.
        const auto drawArmy = [&]( const KingdomOverviewArmy & army, const size_t row, const bool selected ) {
            blitViewPiece( armyView, "ring_background", armyPiece( "ring_background", row ) );
            if ( const auto box = armyPiece( "portrait", row ) ) {
                const engine4heroes::Sprite * picture = army.hero >= 0 ? ( overview.heroPortrait ? overview.heroPortrait( army.hero ) : nullptr )
                                                                       : creaturePicture( Town::creatureInfoById( army.leaderCreature ), false );
                if ( picture != nullptr )
                    engine4heroes::Blit( *picture, display, box->x + ( box->width - picture->width() ) / 2, box->y + ( box->height - picture->height() ) / 2 );
            }
            blitViewPiece( armyView, selected ? "army_frame_highlight" : "army_leader", armyPiece( selected ? "army_frame_highlight" : "army_leader", row ) );
            // A bar shows its bottom rows: movement height x left / 1500; strength on a log scale from 100
            // (empty) to 18000 (full), as the adventure panel's rings (the doubles at 0x0097B308..0x0097B318).
            const auto bar = [&]( const char * name, const int32_t fillOf ) {
                const Piece * piece = findPiece( armyView, name );
                const std::optional<engine4heroes::Rect> at = armyPiece( name, row );
                if ( piece == nullptr || !at )
                    return;
                const int32_t fill = std::clamp( fillOf, 0, at->height );
                if ( fill > 0 )
                    engine4heroes::Blit( piece->sprite, 0, at->height - fill, display, at->x, at->y + at->height - fill, at->width, fill );
            };
            if ( const auto box = armyPiece( "move_bar", row ) )
                bar( "move_bar", box->height * army.movement / 1500 );
            if ( const auto box = armyPiece( "mana_bar", row ); box && army.strength > 0 ) {
                const int32_t value = static_cast<int32_t>( ( std::log( static_cast<double>( army.strength ) ) - std::log( 100.0 ) ) * 1000.0 );
                const int32_t full = static_cast<int32_t>( ( std::log( 18000.0 ) - std::log( 100.0 ) ) * 1000.0 );
                bar( "mana_bar", box->height * value / full );
            }
            if ( const auto window = armyPiece( "map", row ) ) {
                engine4heroes::Fill( display, window->x, window->y, window->width, window->height, 0xFF000000u );
                const engine4heroes::Sprite & map = overview.armyMap;
                if ( !map.empty() ) {
                    const int32_t mapX = window->x + ( window->width - map.width() ) / 2, mapY = window->y + ( window->height - map.height() ) / 2;
                    engine4heroes::Blit( map, 0, 0, display, mapX, mapY, std::min( map.width(), window->width ), std::min( map.height(), window->height ) );
                    const Piece * marker = findPiece( armyView, "marker" );
                    if ( marker != nullptr && army.mapMarker.x >= 0 )
                        engine4heroes::Blit( marker->sprite, display, mapX + army.mapMarker.x - marker->sprite.width() / 2, mapY + army.mapMarker.y - marker->sprite.height() / 2 );
                }
            }
            blitViewPiece( armyView, "frame", armyPiece( "frame", row ) );
            drawArmyRings( armyPiece( "garrison_rings", row ), army.slots );
        };
        const auto blitAt = [&]( const engine4heroes::Sprite * image, const std::optional<engine4heroes::Rect> & box ) {
            if ( image != nullptr && box )
                engine4heroes::Blit( *image, display, box->x + ( box->width - image->width() ) / 2, box->y + ( box->height - image->height() ) / 2 );
        };
        // A two-state look of the hero view (Portrait_ / Bio_ / SpellBook_): Pressed while held or `down`,
        // Highlighted under the pointer, else Released.
        const auto drawLook = [&]( const std::string & base, const std::optional<engine4heroes::Rect> & at, const bool down ) {
            if ( !at )
                return;
            const bool held = events.isMouseLeftButtonPressedAndHeldInArea( *at );
            const bool over = events.isMouseCursorPosInArea( *at );
            const Piece * look = findPiece( heroView, base + ( down || held ? "_pressed" : over ? "_highlighted" : "_released" ) );
            if ( look == nullptr )
                look = findPiece( heroView, base + "_released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, at->x, at->y );
        };
        // One hero's row (FUN_00756EC0): its portrait as a button (Pressed for the hero the panel shows), the
        // name on Name_Scroll, and its primary skills (FUN_00729D30: those of the nine it has, in id order)
        // in Primary_1..5 under Mini_Skill_Frame.
        const auto drawHero = [&]( const KingdomOverviewHero & hero, const size_t row, const bool selected ) {
            blitViewPiece( heroView, "primary_skills_background", heroPiece( "primary_skills_background", row ) );
            size_t primary = 0;
            for ( const auto & [skill, mastery] : hero.skills )
                if ( skill < 9 && primary < 5 )
                    blitAt( overview.skillIcon ? overview.skillIcon( skill, mastery ) : nullptr, heroPiece( "primary_" + std::to_string( ++primary ), row ) );
            blitViewPiece( heroView, "mini_skill_frame", heroPiece( "mini_skill_frame", row ) );
            drawLook( "portrait", heroPiece( "portrait_released", row ), selected );
            blitAt( overview.heroPortrait ? overview.heroPortrait( hero.hero ) : nullptr, heroPiece( "hero_portrait", row ) );
            blitViewPiece( heroView, "name_scroll", heroPiece( "name_scroll", row ) );
            if ( const auto box = heroPiece( "hero_text", row ) )
                drawCentred( hero.name, *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
        };
        // The selected hero's panel (FUN_00758310 / FUN_00757FE0): the statistics' icons and texts, morale and
        // luck with their icons, the Bio button, and the skill grid - one row per primary skill in the order
        // the hero has them (at most five), its skills in id order across (at most four).
        const auto drawHeroPanel = [&]( const KingdomOverviewHero & hero ) {
            for ( const char * name : { "background", "skill_frame", "melee", "hit_points", "spell_points", "experience", "speed", "move" } )
                blitViewPiece( heroView, name, panelPiece( name ) );
            const auto write = [&]( const char * name, const std::string & text ) {
                if ( const auto box = panelPiece( name ) )
                    drawCentred( text, *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            };
            write( "damage_text", hero.damage );
            write( "health_text", hero.health );
            write( "spell_points_text", hero.spellPoints );
            write( "experience_text", hero.experience );
            write( "speed_text", hero.speed );
            write( "movement_text", hero.movement );
            write( "morale_text", std::to_string( hero.morale ) );
            write( "luck_text", std::to_string( hero.luck ) );
            if ( overview.moraleIcon ) {
                blitAt( overview.moraleIcon( true, hero.morale ), panelPiece( "morale" ) );
                blitAt( overview.moraleIcon( false, hero.luck ), panelPiece( "luck" ) );
            }
            drawLook( "bio", panelPiece( "bio_released" ), false );
            // The grid: skill_1..4 give the columns, skill_1's and skill_row_2..5's tops the rows.
            const std::optional<engine4heroes::Rect> first = panelPiece( "skill_1" );
            if ( !first || !overview.skillIcon )
                return;
            std::array<int32_t, 9> rowOf;
            rowOf.fill( -1 );
            std::array<int32_t, 5> used{};
            int32_t rows = 0;
            for ( const auto & [skill, mastery] : hero.skills ) {
                const int32_t tree = skill < 9 ? skill : ( skill - 9 ) / 3;
                if ( tree < 0 || tree >= 9 )
                    continue;
                if ( rowOf[static_cast<size_t>( tree )] < 0 ) {
                    if ( rows == 5 )
                        continue;
                    rowOf[static_cast<size_t>( tree )] = rows++;
                }
                const int32_t r = rowOf[static_cast<size_t>( tree )];
                const int32_t column = used[static_cast<size_t>( r )]++;
                if ( column >= 4 )
                    continue;
                const std::optional<engine4heroes::Rect> columnBox = panelPiece( "skill_" + std::to_string( column + 1 ) );
                const std::optional<engine4heroes::Rect> rowBox = r == 0 ? first : panelPiece( "skill_row_" + std::to_string( r + 1 ) );
                if ( columnBox && rowBox )
                    blitAt( overview.skillIcon( skill, mastery ), engine4heroes::Rect{ columnBox->x, rowBox->y, columnBox->width, columnBox->height } );
            }
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( Town::stringsText( "kingdom_overview_title.misc" ), *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            for ( size_t m = 0; m < keys.size(); ++m ) {
                // "%s/%s" with day.text (FUN_00752180), and what the kingdom has under it.
                // On one line: "32,000/day" is wider than Gold_earned and would wrap after "da".
                if ( const auto box = areaOf( std::string( keys[m] ) + "_earned" ) ) {
                    const engine4heroes::Text label{ withCommas( overview.earned[m] ) + "/" + perDay, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                    label.draw( box->x + ( box->width - label.width() ) / 2, box->y + ( box->height - label.height() ) / 2, display );
                }
                if ( const auto box = areaOf( std::string( keys[m] ) + "_owned" ) )
                    drawCentred( withCommas( overview.owned[m] ), *box, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            }
            if ( shown == Shown::Towns )
                for ( size_t row = 0; row < rowsShown() && offset + row < overview.towns.size(); ++row )
                    drawTown( overview.towns[offset + row], row );
            else if ( shown == Shown::Armies )
                for ( size_t row = 0; row < rowsShown() && offset + row < overview.armies.size(); ++row )
                    drawArmy( overview.armies[offset + row], row, offset + row == selectedArmy );
            else {
                for ( size_t row = 0; row < rowsShown() && offset + row < overview.heroes.size(); ++row )
                    drawHero( overview.heroes[offset + row], row, offset + row == selectedHero );
                if ( selectedHero < overview.heroes.size() )
                    drawHeroPanel( overview.heroes[selectedHero] );
            }
            if ( maximumOffset() > 0 )
                if ( const auto bar = areaOf( "scrollbar" ) )
                    drawTownListScrollbar( display, *bar, offset, maximumOffset(), &events );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return {};
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        const engine4heroes::Rect listArea = viewsArea ? *viewsArea : engine4heroes::Rect{ viewOrigin.x, viewOrigin.y, 711, 457 };
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        Game::ScrollInput listScroll; // the list's scroll bar (heroes4.exe t_scrollbar)
        KingdomOverviewChoice chosen;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || events.MouseClickRight() )
                break;
            const Button * close = view.layout.button( "ok_button" );
            if ( close != nullptr && clickSound( events, buttonArea( *close ) ) )
                break;
            bool changed = false;
            // The view buttons (FUN_0075A440 / FUN_0075A480): the other view goes, this one shows from its top.
            for ( const auto & [name, to] :
                  { std::pair<const char *, Shown>{ "town_list", Shown::Towns }, { "army_list", Shown::Armies }, { "hero_list", Shown::Heroes } } )
                if ( const Button * b = view.layout.button( name ); b != nullptr && clickSound( events, buttonArea( *b ) ) ) {
                    shown = to;
                    offset = 0;
                    changed = true;
                }
            if ( shown == Shown::Towns ) {
                for ( size_t row = 0; row < rowsShown() && offset + row < overview.towns.size(); ++row )
                    if ( const std::optional<engine4heroes::Rect> box = pictureArea( row ); box && clickSound( events, *box ) )
                        chosen.town = static_cast<int32_t>( offset + row );
            }
            else if ( shown == Shown::Heroes ) {
                // A click on a hero's portrait shows it in the panel (FUN_0075AB10); the window stays open.
                for ( size_t row = 0; row < rowsShown() && offset + row < overview.heroes.size(); ++row )
                    if ( const auto box = heroPiece( "portrait_released", row ); box && clickSound( events, *box ) && selectedHero != offset + row ) {
                        selectedHero = offset + row;
                        changed = true;
                    }
                // Bio: the hero's biography (table.heroes).
                if ( const auto box = panelPiece( "bio_released" ); box && selectedHero < overview.heroes.size() && clickSound( events, *box ) ) {
                    const KingdomOverviewHero & hero = overview.heroes[selectedHero];
                    Game::showAdventureMessage( hero.name, hero.biography, {} );
                    redraw();
                }
                // U4: SpellBook - the hero's book, to look at (0x0075A6C5, mode 0: the All bookmark, nothing is cast).
                if ( const auto box = panelPiece( "spellbook_released" ); box && selectedHero < overview.heroes.size() && overview.spellBook && clickSound( events, *box ) ) {
                    overview.spellBook( overview.heroes[selectedHero].hero );
                    redraw();
                }
            }
            else {
                // A click on an army's leader (FUN_0075A8B0, bound to its portrait button).
                for ( size_t row = 0; row < rowsShown() && offset + row < overview.armies.size(); ++row )
                    if ( const std::optional<engine4heroes::Rect> box = armyPiece( "army_leader", row ); box && clickSound( events, *box ) ) {
                        selectedArmy = offset + row;
                        chosen.army = static_cast<int32_t>( offset + row );
                    }
            }
            if ( chosen.town >= 0 || chosen.army >= 0 )
                break;
            if ( maximumOffset() > 0 ) {
                const size_t maximum = maximumOffset();
                const std::optional<engine4heroes::Rect> bar = areaOf( "scrollbar" );
                // The scroll bar as drawTownListScrollbar lays it out, a page the rows shown; the wheel over the list.
                size_t next = offset;
                if ( bar ) {
                    listScroll.setPage( static_cast<int32_t>( rowsShown() ) );
                    handleVerticalScroll( listScroll, *bar, next, maximum, events, listArea, &changed );
                }
                else if ( events.isMouseWheelUpInArea( listArea ) && next > 0 )
                    --next;
                else if ( events.isMouseWheelDownInArea( listArea ) && next < maximum )
                    ++next;
                if ( next != offset ) {
                    offset = next;
                    changed = true;
                }
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            if ( shown == Shown::Heroes ) {
                std::vector<std::optional<engine4heroes::Rect>> looks{ panelPiece( "bio_released" ) };
                for ( size_t row = 0; row < rowsShown() && offset + row < overview.heroes.size(); ++row )
                    looks.push_back( heroPiece( "portrait_released", row ) );
                for ( const std::optional<engine4heroes::Rect> & box : looks )
                    if ( box && events.isMouseCursorPosInArea( *box ) )
                        hover = *box;
            }
            if ( maximumOffset() > 0 )
                if ( const std::optional<engine4heroes::Rect> bar = areaOf( "scrollbar" ) )
                    for ( const engine4heroes::Rect & arrow : { engine4heroes::Rect{ bar->x, bar->y, bar->width, 50 }, engine4heroes::Rect{ bar->x, bar->y + bar->height - 56, bar->width, 56 } } )
                        if ( events.isMouseCursorPosInArea( arrow ) )
                            hover = arrow;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return chosen;
    }

    void showViewWorld( ViewWorld & world )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        if ( world.levels.empty() )
            return;
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "view_world", display.width(), display.height() ) )
            return;
        // Only the background is art; every other piece marks a place the dialog fills in.
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return view.layout.pieces[i].name != "background"; } ),
                               view.layout.art.end() );
        // The close button is the check mark (its help row is shared "ok", FUN_00700700), Enter its hot key.
        for ( Button & b : view.layout.buttons )
            if ( b.name == "close_button" )
                b.name = "ok_button";
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };

        // The icons (icons.view_world, FUN_006FD070). A flagged kind (t_flagged_icon_window, FUN_006FDC30)
        // stands its icon on the owner's banner (the colours at 0x00987AF0, grey for nobody's); a simple
        // one (t_simple_icon_window) is the icon alone (the factories, FUN_006FDE90).
        static const std::vector<Piece> iconArt = loadPieces( "layers.icons.view_world.h4d" );
        struct IconLook
        {
            bool flagged;
            const char * icon;
        };
        static constexpr std::array<IconLook, static_cast<size_t>( ViewWorldIcon::COUNT )> looks{ {
            { true, "mercury" }, { true, "army" },      { false, "artifacts" }, { true, "dwellings" },          { false, "crystal" },
            { true, "crystal" }, { true, "gems" },      { false, "gems" },      { false, "gold" },               { true, "gold" },
            { false, "mercury" }, { false, "ore" },     { true, "ore" },        { true, "wood" },                { false, "subterranean_gates" },
            { false, "sulfur" }, { true, "sulfur" },    { false, "teleporters" }, { true, "town" },             { false, "wood" },
        } };
        static constexpr std::array<const char *, 7> banners{ "red", "blue", "green", "orange", "purple", "teal", "grey" };
        // The icon window is the union of its images; `at` is where its bottom centre goes (FUN_006FF1B0).
        const auto iconParts = [&]( const ViewWorldIcon kind, const uint8_t owner ) {
            std::vector<const engine4heroes::Sprite *> parts;
            const IconLook & look = looks[static_cast<size_t>( kind )];
            if ( look.flagged )
                if ( const Piece * banner = findPiece( iconArt, banners[std::min<size_t>( owner, 6 )] ) )
                    parts.push_back( &banner->sprite );
            if ( const Piece * icon = findPiece( iconArt, look.icon ) )
                parts.push_back( &icon->sprite );
            return parts;
        };
        const auto drawIcon = [&]( const ViewWorldIcon kind, const uint8_t owner, const engine4heroes::Rect & place, const bool bottomCentre, engine4heroes::Image & out ) {
            const std::vector<const engine4heroes::Sprite *> parts = iconParts( kind, owner );
            if ( parts.empty() )
                return;
            int32_t left = INT32_MAX, top = INT32_MAX, right = INT32_MIN, bottom = INT32_MIN;
            for ( const engine4heroes::Sprite * part : parts ) {
                left = std::min( left, part->x() );
                top = std::min( top, part->y() );
                right = std::max( right, part->x() + part->width() );
                bottom = std::max( bottom, part->y() + part->height() );
            }
            const int32_t x = bottomCentre ? place.x - ( right - left ) / 2 : place.x + ( place.width - ( right - left ) ) / 2;
            const int32_t y = bottomCentre ? place.y - ( bottom - top ) : place.y + ( place.height - ( bottom - top ) ) / 2;
            for ( const engine4heroes::Sprite * part : parts )
                engine4heroes::Blit( *part, out, x + part->x() - left, y + part->y() - top );
        };

        // The legend (FUN_00700990 / FUN_00700AC0): each kind's icon (grey banner) in its marker, and its
        // "<name>.view_world" text in "<name>_text", left-aligned and centred upright.
        static constexpr std::array<const char *, static_cast<size_t>( ViewWorldIcon::COUNT )> legendNames{
            "alchemist's_lab", "army", "artifact", "dwelling", "crystal", "crystal_mine", "gem_mine", "gems", "gold", "gold_mine",
            "mercury", "ore", "ore_mine", "sawmill", "gate", "sulfur", "sulfur_mine", "teleporter", "town", "wood" };
        static constexpr std::array<const char *, static_cast<size_t>( ViewWorldIcon::COUNT )> legendIcons{
            "alchemist's_lab", "armies", "artifacts", "dwellings", "crystal", "crystal_mine", "gem_mine", "gems", "gold", "gold_mine",
            "mercury", "ore", "ore_mine", "sawmill", "gates", "sulfur", "sulfur_mine", "teleporters", "towns", "wood" };
        const auto drawLegendText = [&]( const std::string & text, const engine4heroes::Rect & box ) {
            for ( const engine4heroes::FontSize size : { engine4heroes::FontSize::NORMAL, engine4heroes::FontSize::SMALL } ) {
                const engine4heroes::FontType font{ size, engine4heroes::FontColor::GRAY };
                // Words onto lines no wider than the box.
                std::vector<std::string> lines( 1 );
                std::istringstream words( text );
                for ( std::string word; words >> word; ) {
                    const std::string candidate = lines.back().empty() ? word : lines.back() + " " + word;
                    if ( !lines.back().empty() && engine4heroes::Text{ candidate, font }.width() > box.width - 6 )
                        lines.push_back( word );
                    else
                        lines.back() = candidate;
                }
                const int32_t lineHeight = engine4heroes::getFontHeight( size );
                const int32_t height = lineHeight * static_cast<int32_t>( lines.size() );
                if ( height > box.height && size != engine4heroes::FontSize::SMALL )
                    continue;
                int32_t y = box.y + ( box.height - height ) / 2;
                for ( const std::string & line : lines ) {
                    engine4heroes::Text{ line, font }.draw( box.x + 3, y, display );
                    y += lineHeight;
                }
                return;
            }
        };

        // The map pane (t_map_pane): zoom 0, 1, 2 shows the level at 1/2, 1/4, 1/8 (the shifts at
        // 0x00987B5C into the table at 0x00990C20); it opens at zoom 0 on the view's centre (FUN_00700CF0).
        const std::optional<engine4heroes::Rect> pane = areaOf( "adventure_window" );
        const std::optional<engine4heroes::Rect> miniBox = areaOf( "mini_map" );
        if ( !pane )
            return;
        int32_t level = std::clamp( world.level, 0, static_cast<int32_t>( world.levels.size() ) - 1 );
        int32_t zoom = 0;
        // Preview: H4_VIEW_WORLD_ZOOM / H4_VIEW_WORLD_LEVEL open it at that zoom (0..2) / on that level.
        if ( const char * wanted = std::getenv( "H4_VIEW_WORLD_ZOOM" ) )
            zoom = std::clamp( std::atoi( wanted ), 0, 2 );
        if ( const char * wanted = std::getenv( "H4_VIEW_WORLD_LEVEL" ) )
            level = std::clamp( std::atoi( wanted ), 0, static_cast<int32_t>( world.levels.size() ) - 1 );
        engine4heroes::Point centre = world.center;
        std::vector<std::array<engine4heroes::Image, 3>> images( world.levels.size() );
        const auto halve = []( const engine4heroes::Image & in ) {
            engine4heroes::Image out( std::max( 1, in.width() / 2 ), std::max( 1, in.height() / 2 ) );
            const uint32_t * src = in.image();
            uint32_t * dst = out.image();
            const int32_t stride = in.width();
            for ( int32_t y = 0; y < out.height(); ++y )
                for ( int32_t x = 0; x < out.width(); ++x ) {
                    const uint32_t * p = src + static_cast<size_t>( 2 * y ) * stride + 2 * x;
                    const uint32_t a = p[0], b = p[1], c = p[stride], d = p[stride + 1];
                    uint32_t mixed = 0xFF000000u;
                    for ( const int shift : { 0, 8, 16 } )
                        mixed |= ( ( ( ( a >> shift ) & 0xFFu ) + ( ( b >> shift ) & 0xFFu ) + ( ( c >> shift ) & 0xFFu ) + ( ( d >> shift ) & 0xFFu ) + 2 ) / 4 ) << shift;
                    dst[static_cast<size_t>( y ) * out.width() + x] = mixed;
                }
            return out;
        };
        const auto levelImage = [&]() -> const engine4heroes::Image & {
            std::array<engine4heroes::Image, 3> & set = images[static_cast<size_t>( level )];
            if ( set[0].empty() && world.levels[static_cast<size_t>( level )].render ) {
                set[0] = world.levels[static_cast<size_t>( level )].render();
                if ( !set[0].empty() ) {
                    set[1] = halve( set[0] );
                    set[2] = halve( set[1] );
                }
            }
            return set[static_cast<size_t>( zoom )];
        };
        const auto scale = [&]() { return 2 << zoom; };
        // The pane's top-left in image pixels: centred on `centre`, kept inside the image, or the image
        // centred in the pane when it is the smaller (FUN_00700260).
        engine4heroes::Point viewLeftTop{ 0, 0 };
        const auto placeView = [&]() {
            const engine4heroes::Image & image = levelImage();
            const auto fit = [&]( const int32_t wanted, const int32_t size, const int32_t window ) {
                return size <= window ? ( size - window ) / 2 : std::clamp( wanted - window / 2, 0, size - window );
            };
            viewLeftTop.x = fit( ( centre.x - world.origin.x ) / scale(), image.width(), pane->width );
            viewLeftTop.y = fit( ( centre.y - world.origin.y ) / scale(), image.height(), pane->height );
            centre = { world.origin.x + ( viewLeftTop.x + pane->width / 2 ) * scale(), world.origin.y + ( viewLeftTop.y + pane->height / 2 ) * scale() };
        };
        placeView();

        // The buttons: magnify_1 / _2 / _4 (button.magnify, a radio group: "1" is zoom 2, "4" zoom 0,
        // FUN_007014E0), and underground / surface (FUN_007010B0, greyed on a map of one level).
        static const std::vector<Piece> magnifyArt = loadPieces( "layers.button.magnify.h4d" );
        static const std::vector<Piece> undergroundArt = loadPieces( "layers.button.underground.h4d" );
        static const std::vector<Piece> surfaceArt = loadPieces( "layers.button.surface.h4d" );
        static constexpr std::array<std::pair<const char *, int32_t>, 3> magnifiers{ { { "1", 2 }, { "2", 1 }, { "4", 0 } } };
        const bool twoLevels = world.levels.size() > 1;
        const std::optional<engine4heroes::Rect> levelButton = areaOf( "underground" );
        // A button stands at its marker's top left with its art at the art's own offset (FUN_007014E0 makes the
        // magnify buttons there, FUN_0088CEB0 with the marker's left and top; the underground button the same):
        // the 64x64 magnify art overhangs the 51x49 markers to the right and down.
        const auto drawPiece = [&]( const std::vector<Piece> & art, const std::string & name, const engine4heroes::Rect & area ) {
            const Piece * look = findPiece( art, name );
            if ( look == nullptr )
                return;
            engine4heroes::Blit( look->sprite, display, area.x + look->sprite.x(), area.y + look->sprite.y() );
        };
        // Where a button takes clicks: its art (as heroes4.exe's t_button), at the marker's top left.
        const auto artArea = [&]( const std::vector<Piece> & art, const std::string & name, const std::optional<engine4heroes::Rect> & marker ) -> std::optional<engine4heroes::Rect> {
            if ( !marker )
                return std::nullopt;
            const Piece * look = findPiece( art, name );
            if ( look == nullptr )
                return marker;
            return engine4heroes::Rect{ marker->x + look->sprite.x(), marker->y + look->sprite.y(), look->sprite.width(), look->sprite.height() };
        };
        const auto magnifyArea = [&]( const char * name ) { return artArea( magnifyArt, std::string( name ) + "_released", areaOf( std::string( "magnify_" ) + name ) ); };
        const auto levelArea = [&]() { return artArea( level == 0 ? undergroundArt : surfaceArt, "released", levelButton ); };
        const auto stateOf = [&]( const engine4heroes::Rect & area, const bool down ) {
            if ( down || events.isMouseLeftButtonPressedAndHeldInArea( area ) )
                return std::string( "pressed" );
            return std::string( events.isMouseCursorPosInArea( area ) ? "highlighted" : "released" );
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            // The map.
            engine4heroes::Image shown( pane->width, pane->height );
            shown.fill( 0xFF000000u );
            const engine4heroes::Image & image = levelImage();
            if ( !image.empty() ) {
                const int32_t srcX = std::max( 0, viewLeftTop.x ), srcY = std::max( 0, viewLeftTop.y );
                const int32_t dstX = std::max( 0, -viewLeftTop.x ), dstY = std::max( 0, -viewLeftTop.y );
                const int32_t width = std::min( image.width() - srcX, pane->width - dstX ), height = std::min( image.height() - srcY, pane->height - dstY );
                if ( width > 0 && height > 0 )
                    engine4heroes::Blit( image, srcX, srcY, shown, dstX, dstY, width, height );
            }
            for ( const ViewWorldMarker & marker : world.levels[static_cast<size_t>( level )].markers ) {
                const engine4heroes::Rect at{ ( marker.at.x - world.origin.x ) / scale() - viewLeftTop.x, ( marker.at.y - world.origin.y ) / scale() - viewLeftTop.y, 0, 0 };
                if ( at.x < -40 || at.y < 0 || at.x > pane->width + 40 || at.y > pane->height + 40 )
                    continue;
                drawIcon( marker.icon, marker.owner, at, true, shown );
            }
            engine4heroes::Blit( shown, display, pane->x, pane->y );
            // The mini-map, with the part the pane shows outlined (FUN_007A0F20).
            if ( miniBox ) {
                const engine4heroes::Image & mini = world.levels[static_cast<size_t>( level )].miniMap;
                if ( !mini.empty() )
                    engine4heroes::Blit( mini, display, miniBox->x, miniBox->y );
                const engine4heroes::Rect & extent = world.miniMapExtent;
                if ( extent.width > 0 && extent.height > 0 ) {
                    const auto toBoxX = [&]( const int32_t mapX ) {
                        return miniBox->x + std::clamp( ( mapX - extent.x ) * miniBox->width / extent.width, 0, miniBox->width - 1 );
                    };
                    const auto toBoxY = [&]( const int32_t mapY ) {
                        return miniBox->y + std::clamp( ( mapY - extent.y ) * miniBox->height / extent.height, 0, miniBox->height - 1 );
                    };
                    const int32_t mapLeft = world.origin.x + viewLeftTop.x * scale(), mapTop = world.origin.y + viewLeftTop.y * scale();
                    const int32_t left = toBoxX( mapLeft ), right = toBoxX( mapLeft + pane->width * scale() - 1 );
                    const int32_t top = toBoxY( mapTop ), bottom = toBoxY( mapTop + pane->height * scale() - 1 );
                    uint32_t * pixels = display.image();
                    const int32_t stride = display.width();
                    for ( int32_t x = left; x <= right; ++x ) {
                        pixels[static_cast<size_t>( top ) * stride + x] = 0xFFFFFFFFu;
                        pixels[static_cast<size_t>( bottom ) * stride + x] = 0xFFFFFFFFu;
                    }
                    for ( int32_t y = top; y <= bottom; ++y ) {
                        pixels[static_cast<size_t>( y ) * stride + left] = 0xFFFFFFFFu;
                        pixels[static_cast<size_t>( y ) * stride + right] = 0xFFFFFFFFu;
                    }
                }
            }
            // The legend.
            for ( size_t kind = 0; kind < legendNames.size(); ++kind ) {
                if ( const auto box = areaOf( legendIcons[kind] ) )
                    drawIcon( static_cast<ViewWorldIcon>( kind ), 6, *box, false, display );
                if ( const auto box = areaOf( std::string( legendNames[kind] ) + "_text" ) ) {
                    // strings.text files them capitalised ("Alchemist's_Lab.View_World"); heroes4.exe's lookup
                    // ignores case.
                    std::string key = std::string( legendNames[kind] ) + ".view_world";
                    for ( size_t c = 0; c < key.size(); ++c )
                        if ( c == 0 || key[c - 1] == '_' || key[c - 1] == '.' )
                            key[c] = static_cast<char>( std::toupper( static_cast<unsigned char>( key[c] ) ) );
                    drawLegendText( Town::stringsText( key ), *box );
                }
            }
            // The zoom buttons; the one in force stays down.
            for ( const auto & [name, buttonZoom] : magnifiers )
                if ( const auto area = areaOf( std::string( "magnify_" ) + name ) )
                    drawPiece( magnifyArt, std::string( name ) + "_" + stateOf( *magnifyArea( name ), buttonZoom == zoom ), *area );
            if ( levelButton ) {
                const std::vector<Piece> & art = level == 0 ? undergroundArt : surfaceArt;
                drawPiece( art, twoLevels ? stateOf( *levelArea(), false ) : std::string( "disabled" ), *levelButton );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;

        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        bool paneDragging = false;
        bool paneWasDown = true; // a press still down from before is not a new one
        engine4heroes::Point paneLast{ 0, 0 };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || events.MouseClickRight() )
                break;
            const Button * close = view.layout.button( "ok_button" );
            if ( close != nullptr && clickSound( events, buttonArea( *close ) ) )
                break;
            bool changed = false;
            for ( const auto & [name, buttonZoom] : magnifiers ) {
                const auto area = magnifyArea( name );
                if ( area && clickSound( events, *area ) && zoom != buttonZoom ) {
                    zoom = buttonZoom;
                    placeView();
                    changed = true;
                }
            }
            if ( twoLevels && levelButton && clickSound( events, *levelArea() ) ) {
                // FUN_00701800: the other level, at the same place.
                level = level == 0 ? 1 : 0;
                placeView();
                changed = true;
            }
            // The map is dragged (t_map_pane): a press on it takes the mouse (FUN_006FE760), each move shifts the
            // view by the pointer's step at the zoom's scale, the map following the pointer (FUN_006FE850), and
            // the release does the last step (FUN_006FE790); the dialog's handler FUN_00701700 recentres there,
            // clamped. A click without a move leaves the map where it is. The mini-map follows the pointer
            // while the button is held on it.
            const bool leftDown = events.isMouseLeftButtonPressed();
            if ( leftDown && !paneDragging && !paneWasDown && events.isMouseLeftButtonPressedInArea( *pane ) ) {
                paneDragging = true;
                paneLast = events.getMouseCursorPos();
            }
            paneWasDown = leftDown;
            if ( paneDragging ) {
                const engine4heroes::Point at = events.getMouseCursorPos();
                if ( !( at == paneLast ) ) {
                    const engine4heroes::Point before = viewLeftTop;
                    centre = { centre.x + ( paneLast.x - at.x ) * scale(), centre.y + ( paneLast.y - at.y ) * scale() };
                    paneLast = at;
                    placeView();
                    changed = changed || !( before == viewLeftTop );
                }
                if ( !leftDown )
                    paneDragging = false;
                events.MouseClickLeft(); // the release is the drag's, nobody's click
            }
            if ( miniBox && world.miniMapExtent.width > 0 && events.isMouseLeftButtonPressedAndHeldInArea( *miniBox ) ) {
                const engine4heroes::Point & at = events.getMouseCursorPos();
                const engine4heroes::Point wanted{ world.miniMapExtent.x + ( at.x - miniBox->x ) * world.miniMapExtent.width / miniBox->width,
                                                   world.miniMapExtent.y + ( at.y - miniBox->y ) * world.miniMapExtent.height / miniBox->height };
                const engine4heroes::Point before = viewLeftTop;
                centre = wanted;
                placeView();
                changed = changed || !( before == viewLeftTop );
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            for ( const auto & [name, buttonZoom] : magnifiers )
                if ( const auto area = magnifyArea( name ); area && events.isMouseCursorPosInArea( *area ) )
                    hover = *area;
            if ( twoLevels && levelButton && events.isMouseCursorPosInArea( *levelArea() ) )
                hover = *levelArea();
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    int32_t showSpellBook( const SpellBookView & book )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "spell_book", display.width(), display.height() ) )
            return -1;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto pieceOf = [&view]( const std::string & name ) { return findPiece( view.layout.pieces, name ); };
        // What the window draws itself: the pages' frames and the spell slot's template (drawn per spell), the
        // Information buttons (one per spell), and the markers.
        const auto own = []( const std::string & name ) {
            return name == "spell_name_background" || name == "spell_name_2_background" || name == "name_background" || name == "cost_background"
                   || name == "header_background" || name == "charges"; // Charges: an item spell's charges, drawn by the window when there are any
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        const Button * informationLook = nullptr;
        for ( const Button & b : view.layout.buttons )
            if ( b.name == "information" )
                informationLook = &b;
        const Button information = informationLook != nullptr ? *informationLook : Button{};
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(), []( const Button & b ) { return b.name == "information" || b.name == "index_button"; } ),
                                   view.layout.buttons.end() );

        // The bookmarks (FUN_0086AF50): the eight categories (FUN_0086AC70's order: damage, curse, blessings,
        // summoning, all, adventure, combat, items, by FUN_00864C30's flags) and the five schools.
        struct Filter
        {
            const char * button;
            const char * item; // table.interface "spellbook" row: the page title
            std::function<bool( const Game::Spells::Info & )> keep;
        };
        const std::vector<Filter> filters{
            { "damage", "damage", []( const Game::Spells::Info & s ) { return s.damage; } },
            { "curse", "curse", []( const Game::Spells::Info & s ) { return s.curse; } },
            { "blessings", "blessings", []( const Game::Spells::Info & s ) { return s.blessing; } },
            { "summoning", "summoning", []( const Game::Spells::Info & s ) { return s.summoning; } },
            { "all", "all", []( const Game::Spells::Info & ) { return true; } },
            { "adventure", "adventure", []( const Game::Spells::Info & s ) { return s.adventure; } },
            { "combat", "combat", []( const Game::Spells::Info & s ) { return s.combat; } },
            { "items", "item", []( const Game::Spells::Info & ) { return false; } }, // the items' spells: SpellBookSpell::artifact (below)
            { "life", "life", []( const Game::Spells::Info & s ) { return s.school == 0; } },
            { "order", "order", []( const Game::Spells::Info & s ) { return s.school == 1; } },
            { "death", "death", []( const Game::Spells::Info & s ) { return s.school == 2; } },
            { "chaos", "chaos", []( const Game::Spells::Info & s ) { return s.school == 3; } },
            { "nature", "nature", []( const Game::Spells::Info & s ) { return s.school == 4; } },
        };
        size_t filter = static_cast<size_t>( std::clamp( book.startFilter, 0, 12 ) ); // mode 2 (the adventure map) opens on the Adventure Spells, combat on the Combat Spells (FUN_00868980)
        // The spells shown: the filter's, by level then name (FUN_0086A270).
        std::vector<const SpellBookSpell *> shown;
        const auto refill = [&]() {
            shown.clear();
            for ( const SpellBookSpell & spell : book.spells )
                if ( filters[filter].keep( Game::Spells::info( spell.spell ) ) || ( !spell.artifact.empty() && std::string( filters[filter].button ) == "items" ) )
                    shown.push_back( &spell );
            std::stable_sort( shown.begin(), shown.end(), []( const SpellBookSpell * a, const SpellBookSpell * b ) {
                const Game::Spells::Info & x = Game::Spells::info( a->spell );
                const Game::Spells::Info & y = Game::Spells::info( b->spell );
                return x.level != y.level ? x.level < y.level : x.name < y.name;
            } );
        };
        refill();
        // The bookmarks of the categories none of the caster's spells is in are not shown (the window's enabled flags, +0x384; heroes4.exe
        // shows only the tabs with spells - a screenshot of the original: Blessings, Life, Combat, Adventure and All for a hero with Bind Wound alone).
        // All is always there. 🟡 The flags' code (FUN_0086AF50) not followed.
        view.layout.buttons.erase( std::remove_if( view.layout.buttons.begin(), view.layout.buttons.end(),
                                                   [&]( const Button & b ) {
                                                       for ( const Filter & f : filters )
                                                           if ( b.name == f.button )
                                                               return std::string( f.button ) != "all"
                                                                      && std::none_of( book.spells.begin(), book.spells.end(), [&f]( const SpellBookSpell & s ) { return f.keep( Game::Spells::info( s.spell ) ) || ( !s.artifact.empty() && std::string( f.button ) == "items" ); } );
                                                       return false;
                                                   } ),
                                   view.layout.buttons.end() );
        const auto titleOf = [&]( const char * item ) {
            const std::string text = book.title ? book.title( item ) : std::string();
            if ( text.empty() && book.title ) {
                const std::string button = book.title( std::string( item ) + "_button" );
                if ( !button.empty() )
                    return button;
            }
            return text.empty() ? std::string( item ) : text;
        };

        // The spreads (FUN_0086E5F0): twelve spells, two to a row - the left page's rows at spell_1_row_1 /
        // row_2 / row_3, the right page's at row_4..6 - each slot laid out as the first one (its icon at
        // spell_1_row_1, the Information button, the cost, the name).
        const Piece * slotIcon = pieceOf( "spell_1_row_1" );
        const Piece * secondIcon = pieceOf( "spell_2_row_1" );
        const auto slotOrigin = [&]( const size_t slot ) -> std::optional<engine4heroes::Point> {
            if ( slotIcon == nullptr || secondIcon == nullptr )
                return std::nullopt;
            const size_t row = slot / 2, column = slot % 2;
            static constexpr std::array<const char *, 6> rows{ "spell_1_row_1", "row_2", "row_3", "row_4", "row_5", "row_6" };
            const Piece * rowPiece = pieceOf( rows[row] );
            if ( rowPiece == nullptr )
                return std::nullopt;
            const int32_t x = rowPiece->sprite.x() + static_cast<int32_t>( column ) * ( secondIcon->sprite.x() - slotIcon->sprite.x() );
            return engine4heroes::Point{ x + view.offsetX, rowPiece->sprite.y() + view.offsetY };
        };
        const auto inSlot = [&]( const std::string & name, const engine4heroes::Point & origin ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = pieceOf( name );
            if ( piece == nullptr || slotIcon == nullptr )
                return std::nullopt;
            return engine4heroes::Rect{ origin.x + piece->sprite.x() - slotIcon->sprite.x(), origin.y + piece->sprite.y() - slotIcon->sprite.y(), piece->sprite.width(),
                                        piece->sprite.height() };
        };
        size_t first = 0; // the first spell of the spread
        int32_t detail = -1; // the Information pages: the left page's index in `shown` (even), -1 on the spreads

        // The school's 52 px icons in icons.spellbook_frames' frame, and the 180 px one faded for a spell's page.
        static constexpr std::array<const char *, 5> schoolNames{ "life", "order", "death", "chaos", "nature" };
        static std::array<std::vector<Piece>, 5> icons52;
        static std::array<std::vector<Piece>, 5> icons180;
        static const std::vector<Piece> bookFrames = loadPieces( "layers.icons.spellbook_frames.h4d" );
        const auto iconOf = [&]( const Game::Spells::Info & info, std::array<std::vector<Piece>, 5> & sets, const int32_t size ) -> const engine4heroes::Sprite * {
            if ( info.school < 0 || info.school >= 5 )
                return nullptr;
            std::vector<Piece> & set = sets[static_cast<size_t>( info.school )];
            if ( set.empty() )
                set = loadPieces( Game::Spells::iconResource( info.school, size ) );
            for ( const std::string & name : { lowerCase( info.name ), lowerCase( info.shortName ), lowerCase( info.keyword ) } )
                if ( const Piece * piece = findPiece( set, name ); piece != nullptr && !piece->sprite.empty() )
                    return &piece->sprite;
            return nullptr;
        };
        const auto drawIcon = [&]( const Game::Spells::Info & info, const engine4heroes::Rect & at ) {
            const Piece * marker = findPiece( bookFrames, "spell_icon" );
            const Piece * frame = info.school >= 0 && info.school < 5 ? findPiece( bookFrames, schoolNames[static_cast<size_t>( info.school )] ) : nullptr;
            if ( frame == nullptr )
                frame = findPiece( bookFrames, "generic" );
            if ( frame != nullptr )
                engine4heroes::Blit( frame->sprite, display, at.x - ( marker != nullptr ? marker->sprite.x() : 7 ), at.y - ( marker != nullptr ? marker->sprite.y() : 6 ) );
            if ( const engine4heroes::Sprite * icon = iconOf( info, icons52, 52 ) )
                engine4heroes::Blit( *icon, display, at.x + ( at.width - icon->width() ) / 2, at.y + ( at.height - icon->height() ) / 2 );
        };
        const std::vector<Piece> castLooks = loadPieces( "layers.button.spellbook.cast_spell.h4d" );
        const std::vector<Piece> indexLooks = loadPieces( "layers.button.spellbook.index.h4d" );
        const auto drawLooks = [&]( const std::vector<Piece> & looks, const engine4heroes::Rect & at ) {
            const bool held = events.isMouseLeftButtonPressedAndHeldInArea( at );
            const Piece * look = findPiece( looks, held ? "pressed" : events.isMouseCursorPosInArea( at ) ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( looks, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, at.x + ( at.width - look->sprite.width() ) / 2, at.y + ( at.height - look->sprite.height() ) / 2 );
        };
        // The page frames: Spell_Name_Background (left) and Spell_Name_2_Background (right), the second's
        // pieces being the first's moved across by the difference of the two.
        const Piece * leftPage = pieceOf( "spell_name_background" );
        const Piece * rightPage = pieceOf( "spell_name_2_background" );
        const int32_t pageShift = leftPage != nullptr && rightPage != nullptr ? rightPage->sprite.x() - leftPage->sprite.x() : 333;
        const auto onPage = [&]( const char * name, const int32_t page ) -> std::optional<engine4heroes::Rect> {
            std::optional<engine4heroes::Rect> box = areaOf( name );
            if ( box && page == 1 )
                box->x += pageShift;
            return box;
        };
        const std::vector<Piece> typeArt = loadPieces( "layers.icons.spells.type.h4d" );

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto drawSpread = [&]() {
            // The category's plaque on the right page: Header_Background with the bookmark's title ("All Spells") in `header`.
            if ( const Piece * plaque = pieceOf( "header_background" ) )
                engine4heroes::Blit( plaque->sprite, display, plaque->sprite.x() + view.offsetX, plaque->sprite.y() + view.offsetY );
            if ( const auto box = areaOf( "header" ) )
                drawCentred( titleOf( filters[filter].item ), *box, engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY, display );
            // The category's banner (icons.spells.type, named as the bookmark) at header_icon's top left, 5 px down (FUN_00868980; the user's screenshot of the original).
            if ( const auto box = areaOf( "header_icon" ) ) {
                if ( const Piece * banner = findPiece( typeArt, filters[filter].button ) )
                    engine4heroes::Blit( banner->sprite, display, box->x, box->y + 5 ); // from the marker's left edge, as the original draws it (the art is wider than the marker)
            }
            for ( size_t slot = 0; slot < 12 && first + slot < shown.size(); ++slot ) {
                const std::optional<engine4heroes::Point> origin = slotOrigin( slot );
                if ( !origin )
                    continue;
                const SpellBookSpell & spell = *shown[first + slot];
                const Game::Spells::Info & info = Game::Spells::info( spell.spell );
                for ( const char * name : { "name_background", "cost_background" } )
                    if ( const Piece * piece = pieceOf( name ) )
                        if ( const auto at = inSlot( name, *origin ) )
                            engine4heroes::Blit( piece->sprite, display, at->x, at->y );
                if ( const auto at = inSlot( "spell_1_row_1", *origin ) ) {
                    if ( spell.artifact.empty() )
                        drawIcon( info, *at );
                    else {
                        // An item's entry shows the item (FUN_0086E5F0: the backpack's or the worn slot's artifact) in the generic frame.
                        const Piece * marker = findPiece( bookFrames, "spell_icon" );
                        if ( const Piece * frame = findPiece( bookFrames, "generic" ) )
                            engine4heroes::Blit( frame->sprite, display, at->x - ( marker != nullptr ? marker->sprite.x() : 7 ), at->y - ( marker != nullptr ? marker->sprite.y() : 6 ) );
                        const engine4heroes::Sprite picture = Game::artifactIcon( spell.artifact );
                        if ( !picture.empty() )
                            engine4heroes::Blit( picture, display, at->x + ( at->width - picture.width() ) / 2, at->y + ( at->height - picture.height() ) / 2 );
                    }
                }
                if ( information.released != nullptr )
                    if ( const auto at = inSlot( "information_released", *origin ) ) {
                        const engine4heroes::Sprite * look = events.isMouseLeftButtonPressedAndHeldInArea( *at ) && information.pressed != nullptr ? information.pressed
                                                             : events.isMouseCursorPosInArea( *at ) && information.highlighted != nullptr       ? information.highlighted
                                                                                                                                                : information.released;
                        engine4heroes::Blit( *look, display, at->x, at->y );
                    }
                if ( const auto at = inSlot( "cost", *origin ) )
                    // FUN_0086F5D0: a potion's line is its count - "1 " + potion.spellbook, "<n> " + potions.spellbook.
                    drawCentred( spell.potions == 1   ? "1 " + Game::Town::stringsText( "potion.spellbook" )
                                 : spell.potions > 1 ? std::to_string( spell.potions ) + " " + Game::Town::stringsText( "potions.spellbook" )
                                                     : Game::Town::stringsText( "cost.mage_guild" ) + " " + std::to_string( spell.cost ),
                                 *at, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                if ( const auto at = inSlot( "name", *origin ) )
                    // The line names the spell itself ("%Spell_Name", a summon's "%capitalize_spell_name\n%creatures"): drawn alone.
                    drawCentred( spell.line.empty() ? info.name : spell.line.rfind( info.name, 0 ) == 0 ? spell.line : info.name + "\n" + spell.line, *at, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            }
        };
        // A spell's page (FUN_00870BA0): the page frame, the name on its title, the 180 px icon faded under the
        // description (the help text and, when there is room, the flavour text), and Cast for a castable spell.
        const auto drawSpellPage = [&]( const SpellBookSpell & spell, const int32_t page ) {
            const Game::Spells::Info & info = Game::Spells::info( spell.spell );
            if ( const Piece * frame = page == 0 ? leftPage : rightPage )
                engine4heroes::Blit( frame->sprite, display, frame->sprite.x() + view.offsetX, frame->sprite.y() + view.offsetY );
            if ( const auto box = onPage( "spell_name", page ) )
                drawCentred( info.name, *box, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            if ( const auto box = onPage( "icon_silhouette", page ) )
                if ( const engine4heroes::Sprite * icon = iconOf( info, icons180, 180 ) ) {
                    engine4heroes::Sprite faded = *icon;
                    uint32_t * pixel = faded.image();
                    for ( size_t i = 0; i < static_cast<size_t>( faded.width() ) * static_cast<size_t>( faded.height() ); ++i )
                        pixel[i] = ( pixel[i] & 0x00FFFFFFu ) | ( ( ( pixel[i] >> 24 ) * 4 / 16 ) << 24 );
                    engine4heroes::Blit( faded, display, box->x + ( box->width - faded.width() ) / 2, box->y + ( box->height - faded.height() ) / 2 );
                }
            if ( const auto box = onPage( "spell_details", page ) )
                drawIcon( info, *box );
            if ( const auto box = onPage( "description_text", page ) ) {
                std::string text = info.helpText;
                const engine4heroes::Text withFlavour{ text + "\n\n" + info.flavorText, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
                if ( !info.flavorText.empty() && withFlavour.height( box->width ) <= box->height )
                    text += "\n\n" + info.flavorText;
                const engine4heroes::Text body{ text, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
                body.draw( box->x, box->y, box->width, display );
            }
            if ( spell.castable )
                if ( const auto box = onPage( "cast_spell_detail", page ) )
                    drawLooks( castLooks, *box );
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( detail < 0 )
                drawSpread();
            else {
                drawSpellPage( *shown[static_cast<size_t>( detail )], 0 );
                if ( static_cast<size_t>( detail ) + 1 < shown.size() )
                    drawSpellPage( *shown[static_cast<size_t>( detail ) + 1], 1 );
                // Return to Index (button.spellbook.index), on the spell pages only.
                if ( const auto box = areaOf( "index_button" ) )
                    drawLooks( indexLooks, *box );
            }
            // The spell points (FUN_0086C1B0): current / maximum in Points_Frame.
            if ( const auto box = areaOf( "points" ) )
                drawCentred( std::to_string( book.spellPoints ) + "/" + std::to_string( book.maxSpellPoints ), *box, engine4heroes::FontSize::SMALL,
                             engine4heroes::FontColor::GRAY, display );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return -1;
        const auto buttonArea = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        int32_t chosen = -1;
        book.picked = -1;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            const Button * done = view.layout.button( "done" );
            if ( done != nullptr && clickSound( events, buttonArea( *done ) ) )
                break;
            bool changed = false;
            // A bookmark shows its spells from the first spread (FUN_00869E30).
            for ( size_t f = 0; f < filters.size(); ++f )
                if ( const Button * b = view.layout.button( filters[f].button ); b != nullptr && clickSound( events, buttonArea( *b ) ) ) {
                    filter = f;
                    refill();
                    first = 0;
                    detail = -1;
                    changed = true;
                }
            // The page corners: a spread back or on, or on the Information pages the two spells before / after.
            const Button * back = view.layout.button( "back" );
            const Button * forward = view.layout.button( "forward" );
            if ( back != nullptr && clickSound( events, buttonArea( *back ) ) ) {
                if ( detail >= 2 )
                    detail -= 2;
                else if ( detail < 0 && first >= 12 )
                    first -= 12;
                changed = true;
            }
            if ( forward != nullptr && clickSound( events, buttonArea( *forward ) ) ) {
                if ( detail >= 0 && static_cast<size_t>( detail ) + 2 < shown.size() )
                    detail += 2;
                else if ( detail < 0 && first + 12 < shown.size() )
                    first += 12;
                changed = true;
            }
            // Return to Index: back to the spreads, at the spread of the spell shown.
            if ( const auto index = areaOf( "index_button" ); index && detail >= 0 && clickSound( events, *index ) ) {
                first = static_cast<size_t>( detail ) / 12 * 12;
                detail = -1;
                changed = true;
            }
            if ( detail < 0 ) {
                for ( size_t slot = 0; slot < 12 && first + slot < shown.size(); ++slot ) {
                    const std::optional<engine4heroes::Point> origin = slotOrigin( slot );
                    if ( !origin )
                        continue;
                    // Information: the spell's page and the next one (FUN_0086F7B0, pairs from an even index).
                    if ( const auto at = inSlot( "information_released", *origin ); at && clickSound( events, *at ) ) {
                        detail = static_cast<int32_t>( ( first + slot ) / 2 * 2 );
                        changed = true;
                        break;
                    }
                    // The icon of a castable spell casts it (LAB_0086AC40: the window closes with it).
                    if ( const auto at = inSlot( "spell_1_row_1", *origin ); at && shown[first + slot]->castable && clickSound( events, *at ) ) {
                        chosen = shown[first + slot]->spell;
                        book.picked = static_cast<int32_t>( shown[first + slot] - book.spells.data() );
                        break;
                    }
                }
            }
            else {
                for ( int32_t page = 0; page < 2; ++page ) {
                    const size_t index = static_cast<size_t>( detail + page );
                    if ( index < shown.size() && shown[index]->castable )
                        if ( const auto box = onPage( "cast_spell_detail", page ); box && clickSound( events, *box ) )
                            chosen = shown[index]->spell;
                            book.picked = static_cast<int32_t>( shown[index] - book.spells.data() );
                }
            }
            if ( chosen >= 0 )
                break;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( buttonArea( b ) ) )
                    hover = buttonArea( b );
            for ( size_t slot = 0; detail < 0 && slot < 12 && first + slot < shown.size(); ++slot )
                if ( const std::optional<engine4heroes::Point> origin = slotOrigin( slot ) )
                    if ( const auto at = inSlot( "information_released", *origin ); at && events.isMouseCursorPosInArea( *at ) )
                        hover = *at;
            for ( int32_t page = 0; detail >= 0 && page < 2; ++page )
                if ( const auto box = onPage( "cast_spell_detail", page ); box && events.isMouseCursorPosInArea( *box ) )
                    hover = *box;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return chosen;
    }

    void showScenarioInformation( const ScenarioInformation & info )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "scenario_information", display.width(), display.height() ) )
            return;
        // Every layer but the background marks where FUN_00817A20 puts a text, an icon or the button.
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return view.layout.pieces[i].name != "background"; } ),
                               view.layout.art.end() );
        view.layout.buttons.clear();
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // The colours' flags with the team number over them (FUN_00818D20: "flag_%d" per player of the game,
        // the colour's image from the table at 0x0098EBB8 and "team_%d" for player +0x2B8 + 1), and the
        // difficulty icons (the names at 0x00987820: easy .. impossible).
        static const std::vector<Piece> flags = loadPieces( "layers.icons.flags.55.h4d" );
        static const std::vector<Piece> difficulties = loadPieces( "layers.icons.difficulty_60.h4d" );
        static const std::vector<Piece> buttonArt = loadPieces( "layers.button.large.h4d" );
        static constexpr std::array<const char *, 6> colorNames{ "red", "blue", "green", "orange", "purple", "teal" };
        static constexpr std::array<const char *, 5> difficultyNames{ "easy", "normal", "hard", "expert", "impossible" };
        const auto difficultyName = []( const int32_t difficulty ) { return difficultyNames[static_cast<size_t>( std::clamp( difficulty, 0, 4 ) )]; };
        const auto blitPiece = [&]( const Piece * piece, const engine4heroes::Rect & area ) {
            if ( piece != nullptr && !piece->sprite.empty() )
                engine4heroes::Blit( piece->sprite, display, area.x + piece->sprite.x(), area.y + piece->sprite.y() );
        };
        // Text from the top-left of `box`, wrapped to its width, paragraphs at '\n', cut at its bottom.
        const auto drawLeftWrapped = [&]( const std::string & text, const engine4heroes::FontSize size, const engine4heroes::Rect & box ) {
            const engine4heroes::FontType font{ size, engine4heroes::FontColor::GRAY };
            const int32_t lineHeight = engine4heroes::getFontHeight( size );
            int32_t y = box.y;
            const auto emit = [&]( const std::string & line ) {
                if ( y + lineHeight <= box.y + box.height && !line.empty() )
                    engine4heroes::Text{ line, font }.draw( box.x, y, display );
                y += lineHeight;
            };
            std::istringstream paragraphs( text );
            std::string paragraph;
            while ( std::getline( paragraphs, paragraph ) ) {
                std::istringstream words( paragraph );
                std::string word, line;
                while ( words >> word ) {
                    const std::string candidate = line.empty() ? word : line + " " + word;
                    if ( !line.empty() && engine4heroes::Text{ candidate, font }.width() > box.width ) {
                        emit( line );
                        line = word;
                    }
                    else
                        line = candidate;
                }
                emit( line );
            }
        };
        // The texts FUN_00818B20 writes (strings.text "scene_info_*"); Okay is the button's caption.
        const std::array<std::pair<const char *, std::string>, 8> labels{ { { "map_name", info.name },
                                                                          { "map_description_title", Town::stringsText( "scene_info_description_title.misc" ) },
                                                                          { "victory_title", Town::stringsText( "scene_info_victory_title.misc" ) },
                                                                          { "loss_title", Town::stringsText( "scene_info_loss_title.misc" ) },
                                                                          { "difficulty", Town::stringsText( "scene_info_difficulty.misc" ) },
                                                                          { "player_difficulty_text", Town::stringsText( "scene_info_player_difficulty.misc" ) },
                                                                          { "map_difficulty_text", Town::stringsText( "scene_info_map_difficulty.misc" ) },
                                                                          { "teams", Town::stringsText( "scene_info_teams.misc" ) } } };
        const std::string okay = Town::stringsText( "scene_info_back.misc" ).empty() ? std::string( "Okay" ) : Town::stringsText( "scene_info_back.misc" );
        const std::optional<engine4heroes::Rect> backMarker = areaOf( "back" );
        const Piece * released = findPiece( buttonArt, "released" );
        const std::optional<engine4heroes::Rect> backArea
            = backMarker && released != nullptr
                  ? std::optional<engine4heroes::Rect>( engine4heroes::Rect{ backMarker->x + ( backMarker->width - released->sprite.width() ) / 2,
                                                                             backMarker->y + ( backMarker->height - released->sprite.height() ) / 2, released->sprite.width(),
                                                                             released->sprite.height() } )
                  : backMarker;
        // The flags' places: the n-th player of the game at flag_<n>.
        std::vector<std::pair<engine4heroes::Rect, size_t>> flagAreas;
        for ( size_t i = 0; i < info.players.size() && i < 6; ++i )
            if ( const auto area = areaOf( "flag_" + std::to_string( i + 1 ) ) )
                flagAreas.emplace_back( *area, i );

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            for ( const auto & [name, text] : labels )
                if ( const auto area = areaOf( name ) )
                    drawCentred( text, *area, std::string( name ) == "map_name" ? engine4heroes::FontSize::LARGE : engine4heroes::FontSize::NORMAL,
                                 engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "map_description" ) )
                drawLeftWrapped( info.description, engine4heroes::FontSize::SMALL, { area->x + 6, area->y + 5, area->width - 12, area->height - 10 } );
            if ( const auto area = areaOf( "victory_condition" ) )
                drawLeftWrapped( info.victory, engine4heroes::FontSize::SMALL, { area->x + 6, area->y + 5, area->width - 12, area->height - 10 } );
            if ( const auto area = areaOf( "loss_condition" ) )
                drawLeftWrapped( info.loss, engine4heroes::FontSize::SMALL, { area->x + 6, area->y + 5, area->width - 12, area->height - 10 } );
            if ( const auto area = areaOf( "map_difficulty" ) )
                blitPiece( findPiece( difficulties, difficultyName( info.mapDifficulty ) ), *area );
            if ( const auto area = areaOf( "player_difficulty" ) )
                blitPiece( findPiece( difficulties, difficultyName( info.playerDifficulty ) ), *area );
            for ( const auto & [area, i] : flagAreas ) {
                const auto & [color, team] = info.players[i];
                if ( color >= 0 && color < 6 )
                    blitPiece( findPiece( flags, colorNames[static_cast<size_t>( color )] ), area );
                if ( team >= 0 && team < 6 )
                    blitPiece( findPiece( flags, "team_" + std::to_string( team + 1 ) ), area );
            }
            if ( backArea ) {
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( *backArea );
                const Piece * look = findPiece( buttonArt, pressed ? "pressed" : "released" );
                const Piece * caption = findPiece( buttonArt, pressed ? "pressed_text" : "released_text" );
                if ( look != nullptr )
                    engine4heroes::Blit( look->sprite, display, backArea->x, backArea->y );
                if ( caption != nullptr )
                    drawCentred( okay, { backArea->x + caption->sprite.x(), backArea->y + caption->sprite.y(), caption->sprite.width(), caption->sprite.height() },
                                 engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER )
                 || ( backArea && clickSound( events, *backArea ) ) )
                break;
            // Right-click help (FUN_0074BE10): the difficulties "shared/difficulty_<name>", each flag
            // "scenario_information/team_id", the button "scenario_information/close".
            if ( events.isMouseRightButtonPressed() ) {
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                std::string text;
                engine4heroes::Rect at{ 0, 0, 0, 0 };
                const auto offer = [&]( const std::optional<engine4heroes::Rect> & area, const std::string & window, const std::string & item ) {
                    if ( text.empty() && area && ( *area & mouse ) ) {
                        text = Game::interfaceRightClickText( window, item );
                        at = *area;
                    }
                };
                offer( areaOf( "map_difficulty" ), "shared", std::string( "difficulty_" ) + difficultyName( info.mapDifficulty ) );
                offer( areaOf( "player_difficulty" ), "shared", std::string( "difficulty_" ) + difficultyName( info.playerDifficulty ) );
                for ( const auto & flag : flagAreas )
                    offer( flag.first, "scenario_information", "team_id" );
                offer( backArea, "scenario_information", "close" );
                if ( !text.empty() ) {
                    showRightClickHelp( text, at.x + at.width / 2, at.y + at.height );
                    redraw();
                }
                continue;
            }
            const bool held = backArea && events.isMouseLeftButtonPressedAndHeldInArea( *backArea );
            if ( held != lastHeld ) {
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    std::string showScoreDialog( const ScoreInfo & score )
    {
        // DIFFICULTY_PLAN D8c, UI.md "The score dialog": t_score_dialog (FUN_006F7BC0) on layers.dialog.win - the titles, pictures and
        // texts of FUN_006F6530 / FUN_006F57A0, the rank's creature, the box for the player's name, Close.
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false );
        DialogView view;
        std::string name = score.playerName;
        if ( !prepareDialog( view, "", "win", display.width(), display.height() ) )
            return name;
        static constexpr std::array<const char *, 6> townPictures{ "life_town", "order_town", "death_town", "chaos_town", "nature_town", "might_town" };
        // The text places and the pictures the code fills (not drawn as art): FUN_006F6530's texts, the difficulty icons, the hero's
        // portrait, the rank's icon, and the five town pictures but the player's.
        static const std::set<std::string> filled{ "title", "player_difficulty", "map_difficulty", "hero_portrait", "rank_icon", "rank", "score", "name",
                                                    "player", "close_button" };
        const std::string ownTown = townPictures[static_cast<size_t>( std::clamp( score.alignment, 0, 5 ) )];
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                               [&]( const size_t i ) {
                                                   const std::string & piece = view.layout.pieces[i].name;
                                                   const bool text = piece.size() > 5
                                                                     && ( piece.compare( piece.size() - 5, 5, "_text" ) == 0 || piece.compare( piece.size() - 6, 6, "_title" ) == 0 );
                                                   const bool town = piece.size() > 5 && piece.compare( piece.size() - 5, 5, "_town" ) == 0 && piece != ownTown;
                                                   return text || town || filled.count( piece ) != 0;
                                               } ),
                               view.layout.art.end() );
        view.layout.buttons.clear();
        const auto areaOf = [&view]( const std::string & piece ) -> std::optional<engine4heroes::Rect> {
            const Piece * found = findPiece( view.layout.pieces, piece );
            if ( found == nullptr || found->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = found->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        static const std::vector<Piece> difficulties = loadPieces( "layers.icons.difficulty_60.h4d" );
        static const std::vector<Piece> creatureIcons = loadPieces( "layers.icons.creatures.52.h4d" );
        static const std::vector<Piece> closeArt = loadPieces( "layers.button.close.h4d" );
        static constexpr std::array<const char *, 5> difficultyNames{ "easy", "normal", "hard", "expert", "impossible" };
        const auto text = []( const std::string & key ) { return Town::stringsText( key + ".score" ); };
        const auto difficultyText = [&]( const int32_t difficulty ) { return text( difficultyNames[static_cast<size_t>( std::clamp( difficulty, 0, 4 ) )] ); };
        const auto blitIn = [&]( const engine4heroes::Sprite & sprite, const engine4heroes::Rect & area ) {
            if ( !sprite.empty() )
                engine4heroes::Blit( sprite, display, area.x + ( area.width - sprite.width() ) / 2, area.y + ( area.height - sprite.height() ) / 2 );
        };
        const Town::CreatureInfo * rank = Town::creatureInfoById( score.rank );
        const std::string rankName = rank != nullptr ? rank->name : std::string();
        // FUN_006F6530's texts: "%s\n%i" and the like - the count over the points.
        const std::vector<std::pair<std::string, std::string>> texts{
            { "player_difficulty_text", difficultyText( score.playerDifficulty ) + "\n" + std::to_string( score.difficultyPoints ) },
            { "map_difficulty_text", difficultyText( score.mapDifficulty ) + "\n" + std::to_string( score.mapPercent ) + "%" },
            { "time_text", text( "week" ) + " " + std::to_string( score.day / 7 + 1 ) + "\n" + std::to_string( score.timePoints ) },
            { "battles_won_text", text( "battle_won" ) + " " + std::to_string( score.battlesWon ) + "\n" + std::to_string( score.battlePoints ) },
            { "army_size_text", text( "army_value" ) + " " + std::to_string( score.armyValue ) + "\n" + std::to_string( score.armyPoints ) },
            { "wealth_text", text( "resource_value" ) + " " + std::to_string( score.wealth ) + "\n" + std::to_string( score.wealthPoints ) },
            { "quests_text", text( "quests_completed" ) + " " + std::to_string( score.quests ) + "\n" + std::to_string( score.questPoints ) },
            { "artifacts_text", text( "artifacts_collected" ) + " " + std::to_string( score.artifacts ) + "\n" + std::to_string( score.artifactPoints ) },
            { "exploration_text", std::to_string( static_cast<int32_t>( score.explored * 100 ) ) + " " + text( "explored" ) + "\n" + std::to_string( score.explorationPoints ) },
            { "hero_text", score.heroName + "\n" + std::to_string( score.heroPoints ) },
            { "town_text", text( "towns_owned" ) + " " + std::to_string( score.towns ) + "\n" + std::to_string( score.townPoints ) },
            { "player_difficulty_title", text( "player_difficulty_title" ) },
            { "map_difficulty_title", text( "map_difficulty_title" ) },
            { "time_title", text( "time_title" ) },
            { "battles_won_title", text( "battles_won_title" ) },
            { "army_size_title", text( "army_size_title" ) },
            { "wealth_title", text( "wealth_title" ) },
            { "quests_title", text( "quests_title" ) },
            { "artifacts_title", text( "artifacts_title" ) },
            { "exploration_title", text( "exploration_title" ) },
            { "hero_title", text( "hero_title" ) },
            { "town_title", text( "town_title" ) },
            { "title", Town::stringsText( "title.score" ) },
            { "score", text( "total" ) + ": " + std::to_string( score.total ) },
            { "rank", text( "rank" ) + ": " + rankName },
            { "name", text( "name" ) } };
        const std::optional<engine4heroes::Rect> closeArea = areaOf( "close_button" );
        size_t cursor = name.size();
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            for ( const auto & [piece, value] : texts )
                if ( const auto area = areaOf( piece ) ) {
                    // Two lines (the count, the points) or one, centred in the box.
                    const size_t split = value.find( '\n' );
                    const engine4heroes::FontSize size = piece == "title" ? engine4heroes::FontSize::LARGE : engine4heroes::FontSize::SMALL;
                    if ( split == std::string::npos )
                        drawCentred( value, *area, size, engine4heroes::FontColor::GRAY, display );
                    else {
                        const int32_t half = area->height / 2;
                        drawCentred( value.substr( 0, split ), { area->x, area->y, area->width, half }, size, engine4heroes::FontColor::GRAY, display );
                        drawCentred( value.substr( split + 1 ), { area->x, area->y + half, area->width, area->height - half }, size, engine4heroes::FontColor::GRAY,
                                     display );
                    }
                }
            if ( const auto area = areaOf( "player_difficulty" ) )
                if ( const Piece * icon = findPiece( difficulties, difficultyNames[static_cast<size_t>( std::clamp( score.playerDifficulty, 0, 4 ) )] ) )
                    blitIn( icon->sprite, *area );
            if ( const auto area = areaOf( "map_difficulty" ) )
                if ( const Piece * icon = findPiece( difficulties, difficultyNames[static_cast<size_t>( std::clamp( score.mapDifficulty, 0, 4 ) )] ) )
                    blitIn( icon->sprite, *area );
            // The town picture of the player's alignment (FUN_006F57A0: "<alignment>_town", the names at 0x00996634).
            if ( const auto area = areaOf( ownTown ) )
                if ( const Piece * town = findPiece( view.layout.pieces, ownTown ) )
                    engine4heroes::Blit( town->sprite, display, area->x, area->y );
            if ( const auto area = areaOf( "hero_portrait" ); area && score.heroPortrait )
                blitIn( *score.heroPortrait, *area );
            if ( const auto area = areaOf( "rank_icon" ); area && rank != nullptr )
                for ( const std::string & wanted : { rank->keyword, rank->name } ) {
                    std::string lowered = wanted;
                    std::transform( lowered.begin(), lowered.end(), lowered.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                    if ( const Piece * icon = findPiece( creatureIcons, lowered ) ) {
                        blitIn( icon->sprite, *area );
                        break;
                    }
                }
            if ( const auto area = areaOf( "player" ) ) {
                std::string shown = name;
                shown.insert( std::min( cursor, shown.size() ), "|" );
                drawCentred( shown, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            }
            if ( closeArea ) {
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( *closeArea );
                if ( const Piece * look = findPiece( closeArt, pressed ? "pressed" : "released" ) )
                    blitIn( look->sprite, *closeArea );
            }
            display.render();
        };
        redraw();
        std::cout << "Score: total " << score.total << ", rank " << rankName << " (difficulty " << score.difficultyPoints << " -> time " << score.timePoints << ", battles "
                  << score.battlePoints << ", army " << score.armyPoints << ", wealth " << score.wealthPoints << ", quests " << score.questPoints << ", artifacts "
                  << score.artifactPoints << ", exploration " << score.explorationPoints << ", hero " << score.heroPoints << ", towns " << score.townPoints << ")" << std::endl;
        if ( savedObjectDialogPreview( display, under ) )
            return name;
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER )
                 || ( closeArea && clickSound( events, *closeArea ) ) )
                break;
            if ( events.isAnyKeyPressed() ) {
                const std::string before = name;
                const size_t beforeCursor = cursor;
                cursor = engine4heroes::InsertKeySym( name, cursor, events.getPressedKeyValue(), LocalEvent::getCurrentKeyModifiers() );
                if ( name.size() > 32 ) {
                    name = before;
                    cursor = beforeCursor;
                }
                redraw();
                continue;
            }
            const bool held = closeArea && events.isMouseLeftButtonPressedAndHeldInArea( *closeArea );
            if ( held != lastHeld ) {
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return name;
    }

    void showHighScoreDialog( HighScores::Tables & tables, bool campaign )
    {
        // D8d, UI.md "The high scores": t_high_score_dialog (FUN_006B9B00) on layers.dialog.high_score. The first row's places
        // (Position_1, Rank_Text, Creature_Ring / _Portrait, Days_Text, Score_Text, Player_Text, Map_Text) repeat 88 px apart.
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false );
        DialogView view;
        if ( !prepareDialog( view, "", "high_score", display.width(), display.height() ) )
            return;
        static const std::set<std::string> filled{ "title_text", "rank_text", "creature_ring", "creature_portrait", "days_text", "score_text", "player_text",
                                                    "map_text", "position_1", "position_2", "position_3", "position_4", "position_5", "scrollbar",
                                                    "reset_button", "standard_button", "campaign_button", "ok_button" };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(),
                                               [&]( const size_t i ) { return filled.count( view.layout.pieces[i].name ) != 0; } ),
                               view.layout.art.end() );
        view.layout.buttons.clear();
        const auto areaOf = [&view]( const std::string & piece ) -> std::optional<engine4heroes::Rect> {
            const Piece * found = findPiece( view.layout.pieces, piece );
            if ( found == nullptr || found->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = found->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto pieceOf = [&view]( const std::string & piece ) { return findPiece( view.layout.pieces, piece ); };
        static const std::vector<Piece> creatureIcons = loadPieces( "layers.icons.creatures.52.h4d" );
        static const std::vector<Piece> buttonArt = loadPieces( "layers.button.large.h4d" );
        static const std::vector<Piece> okArt = loadPieces( "layers.button.ok.h4d" );
        const auto text = []( const std::string & key ) { return Town::stringsText( key + ".high_score" ); };
        constexpr int32_t rowStep = 88; // Position_n at y 78 + 88 (n - 1)
        int32_t first = 0; // the first of the five rows shown (+0x98)
        bool changed = false;
        size_t cursor = 0;
        const auto table = [&]() -> std::array<HighScores::Entry, 10> & { return campaign ? tables.campaign : tables.standard; };
        for ( size_t i = 0; i < table().size(); ++i )
            if ( table()[i].fresh ) {
                first = std::clamp( static_cast<int32_t>( i ) - 2, 0, 5 );
                cursor = table()[i].playerName.size();
            }
        const auto shifted = [&]( const std::optional<engine4heroes::Rect> & area, const int32_t row ) -> std::optional<engine4heroes::Rect> {
            if ( !area )
                return std::nullopt;
            return engine4heroes::Rect{ area->x, area->y + row * rowStep, area->width, area->height };
        };
        const auto blitAt = [&]( const Piece * piece, const int32_t dx, const int32_t dy ) {
            if ( piece != nullptr && !piece->sprite.empty() )
                engine4heroes::Blit( piece->sprite, display, view.offsetX + piece->sprite.x() + dx, view.offsetY + piece->sprite.y() + dy );
        };
        const auto blitIn = [&]( const engine4heroes::Sprite & sprite, const engine4heroes::Rect & area ) {
            if ( !sprite.empty() )
                engine4heroes::Blit( sprite, display, area.x + ( area.width - sprite.width() ) / 2, area.y + ( area.height - sprite.height() ) / 2 );
        };
        // The text buttons (FUN_005A0010: the layer's place, the large button's art, the caption) and OK.
        const std::array<std::pair<const char *, std::string>, 3> textButtons{
            { { "reset_button", text( "reset" ) }, { "standard_button", text( "standard" ) }, { "campaign_button", text( "campaign" ) } } };
        const std::optional<engine4heroes::Rect> okArea = areaOf( "ok_button" );
        const std::optional<engine4heroes::Rect> rail = areaOf( "scrollbar" );
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title_text" ) )
                drawCentred( text( "title" ), *area, engine4heroes::FontSize::LARGE,
                             engine4heroes::FontColor::GRAY, display );
            for ( int32_t row = 0; row < 5 && first + row < 10; ++row ) {
                const HighScores::Entry & entry = table()[static_cast<size_t>( first + row )];
                blitAt( pieceOf( "position_1" ), 0, row * rowStep );
                blitAt( pieceOf( "creature_ring" ), 0, row * rowStep );
                if ( const auto area = shifted( areaOf( "creature_portrait" ), row ) )
                    if ( const Town::CreatureInfo * rank = Town::creatureInfoById( entry.rank ) )
                        for ( const std::string & wanted : { rank->keyword, rank->name } ) {
                            std::string lowered = wanted;
                            std::transform( lowered.begin(), lowered.end(), lowered.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                            if ( const Piece * icon = findPiece( creatureIcons, lowered ) ) {
                                blitIn( icon->sprite, *area );
                                break;
                            }
                        }
                const engine4heroes::FontColor color = entry.fresh ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY;
                if ( const auto area = shifted( areaOf( "rank_text" ), row ) )
                    drawCentred( std::to_string( first + row + 1 ), *area, engine4heroes::FontSize::LARGE, color, display );
                if ( const auto area = shifted( areaOf( "days_text" ), row ) )
                    drawCentred( text( "days" ) + ": " + entry.days, *area, engine4heroes::FontSize::NORMAL, color, display );
                if ( const auto area = shifted( areaOf( "score_text" ), row ) )
                    drawCentred( text( "score" ) + ": " + entry.score, *area, engine4heroes::FontSize::NORMAL, color, display );
                if ( const auto area = shifted( areaOf( "player_text" ), row ) ) {
                    std::string shown = entry.playerName;
                    if ( entry.fresh )
                        shown.insert( std::min( cursor, shown.size() ), "|" );
                    drawCentred( shown, *area, engine4heroes::FontSize::NORMAL, color, display );
                }
                if ( const auto area = shifted( areaOf( "map_text" ), row ) )
                    drawCentred( entry.mapName, *area, engine4heroes::FontSize::NORMAL, color, display );
            }
            if ( rail ) {
                const auto & middle = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 0 );
                for ( int32_t y = rail->y + 50; middle.height() > 0 && y < rail->y + rail->height - 56; y += middle.height() )
                    engine4heroes::Blit( middle, 0, 0, display, rail->x, y, middle.width(), std::min( middle.height(), rail->y + rail->height - 56 - y ) );
                engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 5 ), display, rail->x, rail->y );
                engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 2 ), display, rail->x, rail->y + rail->height - 56 );
                engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 3 ), display, rail->x + 8, rail->y + 50 + first * ( rail->height - 133 ) / 5 );
            }
            for ( const auto & [piece, caption] : textButtons )
                if ( const auto area = areaOf( piece ) ) {
                    const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( *area );
                    if ( const Piece * look = findPiece( buttonArt, pressed ? "pressed" : "released" ) )
                        blitIn( look->sprite, *area );
                    drawCentred( caption, *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                }
            if ( okArea ) {
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( *okArea );
                if ( const Piece * look = findPiece( okArt, pressed ? "pressed" : "released" ) )
                    blitIn( look->sprite, *okArea );
            }
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) ) {
            if ( changed )
                HighScores::save( tables );
            return;
        }
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || ( okArea && clickSound( events, *okArea ) ) )
                break;
            if ( const auto area = areaOf( "standard_button" ); area && clickSound( events, *area ) ) {
                campaign = false;
                first = 0;
                redraw();
                continue;
            }
            if ( const auto area = areaOf( "campaign_button" ); area && clickSound( events, *area ) ) {
                campaign = true;
                first = 0;
                redraw();
                continue;
            }
            if ( const auto area = areaOf( "reset_button" ); area && clickSound( events, *area ) ) {
                if ( askAdventureQuestion( "", text( "confirm_reset" ) ) ) {
                    tables = HighScores::defaults();
                    changed = true;
                    if ( !HighScores::save( tables ) )
                        showAdventureMessage( "", Town::stringsText( "high_score_save_problem.misc" ), {} );
                    changed = false;
                }
                redraw();
                continue;
            }
            const int32_t scroll = events.isMouseWheelUp() || ( rail && events.MouseClickLeft( { rail->x, rail->y, rail->width, 50 } ) ) ? -1
                                   : events.isMouseWheelDown() || ( rail && events.MouseClickLeft( { rail->x, rail->y + rail->height - 56, rail->width, 56 } ) ) ? 1
                                                                                                                                                                   : 0;
            if ( scroll != 0 ) {
                first = std::clamp( first + scroll, 0, 5 );
                redraw();
                continue;
            }
            // The fresh entry's name is typed in place (its text box, +0x138).
            for ( HighScores::Entry & entry : table() )
                if ( entry.fresh && events.isAnyKeyPressed() ) {
                    const std::string before = entry.playerName;
                    const size_t beforeCursor = cursor;
                    cursor = engine4heroes::InsertKeySym( entry.playerName, cursor, events.getPressedKeyValue(), LocalEvent::getCurrentKeyModifiers() );
                    if ( entry.playerName.size() > 32 ) {
                        entry.playerName = before;
                        cursor = beforeCursor;
                    }
                    changed = changed || entry.playerName != before;
                    redraw();
                }
        }
        if ( changed && !HighScores::save( tables ) )
            showAdventureMessage( "", Town::stringsText( "high_score_save_problem.misc" ), {} );
        engine4heroes::Copy( under, display );
        display.render();
    }

    void showBlacksmithDialog( const std::string & title, const std::vector<std::string> & gear, const std::vector<std::string> & potions, int32_t & gold,
                               const TownArmy & army, const std::function<const engine4heroes::Sprite *( int32_t )> & portrait52,
                               const std::function<const engine4heroes::Sprite *( int32_t )> & portrait82,
                               const std::function<void( int32_t row, int32_t slot, const std::vector<std::string> & artifacts )> & buy,
                               const TownArmy * visitors, const std::string & shelvesName )
    {
        const bool twoRows = visitors != nullptr;
        const bool byKeyword = shelvesName != "generic";
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false ); // not movable (game_window_layer.h)
        DialogView view;
        if ( !prepareDialog( view, "", "blacksmith.layout", display.width(), display.height() ) )
            return;
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr || piece->sprite.empty() )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        // The adventure version (FUN_00670D90) lays the one-row "Border" over the background's
        // two-row ring area and draws the rest itself; the town's hero list pieces are not used.
        // With an army at the gate the town's shop shows both rows in Army_display and no Border
        // (FUN_0059D2C0 adds the Border only without one).
        const auto own = [twoRows]( const std::string & name ) {
            return name.rfind( "army_display", 0 ) == 0 || name == "hero_portrait" || name == "large_portrait_frame" || name == "picture" || name == "title_banner"
                   || name.find( "_text" ) != std::string::npos || ( twoRows && name == "border" );
        };
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return own( view.layout.pieces[i].name ); } ),
                               view.layout.art.end() );
        // The town's shop (FUN_0059ACC0) makes its close button of the shared "ok" art (the check mark, as
        // heroes4.exe shows it), at the close_button marker.
        if ( byKeyword )
            for ( Button & b : view.layout.buttons )
                if ( b.name == "close_button" )
                    b.name = "castle_close_button";
        const Piece * frame = findPiece( view.layout.pieces, "large_portrait_frame" );
        const std::optional<engine4heroes::Rect> picture = areaOf( "picture" );
        const std::optional<engine4heroes::Rect> row = areaOf( twoRows ? "army_display" : "army_display_single" );
        const std::optional<engine4heroes::Rect> portraitArea = areaOf( "hero_portrait" );
        const Button * purchase = view.layout.button( "purchase_button" );
        const std::optional<engine4heroes::Rect> closeArea = areaOf( "close_button" );
        // FUN_0059C2B0: each ware's count sits on "dialog.blacksmith.center_box" (its "Box", 44x34) put at the
        // Number_ marker, written in the font for two thirds of the box's height.
        const std::vector<Piece> centerBox = loadPieces( "layers.dialog.blacksmith.center_box.h4d" );
        const Piece * countBox = findPiece( centerBox, "box" );
        // Purchase while it cannot buy: its art has no Disabled look; heroes4.exe shows it grey (🟡 the exact
        // grey not traced: luminance here).
        const engine4heroes::Sprite purchaseGrey = [&]() {
            engine4heroes::Sprite grey = purchase != nullptr && purchase->released != nullptr ? *purchase->released : engine4heroes::Sprite{};
            uint32_t * pixels = grey.empty() ? nullptr : grey.image();
            for ( size_t i = 0; pixels != nullptr && i < static_cast<size_t>( grey.width() ) * grey.height(); ++i ) {
                const uint32_t p = pixels[i];
                const uint32_t l = ( ( p & 0xFFu ) * 30 + ( ( p >> 8 ) & 0xFFu ) * 59 + ( ( p >> 16 ) & 0xFFu ) * 11 ) / 100;
                pixels[i] = ( p & 0xFF000000u ) | ( l << 16 ) | ( l << 8 ) | l;
            }
            return grey;
        }();
        if ( !picture || !row || purchase == nullptr )
            return;
        const engine4heroes::Rect purchaseArea{ purchase->area.x + view.offsetX, purchase->area.y + view.offsetY, purchase->area.width, purchase->area.height };

        // The shelves (blacksmith.generic, at the layout's Picture): per slot "item_N" / "potion_N"
        // where the item's own art goes (layers.dialog.blacksmith.<keyword>: its Released /
        // Highlighted / Pressed looks, relative to that corner), "l_arrow_" / "r_arrow_" its count
        // buttons, "number_" the count and "text_" the price (FUN_00672520).
        const std::vector<Piece> shelves = loadPieces( "layers.dialog.blacksmith." + shelvesName + ".h4d" );
        const std::vector<Piece> leftArrow = loadPieces( "layers.dialog.blacksmith.l_arrow.h4d" );
        const std::vector<Piece> rightArrow = loadPieces( "layers.dialog.blacksmith.r_arrow.h4d" );
        const auto shelfArea = [&]( const std::string & name ) -> engine4heroes::Rect {
            const Piece * piece = findPiece( shelves, name );
            if ( piece == nullptr )
                return { -1000, -1000, 0, 0 };
            return { picture->x + piece->sprite.x(), picture->y + piece->sprite.y(), piece->sprite.width(), piece->sprite.height() };
        };
        struct Ware
        {
            std::string artifact;
            int32_t cost{ 0 };
            int32_t count{ 0 };
            std::vector<Piece> art; // its blacksmith looks, empty when it has none
            engine4heroes::Sprite icon; // drawn instead when it has none (ðŸŸ¡)
            engine4heroes::Sprite spellIcon; // a parchment's spell, drawn on it
            engine4heroes::Rect item, left, right, number, price, iconArea;
        };
        std::vector<Ware> wares;
        const auto addWare = [&]( const std::string & artifact, const std::string & kind, const int32_t index ) {
            if ( artifact.empty() )
                return;
            Ware ware;
            ware.artifact = artifact;
            ware.cost = artifactCost( artifact );
            const std::string keyword = artifactKeyword( artifact );
            if ( !keyword.empty() )
                ware.art = loadPieces( "layers.dialog.blacksmith." + lowerCase( keyword ) + ".h4d" );
            // A parchment's looks are per row: layers.dialog.blacksmith.parchment.item / .potion (FUN_00672520).
            if ( ware.art.empty() && !keyword.empty() )
                ware.art = loadPieces( "layers.dialog.blacksmith." + lowerCase( keyword ) + "." + kind + ".h4d" );
            if ( ware.art.empty() )
                ware.icon = artifactIcon( artifact );
            if ( const int32_t spell = artifactSpell( artifact ); spell >= 0 ) {
                const Game::Spells::Info & info = Game::Spells::info( spell );
                if ( info.school >= 0 && info.school < 5 ) {
                    const std::vector<Piece> icons = loadPieces( Game::Spells::iconResource( info.school, 52 ) );
                    for ( const std::string & name : { lowerCase( info.name ), lowerCase( info.shortName ), lowerCase( info.keyword ) } )
                        if ( const Piece * piece = findPiece( icons, name ); piece != nullptr && ware.spellIcon.empty() ) {
                            ware.spellIcon = piece->sprite;
                            ware.spellIcon.setPosition( 0, 0 );
                        }
                }
            }
            // The generic shelves name their places item_N / potion_N; a faction's (FUN_0059C2B0) after
            // the ware's keyword ("Plate_Mail", "L_Arrow_Plate_Mail", ...).
            const std::string suffix = byKeyword ? lowerCase( keyword ) : kind + "_" + std::to_string( index );
            ware.item = shelfArea( suffix );
            ware.left = shelfArea( "l_arrow_" + suffix );
            ware.right = shelfArea( "r_arrow_" + suffix );
            ware.number = shelfArea( "number_" + suffix );
            ware.price = shelfArea( "text_" + suffix );
            ware.iconArea = byKeyword ? ware.item : shelfArea( "icon_" + suffix );
            wares.push_back( std::move( ware ) );
        };
        for ( size_t i = 0; i < gear.size() && i < 4; ++i )
            addWare( gear[i], "item", static_cast<int32_t>( i ) + 1 );
        for ( size_t i = 0; i < potions.size() && i < 5; ++i )
            addWare( potions[i], "potion", static_cast<int32_t>( i ) + 1 );
        // A ware's clickable area: its Released look.
        const auto wareHit = [&]( const Ware & ware ) -> engine4heroes::Rect {
            const Piece * look = findPiece( ware.art, "released" );
            if ( look == nullptr )
                return ware.icon.empty() ? ware.item : ware.iconArea;
            return { ware.item.x + look->sprite.x(), ware.item.y + look->sprite.y(), look->sprite.width(), look->sprite.height() };
        };

        // The ring rows: one ("left" / "middle" / "right") centred in Army_Display_Single's height,
        // or - the town's shop with an army at the gate - the garrison (style 1) at Army_display's top
        // left and the visitors (style 2) one top piece's height (72) below, as the town panel.
        const RingArt & rings = townRingArt();
        const Piece * leftRing = rings.find( "left" );
        const Piece * topRing = rings.find( "top_left" );
        const std::array<const TownArmy *, 2> armies{ &army, visitors };
        const std::array<int32_t, 2> styles{ twoRows ? 1 : 0, 2 };
        std::array<engine4heroes::Point, 2> rowOrigins{ engine4heroes::Point{ row->x, row->y + ( leftRing != nullptr ? ( row->height - leftRing->sprite.height() ) / 2 : 0 ) },
                                                        engine4heroes::Point{ -1000, -1000 } };
        if ( twoRows )
            rowOrigins = { engine4heroes::Point{ row->x, row->y }, engine4heroes::Point{ row->x, row->y + ( topRing != nullptr ? topRing->sprite.height() : 72 ) } };
        engine4heroes::Image scratch( 1, 1 );
        std::array<std::array<engine4heroes::Rect, 7>, 2> ringAreas{};
        for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
            ringAreas[r] = drawRingRow( scratch, styles[r], rowOrigins[r], false );
        // Who gets what is bought (the army display's selection, +0x5C8). The adventure shop: the
        // first hero here. The town's (FUN_0059D2C0 -> FUN_00645960): the first stack at the gate,
        // else the garrison's first.
        int32_t selectedRow = -1;
        int32_t selected = -1;
        if ( twoRows ) {
            for ( int32_t r = 1; r >= 0 && selected < 0; --r )
                for ( size_t i = 0; i < 7 && selected < 0; ++i )
                    if ( !( *armies[static_cast<size_t>( r )] )[i].empty() ) {
                        selectedRow = r;
                        selected = static_cast<int32_t>( i );
                    }
        }
        else
            for ( size_t i = 0; i < army.size() && selected < 0; ++i )
                if ( byKeyword ? !army[i].empty() : army[i].hero ) {
                    selectedRow = 0;
                    selected = static_cast<int32_t>( i );
                }
        const auto selectedStack = [&]() -> const TownArmySlot * {
            return selected >= 0 ? &( *armies[static_cast<size_t>( selectedRow )] )[static_cast<size_t>( selected )] : nullptr;
        };

        int32_t total = 0;
        // FUN_006740C0: Purchase only for a picked army member, something chosen, and gold enough. A
        // creature stack may buy too: the wares go into its pack, which it cannot use (user check of
        // heroes4.exe, 2026-10-02).
        const auto canBuy = [&]() {
            return selectedStack() != nullptr && !selectedStack()->empty() && total > 0 && total <= gold;
        };
        const auto drawLook = [&]( const std::vector<Piece> & looks, const engine4heroes::Rect & area, const bool enabled ) {
            const bool hovered = enabled && events.isMouseCursorPosInArea( area );
            const bool pressed = enabled && events.isMouseLeftButtonPressedAndHeldInArea( area );
            const Piece * look = findPiece( looks, !enabled ? "disabled" : pressed ? "pressed" : hovered ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( looks, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, area.x + look->sprite.x(), area.y + look->sprite.y() );
        };

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events, canBuy() ? std::string() : std::string( "purchase_button" ) );
            if ( !canBuy() && purchase->released != nullptr )
                engine4heroes::Blit( purchaseGrey.empty() ? *purchase->released : purchaseGrey, display, purchase->released->x() + view.offsetX,
                                     purchase->released->y() + view.offsetY );
            if ( const Piece * backdrop = findPiece( shelves, "bg_picture" ) )
                engine4heroes::Blit( backdrop->sprite, display, picture->x + backdrop->sprite.x(), picture->y + backdrop->sprite.y() );
            for ( const Ware & ware : wares ) {
                const engine4heroes::Rect hit = wareHit( ware );
                if ( !ware.art.empty() ) {
                    const bool hovered = events.isMouseCursorPosInArea( hit );
                    const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( hit );
                    const Piece * look = findPiece( ware.art, pressed ? "pressed" : hovered ? "highlighted" : "released" );
                    if ( look == nullptr )
                        look = findPiece( ware.art, "released" );
                    if ( look != nullptr )
                        engine4heroes::Blit( look->sprite, display, ware.item.x + look->sprite.x(), ware.item.y + look->sprite.y() );
                }
                else if ( !ware.icon.empty() )
                    engine4heroes::Blit( ware.icon, display, ware.iconArea.x + ( ware.iconArea.width - ware.icon.width() ) / 2,
                                         ware.iconArea.y + ( ware.iconArea.height - ware.icon.height() ) / 2 );
                // A parchment's spell on it, at its icon place (FUN_00672520: icon_<row>_<n>, the artifact's effect icon at the place's
                // height, FUN_00551DE0 - only a spell effect has one).
                if ( !ware.spellIcon.empty() && !ware.art.empty() )
                    engine4heroes::Blit( ware.spellIcon, display, ware.iconArea.x + ( ware.iconArea.width - ware.spellIcon.width() ) / 2,
                                         ware.iconArea.y + ( ware.iconArea.height - ware.spellIcon.height() ) / 2 );
                // The town's shop keeps both arrows lit, a count of 0 too (heroes4.exe screenshot, 2026-10-12).
                drawLook( leftArrow, ware.left, byKeyword || ware.count > 0 );
                drawLook( rightArrow, ware.right, true );
                if ( byKeyword && countBox != nullptr ) {
                    const engine4heroes::Rect box{ ware.number.x + countBox->sprite.x(), ware.number.y + countBox->sprite.y(), countBox->sprite.width(),
                                                   countBox->sprite.height() };
                    engine4heroes::Blit( countBox->sprite, display, box.x, box.y );
                    drawCentred( std::to_string( ware.count ), box, engine4heroes::fontForBoxHeight( box.height * 2 / 3 ), engine4heroes::FontColor::GRAY, display );
                    // The price: the font for its Text_ marker's height (FUN_00875BC0).
                    drawCentred( std::to_string( ware.cost ), ware.price, engine4heroes::fontForBoxHeight( ware.price.height ), engine4heroes::FontColor::GRAY, display );
                }
                else {
                    drawCentred( std::to_string( ware.count ), ware.number, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
                    drawCentred( std::to_string( ware.cost ), ware.price, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
                }
            }
            // The visitors' row first: the garrison's rings overlap it from above (as the town panel).
            for ( size_t r = twoRows ? 2u : 1u; r-- > 0; ) {
                drawRingRow( display, styles[r], rowOrigins[r], true, selectedRow == static_cast<int32_t>( r ) ? selected : -1 );
                for ( size_t i = 0; i < 7; ++i )
                    if ( !( *armies[r] )[i].empty() )
                        drawStack( display, ( *armies[r] )[i], ringAreas[r][i], &portrait52 );
            }
            // The 82 px portrait at Hero_Portrait's top left (the marker is 88x90 at 44,472): its
            // centre is then large_portrait_frame's (128x128 at 21,449 -> 85,513). Centring it in the
            // marker put it 3 px right and 4 px down in the ring (user report, 2026-10-02).
            // A creature stack shows its own 82 px picture there (layers.icons.creatures.82).
            if ( portraitArea && selectedStack() != nullptr && !selectedStack()->empty() ) {
                const engine4heroes::Sprite * face = selectedStack()->hero ? ( portrait82 ? portrait82( selectedStack()->heroIndex ) : nullptr )
                                                                           : creaturePicture( Town::creatureInfoById( selectedStack()->creature ), true );
                if ( face != nullptr && !face->empty() )
                    engine4heroes::Blit( *face, display, portraitArea->x, portraitArea->y );
            }
            if ( frame != nullptr )
                engine4heroes::Blit( frame->sprite, display, frame->sprite.x() + view.offsetX, frame->sprite.y() + view.offsetY );
            if ( const auto area = areaOf( "title_banner" ) )
                drawCentred( title, *area, engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY, display );
            // FUN_0059ACC0: the kingdom's gold through FUN_00401000 (thousands separated, "12,000") in font .16,
            // the total spent "%i" in .22.
            if ( const auto area = areaOf( "kingdom_gold_text" ) )
                drawCentred( byKeyword ? withCommas( gold ) : std::to_string( gold ), *area, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "total_spent_text" ) )
                drawCentred( std::to_string( total ), *area, byKeyword ? engine4heroes::FontSize::PROSE_22 : engine4heroes::FontSize::SMALL,
                             engine4heroes::FontColor::GRAY, display );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            if ( closeArea && clickSound( events, *closeArea ) )
                break;
            bool changed = false;
            // FUN_00673790 (the ware or its right arrow): one more, up to 9999; the left arrow one less.
            for ( Ware & ware : wares ) {
                if ( ( events.MouseClickLeft( wareHit( ware ) ) || clickSound( events, ware.right ) ) && ware.count < 9999 ) {
                    ++ware.count;
                    total += ware.cost;
                    changed = true;
                }
                else if ( clickSound( events, ware.left ) && ware.count > 0 ) {
                    --ware.count;
                    total -= ware.cost;
                    changed = true;
                }
            }
            for ( size_t r = 0; r < ( twoRows ? 2u : 1u ); ++r )
                for ( size_t i = 0; i < 7; ++i )
                    if ( !( *armies[r] )[i].empty() && events.MouseClickLeft( ringAreas[r][i] ) ) {
                        selectedRow = static_cast<int32_t>( r );
                        selected = static_cast<int32_t>( i );
                        changed = true;
                    }
            // FUN_00673DC0: every chosen ware, count times, to the picked army member; the counts
            // back to 0, the total paid in gold.
            if ( ( clickSound( events, purchaseArea ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) && canBuy() ) {
                std::vector<std::string> bought;
                for ( Ware & ware : wares ) {
                    for ( int32_t n = 0; n < ware.count; ++n )
                        bought.push_back( ware.artifact );
                    ware.count = 0;
                }
                gold -= total;
                total = 0;
                if ( buy )
                    buy( selectedRow, selected, bought );
                changed = true;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Ware & ware : wares )
                for ( const engine4heroes::Rect & area : { wareHit( ware ), ware.left, ware.right } )
                    if ( events.isMouseCursorPosInArea( area ) )
                        hover = area;
            for ( const std::optional<engine4heroes::Rect> & area : { std::optional<engine4heroes::Rect>( purchaseArea ), closeArea } )
                if ( area && events.isMouseCursorPosInArea( *area ) )
                    hover = *area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    void showBootyDialog( std::vector<std::string> & booty, const TownArmy & army, const std::function<const engine4heroes::Sprite *( int32_t )> & portrait52,
                          const std::function<bool( int32_t slot, const std::string & artifact )> & give, const std::string & title, const std::string & body )
    {
        if ( booty.empty() )
            return;
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer( false );
        DialogView view;
        if ( !prepareDialog( view, "", "booty", display.width(), display.height() ) )
            return;
        // "Ignore" is the icons' hit area, not art.
        view.layout.art.erase( std::remove_if( view.layout.art.begin(), view.layout.art.end(), [&]( const size_t i ) { return view.layout.pieces[i].name == "ignore"; } ),
                               view.layout.art.end() );
        const auto areaOf = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Piece * piece = findPiece( view.layout.pieces, name );
            if ( piece == nullptr )
                return std::nullopt;
            const engine4heroes::Rect r = piece->rect();
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto buttonArea = [&view]( const std::string & name ) -> std::optional<engine4heroes::Rect> {
            const Button * b = view.layout.button( name );
            if ( b == nullptr )
                return std::nullopt;
            return engine4heroes::Rect{ b->area.x + view.offsetX, b->area.y + view.offsetY, b->area.width, b->area.height };
        };
        std::array<std::optional<engine4heroes::Rect>, 5> icons;
        for ( size_t i = 0; i < icons.size(); ++i )
            icons[i] = areaOf( "icon_" + std::to_string( i + 1 ) );
        const std::optional<engine4heroes::Rect> left = buttonArea( "left" ), right = buttonArea( "right" ), ok = buttonArea( "ok_button" );
        // The winner's army in one ring row (FUN_006439C0, style 0) at Creature_Rings, centred in its height.
        const std::optional<engine4heroes::Rect> ringBox = areaOf( "creature_rings" );
        const Piece * leftRing = townRingArt().find( "left" );
        const engine4heroes::Point ringOrigin{ ringBox ? ringBox->x : -1000,
                                               ringBox ? ringBox->y + ( leftRing != nullptr ? ( ringBox->height - leftRing->sprite.height() ) / 2 : 0 ) : -1000 };
        engine4heroes::Image scratch( 1, 1 );
        const std::array<engine4heroes::Rect, 7> rings = drawRingRow( scratch, 0, ringOrigin, false );
        // FUN_00676190: five spoils from the scroll offset (+0x124), the one lifted (+0x128) left out of its place; the arrows only with
        // more than five.
        size_t offset = 0;
        int32_t lifted = -1;
        std::vector<engine4heroes::Sprite> pictures;
        for ( const std::string & artifact : booty )
            pictures.push_back( artifactIcon( artifact ) );
        const auto shown = [&]( const size_t place ) -> int32_t {
            const size_t index = offset + place;
            return index < booty.size() && static_cast<int32_t>( index ) != lifted ? static_cast<int32_t>( index ) : -1;
        };
        const std::string text = !body.empty() ? body
                                               : Game::Town::stringsText( booty.size() == 1 ? "post_combat_booty_text_singular" : "post_combat_booty_text_plural" );
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawLayout( view.layout, display, view.offsetX, view.offsetY, &events );
            if ( const auto area = areaOf( "title" ) )
                drawCentred( !title.empty() ? title : Game::Town::stringsText( "post_combat_booty_title" ), *area, engine4heroes::FontSize::LARGE,
                             engine4heroes::FontColor::GRAY, display );
            if ( const auto area = areaOf( "text" ) )
                drawCentred( text, *area, engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            for ( size_t place = 0; place < icons.size(); ++place )
                if ( const int32_t index = shown( place ); index >= 0 && icons[place] ) {
                    const engine4heroes::Sprite & picture = pictures[static_cast<size_t>( index )];
                    engine4heroes::Blit( picture, display, icons[place]->x + ( icons[place]->width - picture.width() ) / 2,
                                         icons[place]->y + ( icons[place]->height - picture.height() ) / 2 );
                }
            drawRingRow( display, 0, ringOrigin, true );
            for ( size_t i = 0; i < 7; ++i )
                if ( !army[i].empty() )
                    drawStack( display, army[i], rings[i], &portrait52 );
            display.render();
        };
        const auto release = [&]() {
            lifted = -1;
            Cursor::Get().SetThemes( Cursor::POINTER, true );
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            bool changed = false;
            if ( ok && clickSound( events, *ok ) )
                break;
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) )
                break;
            if ( booty.size() > 5 && left && clickSound( events, *left ) && offset > 0 ) {
                --offset;
                changed = true;
            }
            if ( booty.size() > 5 && right && clickSound( events, *right ) && offset + 5 < booty.size() ) {
                ++offset;
                changed = true;
            }
            // Right click on a spoil: its help (the army screen's, I1).
            if ( events.MouseClickRight() ) {
                for ( size_t place = 0; place < icons.size(); ++place )
                    if ( const int32_t index = shown( place ); index >= 0 && icons[place] && events.isMouseCursorPosInArea( *icons[place] ) ) {
                        const std::string & artifact = booty[static_cast<size_t>( index )];
                        showRightClickHelp( artifactDisplayName( artifact ) + ": " + artifactHelpText( artifact ), icons[place]->x + icons[place]->width / 2,
                                            icons[place]->y + icons[place]->height );
                    }
                changed = true;
            }
            if ( events.MouseClickLeft() ) {
                bool used = false;
                // A lifted spoil goes to the ring it is dropped on (FUN_00642F80: any stack - a hero takes it as a find, a creature carries it).
                if ( lifted >= 0 ) {
                    for ( size_t i = 0; i < 7 && !used; ++i )
                        if ( !army[i].empty() && events.isMouseCursorPosInArea( rings[i] ) && give && give( static_cast<int32_t>( i ), booty[static_cast<size_t>( lifted )] ) ) {
                            booty.erase( booty.begin() + lifted );
                            pictures.erase( pictures.begin() + lifted );
                            offset = std::min( offset, booty.size() > 5 ? booty.size() - 5 : size_t{ 0 } );
                            used = true;
                        }
                    release();
                    changed = true;
                    if ( booty.empty() )
                        break;
                }
                else
                    for ( size_t place = 0; place < icons.size() && !used; ++place )
                        if ( const int32_t index = shown( place ); index >= 0 && icons[place] && events.isMouseCursorPosInArea( *icons[place] ) ) {
                            lifted = index;
                            const engine4heroes::Sprite & picture = pictures[static_cast<size_t>( index )];
                            Cursor::Get().setCustomImage( picture, { picture.width() / 2, picture.height() / 2 } );
                            used = true;
                            changed = true;
                        }
            }
            // The buttons' highlighted / pressed looks follow the pointer.
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const std::optional<engine4heroes::Rect> & area : { ok, left, right } )
                if ( area && events.isMouseCursorPosInArea( *area ) )
                    hover = *area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        release();
        engine4heroes::Copy( under, display );
        display.render();
    }

    HireHeroChoice showHireHeroDialog( const std::string & title, const std::array<HireHeroClass, 11> & classes, int32_t gold, uint32_t & lcg,
                                       const std::function<const engine4heroes::Sprite *( const std::string & keyword, int32_t size )> & portrait,
                                       const std::function<std::string( const std::string & keyword )> & nameOf,
                                       const std::function<std::string( const std::string & keyword )> & biographyOf )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowLayer windowLayer; // t_hire_hero_dialog moves (game_window_layer.h)
        const std::vector<Piece> pieces = loadPieces( "layers.dialog.hire_hero.h4d" );
        const Piece * background = findPiece( pieces, "background" );
        if ( background == nullptr )
            return {};
        const int32_t offsetX = ( display.width() - background->sprite.width() ) / 2 - background->sprite.x();
        const int32_t offsetY = ( display.height() - background->sprite.height() ) / 2 - background->sprite.y();
        const auto areaOf = [&]( const std::string & name ) -> engine4heroes::Rect {
            const Piece * piece = findPiece( pieces, name );
            if ( piece == nullptr )
                return { -1000, -1000, 0, 0 };
            const engine4heroes::Rect r = piece->rect();
            return { r.x + offsetX, r.y + offsetY, r.width, r.height };
        };
        const auto drawPiece = [&]( const std::string & name ) {
            if ( const Piece * piece = findPiece( pieces, name ) )
                engine4heroes::Blit( piece->sprite, display, piece->sprite.x() + offsetX, piece->sprite.y() + offsetY );
        };
        const auto random = [&lcg]() {
            lcg = lcg * 0x343FDu + 0x269EC3u;
            return ( lcg >> 16 ) & 0x7FFFu;
        };

        static constexpr std::array<const char *, 11> classKeys{ "knight", "priest", "lord", "mage", "death_knight", "necromancer",
                                                                 "thief", "sorcerer", "archer", "druid", "barbarian" };
        std::array<engine4heroes::Rect, 11> rings;
        for ( size_t i = 0; i < rings.size(); ++i )
            rings[i] = areaOf( std::string( classKeys[i] ) + "_portrait" );
        // The highlight goes where Might_Highlight sits relative to knight_portrait, for every class
        // (FUN_00746DD0 moves both by knight_portrait - Might_Highlight, +0x33C / +0x340).
        const engine4heroes::Rect might = areaOf( "might_highlight" );
        const engine4heroes::Point highlightShift{ rings[0].x - might.x, rings[0].y - might.y };

        // FUN_00746610: every offered class gets the sex with more heroes (a tie: an even roll means
        // male) and one of them at random; the selection is a random one of the cheapest classes.
        struct ClassState
        {
            uint8_t gender{ 1 };
            size_t index{ 0 };
        };
        std::array<ClassState, 11> state{};
        const auto heroesOf = [&]( const size_t heroClass, const uint8_t gender ) -> const std::vector<std::string> & {
            return classes[heroClass].heroes[gender == 0 ? 0 : 1];
        };
        int32_t cheapest = INT32_MAX;
        std::vector<size_t> cheapestClasses;
        for ( size_t i = 0; i < classes.size(); ++i ) {
            if ( classes[i].price == 0 )
                continue;
            const size_t males = classes[i].heroes[1].size();
            const size_t females = classes[i].heroes[0].size();
            bool male = females < males;
            if ( females == males )
                male = ( random() & 1u ) == 0;
            state[i].gender = male ? 1 : 0;
            const size_t count = heroesOf( i, state[i].gender ).size();
            state[i].index = count > 0 ? random() % count : 0;
            if ( classes[i].price < cheapest ) {
                cheapest = classes[i].price;
                cheapestClasses.clear();
            }
            if ( classes[i].price <= cheapest )
                cheapestClasses.push_back( i );
        }
        if ( cheapestClasses.empty() )
            return {};
        size_t selected = cheapestClasses[random() % cheapestClasses.size()];

        const auto currentHero = [&]( const size_t heroClass ) -> std::string {
            const std::vector<std::string> & list = heroesOf( heroClass, state[heroClass].gender );
            return state[heroClass].index < list.size() ? list[state[heroClass].index] : std::string();
        };
        const auto canBuy = [&]() { return !currentHero( selected ).empty() && classes[selected].price <= gold; };

        // The hero scroll bar (FUN_0083AC10 on "scrollbar", 0 .. heroes - 1): layers.control.vertical_scroll's
        // Up and Down arrows at the ends and the tiled track between; the thumb only where it fits
        // (FUN_0083B710), which the 127 px bar here is not.
        static const std::vector<Piece> scrollArt = loadPieces( "layers.control.vertical_scroll.h4d" );
        const engine4heroes::Rect bar = areaOf( "scrollbar" );
        const engine4heroes::Rect upArrow{ bar.x, bar.y, bar.width, 50 };
        const engine4heroes::Rect downArrow{ bar.x, bar.y + bar.height - 56, bar.width, 56 };
        const auto drawScrollbar = [&]() {
            const Piece * up = findPiece( scrollArt, events.isMouseLeftButtonPressedAndHeldInArea( upArrow ) ? "up_pressed" : "up_released" );
            const Piece * down = findPiece( scrollArt, events.isMouseLeftButtonPressedAndHeldInArea( downArrow ) ? "down_pressed" : "down_released" );
            const Piece * track = findPiece( scrollArt, "background" );
            const Piece * thumb = findPiece( scrollArt, "thumb" );
            if ( up == nullptr || down == nullptr || track == nullptr )
                return;
            const int32_t x = bar.x + ( bar.width - up->sprite.width() ) / 2;
            const int32_t trackTop = bar.y + up->sprite.height();
            const int32_t trackBottom = bar.y + bar.height - down->sprite.height();
            for ( int32_t y = trackTop; y < trackBottom; y += track->sprite.height() )
                engine4heroes::Blit( track->sprite, 0, 0, display, x, y, track->sprite.width(), std::min( track->sprite.height(), trackBottom - y ) );
            engine4heroes::Blit( up->sprite, display, x, bar.y );
            engine4heroes::Blit( down->sprite, display, x, trackBottom );
            const size_t count = heroesOf( selected, state[selected].gender ).size();
            if ( thumb != nullptr && trackBottom - trackTop >= thumb->sprite.height() && count > 1 ) {
                const int32_t travel = trackBottom - trackTop - thumb->sprite.height();
                engine4heroes::Blit( thumb->sprite, display, x + thumb->sprite.x(),
                                     trackTop + static_cast<int32_t>( state[selected].index * static_cast<size_t>( travel ) / ( count - 1 ) ) );
            }
        };
        // The Buy (button.buy, disabled while the price is above the gold) and close (button.close:
        // ok_button's art is the "cancel" cross) buttons, centred on their markers.
        static const std::vector<Piece> buyArt = loadPieces( "layers.button.buy.h4d" );
        static const std::vector<Piece> closeArt = loadPieces( "layers.button.close.h4d" );
        const engine4heroes::Rect buyArea = areaOf( "buy_button" );
        const engine4heroes::Rect closeArea = areaOf( "ok_button" );
        const auto drawButton = [&]( const std::vector<Piece> & art, const engine4heroes::Rect & area, const bool enabled ) {
            const bool pressed = enabled && events.isMouseLeftButtonPressedAndHeldInArea( area );
            const bool hovered = enabled && events.isMouseCursorPosInArea( area );
            const Piece * look = findPiece( art, !enabled ? "disabled" : pressed ? "pressed" : hovered ? "highlighted" : "released" );
            if ( look == nullptr )
                look = findPiece( art, "released" );
            if ( look != nullptr )
                engine4heroes::Blit( look->sprite, display, area.x + ( area.width - look->sprite.width() ) / 2, area.y + ( area.height - look->sprite.height() ) / 2 );
        };
        const auto drawCheckbox = [&]( const engine4heroes::Rect & area, const bool checked, const bool enabled ) {
            // Frame 0 is disabled, 1/2 hovered empty/checked, 3/4 checked/empty (as the options dialog).
            const uint32_t frame = !enabled ? 0 : events.isMouseCursorPosInArea( area ) ? ( checked ? 2 : 1 ) : ( checked ? 3 : 4 );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_BUTTON_CHECKBOX, frame ), display, area.x, area.y );
        };
        const auto drawPortrait = [&]( const std::string & keyword, const int32_t size, const engine4heroes::Rect & area ) {
            if ( keyword.empty() )
                return;
            if ( const engine4heroes::Sprite * face = portrait( keyword, size ) )
                if ( !face->empty() )
                    engine4heroes::Blit( *face, display, area.x + ( area.width - face->width() ) / 2, area.y + ( area.height - face->height() ) / 2 );
        };
        const engine4heroes::Rect maleBox = areaOf( "male_checkbox" );
        const engine4heroes::Rect femaleBox = areaOf( "female_checkbox" );

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        // The widgets in the order FUN_00743F40 adds them: the background, the chosen hero's portrait,
        // the scroll bar, the sex boxes and texts, name, class, title, skills, biography, gold, the
        // buttons, the class rings' portraits, then the wheel ("Foreground") over them, the highlight,
        // the portrait ring and the skill frame.
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawPiece( "background" );
            const std::string hero = currentHero( selected );
            // The 82 px portrait at the "selected_portrait" marker's top left (the marker is only
            // 72x73): that puts its centre on selected_ring's (587,138 at 1x), as heroes4.exe shows it.
            // Centring it in the marker left it 5 px left and 4 px up in the ring (user report, 2026-10-02).
            {
                const engine4heroes::Rect marker = areaOf( "selected_portrait" );
                drawPortrait( hero, 82, { marker.x, marker.y, 82, 82 } );
            }
            drawScrollbar();
            const uint8_t gender = state[selected].gender;
            drawCheckbox( maleBox, gender == 1, !heroesOf( selected, 1 ).empty() );
            drawCheckbox( femaleBox, gender == 0, !heroesOf( selected, 0 ).empty() );
            // strings.text tavern_male.text / tavern_female.text.
            const engine4heroes::Rect maleText = areaOf( "male_text" );
            const engine4heroes::Rect femaleText = areaOf( "female_text" );
            engine4heroes::Text{ "Male", { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } }.draw( maleText.x, maleText.y, display );
            engine4heroes::Text{ "Female", { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } }.draw( femaleText.x, femaleText.y, display );
            drawCentred( nameOf( hero ), areaOf( "hero_name" ), engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY, display );
            drawCentred( classes[selected].classLine, areaOf( "hero_class" ), engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            drawCentred( title, areaOf( "title" ), engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY, display );
            for ( size_t i = 0; i < 3 && i < classes[selected].skills.size(); ++i ) {
                const engine4heroes::Sprite & icon = classes[selected].skills[i];
                const engine4heroes::Rect slot = areaOf( "skill_" + std::to_string( i + 1 ) );
                if ( !icon.empty() )
                    engine4heroes::Blit( icon, display, slot.x + ( slot.width - icon.width() ) / 2, slot.y + ( slot.height - icon.height() ) / 2 );
            }
            const engine4heroes::Rect biography = areaOf( "biography" );
            engine4heroes::Text{ biographyOf( hero ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } }.draw( biography.x, biography.y, biography.width,
                                                                                                                           display );
            drawPiece( "gold" );
            drawCentred( std::to_string( classes[selected].price ), areaOf( "gold_number" ), engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, display );
            drawButton( buyArt, buyArea, canBuy() );
            drawButton( closeArt, closeArea, true );
            for ( size_t i = 0; i < classes.size(); ++i )
                if ( classes[i].price != 0 )
                    drawPortrait( currentHero( i ), 52, rings[i] );
            drawPiece( "foreground" );
            // The selected class's ring lit up: the highlight is a brighter copy of the wheel's ring there,
            // which the wheel covers completely, so it goes over it (ðŸŸ¡ the original creates it before
            // the wheel; how its window list stacks them is not traced).
            if ( const Piece * glow = findPiece( pieces, classes[selected].magic ? "magic_highlight" : "might_highlight" ) )
                engine4heroes::Blit( glow->sprite, display, rings[selected].x - highlightShift.x, rings[selected].y - highlightShift.y );
            drawPiece( "selected_ring" );
            drawPiece( "skill_frame" );
            display.render();
        };
        redraw();
        if ( savedObjectDialogPreview( display, under ) )
            return {};

        HireHeroChoice choice;
        Game::ScrollInput heroScroll; // the hero scroll bar (heroes4.exe t_scrollbar)
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() || clickSound( events, closeArea ) )
                break;
            if ( ( clickSound( events, buyArea ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) && canBuy() ) {
                choice.heroClass = static_cast<int32_t>( selected );
                choice.gender = state[selected].gender;
                choice.keyword = currentHero( selected );
                break;
            }
            bool changed = false;
            // FUN_00746DD0: a click on an offered class's ring selects it.
            for ( size_t i = 0; i < classes.size(); ++i )
                if ( classes[i].price != 0 && i != selected && clickSound( events, rings[i] ) ) {
                    selected = i;
                    changed = true;
                }
            // FUN_00747750: the other sex (when it has heroes) rolls a new hero of it.
            for ( const uint8_t gender : { uint8_t{ 1 }, uint8_t{ 0 } } ) {
                const engine4heroes::Rect & box = gender == 1 ? maleBox : femaleBox;
                const size_t count = heroesOf( selected, gender ).size();
                if ( count > 0 && gender != state[selected].gender && clickSound( events, box ) ) {
                    state[selected].gender = gender;
                    state[selected].index = random() % count;
                    changed = true;
                }
            }
            // FUN_00747720: the scroll bar walks through the class's heroes of that sex.
            const size_t count = heroesOf( selected, state[selected].gender ).size();
            size_t & index = state[selected].index;
            if ( handleVerticalScroll( heroScroll, bar, index, count > 0 ? count - 1 : 0, events, bar, &changed ) )
                changed = true;
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const engine4heroes::Rect & area : { buyArea, closeArea, upArrow, downArrow, maleBox, femaleBox } )
                if ( events.isMouseCursorPosInArea( area ) )
                    hover = area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( changed || !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
        engine4heroes::Copy( under, display );
        display.render();
        return choice;
    }
}
