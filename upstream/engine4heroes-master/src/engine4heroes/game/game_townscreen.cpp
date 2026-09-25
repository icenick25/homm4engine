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
#include <map>
#include <cstdint>
#include <vector>

#include "game_assets.h"
#include "game_scrollmenu.h"
#include "h4c_map_data.h"
#include "h4d_file.h"
#include "image.h"
#include "localevent.h"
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
    constexpr std::array<DialogLink, 5> dialogLinks{ {
        { "caravan_initial", "create", "caravan_create" },
        { "caravan_initial", "view", "caravan_view" },
        { "caravan_initial", "arrived", "caravan_arrival" },
        { "buy_building", "row ", "buy_building_detail" },
        { "castle_screen", "monster_", "recruit" },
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
        // A building row's "can't build" cross is a state, not part of the empty row.
        if ( dialog == "buy_building" )
            return { "cannot build" };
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
                             const std::string & name, const LocalEvent * events )
        {
            // The backdrop: one image per faction and adventure terrain, always 1280x825
            // ("layers.town.<faction>.<terrain>.h4d", TOWN_SCREEN.md). It is drawn from the top
            // left and the panel covers the rest of the screen. ❓ How the original fits a
            // 1280-wide backdrop into the 800 and 1024 screens has not been checked.
            std::vector<engine4heroes::Sprite> backdrop;
            {
                const std::string resource = "layers.town." + faction + "." + terrain + ".h4d";
                std::vector<uint8_t> data = Assets::getRawResource( resource );
                if ( data.empty() )
                    data = Assets::getRawResource( "layers.town." + faction + ".grass.h4d" );
                if ( !data.empty() )
                    backdrop = File::getImages( resource, data );
            }
            output.fill( 0xFF000000u );
            // Image 0 is the terrain itself; the rest are its own decorations, placed by position.
            for ( const engine4heroes::Sprite & piece : backdrop )
                engine4heroes::Blit( piece, output, piece.x(), piece.y() );
            drawLayout( panel, output, 0, 0, events );

            if ( const Piece * title = panel.find( "town_name" ) ) {
                // Dark writing on the parchment scroll, like every other scroll's text.
                const engine4heroes::Text text{ name.empty() ? std::string( townName( faction ) ) : name, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
                const engine4heroes::Rect r = title->rect();
                text.draw( r.x + ( r.width - text.width() ) / 2, r.y + ( r.height - text.height() ) / 2 + 2, output );
            }
        }
    }

    void renderTownScreen( engine4heroes::Image & output, const std::string & faction, const std::string & terrain, const std::string & name )
    {
        drawTownScreen( output, loadTownLayout( output.width() ), faction, terrain, name, nullptr );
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

    bool renderTownDialog( engine4heroes::Image & output, const std::string & faction, const std::string & action )
    {
        const TownAction * known = findAction( action );
        DialogView view;
        if ( !prepareDialog( view, faction, known != nullptr ? known->dialog : action, output.width(), output.height() ) )
            return false;
        drawLayout( view.layout, output, view.offsetX, view.offsetY, nullptr );
        return true;
    }

    void showTownScreen( const std::string & faction, const std::string & terrain, const std::string & name )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        const Layout panel = loadTownLayout( display.width() );

        const auto redraw = [&]() {
            drawTownScreen( display, panel, faction, terrain, name, &events );
            display.render();
        };
        const auto open = [&]( const char * actionId ) {
            if ( const TownAction * action = findAction( actionId ) )
                runDialog( faction, action->dialog );
            redraw();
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
            if ( clicked( "ok_button" ) )
                return;
            if ( panel.button( "menu_button" ) != nullptr && events.MouseClickLeft( panel.button( "menu_button" )->area ) ) {
                townMenu();
                continue;
            }
            bool opened = false;
            for ( int32_t i = 1; i <= 6 && !opened; ++i ) {
                if ( clicked( "dwelling_" + std::to_string( i ) ) ) {
                    open( "recruit" );
                    opened = true;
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
