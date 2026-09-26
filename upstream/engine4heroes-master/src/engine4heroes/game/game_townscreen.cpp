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
#include <cctype>
#include <climits>
#include <iostream>
#include <map>
#include <optional>
#include <tuple>
#include <cstdint>
#include <vector>

#include "game_assets.h"
#include "game_mainmenu.h"
#include "game_scrollmenu.h"
#include "game_town.h"
#include "h4c_map_data.h"
#include "h4d_file.h"
#include "image.h"
#include "localevent.h"
#include "resource_id.h"
#include "screen.h"
#include "ui_text.h"

namespace
{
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
    // 🟡 The castle window's Purchase All has no button resource; the Buy one stands in.
    const Piece * findPiece( const std::vector<Piece> & pieces, const std::string & name );

    const std::vector<Piece> * standAloneButton( const std::string & name )
    {
        static std::map<std::string, std::vector<Piece>> cache;
        static const std::map<std::string, std::string> kinds{ { "buy_button", "buy" },     { "cancel_button", "cancel" }, { "close_button", "close" },
                                                               { "ok_button", "ok" },       { "purchase_all_button", "buy" }, { "max_button", "max" } };
        const auto kind = kinds.find( name );
        if ( kind == kinds.end() )
            return nullptr;
        auto found = cache.find( kind->second );
        if ( found == cache.end() )
            found = cache.emplace( kind->second, loadPieces( "layers.button." + kind->second + ".h4d" ) ).first;
        return found->second.empty() ? nullptr : &found->second;
    }

    void drawLayout( const Layout & layout, engine4heroes::Image & output, const int32_t offsetX, const int32_t offsetY, const LocalEvent * events );

    void drawStandAloneButton( const Button & b, engine4heroes::Image & output, const int32_t offsetX, const int32_t offsetY, const bool hovered, const bool pressed )
    {
        const std::vector<Piece> * pieces = standAloneButton( b.name );
        if ( pieces == nullptr )
            return;
        const Piece * look = findPiece( *pieces, pressed ? "pressed" : hovered ? "highlighted" : "released" );
        if ( look == nullptr )
            look = findPiece( *pieces, "released" );
        if ( look == nullptr )
            return;
        engine4heroes::Blit( look->sprite, output, b.area.x + offsetX + ( b.area.width - look->sprite.width() ) / 2,
                             b.area.y + offsetY + ( b.area.height - look->sprite.height() ) / 2 );
    }

    void drawLayout( const Layout & layout, engine4heroes::Image & output, const int32_t offsetX, const int32_t offsetY, const LocalEvent * events )
    {
        for ( const size_t i : layout.art ) {
            const engine4heroes::Sprite & sprite = layout.pieces[i].sprite;
            engine4heroes::Blit( sprite, output, sprite.x() + offsetX, sprite.y() + offsetY );
        }
        for ( const Button & b : layout.buttons ) {
            const engine4heroes::Rect area{ b.area.x + offsetX, b.area.y + offsetY, b.area.width, b.area.height };
            const bool hovered = events != nullptr && events->isMouseCursorPosInArea( area );
            const bool pressed = events != nullptr && events->isMouseLeftButtonPressedAndHeldInArea( area );
            if ( b.released == nullptr )
                drawStandAloneButton( b, output, offsetX, offsetY, hovered, pressed );
            else
                drawButton( b, output, offsetX, offsetY, hovered, pressed );
        }
    }

    // "layers.town.0800/1024/1280.h4d" hold the panel, exactly as the adventure screen's layouts
    // do: the largest one that fits the window is the one to use.
    Layout loadTownLayout( const int32_t width )
    {
        for ( const char * name : { "layers.town.1280.h4d", "layers.town.1024.h4d", "layers.town.0800.h4d" } ) {
            const int32_t layoutWidth = std::atoi( std::string( name ).substr( 12, 4 ).c_str() );
            if ( layoutWidth > width )
                continue;
            std::vector<Piece> pieces = loadPieces( name );
            if ( !pieces.empty() )
                return makeLayout( std::move( pieces ) );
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
    // Marketplace last. Build Ship has no dialog art of its own (❓); it opens nothing yet.
    constexpr std::array<TownAction, 18> townActions{ {
        { "purchase_building", "Purchase Building", "buy_building", nullptr },
        { "recruit_creatures", "Recruit Creatures", "castle_screen", nullptr },
        { "hire_heroes", "Hire Heroes", "hire_hero", nullptr },
        { "learn_spells", "Learn Spells", "mage_guild", nullptr },
        { "purchase_equipment", "Purchase Equipment", "blacksmith.layout", nullptr },
        { "visit_prisoners", "Visit Prisoners", "prison", nullptr },
        { "undead_transformer", "View Undead Transformer", "skeleton_transformer", "death" },
        { "learn_skills", "Learn Skills", "magic_university", "order" },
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
    constexpr std::array<DialogLink, 3> dialogLinks{ {
        { "caravan_initial", "create", "caravan_create" },
        { "caravan_initial", "view", "caravan_view" },
        { "caravan_initial", "arrived", "caravan_arrival" },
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
            // Only the book's empty pages and its buttons for now: the rest are spell slots.
            for ( Piece & piece : book ) {
                if ( piece.name != "book_pages" && piece.name.find( "button" ) == std::string::npos && piece.name.find( "page" ) == std::string::npos )
                    continue;
                piece.sprite.setPosition( piece.sprite.x() + bookX, piece.sprite.y() + bookY );
                pieces.push_back( std::move( piece ) );
            }
            view.layout = makeLayout( std::move( pieces ) );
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
        view.offsetX = ( screenWidth - ( right - left ) ) / 2 - left;
        view.offsetY = ( screenHeight - ( bottom - top ) ) / 2 - top;
        return true;
    }

    void runDialog( const std::string & faction, const std::string & dialog )
    {
        auto & display = engine4heroes::Display::instance();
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
                if ( !events.MouseClickLeft( areaOf( b.area ) ) )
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
                    if ( piece.name.rfind( link.piece, 0 ) == 0 && piece.name.find( "button" ) == std::string::npos && events.MouseClickLeft( areaOf( piece.rect() ) ) ) {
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
    struct TownArt
    {
        std::vector<Piece> pieces;
        std::array<int32_t, Game::Town::BUILDING_COUNT> building{};
        std::array<int32_t, Game::Town::BUILDING_COUNT> shadow{};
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
        }
        return art;
    }

    // The visible buildings over the backdrop, in the faction's creation order (later on top).
    // 🟡 The shadows go down first, all of them, so no shadow falls across another building; the
    // original gives each building's shadow a window of its own and its order is not traced.
    void drawBuildings( engine4heroes::Image & output, const TownArt & art, const int32_t faction, const Mask visible )
    {
        for ( const std::array<int32_t, Game::Town::BUILDING_COUNT> * layer : { &art.shadow, &art.building } ) {
            for ( const int32_t b : Game::Town::drawOrder( faction ) ) {
                const int32_t index = ( *layer )[static_cast<size_t>( b )];
                if ( index < 0 || ( visible & Game::Town::bit( b ) ) == 0 )
                    continue;
                const engine4heroes::Sprite & sprite = art.pieces[static_cast<size_t>( index )].sprite;
                engine4heroes::Blit( sprite, output, sprite.x(), sprite.y() );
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
    };

    // Purchase <building>'s page: the dialog's art, the building's picture, name, description, what
    // it still needs and its cost.
    void drawBuildingDetail( engine4heroes::Image & output, const DialogView & view, const std::vector<Piece> & thumbnails, const int32_t faction,
                             const int32_t building, const Mask built, const LocalEvent * events )
    {
        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, building );
        if ( info == nullptr )
            return;
        const auto areaOf = [&view]( const engine4heroes::Rect & r ) {
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        drawLayout( view.layout, output, view.offsetX, view.offsetY, events );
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
            drawCentred( Game::Town::missingRequirementsText( faction, built, building ), areaOf( requirements->rect() ), engine4heroes::FontSize::SMALL,
                         engine4heroes::FontColor::GRAY, output );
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
                drawCentred( std::to_string( info->cost[m] ), areaOf( text->rect() ), engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
        }
    }

    // Purchase <building> (heroes4.exe t_buy_building_detail, FUN_005A3620): its picture, name,
    // description, what it still needs and its cost, Buy and Cancel. Buy is refused with the game's
    // own messages when the building cannot be had; true once it is bought.
    bool runBuildingDetail( const std::string & faction, const PurchaseContext & context, const int32_t building )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        DialogView view;
        if ( !prepareDialog( view, faction, "buy_building_detail", display.width(), display.height() ) )
            return false;
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( factionIndex, building );
        if ( info == nullptr )
            return false;
        const std::vector<Piece> thumbnails = loadPieces( "layers.town." + faction + ".thumbnails.h4d" );

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto areaOf = [&view]( const engine4heroes::Rect & r ) {
            return engine4heroes::Rect{ r.x + view.offsetX, r.y + view.offsetY, r.width, r.height };
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawBuildingDetail( display, view, thumbnails, factionIndex, building, context.town != nullptr ? context.town->townBuilt : 0, &events );
            display.render();
        };
        redraw();

        bool bought = false;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            const Button * buy = view.layout.button( "buy_button" );
            const Button * cancel = view.layout.button( "cancel_button" );
            if ( cancel != nullptr && events.MouseClickLeft( areaOf( cancel->area ) ) )
                break;
            if ( ( buy != nullptr && events.MouseClickLeft( areaOf( buy->area ) ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                // FUN_005A3620's refusals, in the order the buy dialog ranks them.
                const Game::Town::State state = context.town != nullptr ? Game::Town::stateOf( *context.town ) : Game::Town::State{};
                const Materials owned = context.materials != nullptr ? *context.materials : Materials{};
                const Game::Town::BuildState buildState = Game::Town::buildState( state, building, owned, context.viewerOwns );
                std::string refusal;
                if ( buildState == Game::Town::BuildState::Built )
                    refusal = "The " + info->name + " has already been built."; // built_building.dialog
                else if ( buildState == Game::Town::BuildState::NotAllowed )
                    refusal = "This building has been disabled."; // disabled_building.dialog
                else if ( buildState == Game::Town::BuildState::NotOwner )
                    refusal = "You can only build structures in your own towns."; // town.buy_building_not_owner
                else if ( buildState == Game::Town::BuildState::CannotAfford )
                    refusal = "You don't have enough resources to build this structure."; // not_enough_resources_to_build.dialog
                else if ( state.builtToday )
                    refusal = "You've already built in this town for the day."; // already_built_for_day.dialog
                else if ( buildState != Game::Town::BuildState::CanBuild )
                    refusal = Game::Town::missingRequirementsText( factionIndex, state.built, building );
                if ( refusal.empty() && context.town != nullptr && context.materials != nullptr ) {
                    Game::Town::buy( *context.town, building, *context.materials );
                    bought = true;
                    break;
                }
                Game::showAdventureMessage( "", refusal, {} );
                redraw();
                continue;
            }
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : view.layout.buttons )
                if ( events.isMouseCursorPosInArea( areaOf( b.area ) ) )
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
            if ( label != nullptr )
                if ( const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( factionIndex, cell.building ) )
                    drawCentred( info->name, { label->sprite.x() + dx, label->sprite.y() + dy, label->sprite.width(), label->sprite.height() },
                                 engine4heroes::FontSize::SMALL, engine4heroes::FontColor::WHITE, output );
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
                drawCentred( std::to_string( owned[m] ), { slot->sprite.x() + view.offsetX, slot->sprite.y() + view.offsetY, slot->sprite.width(), slot->sprite.height() },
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

    // A horizontal slider on a layout's "scrollbar" rectangle, as the split dialog draws it:
    // layers.control.horizontal_scroll's left button (52 px), the 95 px track repeated, the right
    // button (56 px) and the 28 px thumb (Game::showSplitDialog).
    struct Slider
    {
        engine4heroes::Rect bar;
        int32_t minimum{ 0 };
        int32_t maximum{ 0 };
        int32_t value{ 0 };
        bool dragging{ false };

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
        void draw( engine4heroes::Image & output ) const
        {
            const engine4heroes::Rect t = track();
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 7 ), output, bar.x, bar.y );
            for ( int32_t tx = t.x; tx < t.x + t.width; tx += 95 ) {
                const engine4heroes::Sprite & piece = Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 0 );
                engine4heroes::Blit( piece, 0, 0, output, tx, t.y, std::min( piece.width(), t.x + t.width - tx ), piece.height() );
            }
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 3 ), output, rightArrow().x, rightArrow().y );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 4 ), output, thumbX(), t.y + 2 );
        }
        // True when the value changed.
        bool handle( LocalEvent & events )
        {
            const int32_t before = value;
            const engine4heroes::Point mouse = events.getMouseCursorPos();
            const bool leftDown = events.isMouseLeftButtonPressed();
            const engine4heroes::Rect t = track();
            if ( events.MouseClickLeft( leftArrow() ) )
                value = std::max( minimum, value - 1 );
            else if ( events.MouseClickLeft( rightArrow() ) )
                value = std::min( maximum, value + 1 );
            if ( leftDown && events.isMouseLeftButtonPressedInArea( t ) ) {
                const int32_t thumb = thumbX();
                const int32_t page = std::max( 1, ( maximum - minimum + 4 ) / 5 );
                if ( !dragging && ( mouse.x < thumb || mouse.x >= thumb + 28 ) && events.MouseClickLeft( t ) )
                    value = std::clamp( value + ( mouse.x < thumb ? -page : page ), minimum, maximum );
                else if ( mouse.x >= thumb && mouse.x < thumb + 28 )
                    dragging = true;
            }
            if ( dragging ) {
                if ( !leftDown )
                    dragging = false;
                else if ( maximum > minimum )
                    value = std::clamp( minimum + ( ( mouse.x - t.x - 14 ) * ( maximum - minimum ) + ( t.width - 28 ) / 2 ) / std::max( 1, t.width - 28 ), minimum,
                                        maximum );
            }
            return value != before;
        }
    };

    // Recruit <creatures> (heroes4.exe t_recruit_dialog, FUN_007F5B00 / FUN_007F9C30 / FUN_007FA510;
    // TOWN_SCREEN.md 4g): the creature and its statistics, the player's materials, the cost of one
    // and of all, how many are available and how many to hire - a slider that starts at the most the
    // player can have - and Buy / Cancel.
    void drawRecruitDialog( engine4heroes::Image & output, const DialogView & view, const Game::Town::CreatureInfo & creature, const int32_t availableCount,
                            const int32_t count, const Game::Town::Materials & unit, const Game::Town::Materials & owned, const Slider & slider,
                            const LocalEvent * events )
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
        drawLayout( view.layout, output, view.offsetX, view.offsetY, events );
        text( "title", replaceToken( "Recruit %creatures", "%creatures", creature.plural ), engine4heroes::FontSize::NORMAL ); // recruit_creatures.recruit
        if ( const auto box = areaOf( "creature_box" ) )
            if ( const engine4heroes::Sprite * picture = creaturePicture( &creature, true ) )
                engine4heroes::Blit( *picture, output, box->x + ( box->width - picture->width() ) / 2, box->y + ( box->height - picture->height() ) / 2 );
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
            text( ownedTexts[m], std::to_string( owned[m] ) );
        // The cost of one (individual_resource_1..3) and of them all (resource_1..3), in material
        // order, each an icon over its amount.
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
                text( label.c_str(), std::to_string( amount ) );
            }
        }
        if ( const auto box = areaOf( "creature_box" ) ) // cost_per.recruit, over the cost of one
            drawCentred( replaceToken( "Cost per %creature", "%creature", creature.name ), { box->x - 20, box->y + box->height + 4, box->width + 40, 20 },
                         engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
        text( "total_cost_text", "Total Cost" ); // total_cost.recruit
        // "Available" / "Recruit" over their numbers (available.recruit, recruit.recruit).
        for ( const auto & [box, label, value] : { std::tuple<const char *, const char *, int32_t>{ "available_number", "Available", availableCount },
                                                   { "recruit_number", "Recruit", count } } ) {
            if ( const auto area = areaOf( box ) ) {
                // 🟡 The label and the number share the box, one over the other.
                drawCentred( label, { area->x, area->y + 2, area->width, area->height / 2 - 2 }, engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY, output );
                drawCentred( std::to_string( value ), { area->x, area->y + area->height / 2, area->width, area->height / 2 }, engine4heroes::FontSize::SMALL,
                             engine4heroes::FontColor::GRAY, output );
            }
        }
        slider.draw( output );
    }

    // Returns how many were hired.
    int32_t runRecruitDialog( const std::string & faction, const PurchaseContext & context, const int32_t building )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        if ( context.town == nullptr || context.materials == nullptr )
            return 0;
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        const Game::Town::CreatureInfo * creature = Game::Town::dwellingCreatureInfo( factionIndex, building );
        if ( creature == nullptr )
            return 0;
        // FUN_008B50D0: only the owner hires, and only with room in the garrison.
        if ( !context.viewerOwns ) {
            Game::showAdventureMessage( "", "You can only buy creatures in your own towns.", {} ); // town.buy_creatures_not_owner
            return 0;
        }
        if ( !Game::Town::garrisonHasRoom( *context.town, creature->id ) ) {
            Game::showAdventureMessage( "", replaceToken( "There is no room in your garrison to hire %creatures.", "%creatures", creature->plural ), {} ); // no_room.town
            return 0;
        }
        DialogView view;
        if ( !prepareDialog( view, faction, "recruit", display.width(), display.height() ) )
            return 0;
        const Game::Town::Materials unit = Game::Town::unitCost( *creature );
        Slider slider;
        if ( const Piece * bar = findPiece( view.layout.pieces, "scrollbar" ) )
            slider.bar = { bar->sprite.x() + view.offsetX, bar->sprite.y() + view.offsetY, bar->sprite.width(), bar->sprite.height() };
        slider.maximum = Game::Town::maxRecruit( *context.town, building, *context.materials );
        slider.value = slider.maximum; // FUN_007FA510: the count starts at the most there can be

        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawRecruitDialog( display, view, *creature, Game::Town::available( *context.town, building ), slider.value, unit, *context.materials, slider, &events );
            display.render();
        };
        redraw();
        const auto areaOf = [&view]( const Button & b ) {
            return engine4heroes::Rect{ b.area.x + view.offsetX, b.area.y + view.offsetY, b.area.width, b.area.height };
        };
        int32_t hired = 0;
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.MouseClickRight() )
                break;
            const Button * buy = view.layout.button( "buy_button" );
            const Button * cancel = view.layout.button( "cancel_button" );
            if ( cancel != nullptr && events.MouseClickLeft( areaOf( *cancel ) ) )
                break;
            // Buy works only with something to hire (FUN_007FAE00 enables it for count >= 1).
            if ( ( ( buy != nullptr && events.MouseClickLeft( areaOf( *buy ) ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) && slider.value > 0 ) {
                hired = Game::Town::recruit( *context.town, building, slider.value, *context.materials );
                break;
            }
            bool changed = slider.handle( events );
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
        return hired;
    }

    // The castle window (heroes4.exe t_castle_window, FUN_005C1A90; TOWN_SCREEN.md 4g): one card per
    // dwelling built - the creature, its name with the number ready, its weekly growth, statistics
    // and cost - three on top and two or three below (monster_4_of_5 / _of_6 ...). A card opens that
    // creature's recruit dialog; Purchase All hires as many as possible of each, the highest level
    // first (FUN_005C6D00).
    struct CastleCard
    {
        int32_t building{ -1 };
        engine4heroes::Point offset; // from the template card, "monster_1"
    };

    std::vector<CastleCard> castleCards( const DialogView & view, const std::vector<int32_t> & dwellings )
    {
        std::vector<CastleCard> cards;
        const Piece * first = findPiece( view.layout.pieces, "monster_1" );
        if ( first == nullptr )
            return cards;
        const size_t count = std::min<size_t>( dwellings.size(), 6 );
        for ( size_t i = 0; i < count; ++i ) {
            std::string name = "monster_" + std::to_string( i + 1 );
            if ( i >= 3 )
                name += count <= 5 ? "_of_5" : "_of_6";
            const Piece * place = findPiece( view.layout.pieces, name );
            if ( place == nullptr )
                continue;
            cards.push_back( { dwellings[i], { place->sprite.x() - first->sprite.x(), place->sprite.y() - first->sprite.y() } } );
        }
        return cards;
    }

    // A card's art: the pieces lying inside the template card ("monster_1"), which the layout holds
    // only once.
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

    void drawCastleWindow( engine4heroes::Image & output, const DialogView & view, const std::string & faction, const H4Map::PlacedObject & town,
                           const Game::Town::Materials & owned, const LocalEvent * events )
    {
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        const std::vector<size_t> cardArt = castleCardPieces( view );
        // Everything but the template card's art as it is, the card once per creature.
        DialogView frame = view;
        frame.layout.art.clear();
        for ( const size_t i : view.layout.art )
            if ( std::find( cardArt.begin(), cardArt.end(), i ) == cardArt.end() && view.layout.pieces[i].name != "blank_background" )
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
        for ( const CastleCard & card : castleCards( view, Game::Town::builtDwellings( town ) ) ) {
            const Game::Town::CreatureInfo * creature = Game::Town::dwellingCreatureInfo( factionIndex, card.building );
            if ( creature == nullptr )
                continue;
            for ( const size_t i : cardArt ) {
                if ( view.layout.pieces[i].name == "blank_background" )
                    continue;
                const engine4heroes::Sprite & sprite = view.layout.pieces[i].sprite;
                engine4heroes::Blit( sprite, output, sprite.x() + view.offsetX + card.offset.x, sprite.y() + view.offsetY + card.offset.y );
            }
            if ( const auto box = areaOf( "animation", card.offset ) )
                if ( const engine4heroes::Sprite * picture = creaturePicture( creature, true ) )
                    engine4heroes::Blit( *picture, output, box->x + ( box->width - picture->width() ) / 2, box->y + ( box->height - picture->height() ) / 2 );
            const int32_t ready = Game::Town::available( town, card.building );
            text( "creature_name", card.offset, std::to_string( ready ) + " " + ( ready == 1 ? creature->name : creature->plural ) ); // "%d %s"
            text( "creature_growth", card.offset, "Growth:  " + std::to_string( creature->growth ) ); // weekly_growth.castle_window
            text( "damage_text", card.offset, std::to_string( creature->damageLow ) + "-" + std::to_string( creature->damageHigh ) );
            text( "hit_points_text", card.offset, std::to_string( creature->hitPoints ) );
            text( "melee_attack_text", card.offset, std::to_string( creature->attack ) );
            text( "melee_defense_text", card.offset, std::to_string( creature->defense ) );
            text( "ranged_attack_text", card.offset, creature->shots > 0 ? std::to_string( creature->attack ) : "-" );
            text( "ranged_defense_text", card.offset, std::to_string( creature->defense ) );
            text( "movement_text", card.offset, std::to_string( creature->move ) );
            text( "speed_text", card.offset, std::to_string( creature->speed ) );
            text( "shots_text", card.offset, std::to_string( creature->shots ) );
            int32_t slot = 1;
            const Game::Town::Materials unit = Game::Town::unitCost( *creature );
            for ( size_t m = 0; m < unit.size() && slot <= 3; ++m ) {
                if ( unit[m] <= 0 )
                    continue;
                const std::string n = std::to_string( slot++ );
                if ( const auto area = areaOf( ( "resource_" + n ).c_str(), card.offset ) )
                    if ( const engine4heroes::Sprite * sprite = materialIcons()[m] )
                        engine4heroes::Blit( *sprite, output, area->x + ( area->width - sprite->width() ) / 2, area->y + ( area->height - sprite->height() ) / 2 );
                text( ( "resource_" + n + "_text" ).c_str(), card.offset, std::to_string( unit[m] ) );
            }
        }
        static constexpr std::array<const char *, H4Map::MATERIAL_COUNT> ownedTexts{ "text_gold", "text_wood", "text_ore", "text_crystal",
                                                                                    "text_sulfur", "text_mercury", "text_gems" };
        for ( size_t m = 0; m < ownedTexts.size(); ++m )
            text( ownedTexts[m], { 0, 0 }, std::to_string( owned[m] ) );
    }

    void runCastleWindow( const std::string & faction, const PurchaseContext & context )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        if ( context.town == nullptr || context.materials == nullptr )
            return;
        const std::vector<int32_t> dwellings = Game::Town::builtDwellings( *context.town );
        if ( dwellings.empty() ) {
            Game::showAdventureMessage( "", "You must build a creature dwelling before you can recruit creatures.", {} ); // town.castle_no_dwellings
            return;
        }
        DialogView view;
        if ( !prepareDialog( view, faction, "castle_screen", display.width(), display.height() ) )
            return;
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );
        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            drawCastleWindow( display, view, faction, *context.town, *context.materials, &events );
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
            const Button * close = view.layout.button( "close_button" );
            if ( close != nullptr && events.MouseClickLeft( areaOf( close->area ) ) )
                break;
            const Button * purchaseAll = view.layout.button( "purchase_all_button" );
            if ( purchaseAll != nullptr && events.MouseClickLeft( areaOf( purchaseAll->area ) ) ) {
                if ( !context.viewerOwns ) {
                    Game::showAdventureMessage( "", "You can only buy creatures in your own towns.", {} ); // town.buy_creatures_not_owner
                    redraw();
                    continue;
                }
                // FUN_005C6D00: from the last card (the highest level) to the first.
                bool anyAvailable = false;
                bool anyRoom = false;
                std::string hired;
                for ( auto it = dwellings.rbegin(); it != dwellings.rend(); ++it ) {
                    const Game::Town::CreatureInfo * creature = Game::Town::dwellingCreatureInfo( factionIndex, *it );
                    if ( creature == nullptr || Game::Town::available( *context.town, *it ) <= 0 )
                        continue;
                    anyAvailable = true;
                    if ( !Game::Town::garrisonHasRoom( *context.town, creature->id ) )
                        continue;
                    anyRoom = true;
                    const int32_t count = Game::Town::recruit( *context.town, *it, Game::Town::available( *context.town, *it ), *context.materials );
                    if ( count > 0 )
                        hired += ( hired.empty() ? "" : "\n" ) + std::to_string( count ) + " " + ( count == 1 ? creature->name : creature->plural );
                }
                if ( !hired.empty() )
                    Game::showAdventureMessage( "", "Here are the creatures you recruited:\n\n" + hired, {} ); // creatures_recruited.castle_window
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
                for ( const CastleCard & card : castleCards( view, dwellings ) ) {
                    const engine4heroes::Rect r = templateCard->rect();
                    if ( events.MouseClickLeft( areaOf( { r.x + card.offset.x, r.y + card.offset.y, r.width, r.height } ) ) ) {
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
            // As the adventure strip's counts (dark, 1 px up).
            const engine4heroes::Text text{ std::to_string( count ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
            text.draw( insetText->sprite.x() + dx + ( insetText->sprite.width() - text.width() ) / 2,
                       insetText->sprite.y() + dy + ( insetText->sprite.height() - text.height() ) / 2 - 1, output );
        }
    }

    // Where each of a row's seven portraits goes, and the row's ring art drawn.
    std::array<engine4heroes::Rect, 7> drawRingRow( engine4heroes::Image & output, const int32_t style, const engine4heroes::Point & origin, const bool drawArt )
    {
        static constexpr std::array<std::array<const char *, 3>, 2> names{ { { "top_left", "top", "top_right" }, { "bottom_left", "bottom", "bottom_right" } } };
        const RingArt & art = townRingArt();
        const Piece * marker = art.find( "portrait" );
        std::array<engine4heroes::Rect, 7> portraits{};
        int32_t x = origin.x;
        for ( size_t i = 0; i < 7; ++i ) {
            const char * name = names[static_cast<size_t>( style - 1 )][i == 0 ? 0 : i == 6 ? 2 : 1];
            const Piece * piece = art.find( name );
            if ( piece == nullptr || marker == nullptr )
                return portraits;
            if ( drawArt )
                engine4heroes::Blit( piece->sprite, output, x, origin.y );
            portraits[i] = { x + marker->sprite.x() - piece->sprite.x(), origin.y + marker->sprite.y() - piece->sprite.y(), marker->sprite.width(),
                             marker->sprite.height() };
            x += piece->sprite.width();
        }
        return portraits;
    }

    // The rows' origins inside "army_display": centred across it, the garrison at its top and the
    // visitors' at its bottom. 🟡 heroes4.exe places the two creature-array windows from the town
    // layout; where exactly is not traced.
    std::array<engine4heroes::Point, 2> armyRowOrigins( const Layout & panel )
    {
        const Piece * display = panel.find( "army_display" );
        const RingArt & art = townRingArt();
        int32_t width = 0;
        for ( size_t i = 0; i < 7; ++i )
            if ( const Piece * piece = art.find( i == 0 ? "top_left" : i == 6 ? "top_right" : "top" ) )
                width += piece->sprite.width();
        const Piece * bottom = art.find( "bottom" );
        if ( display == nullptr || bottom == nullptr )
            return { engine4heroes::Point{ -1000, -1000 }, engine4heroes::Point{ -1000, -1000 } };
        const engine4heroes::Rect r = display->rect();
        const int32_t x = r.x + ( r.width - width ) / 2;
        return { engine4heroes::Point{ x, r.y }, engine4heroes::Point{ x, r.y + r.height - bottom->sprite.height() } };
    }

    // The dwelling rings' areas, in the order builtDwellings lists the dwellings.
    std::vector<std::pair<engine4heroes::Rect, int32_t>> dwellingRings( const Layout & panel, const H4Map::PlacedObject & town )
    {
        std::vector<std::pair<engine4heroes::Rect, int32_t>> rings;
        const std::vector<int32_t> dwellings = Game::Town::builtDwellings( town );
        for ( size_t i = 0; i < dwellings.size() && i < 6; ++i )
            if ( const Piece * ring = panel.find( "dwelling_" + std::to_string( i + 1 ) ) )
                rings.push_back( { ring->rect(), dwellings[i] } );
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
            else if ( creature >= 0 && count > 0 )
                army[i] = { false, creature, count, -1 };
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
            slot.count += stack.count;
        stack = {};
    }

    // A row takes any number of heroes, as in heroes4.exe: an army carries several (one leads it
    // on the map, the others ride along), and so does a garrison.
    constexpr int32_t maxHeroesPerRow = 7;

    // Move Up / Move Down (FUN_008B0FF0 / FUN_008B0F80 -> FUN_00647280; TOWN_SCREEN.md 4h): every
    // stack of `from` goes to the same slot of `to` if that takes it, else to the first slot that
    // does; one that fits nowhere stays. Heroes go only when `heroesMove` (and `to` has room for a
    // hero). With `keepLast`, `from` keeps its last stack (the player's last army on the map).
    // ❓ Not yet: the movement points a stack needs to change rows.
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

    // Where the army rows' portraits are (garrison row 0, visitors row 1).
    std::array<std::array<engine4heroes::Rect, 7>, 2> armyPortraits( engine4heroes::Image & scratch, const Layout & panel )
    {
        const std::array<engine4heroes::Point, 2> origins = armyRowOrigins( panel );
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

    // What the army rows show: the visiting army (or none), its hero's portrait, and a slot left
    // empty because its stack is being dragged (row, slot; -1 for none).
    struct ArmyRows
    {
        const Game::TownArmy * visitors{ nullptr };
        const std::function<const engine4heroes::Sprite *( int32_t )> * heroPortrait{ nullptr };
        int32_t draggedRow{ -1 };
        int32_t draggedSlot{ -1 };
    };

    void drawStack( engine4heroes::Image & output, const Game::TownArmySlot & stack, const engine4heroes::Rect & portrait,
                    const std::function<const engine4heroes::Sprite *( int32_t )> * heroPortrait )
    {
        const engine4heroes::Sprite * picture = stack.hero ? ( heroPortrait != nullptr && *heroPortrait ? ( *heroPortrait )( stack.heroIndex ) : nullptr )
                                                          : creaturePicture( Game::Town::creatureInfoById( stack.creature ), false );
        if ( picture != nullptr )
            engine4heroes::Blit( *picture, output, portrait.x + ( portrait.width - picture->width() ) / 2, portrait.y + ( portrait.height - picture->height() ) / 2 );
        if ( stack.hero )
            drawHeroInset( output, { portrait.x, portrait.y } );
        else
            drawCountInset( output, { portrait.x, portrait.y }, stack.count );
    }

    void drawTownCreatures( engine4heroes::Image & output, const Layout & panel, const std::string & faction, const H4Map::PlacedObject & town,
                            const ArmyRows & rows = {} )
    {
        const int32_t factionIndex = Game::Town::factionIndex( faction );
        for ( const auto & [area, building] : dwellingRings( panel, town ) ) {
            if ( const engine4heroes::Sprite * picture = creaturePicture( Game::Town::dwellingCreatureInfo( factionIndex, building ), false ) )
                engine4heroes::Blit( *picture, output, area.x + ( area.width - picture->width() ) / 2, area.y + ( area.height - picture->height() ) / 2 );
            drawCountInset( output, { area.x, area.y }, Game::Town::available( town, building ) );
        }
        const std::array<engine4heroes::Point, 2> origins = armyRowOrigins( panel );
        // The visitors' row first: the garrison's rings overlap it from above.
        const std::array<engine4heroes::Rect, 7> visitors = drawRingRow( output, 2, origins[1], true );
        const std::array<engine4heroes::Rect, 7> garrison = drawRingRow( output, 1, origins[0], true );
        const Game::TownArmy garrisonStacks = garrisonArmy( town );
        for ( size_t i = 0; i < garrison.size(); ++i )
            if ( !garrisonStacks[i].empty() && !( rows.draggedRow == 0 && rows.draggedSlot == static_cast<int32_t>( i ) ) )
                drawStack( output, garrisonStacks[i], garrison[i], rows.heroPortrait );
        if ( rows.visitors != nullptr )
            for ( size_t i = 0; i < visitors.size(); ++i )
                if ( !( *rows.visitors )[i].empty() && !( rows.draggedRow == 1 && rows.draggedSlot == static_cast<int32_t>( i ) ) )
                    drawStack( output, ( *rows.visitors )[i], visitors[i], rows.heroPortrait );
    }

    // Returns the building bought, or -1.
    int32_t runBuyBuildingDialog( const std::string & faction, const PurchaseContext & context )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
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
            if ( ok != nullptr && events.MouseClickLeft( engine4heroes::Rect{ ok->area.x + view.offsetX, ok->area.y + view.offsetY, ok->area.width, ok->area.height } ) )
                break;
            const std::array<BuyCell, Game::Town::BUY_CELLS> shown = cells();
            bool handled = false;
            for ( int32_t c = 0; c < Game::Town::BUY_CELLS && !handled; ++c ) {
                const BuyCell & cell = shown[static_cast<size_t>( c )];
                if ( cell.building < 0 )
                    continue;
                const engine4heroes::Rect area = cellArea( c );
                if ( events.MouseClickLeft( area ) ) {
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
        std::map<std::string, std::vector<uint8_t>> used;
        uint32_t state = map.gameSeed ^ 0x6E616D65u; // "name": a sequence of its own
        for ( H4Map::PlacedObject & object : map.objects ) {
            if ( !object.townName.empty() )
                continue;
            const std::string faction = townFaction( object.name );
            if ( faction.empty() )
                continue;
            const auto list = lists.find( faction + "_town" );
            if ( list == lists.end() || list->second.empty() )
                continue;
            std::vector<uint8_t> & flags = used[list->first];
            flags.resize( list->second.size(), uint8_t{ 0 } );
            int32_t free = static_cast<int32_t>( std::count( flags.begin(), flags.end(), uint8_t{ 0 } ) );
            if ( free == 0 ) {
                std::fill( flags.begin(), flags.end(), uint8_t{ 0 } );
                free = static_cast<int32_t>( flags.size() );
            }
            state = state * 0x343FDu + 0x269EC3u;
            int32_t pick = static_cast<int32_t>( ( state >> 16 ) & 0x7FFFu ) % free + 1;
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
        // The backdrop, then the panel's art and buttons (in their resting look unless `events`
        // is given), then the town's name on the title scroll.
        void drawTownScreen( engine4heroes::Image & output, const Layout & panel, const std::string & faction, const std::string & terrain,
                             const std::string & name, const LocalEvent * events, const TownArt * buildings = nullptr, const Mask visible = 0,
                             const H4Map::PlacedObject * town = nullptr, const ArmyRows & rows = {} )
        {
            // The backdrop: one image per faction and adventure terrain, always 1280x825
            // ("layers.town.<faction>.<terrain>.h4d", TOWN_SCREEN.md). It is drawn from the top
            // left and the panel covers the rest of the screen. ❓ How the original fits a
            // 1280-wide backdrop into the 800 and 1024 screens has not been checked.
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
            // Image 0 is the terrain itself; the rest are its own decorations, placed by position.
            for ( const engine4heroes::Sprite & piece : backdrop )
                engine4heroes::Blit( piece, output, piece.x(), piece.y() );
            if ( buildings != nullptr )
                drawBuildings( output, *buildings, Town::factionIndex( faction ), visible );
            drawLayout( panel, output, 0, 0, events );
            if ( town != nullptr )
                drawTownCreatures( output, panel, faction, *town, rows );

            if ( const Piece * title = panel.find( "town_name" ) ) {
                // Dark writing on the parchment scroll, like every other scroll's text.
                const engine4heroes::Text text{ name.empty() ? std::string( townName( faction ) ) : name, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
                const engine4heroes::Rect r = title->rect();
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
        drawTownScreen( output, loadTownLayout( output.width() ), faction, terrain, name, nullptr, &art, Town::visibleBuildings( town.townBuilt ), &town );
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
        if ( action == "purchase_building" ) {
            renderBuyBuildingDialog( output, faction, sampleTownBuildings( faction, "start" ), { 20000, 30, 30, 10, 10, 10, 10 } );
            return true;
        }
        if ( action == "recruit_dialog" || action == "castle_window" ) {
            // The starting town of that faction with every building, its first week ready.
            H4Map::PlacedObject town;
            town.name = std::string( "castle." ) + townName( faction );
            town.owner = 0;
            town.townCustomBuildings = true;
            town.townBuilt = sampleTownBuildings( faction, "all" );
            uint32_t lcg = 1;
            Town::initializeTown( town, lcg );
            const Town::Materials owned{ 20000, 30, 30, 10, 10, 10, 10 };
            DialogView view;
            if ( action == "castle_window" ) {
                if ( !prepareDialog( view, faction, "castle_screen", output.width(), output.height() ) )
                    return false;
                drawCastleWindow( output, view, faction, town, owned, nullptr );
                return true;
            }
            if ( !prepareDialog( view, faction, "recruit", output.width(), output.height() ) )
                return false;
            const int32_t building = Town::DWELLING_FIRST + 2;
            const Town::CreatureInfo * creature = Town::dwellingCreatureInfo( Town::factionIndex( faction ), building );
            if ( creature == nullptr )
                return false;
            Slider slider;
            if ( const Piece * bar = findPiece( view.layout.pieces, "scrollbar" ) )
                slider.bar = { bar->sprite.x() + view.offsetX, bar->sprite.y() + view.offsetY, bar->sprite.width(), bar->sprite.height() };
            slider.maximum = Town::maxRecruit( town, building, owned );
            slider.value = slider.maximum;
            drawRecruitDialog( output, view, *creature, Town::available( town, building ), slider.value, Town::unitCost( *creature ), owned, slider, nullptr );
            return true;
        }
        if ( action == "building_detail" ) {
            // A level-3 dwelling's page for a town with its starting buildings: missing
            // prerequisites and a cost in several materials.
            DialogView view;
            if ( !prepareDialog( view, faction, "buy_building_detail", output.width(), output.height() ) )
                return false;
            drawBuildingDetail( output, view, loadPieces( "layers.town." + faction + ".thumbnails.h4d" ), Town::factionIndex( faction ), 0x11,
                                sampleTownBuildings( faction, "start" ), nullptr );
            return true;
        }
        const TownAction * known = findAction( action );
        DialogView view;
        if ( !prepareDialog( view, faction, known != nullptr ? known->dialog : action, output.width(), output.height() ) )
            return false;
        drawLayout( view.layout, output, view.offsetX, view.offsetY, nullptr );
        return true;
    }

    void showTownScreen( const std::string & faction, const std::string & terrain, const std::string & name, const TownContext & context )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        const Layout panel = loadTownLayout( display.width() );
        const TownArt art = loadTownArt( faction );
        const int32_t factionIndex = Town::factionIndex( faction );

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
        }
        const auto visible = [&purchase]() { return Town::visibleBuildings( purchase.town->townBuilt ); };

        // The two army rows (TOWN_SCREEN.md 4h): the garrison on top, the army at the gate below. A
        // stack is dragged with the left button held: dropped on a slot it moves, merges or swaps.
        TownArmy * visitors = context.visitors;
        int32_t dragRow = -1, dragSlot = -1;
        bool wasLeftDown = false;
        const auto armyOf = [&]( const int32_t row, TownArmy & garrison ) -> TownArmy * { return row == 0 ? &garrison : visitors; };
        const auto slotUnder = [&]( const engine4heroes::Point & point ) -> std::pair<int32_t, int32_t> {
            const auto portraits = armyPortraits( display, panel );
            for ( int32_t row = 0; row < 2; ++row ) {
                if ( row == 1 && visitors == nullptr )
                    continue;
                for ( int32_t slot = 0; slot < 7; ++slot )
                    if ( portraits[static_cast<size_t>( row )][static_cast<size_t>( slot )] & point )
                        return { row, slot };
            }
            return { -1, -1 };
        };

        const auto redraw = [&]() {
            drawTownScreen( display, panel, faction, terrain, name, &events, &art, visible(), purchase.town,
                            ArmyRows{ visitors, &context.heroPortrait, dragRow, dragSlot } );
            // The dragged stack follows the pointer.
            if ( dragRow >= 0 ) {
                TownArmy garrison = garrisonArmy( *purchase.town );
                if ( const TownArmy * army = armyOf( dragRow, garrison ) ) {
                    const engine4heroes::Point mouse = events.getMouseCursorPos();
                    drawStack( display, ( *army )[static_cast<size_t>( dragSlot )], { mouse.x - 26, mouse.y - 26, 52, 52 }, &context.heroPortrait );
                }
            }
            display.render();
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
            redraw();
        };
        // Purchase Building: after a purchase the town shows its new building (FUN_008B4A80 then
        // FUN_008B4C90; ❓ the original fades it in, the engine just shows it).
        const auto purchaseBuilding = [&]() {
            runBuyBuildingDialog( faction, purchase );
            redraw();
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
            if ( const TownAction * action = findAction( actionId ) )
                runDialog( faction, action->dialog );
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
            else if ( building >= Town::MAGE_GUILD_1 && building <= Town::MAGE_GUILD_5 )
                open( "learn_spells" );
            else if ( building == Town::TAVERN )
                open( "hire_heroes" );
            else if ( building == Town::BLACKSMITH )
                open( "purchase_equipment" );
            else if ( building == Town::CARAVAN )
                open( "caravans" );
            else if ( building == Town::PRISON )
                open( "visit_prisoners" );
            else if ( building == Town::SKELETON_TRANSFORMER )
                open( "undead_transformer" );
            else if ( building == Town::UNIVERSITY )
                open( "learn_skills" );
        };

        // The town menu: the panel's menu button unrolls the scroll with every action this town
        // offers, sitting just above the button.
        const auto townMenu = [&]() {
            std::vector<const TownAction *> offered;
            std::vector<ScrollMenuEntry> entries;
            for ( const TownAction & action : townActions ) {
                if ( action.label == nullptr || ( action.faction != nullptr && faction != action.faction ) )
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
        engine4heroes::Rect lastHover{ -1, -1, 0, 0 };
        bool lastHeld = false;
        while ( events.HandleEvents( true, true ) ) {
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) )
                return;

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
            if ( events.isKeyPressed( engine4heroes::Key::KEY_L ) ) {
                open( "choose_governor" );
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
                    return b != nullptr && events.MouseClickLeft( b->area );
                }
                return events.MouseClickLeft( piece->rect() );
            };
            // Dragging stacks between and within the army rows.
            {
                const bool leftDown = events.isMouseLeftButtonPressed();
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                if ( leftDown && !wasLeftDown && dragRow < 0 ) {
                    const auto [row, slot] = slotUnder( mouse );
                    TownArmy garrison = garrisonArmy( *purchase.town );
                    const TownArmy * army = row >= 0 ? armyOf( row, garrison ) : nullptr;
                    if ( army != nullptr && !( *army )[static_cast<size_t>( slot )].empty() ) {
                        dragRow = row;
                        dragSlot = slot;
                    }
                }
                wasLeftDown = leftDown;
                if ( dragRow >= 0 ) {
                    if ( !leftDown ) {
                        const auto [row, slot] = slotUnder( mouse );
                        if ( row >= 0 ) {
                            TownArmy garrison = garrisonArmy( *purchase.town );
                            TownArmy * from = armyOf( dragRow, garrison );
                            TownArmy * to = armyOf( row, garrison );
                            const bool keepLast = dragRow == 1 && context.visitorsMustRemain;
                            if ( from != nullptr && to != nullptr
                                 && dropStack( *from, static_cast<size_t>( dragSlot ), *to, static_cast<size_t>( slot ), row == dragRow, keepLast ) )
                                storeGarrison( *purchase.town, garrison );
                        }
                        dragRow = dragSlot = -1;
                        events.MouseClickLeft(); // the release is the drop, not a click
                    }
                    redraw();
                    continue;
                }
            }
            if ( const Button * up = panel.button( "move_up" ); up != nullptr && events.MouseClickLeft( up->area ) ) {
                moveRows( true );
                continue;
            }
            if ( const Button * down = panel.button( "move_down" ); down != nullptr && events.MouseClickLeft( down->area ) ) {
                moveRows( false );
                continue;
            }
            if ( clicked( "ok_button" ) )
                return;
            if ( panel.button( "menu_button" ) != nullptr && events.MouseClickLeft( panel.button( "menu_button" )->area ) ) {
                townMenu();
                continue;
            }
            bool opened = false;
            for ( const auto & [ring, building] : dwellingRings( panel, *purchase.town ) ) {
                if ( events.MouseClickLeft( ring ) ) {
                    runRecruitDialog( faction, purchase, building );
                    redraw();
                    opened = true;
                    break;
                }
            }
            if ( opened )
                continue;
            if ( clicked( "lord_portrait" ) ) {
                open( "choose_governor" );
                continue;
            }
            if ( clicked( "split_button" ) || clicked( "single_split_button" ) ) {
                open( "split_creatures" );
                continue;
            }
            // The buildings, above the panel's top edge (the panel covers the view's bottom).
            {
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                const Piece * view = panel.find( "town_image" );
                const bool inView = view == nullptr || view->rect() & mouse;
                const int32_t building = inView ? buildingAt( art, factionIndex, visible(), mouse ) : -1;
                if ( building >= 0 && events.MouseClickLeft() ) {
                    clickBuilding( building );
                    continue;
                }
                if ( building >= 0 && events.isMouseRightButtonPressed() ) {
                    if ( const Town::BuildingInfo * info = Town::buildingInfo( factionIndex, building ) )
                        showRightClickHelp( info->name + "\n\n" + info->help, mouse.x, mouse.y );
                    redraw();
                    continue;
                }
            }

            // Button looks follow the pointer: redraw only when what it is over or holds changes.
            engine4heroes::Rect hover{ -1, -1, 0, 0 };
            for ( const Button & b : panel.buttons )
                if ( events.isMouseCursorPosInArea( b.area ) )
                    hover = b.area;
            const bool held = events.isMouseLeftButtonPressedInArea( hover );
            if ( !( hover == lastHover ) || held != lastHeld ) {
                lastHover = hover;
                lastHeld = held;
                redraw();
            }
        }
    }
}
