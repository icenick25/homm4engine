/***************************************************************************
 *   engine4heroes: https://github.com/ihhub/engine4heroes                 *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2019 - 2026                                             *
 *                                                                         *
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2019 - 2025                                             *
 *                                                                         *
 *   Free Heroes2 Engine: http://sourceforge.net/projects/fheroes2         *
 *   Copyright (C) 2009 by Andrey Afletdinov <fheroes2@gmail.com>          *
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

#include <algorithm>
#include <array>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic push

#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wswitch-default"
#endif

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_main.h> // IWYU pragma: keep
#include <SDL3/SDL_mouse.h>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

#if defined( _WIN32 )
#include <cassert>
#endif

#include "audio.h"
#include "audio_manager.h"
#include "combat_battlefield.h"
#include "combat_obstacles.h"
#include "configuration.h"
#include "core.h"
#include "cursor.h"
#include "exception.h"
#include "game_adventuremap.h"
#include "game_assets.h"
#include "game_hotkeys.h"
#include "game_mainmenu.h"
#include "game_town.h"
#include "game_townscreen.h"
#include "adv_actor_model.h"
#include "adv_object_model.h"
#include "h4c_map_data.h"
#include "h4d_file.h"
#include "image.h"
#include "terrain_assets.h"
#include "object_renderer.h"
#include "terrain_raster.h"
#include "terrain_renderer.h"
#include "terrain_transition_builder.h"
#include "tools.h"
#include "zzlib.h"
#include "localevent.h"
#include "logging.h"
#include "render_processor.h"
#include "resource_id.h"
#include "image_tool.h"
#include "screen.h"
#include "save_manager.h"
#include "system.h"
#include "ui_tool.h"

namespace
{
    // True when an object's art is the developers' magenta "DELETE ME NOW!!!" placeholder rather
    // than a real picture: a large image that is mostly flat magenta with yellow lettering, colours
    // no landscape object uses (ADVENTURE_MAP.md 39i).
    bool isPlaceholderArt( const AdvObject::Model & model )
    {
        for ( const AdvObject::Image & image : model.images ) {
            if ( image.name.rfind( "shadow", 0 ) == 0 || image.width < 64 || image.height < 64 )
                continue;
            int32_t opaque = 0, magenta = 0, yellow = 0;
            for ( size_t i = 0; i < image.alpha.size(); ++i ) {
                if ( image.alpha[i] == 0 )
                    continue;
                ++opaque;
                const uint16_t colour = image.color[i];
                const int32_t red = ( ( colour >> 11 ) & 0x1F ) * 255 / 31;
                const int32_t green = ( ( colour >> 5 ) & 0x3F ) * 255 / 63;
                const int32_t blue = ( colour & 0x1F ) * 255 / 31;
                if ( red > 100 && green < 70 && blue > 40 && blue < 150 )
                    ++magenta;
                else if ( red > 200 && green > 170 && blue < 90 )
                    ++yellow;
            }
            if ( opaque >= 4000 && magenta * 100 / opaque >= 25 && yellow * 100 / opaque >= 2 )
                return true;
        }
        return false;
    }

    // Writes an engine4heroes::Image (red in the low byte) as an uncompressed 24-bit bottom-up BMP.
    bool writeBmp24( const engine4heroes::Image & image, const std::string & path )
    {
        const int32_t w = image.width();
        const int32_t h = image.height();
        const uint32_t * pixels = image.image();
        if ( w <= 0 || h <= 0 || pixels == nullptr )
            return false;
        const int32_t rowBytes = ( w * 3 + 3 ) & ~3;
        const uint32_t dataSize = static_cast<uint32_t>( rowBytes ) * static_cast<uint32_t>( h );
        std::ofstream out( path, std::ios::binary );
        const auto putU16 = [&out]( const uint16_t v ) { out.write( reinterpret_cast<const char *>( &v ), 2 ); };
        const auto putU32 = [&out]( const uint32_t v ) { out.write( reinterpret_cast<const char *>( &v ), 4 ); };
        out.write( "BM", 2 );
        putU32( 54 + dataSize );
        putU32( 0 );
        putU32( 54 );
        putU32( 40 );
        putU32( static_cast<uint32_t>( w ) );
        putU32( static_cast<uint32_t>( h ) );
        putU16( 1 );
        putU16( 24 );
        putU32( 0 );
        putU32( dataSize );
        putU32( 2835 );
        putU32( 2835 );
        putU32( 0 );
        putU32( 0 );
        std::vector<uint8_t> row( static_cast<size_t>( rowBytes ), 0 );
        for ( int32_t y = h - 1; y >= 0; --y ) {
            for ( int32_t x = 0; x < w; ++x ) {
                const uint32_t v = pixels[static_cast<size_t>( y ) * w + x];
                row[static_cast<size_t>( x ) * 3 + 0] = static_cast<uint8_t>( ( v >> 16 ) & 0xFF ); // B
                row[static_cast<size_t>( x ) * 3 + 1] = static_cast<uint8_t>( ( v >> 8 ) & 0xFF ); // G
                row[static_cast<size_t>( x ) * 3 + 2] = static_cast<uint8_t>( v & 0xFF ); // R
            }
            out.write( reinterpret_cast<const char *>( row.data() ), rowBytes );
        }
        return static_cast<bool>( out );
    }

    std::string GetCaption()
    {
        return std::string( "homm4engine, version: " + Configuration::getVersion() );
    }

    engine4heroes::ResolutionInfo GetSupportedGameResolution( const engine4heroes::ResolutionInfo & requested )
    {
        // The current main-menu implementation has resources for only these three
        // logical sizes. Keep the requested physical screen size for SDL scaling,
        // but never let an arbitrary desktop/config size reach the menu resource
        // selectors: their release-build fallback is resource ID 0.
        const std::array<engine4heroes::ResolutionInfo, 3> supported{ {
            { 800, 600 },
            { 1024, 768 },
            { 1280, 1024 },
        } };

        const auto exact = std::find_if( supported.begin(), supported.end(), [&requested]( const auto & candidate ) {
            return candidate.gameWidth == requested.gameWidth && candidate.gameHeight == requested.gameHeight;
        } );
        if ( exact != supported.end() ) {
            return requested;
        }

        const auto nearest = std::min_element( supported.begin(), supported.end(), [&requested]( const auto & left, const auto & right ) {
            const int64_t leftWidth = static_cast<int64_t>( left.gameWidth ) - requested.gameWidth;
            const int64_t leftHeight = static_cast<int64_t>( left.gameHeight ) - requested.gameHeight;
            const int64_t rightWidth = static_cast<int64_t>( right.gameWidth ) - requested.gameWidth;
            const int64_t rightHeight = static_cast<int64_t>( right.gameHeight ) - requested.gameHeight;
            return leftWidth * leftWidth + leftHeight * leftHeight < rightWidth * rightWidth + rightHeight * rightHeight;
        } );

        return { nearest->gameWidth, nearest->gameHeight, requested.screenWidth, requested.screenHeight };
    }

    void InitConfigDir()
    {
        const std::string configDir = System::GetConfigDirectory( "homm4engine" );

        System::MakeDirectory( configDir );
    }

    void ReadConfigs()
    {
        const std::string configurationFileName( Configuration::configFileName );
        const std::string confFile = Configuration::getLastFoundFile( "", configurationFileName );

        auto & conf = Configuration::instance();
        if ( !System::IsFile( confFile ) || !conf.load( confFile ) ) {
            conf.save();

            // Fullscreen mode can be enabled by default for some devices, we need to forcibly
            // synchronize reality with the default config if config file was not read
            conf.setFullScreen( conf.isFullScreen() );
        }
    }

    class DisplayInitializer final
    {
    public:
        DisplayInitializer()
        {
            const auto & conf = Configuration::instance();

            auto & display = engine4heroes::Display::instance();
            engine4heroes::ResolutionInfo bestResolution{ GetSupportedGameResolution( conf.getResolutionInfo() ) };

            if ( conf.isFirstGameRun() && System::isHandheldDevice() ) {
                // We do not show resolution dialog for first run on handheld devices. In this case it is wise to set 'widest' resolution by default.
                const auto resolutions = engine4heroes::engine().getAvailableResolutions();

                for ( const auto & info : resolutions ) {
                    if ( info.gameWidth > bestResolution.gameWidth && info.gameHeight == bestResolution.gameHeight ) {
                        bestResolution = info;
                    }
                }
            }

            // display.setWindowPos( conf.getSavedWindowPos() );
            display.setResolution( bestResolution );

            engine4heroes::engine().setTitle( GetCaption() );

            // Hide system cursor.
            if ( !SDL_HideCursor() ) {
                ERROR_LOG( "Failed to hide system cursor. Error description: " << SDL_GetError() )
            }

            auto & renderProcessor = engine4heroes::RenderProcessor::instance();

            display.subscribe( [&renderProcessor]() { return renderProcessor.preRenderAction(); }, [&renderProcessor]() { renderProcessor.postRenderAction(); } );

            // Initialize system info renderer.
            _systemInfoRenderer = std::make_unique<engine4heroes::SystemInfoRenderer>();

            renderProcessor.registerRenderers( [sysInfoRenderer = _systemInfoRenderer.get()]() { sysInfoRenderer->preRender(); },
                                               [sysInfoRenderer = _systemInfoRenderer.get()]() { sysInfoRenderer->postRender(); } );

            // Update mouse cursor when switching between software emulation and OS mouse modes.
            engine4heroes::cursor().registerUpdater( Cursor::Refresh );

            // TODO: fix this.
            // #if !defined( MACOS_APP_BUNDLE )
            //             const engine4heroes::Image & appIcon = Compression::CreateImageFromZlib( 32, 32, iconImage, sizeof( iconImage ), true );
            //             engine4heroes::engine().setIcon( appIcon );
            // #endif
        }

        DisplayInitializer( const DisplayInitializer & ) = delete;
        DisplayInitializer & operator=( const DisplayInitializer & ) = delete;

        ~DisplayInitializer()
        {
            engine4heroes::RenderProcessor::instance().unregisterRenderers();

            auto & display = engine4heroes::Display::instance();
            display.subscribe( {}, {} );
            display.release();
        }

    private:
        // This member must not be initialized before Display.
        std::unique_ptr<engine4heroes::SystemInfoRenderer> _systemInfoRenderer;
    };
}

int main( int argc, char ** argv )
{
// SDL2main.lib converts argv to UTF-8, but this application expects ANSI, use the original argv
#if defined( _WIN32 )
    assert( argc == __argc );

    argv = __argv;
#else
    (void)argc;
#endif

    try {
        auto & conf = Configuration::instance();
        conf.setProgramPath( argv[0] );

        if ( !GameSave::initialize( argv[0] ) ) {
            std::cerr << "Unable to create the project save directory." << std::endl;
            return EXIT_FAILURE;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--save-self-test" ) {
            const bool success = GameSave::runSelfTest( argv[0] );
            std::cout << ( success ? "H4S save/load self-test passed." : "H4S save/load self-test failed." ) << std::endl;
            return success ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 4 && std::string( argv[1] ) == "--list-objects" ) {
            // <map.h4c> <maxRowPlusCol>: the placed objects nearest the map's TOP edge, which in
            // the diamond layout are the ones with the smallest row + col, with their names.
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                const int32_t limit = std::atoi( argv[3] );
                for ( const H4Map::PlacedObject & object : map.objects ) {
                    if ( object.row + object.col > limit )
                        continue;
                    // A random monster's strength band, when the map sets one (SKILLS.md 6c).
                    if ( object.minStrength != 0 || object.maxStrength != 0 )
                        std::cout << "  strength " << object.minStrength << ".." << object.maxStrength << " for:" << std::endl;
                    const H4Map::VertexGrid * vertices
                        = object.level < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( object.level )] : nullptr;
                    const bool tileExists = object.level < static_cast<int32_t>( map.levels.size() )
                                            && map.levels[static_cast<size_t>( object.level )].at( object.row, object.col ).exists;
                    std::cout << object.row + object.col << "  row=" << object.row << " col=" << object.col << " level=" << object.level << " owner=" << static_cast<int>( object.owner )
                              << " height=" << ( vertices != nullptr ? vertices->height( object.row, object.col ) : -1 )
                              << ( tileExists ? " tile=yes  " : " tile=NO   " ) << object.majorType << " / " << object.name;
                    for ( const auto & [creature, count] : object.guards )
                        std::cout << ( &creature == &object.guards.front().first ? "  guards:" : "," ) << " " << count << " x " << creature;
                    std::cout << std::endl;
                }
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--parse-map" ) {
            // <map.h4c> [<game seed>]: without a seed the random placeholders resolve from the map's
            // own seed (the fixed world); with one, as a game started with that seed would.
            // H4_TEST_DIFFICULTY=<0..4>: as a game started on that difficulty (the unowned stacks and random monsters scaled, AI.md 4a).
            try {
                H4Map::StartOptions options;
                const char * difficulty = std::getenv( "H4_TEST_DIFFICULTY" );
                if ( difficulty != nullptr )
                    options.difficulty = std::atoi( difficulty );
                const H4Map::MapData map
                    = difficulty != nullptr ? H4Map::parseFullMap( argv[2], argc == 4 ? static_cast<uint32_t>( std::strtoul( argv[3], nullptr, 10 ) ) : 0u, options )
                      : argc == 4           ? H4Map::parseFullMap( argv[2], static_cast<uint32_t>( std::strtoul( argv[3], nullptr, 10 ) ) )
                                            : H4Map::parseFullMap( argv[2] );
                std::cout << "Parsed OK: " << argv[2] << "\n"
                          << "  dimension=" << map.dimension << " numLevels=" << static_cast<int>( map.numLevels ) << "\n"
                          << "  heroes=" << map.heroes.size() << "\n";
                for ( const auto & hero : map.heroes ) {
                    std::cout << "    row=" << hero.row << " col=" << hero.col << " level=" << hero.level << " player=" << static_cast<int>( hero.player )
                              << " class=" << static_cast<int>( hero.mainClass ) << ( hero.randomClass ? "(random)" : "" )
                              << " gender=" << static_cast<int>( hero.gender ) << ( hero.randomGender ? "(random)" : "" )
                              << " portrait=" << hero.portrait << "  \"" << hero.name << "\"" << " startLevel=" << static_cast<int>( hero.startLevel ) << " bonuses="
                              << static_cast<int>( hero.attackBonus ) << "/" << static_cast<int>( hero.defenseBonus ) << "/" << static_cast<int>( hero.speedBonus ) << "/"
                              << static_cast<int>( hero.spellPointsBonus ) << " startSpells=" << static_cast<int>( hero.startSpellsFlag ) << " spellMask=";
                    for ( const uint8_t byte : hero.spellMask )
                        std::cout << std::hex << ( byte < 16 ? "0" : "" ) << static_cast<int>( byte ) << std::dec;
                    for ( size_t i = 0; i < hero.customSkills.size(); ++i )
                        std::cout << ( i == 0 ? " skills:" : "" ) << " " << static_cast<int>( hero.customSkills[i] );
                    std::cout << "\n";
                }
                std::cout << "  ships=" << map.ships.size() << "\n";
                for ( const auto & ship : map.ships )
                    std::cout << "    ship row=" << ship.row << " col=" << ship.col << " level=" << ship.level << " player=" << static_cast<int>( ship.player )
                              << " alignment=" << static_cast<int>( ship.alignment ) << ( ship.heroOnBoard ? " hero-aboard" : "" ) << "\n";
                // H4_LIST_OBJECTS=<text>: the placed objects whose type or name contains it (row, col
                // in TileGrid coordinates, like the ships).
                if ( const char * filter = std::getenv( "H4_LIST_OBJECTS" ) ) {
                    for ( const auto & object : map.objects )
                        if ( object.majorType.find( filter ) != std::string::npos || object.name.find( filter ) != std::string::npos ) {
                            static const bool assetsReady = Assets::initializeResources();
                            const AdvObject::Model * model = assetsReady ? AdvObject::model( AdvObject::resourceName( object.name ) ) : nullptr;
                            int32_t blocked = 0;
                            if ( model != nullptr )
                                for ( int32_t dx = 0; dx < model->footprintHeight; ++dx )
                                    for ( int32_t dy = 0; dy < model->footprintWidth; ++dy )
                                        blocked += model->blocksCell( dx, dy ) ? 1 : 0;
                            std::cout << "    object " << object.majorType << "/" << object.minorType << " \"" << object.name << "\" row=" << object.row + 1 << " col=" << object.col + 1
                                      << " level=" << object.level << " owner=" << static_cast<int>( object.owner ) << " model "
                                      << ( model != nullptr ? std::to_string( model->footprintHeight ) + "x" + std::to_string( model->footprintWidth ) + " blocked " + std::to_string( blocked ) + " entrances "
                                                                  + std::to_string( model->entrances().size() )
                                                            : std::string( "none" ) )
                                      << "\n";
                        }
                }
                std::cout << "  armies=" << map.armies.size() << "\n";
                {
                    std::map<int, int> creatureIds;
                    for ( const auto & army : map.armies )
                        for ( const auto & slot : army.creatures )
                            ++creatureIds[slot.first];
                    std::cout << "    distinct creature ids " << creatureIds.size() << ":";
                    for ( const auto & [id, count] : creatureIds )
                        std::cout << " " << id << "x" << count;
                    std::cout << "\n";
                    for ( const auto & army : map.armies ) {
                        const int32_t first = army.creatures.empty() ? -1 : static_cast<int32_t>( army.creatures.front().first );
                        std::cout << "    army row=" << army.row << " col=" << army.col << " player=" << static_cast<int>( army.player )
                                  << ( army.hasHero ? " hero" : "" ) << " first=" << first << " \"" << AdvActor::creatureKeyword( first ) << "\" x"
                                  << ( army.creatures.empty() ? 0 : army.creatures.front().second ) << " level" << AdvActor::creatureLevel( first )
                                  << ( army.giveStartingTroops ? " starting-troops" : "" );
                        if ( army.hasHero ) {
                            // The whole army by slot: the hero, then each stack as slot:count creature.
                            std::cout << " slots: hero@" << static_cast<int>( army.heroSlot );
                            for ( size_t i = 0; i < army.creatures.size(); ++i )
                                std::cout << " " << ( i < army.slots.size() ? static_cast<int>( army.slots[i] ) : -1 ) << ":" << army.creatures[i].second << " "
                                          << AdvActor::creatureKeyword( army.creatures[i].first );
                        }
                        std::cout << "\n";
                    }
                    if ( difficulty != nullptr )
                        for ( const auto & object : map.objects )
                            if ( !object.guards.empty() ) {
                                std::cout << "    guards " << object.majorType << " row=" << object.row + 1 << " col=" << object.col + 1 << " owner=" << static_cast<int>( object.owner )
                                          << ( object.garrisonHeroRandom ? " random-hero" : "" ) << ":";
                                for ( const auto & stack : object.guards )
                                    std::cout << " " << stack.second << " " << AdvActor::creatureKeyword( stack.first );
                                std::cout << "\n";
                            }
                    // With H4_TEST_BANK too: the creature banks' guards after their 0-35 days of growth (D2), and after 28 more days.
                    if ( difficulty != nullptr && std::getenv( "H4_TEST_BANK" ) != nullptr && Assets::initializeResources() ) {
                        H4Map::MapData banks = map;
                        Game::Town::initializeCreatureBanks( banks );
                        for ( auto & object : banks.objects ) {
                            if ( object.majorType != "creature_bank" )
                                continue;
                            std::cout << "    bank " << object.minorType << " row=" << object.row + 1 << " col=" << object.col + 1 << ":";
                            for ( const auto & stack : object.bankStacks )
                                std::cout << " " << stack.count << "+" << stack.growth << "/256 " << AdvActor::creatureKeyword( stack.creature );
                            for ( int32_t day = 0; day < 28; ++day )
                                Game::Town::creatureBankNewDay( object, banks.start.difficulty );
                            std::cout << "  28 days later:";
                            for ( const auto & stack : object.bankStacks )
                                std::cout << " " << stack.count << " " << AdvActor::creatureKeyword( stack.creature );
                            std::cout << "\n";
                        }
                    }
                }
                for ( size_t level = 0; level < map.vertices.size(); ++level ) {
                    const auto & grid = map.vertices[level];
                    int32_t lowest = 256;
                    int32_t highest = -1;
                    int32_t count = 0;
                    int32_t unlit = 0;
                    for ( int32_t x = 0; x < grid.size(); ++x )
                        for ( int32_t y = 0; y < grid.size(); ++y )
                            if ( grid.exists( x, y ) ) {
                                ++count;
                                lowest = std::min( lowest, grid.height( x, y ) );
                                highest = std::max( highest, grid.height( x, y ) );
                                unlit += grid.light( x, y ) != 0x8000 ? 1 : 0;
                            }
                    std::cout << "  elevation level " << level << ": " << count << " vertices, height " << lowest << ".." << highest << ", " << unlit
                              << " not at neutral light\n";
                }
                std::map<int16_t, int> terrainCounts;
                std::map<int16_t, int> stoneCounts;
                int existingTileTotal = 0;
                for ( const auto & grid : map.levels ) {
                    for ( int32_t row = 0; row < grid.size(); ++row ) {
                        for ( int32_t col = 0; col < grid.size(); ++col ) {
                            const auto & tile = grid.at( row, col );
                            if ( !tile.exists )
                                continue;
                            ++existingTileTotal;
                            ++terrainCounts[tile.terrainCode];
                            if ( tile.stoneCode != 0 )
                                ++stoneCounts[tile.stoneCode];
                        }
                    }
                }
                std::cout << "  total existing tiles (all levels)=" << existingTileTotal << "\n";
                std::cout << "  occupied tiles (objects+heroes)=" << map.occupiedTiles.size() << "\n";
                std::cout << "  terrain code frequency:\n";
                for ( const auto & [code, count] : terrainCounts )
                    std::cout << "    code=" << code << " count=" << count << "\n";
                if ( !stoneCounts.empty() ) {
                    std::cout << "  non-zero stoneCode frequency:\n";
                    for ( const auto & [code, count] : stoneCounts )
                        std::cout << "    stoneCode=" << code << " count=" << count << "\n";
                }
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 4 && std::string( argv[1] ) == "--dump-terrain-data" ) {
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                std::ofstream out( argv[3] );
                out << "level,row,col,terrain,road,stone,variation,shape,boundaries\n";
                for ( size_t level = 0; level < map.levels.size(); ++level ) {
                    const auto & grid = map.levels[level];
                    for ( int32_t row = 0; row < grid.size(); ++row ) {
                        for ( int32_t col = 0; col < grid.size(); ++col ) {
                            const auto & tile = grid.at( row, col );
                            if ( !tile.exists )
                                continue;
                            out << level << ',' << row << ',' << col << ',' << tile.terrainCode << ',' << static_cast<int>( tile.roadCode ) << ','
                                << tile.stoneCode << ',' << tile.terrainVariation << ',' << tile.terrainShape << ',' << tile.boundaries.size() << '\n';
                        }
                    }
                }
                return out ? EXIT_SUCCESS : EXIT_FAILURE;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Terrain dump failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 6 && std::string( argv[1] ) == "--dump-terrain-grid" ) {
            // Temporary diagnostic: print a compact terrain-code grid around (row, col) within
            // radius, to visually locate a real screenshot's location before inspecting boundary
            // bytes there.
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                const auto & grid = map.levels[0];
                const int32_t centerRow = std::atoi( argv[3] );
                const int32_t centerCol = std::atoi( argv[4] );
                const int32_t radius = std::atoi( argv[5] );
                for ( int32_t row = centerRow - radius; row <= centerRow + radius; ++row ) {
                    for ( int32_t col = centerCol - radius; col <= centerCol + radius; ++col ) {
                        const auto & tile = grid.at( row, col );
                        if ( !tile.exists ) {
                            std::cout << "  . ";
                        }
                        else {
                            char buf[8];
                            snprintf( buf, sizeof( buf ), "%3d ", tile.terrainCode );
                            std::cout << buf;
                        }
                    }
                    std::cout << "\n";
                }
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 6 && std::string( argv[1] ) == "--dump-road-grid" ) {
            // <map.h4c> <row> <col> <radius>: level 0 around a one-based TileGrid tile, one character
            // per tile - its road type (tile.roadCode & 3: 1, 2, 3), '.' for none, ' ' for no tile;
            // '@' marks the centre. Rows are map rows (x), columns map columns (y).
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                const auto & grid = map.levels[0];
                const int32_t centerRow = std::atoi( argv[3] ), centerCol = std::atoi( argv[4] ), radius = std::atoi( argv[5] );
                for ( int32_t row = centerRow - radius; row <= centerRow + radius; ++row ) {
                    std::cout << ( row < 100 ? " " : "" ) << row << " ";
                    for ( int32_t col = centerCol - radius; col <= centerCol + radius; ++col ) {
                        if ( row < 0 || col < 0 || row >= grid.size() || col >= grid.size() || !grid.at( row, col ).exists ) {
                            std::cout << ' ';
                            continue;
                        }
                        const int32_t road = grid.at( row, col ).roadCode & 3;
                        std::cout << ( row == centerRow && col == centerCol ? '@' : road == 0 ? '.' : static_cast<char>( '0' + road ) );
                    }
                    std::cout << "\n";
                }
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( ( argc == 3 || argc == 6 ) && std::string( argv[1] ) == "--dump-boundaries" ) {
            // Temporary diagnostic: correlate each tile's H4TerrainBoundary records with its
            // actual 8 grid neighbors' terrain codes, to reverse-engineer what the boundary
            // fields (code/direction/unk1/variation) mean, empirically, from real map data.
            // Optional argv[3..5] = centerRow centerCol radius, to target a specific area
            // instead of scanning from the top-left corner.
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                const auto & grid = map.levels[0];
                const int32_t centerRow = argc == 6 ? std::atoi( argv[3] ) : -1;
                const int32_t centerCol = argc == 6 ? std::atoi( argv[4] ) : -1;
                const int32_t radius = argc == 6 ? std::atoi( argv[5] ) : -1;
                const int32_t rowStart = argc == 6 ? std::max<int32_t>( 0, centerRow - radius ) : 0;
                const int32_t rowEnd = argc == 6 ? std::min<int32_t>( grid.size(), centerRow + radius ) : grid.size();
                const int32_t colStart = argc == 6 ? std::max<int32_t>( 0, centerCol - radius ) : 0;
                const int32_t colEnd = argc == 6 ? std::min<int32_t>( grid.size(), centerCol + radius ) : grid.size();
                int shown = 0;
                const int maxShown = argc == 6 ? 100000 : 40;
                for ( int32_t row = rowStart; row < rowEnd && shown < maxShown; ++row ) {
                    for ( int32_t col = colStart; col < colEnd && shown < maxShown; ++col ) {
                        const auto & tile = grid.at( row, col );
                        if ( !tile.exists || tile.boundaries.empty() )
                            continue;
                        std::cout << "tile(" << row << "," << col << ") terrainCode=" << tile.terrainCode << " neighbors[N,S,E,W,NE,NW,SE,SW]=";
                        static const int32_t dr[8] = { -1, 1, 0, 0, -1, -1, 1, 1 };
                        static const int32_t dc[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
                        for ( int i = 0; i < 8; ++i ) {
                            const auto & n = grid.at( row + dr[i], col + dc[i] );
                            std::cout << ( n.exists ? std::to_string( n.terrainCode ) : std::string( "x" ) ) << ( i == 7 ? "" : "," );
                        }
                        std::cout << "\n";
                        for ( const auto & b : tile.boundaries ) {
                            std::cout << "    boundary code=" << b.code << " direction=" << static_cast<int>( b.direction ) << " (0b";
                            for ( int bit = 7; bit >= 0; --bit )
                                std::cout << ( ( b.direction >> bit ) & 1 );
                            std::cout << ") unk1=" << static_cast<int>( b.unk1 ) << " variation=" << static_cast<int>( b.variation ) << "\n";
                        }
                        ++shown;
                    }
                }
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 9 && std::string( argv[1] ) == "--render-terrain16" ) {
            // Renders a map region through the pixel-exact 16-bit terrain pipeline:
            // <map.h4c> <level> <centerRow> <centerCol> <width> <height> <out.bmp>
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            try {
                std::string report;
                const engine4heroes::Image image = Game::renderTerrain16ForTesting( argv[2], std::atoi( argv[3] ), std::atoi( argv[4] ), std::atoi( argv[5] ),
                                                                                    std::atoi( argv[6] ), std::atoi( argv[7] ), report );
                if ( image.empty() || !writeBmp24( image, argv[8] ) ) {
                    std::cerr << "Render failed" << std::endl;
                    return EXIT_FAILURE;
                }
                std::cout << "Wrote " << argv[8] << " (" << image.width() << "x" << image.height() << "): " << report << std::endl;
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 2 && std::string( argv[1] ) == "--terrain-raster-self-test" ) {
            // Checks the 16-bit terrain rasteriser's building blocks against values measured
            // from, or read out of, heroes4.exe (see TerrainRaster::selfTest).
            std::vector<std::string> errors;
            if ( TerrainRaster::selfTest( errors ) ) {
                std::cout << "terrain raster self-test: all checks passed" << std::endl;
                return EXIT_SUCCESS;
            }
            for ( const std::string & error : errors )
                std::cerr << "FAIL: " << error << std::endl;
            return EXIT_FAILURE;
        }
        if ( argc == 5 && std::string( argv[1] ) == "--check-vertex-lights" ) {
            // Validates TerrainRaster::vertexLight against vertex data captured read-only from a
            // running heroes4.exe (6-byte records: u16 height, u16 light, u16 originalHeight).
            // Row boundaries are not in the capture, so each vertex must match one of the three
            // row positions (first / middle / last) using its neighbours in memory.
            std::ifstream input( argv[2], std::ios::binary );
            const std::vector<uint8_t> raw( ( std::istreambuf_iterator<char>( input ) ), std::istreambuf_iterator<char>() );
            const int32_t stride = std::atoi( argv[3] );
            const int32_t levels = std::atoi( argv[4] );
            if ( raw.size() < static_cast<size_t>( stride ) * static_cast<size_t>( levels ) * 6 ) {
                std::cerr << "Capture is smaller than stride * levels vertices" << std::endl;
                return EXIT_FAILURE;
            }
            const auto u16 = [&raw]( const size_t offset ) { return static_cast<int32_t>( raw[offset] | ( raw[offset + 1] << 8 ) ); };
            int64_t checked = 0;
            int64_t matched = 0;
            for ( int32_t level = 0; level < levels; ++level ) {
                for ( int32_t i = 1; i + 1 < stride; ++i ) {
                    const size_t k = static_cast<size_t>( level ) * stride + i;
                    const int32_t previous = u16( ( k - 1 ) * 6 );
                    const int32_t current = u16( k * 6 );
                    const int32_t next = u16( ( k + 1 ) * 6 );
                    const int32_t stored = u16( k * 6 + 2 );
                    ++checked;
                    if ( stored == TerrainRaster::vertexLight( previous, current, next ) || stored == TerrainRaster::vertexLight( -1, current, next )
                         || stored == TerrainRaster::vertexLight( previous, current, -1 ) )
                        ++matched;
                    else if ( checked - matched <= 10 )
                        std::cerr << "mismatch at vertex " << k << ": heights " << previous << "," << current << "," << next << " stored light " << stored
                                  << std::endl;
                }
            }
            std::cout << "vertex lights matched: " << matched << " / " << checked << std::endl;
            return matched == checked ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 4 && std::string( argv[1] ) == "--compare-vertices" ) {
            // End-to-end check of elevation parsing: lays the vertices parsed from a .h4c out in
            // heroes4.exe's in-memory order (level, then vertex row, then column) and compares
            // height and light against a read-only capture of the game's vertex array.
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                std::ifstream input( argv[3], std::ios::binary );
                const std::vector<uint8_t> raw( ( std::istreambuf_iterator<char>( input ) ), std::istreambuf_iterator<char>() );
                const auto u16 = [&raw]( const size_t offset ) { return static_cast<int32_t>( raw[offset] | ( raw[offset + 1] << 8 ) ); };
                const auto spans = H4Map::vertexRowSpans( map.dimension );
                size_t k = 0;
                int64_t heightMismatch = 0;
                int64_t lightMismatch = 0;
                for ( size_t level = 0; level < map.vertices.size(); ++level ) {
                    for ( int32_t x = 0; x < static_cast<int32_t>( spans.size() ); ++x ) {
                        for ( int32_t y = spans[static_cast<size_t>( x )].first; y < spans[static_cast<size_t>( x )].second; ++y, ++k ) {
                            if ( ( k + 1 ) * 6 > raw.size() ) {
                                std::cout << "capture ended at vertex " << k << std::endl;
                                return EXIT_FAILURE;
                            }
                            heightMismatch += map.vertices[level].height( x, y ) != u16( k * 6 ) ? 1 : 0;
                            lightMismatch += map.vertices[level].light( x, y ) != u16( k * 6 + 2 ) ? 1 : 0;
                        }
                    }
                }
                std::cout << "dimension " << map.dimension << ", levels " << static_cast<int>( map.numLevels ) << ", vertices " << k << " (capture holds "
                          << raw.size() / 6 << "): height mismatches " << heightMismatch << ", light mismatches " << lightMismatch << std::endl;
                return heightMismatch == 0 && lightMismatch == 0 && k * 6 == raw.size() ? EXIT_SUCCESS : EXIT_FAILURE;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 3 && std::string( argv[1] ) == "--sound-info" ) {
            // <resource.h4d>: the decoded sound's size and, when it is a WAV, its format and length.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> sound = File::getAudioStream( argv[2], Assets::getRawResource( argv[2] ) );
            std::cout << argv[2] << ": " << sound.size() << " bytes";
            if ( sound.size() > 44 && std::string( sound.begin(), sound.begin() + 4 ) == "RIFF" ) {
                const auto u32 = [&sound]( const size_t at ) { return static_cast<uint32_t>( sound[at] | ( sound[at + 1] << 8 ) | ( sound[at + 2] << 16 ) | ( static_cast<uint32_t>( sound[at + 3] ) << 24 ) ); };
                const uint32_t rate = u32( 24 ), byteRate = u32( 28 );
                std::cout << ", " << rate << " Hz, " << ( sound[22] | ( sound[23] << 8 ) ) << " ch, " << ( byteRate != 0 ? ( sound.size() - 44 ) * 1000 / byteRate : 0 ) << " ms";
            }
            std::cout << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--list-resources" ) {
            // Lists archive resource names containing a substring.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            for ( const std::string & name : Assets::listResources( argv[2] ) )
                std::cout << name << "\n";
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--list-combat-actions" ) {
            // Every combat_actor.*: its action groups, with the facings that have frames (frame count) - what each figure can play.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            for ( const std::string & name : Assets::listResources( "combat_actor." ) ) {
                const AdvActor::Model * actor = AdvActor::combatModel( name );
                if ( actor == nullptr )
                    continue;
                std::cout << name;
                for ( const AdvActor::ActionGroup & group : actor->groups ) {
                    int32_t facings = 0, frames = 0;
                    for ( int32_t facing = 0; facing < 8; ++facing )
                        if ( const AdvObject::Model * model = AdvActor::combatObjectModel( name, group.name, facing ); model != nullptr && model->frameCount() > 0 ) {
                            ++facings;
                            frames = std::max( frames, model->frameCount() );
                        }
                    std::cout << " " << group.name << ( facings == 0 ? ":-" : ":" + std::to_string( frames ) );
                }
                std::cout << "\n";
            }
            return EXIT_SUCCESS;
        }
        if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--dump-table" ) {
            // <resource> [substring]: a text table's rows (u32 row count; per row a u16 cell count and u16-length
            // cells), one per line with the cells tab-separated - only rows containing the substring when given.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> data = Assets::getRawResource( argv[2] );
            size_t at = 4;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            const uint32_t count = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
            for ( uint32_t row = 0; row < count && at < data.size(); ++row ) {
                const int columns = u16();
                std::string line;
                for ( int column = 0; column < columns; ++column ) {
                    const int length = u16();
                    if ( at + static_cast<size_t>( length ) > data.size() )
                        break;
                    line += ( column == 0 ? "" : "\t" ) + std::string( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                    at += static_cast<size_t>( length );
                }
                if ( argc == 3 || line.find( argv[3] ) != std::string::npos )
                    std::cout << line << "\n";
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 6 && std::string( argv[1] ) == "--compare-tiles" ) {
            // <map.h4c> <tiles.bin> <rows.bin> <stride>: compares the parsed tiles against a
            // read-only capture of heroes4.exe's tile array (68-byte records, first dword = tile
            // word; index = rowStart[x] + level*stride + y, rowStart = first dword of each 12-byte
            // row entry). Validates the layout via type/variant/road, then shows how the file's
            // stoneCode maps onto word bits 8-10 and scores the stone test.
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                const auto readAll = []( const char * path ) {
                    std::ifstream in( path, std::ios::binary );
                    return std::vector<uint8_t>( ( std::istreambuf_iterator<char>( in ) ), std::istreambuf_iterator<char>() );
                };
                const std::vector<uint8_t> tiles = readAll( argv[3] );
                const std::vector<uint8_t> rows = readAll( argv[4] );
                const int32_t stride = std::atoi( argv[5] );
                const auto u32 = []( const std::vector<uint8_t> & b, const size_t o ) {
                    return static_cast<uint32_t>( b[o] | ( b[o + 1] << 8 ) | ( b[o + 2] << 16 ) | ( static_cast<uint32_t>( b[o + 3] ) << 24 ) );
                };
                int64_t checked = 0;
                int64_t layoutOk = 0;
                int64_t stoneAgree = 0;
                int64_t skipped = 0;
                std::map<int, std::map<int, int>> stoneToBits;
                for ( size_t level = 0; level < map.levels.size(); ++level ) {
                    for ( const auto & [row, col] : H4Map::diamondOrder( map.dimension ) ) {
                        const int32_t x = row - 1;
                        const int32_t y = col - 1;
                        const auto & tile = map.levels[level].at( row, col );
                        if ( !tile.exists )
                            continue;
                        if ( x < 0 || static_cast<size_t>( x ) * 12 + 12 > rows.size() ) {
                            if ( ++skipped <= 6 )
                                std::cout << "  skipped (row table): x=" << x << " y=" << y << "\n";
                            continue;
                        }
                        const size_t k = static_cast<size_t>( static_cast<int64_t>( static_cast<int32_t>( u32( rows, static_cast<size_t>( x ) * 12 ) ) ) + static_cast<int64_t>( level ) * stride + y ); // rowStart is signed
                        const int32_t begin = static_cast<int32_t>( u32( rows, static_cast<size_t>( x ) * 12 + 4 ) );
                        const int32_t end = static_cast<int32_t>( u32( rows, static_cast<size_t>( x ) * 12 + 8 ) );
                        if ( y < begin || y >= end || ( k + 1 ) * 68 > tiles.size() ) {
                            if ( ++skipped <= 6 )
                                std::cout << "  skipped (outside the game row span " << begin << ".." << end << "): x=" << x << " y=" << y << "\n";
                            continue;
                        }
                        const uint32_t word = u32( tiles, k * 68 );
                        ++checked;
                        const bool layout = static_cast<int32_t>( word & 0x1F ) == ( tile.terrainCode & 0xFF )
                                            && static_cast<int32_t>( ( word >> 5 ) & 1 ) == ( ( tile.terrainCode >> 8 ) & 1 )
                                            && static_cast<int32_t>( ( word >> 6 ) & 3 ) == ( tile.roadCode & 3 );
                        layoutOk += layout ? 1 : 0;
                        ++stoneToBits[tile.stoneCode][static_cast<int>( ( word >> 8 ) & 7 )];
                        const bool gameStone = ( word & 0x300 ) != 0 && ( word & 0x400 ) == 0;
                        const bool ourStone = ( tile.stoneCode & 3 ) != 0 && ( tile.stoneCode & 0x100 ) == 0;
                        stoneAgree += gameStone == ourStone ? 1 : 0;
                    }
                }
                std::cout << "tiles compared " << checked << ", skipped " << skipped << ", layout (type/variant/road) matches " << layoutOk << "\n";
                for ( const auto & [stone, bits] : stoneToBits ) {
                    std::cout << "  file stoneCode " << stone << " -> game word bits 8-10:";
                    for ( const auto & [value, count] : bits )
                        std::cout << " " << value << "x" << count;
                    std::cout << "\n";
                }
                std::cout << "stone test agrees with the game on " << stoneAgree << " / " << checked << " tiles" << std::endl;
                return layoutOk == checked && stoneAgree == checked ? EXIT_SUCCESS : EXIT_FAILURE;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 3 && std::string( argv[1] ) == "--dump-roads" ) {
            // Summarises a map's road data and stone codes: the tile road types, and for road
            // boundary records the value range of each field, to pin down what they mean.
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                std::map<int, int> roadTypes;
                std::map<int, int> stoneCodes;
                std::map<int, int> codes;
                std::map<int, int> unk1Values;
                std::map<int, int> unk2Values;
                std::map<std::pair<int, int>, int> ownVsNeighbour;
                int64_t records = 0;
                for ( const auto & grid : map.levels ) {
                    for ( int32_t row = 0; row < grid.size(); ++row ) {
                        for ( int32_t col = 0; col < grid.size(); ++col ) {
                            const auto & tile = grid.at( row, col );
                            if ( !tile.exists )
                                continue;
                            ++roadTypes[tile.roadCode];
                            ++stoneCodes[tile.stoneCode];
                            for ( const auto & road : tile.roadBoundaries ) {
                                ++records;
                                ++codes[road.code];
                                ++unk1Values[road.unk1];
                                ++unk2Values[road.unk2];
                                ++ownVsNeighbour[{ tile.roadCode, road.code }];
                            }
                        }
                    }
                }
                const auto print = []( const char * label, const auto & histogram ) {
                    std::cout << label << ":";
                    for ( const auto & [value, count] : histogram )
                        std::cout << " " << value << "x" << count;
                    std::cout << "\n";
                };
                print( "tile roadCode", roadTypes );
                print( "tile stoneCode", stoneCodes );
                std::cout << "road boundary records: " << records << "\n";
                print( "  code", codes );
                print( "  unk1", unk1Values );
                print( "  unk2", unk2Values );
                std::cout << "  (own roadCode, neighbour code):";
                for ( const auto & [pair, count] : ownVsNeighbour )
                    std::cout << " (" << pair.first << "," << pair.second << ")x" << count;
                std::cout << std::endl;
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 10 && std::string( argv[1] ) == "--render-terrain16-at" ) {
            // --render-terrain16 with the object animation clock set: ... <timeMs> <out.bmp>
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            try {
                std::string report;
                const engine4heroes::Image image = Game::renderTerrain16ForTesting( argv[2], std::atoi( argv[3] ), std::atoi( argv[4] ), std::atoi( argv[5] ),
                                                                                    std::atoi( argv[6] ), std::atoi( argv[7] ), report,
                                                                                    static_cast<uint32_t>( std::strtoul( argv[8], nullptr, 10 ) ) );
                if ( image.empty() || !writeBmp24( image, argv[9] ) ) {
                    std::cerr << "Render failed" << std::endl;
                    return EXIT_FAILURE;
                }
                std::cout << "Wrote " << argv[9] << ": " << report << std::endl;
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 4 && std::string( argv[1] ) == "--frame-info" ) {
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            Game::printFrameInfo( std::atoi( argv[2] ), std::atoi( argv[3] ) );
            return EXIT_SUCCESS;
        }
        if ( ( argc == 8 || argc == 10 ) && std::string( argv[1] ) == "--battlefield-shot" ) {
            // <map.h4c> <level> <row> <col> <seed> <out.bmp> [<width> <height>]: the battlefield of a
            // battle on that tile (TileGrid row / column, one-based), 1180x1024 or shrunk to the size
            // given (692 600 / 885 768: the 800 / 1024 screens' battle_scene). COMBAT.md 8.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
            Battlefield::Site site;
            site.map = &map;
            site.level = std::atoi( argv[3] );
            site.x = std::atoi( argv[4] ) - 1;
            site.y = std::atoi( argv[5] ) - 1;
            // <row> "b<type>" / "r<type>": the first tile of that terrain with another land terrain
            // (b) or water / a river (r) next to it, scanning from the top.
            if ( argv[4][0] == 'b' || argv[4][0] == 'r' ) {
                const int32_t wanted = std::atoi( argv[4] + 1 );
                const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( site.level )];
                bool found = false;
                for ( int32_t row = 2; row + 2 < grid.size() && !found; ++row )
                    for ( int32_t col = 2; col + 2 < grid.size() && !found; ++col ) {
                        const H4Map::Tile & tile = grid.at( row, col );
                        if ( !tile.exists || ( tile.terrainCode & 0x1F ) != wanted )
                            continue;
                        for ( const auto & [dr, dc] : TerrainTransitionBuilder::directions ) {
                            const H4Map::Tile & next = grid.at( row + dr, col + dc );
                            const int32_t type = next.terrainCode & 0x1F;
                            const bool water = type == 0 || type == 9 || type == 11;
                            if ( next.exists && type != wanted && ( argv[4][0] == 'r' ? water : !water ) ) {
                                site.x = row - 1;
                                site.y = col - 1;
                                // r: only where the field gets its river.
                                found = argv[4][0] != 'r' || Battlefield::generate( site, 1 ).river;
                                break;
                            }
                        }
                    }
                std::cout << ( found ? "site " + std::to_string( site.x + 1 ) + "," + std::to_string( site.y + 1 ) : std::string( "no such tile" ) ) << std::endl;
            }
            const Battlefield::Field field = Battlefield::generate( site, static_cast<uint32_t>( std::strtoul( argv[6], nullptr, 10 ) ) );
            std::cout << "tile terrain " << ( map.levels[static_cast<size_t>( site.level )].at( site.x + 1, site.y + 1 ).terrainCode & 0x1F ) << ( field.river ? ", river" : "" )
                      << ", shift " << field.shiftX << "," << field.shiftY << ":";
            for ( size_t type = 0; type < field.cells.size(); ++type )
                if ( field.cells[type] > 0 )
                    std::cout << " " << field.cells[type] << "x" << type;
            std::cout << std::endl;
            TerrainRaster::Surface surface = Battlefield::render( field );
            const CombatObstacles::Placement obstacles = CombatObstacles::place( field, static_cast<uint32_t>( std::strtoul( argv[6], nullptr, 10 ) ) );
            const int32_t missing = CombatObstacles::draw( surface, field, obstacles.obstacles );
            std::cout << "obstacles " << obstacles.obstacles.size() << " of " << obstacles.placed << " placed, " << obstacles.clearedForPassage << " cleared in " << obstacles.passages
                      << " passages, " << missing << " models missing:";
            for ( const CombatObstacles::Obstacle & o : obstacles.obstacles )
                std::cout << " " << o.row << "," << o.col << ":" << o.type;
            std::cout << std::endl;
            if ( argc == 10 ) {
                TerrainRaster::Surface shrunk;
                shrunk.resize( std::atoi( argv[8] ), std::atoi( argv[9] ) );
                Battlefield::downscale( surface, shrunk );
                surface = std::move( shrunk );
            }
            engine4heroes::Image image( surface.width, surface.height );
            for ( size_t i = 0; i < surface.pixels.size(); ++i )
                image.image()[i] = TerrainRaster::rgb565ToImagePixel( surface.pixels[i] );
            return engine4heroes::save( image, argv[7] ) ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--check-transitions" ) {
            // The ported transition calculator (TerrainTransitionBuilder, heroes4.exe FUN_008C1E90)
            // against the boundary records the map editor saved: per tile whose eight neighbours
            // all exist, the same (terrain, descriptor) list in the same order, and every saved
            // category inside the window the chooser rolls in (COMBAT.md 8d).
            const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
            int32_t tiles = 0, exact = 0, categoriesOutside = 0, shown = 0;
            for ( size_t level = 0; level < map.levels.size(); ++level ) {
                const H4Map::TileGrid & grid = map.levels[level];
                for ( int32_t row = 1; row + 1 < grid.size(); ++row ) {
                    for ( int32_t col = 1; col + 1 < grid.size(); ++col ) {
                        const H4Map::Tile & tile = grid.at( row, col );
                        if ( !tile.exists )
                            continue;
                        const auto cell = []( const H4Map::Tile & t ) { return TerrainTransitionBuilder::Cell{ t.terrainCode & 0xFF, ( t.terrainCode >> 8 ) & 1 }; };
                        std::array<TerrainTransitionBuilder::Cell, 8> neighbours;
                        bool complete = true;
                        for ( size_t d = 0; d < 8; ++d ) {
                            const H4Map::Tile & n = grid.at( row + TerrainTransitionBuilder::directions[d].first, col + TerrainTransitionBuilder::directions[d].second );
                            complete = complete && n.exists;
                            neighbours[d] = cell( n );
                        }
                        if ( !complete )
                            continue;
                        ++tiles;
                        const std::vector<H4Map::Boundary> built = TerrainTransitionBuilder::build( cell( tile ), neighbours, []() { return 0; } );
                        bool same = built.size() == tile.boundaries.size();
                        for ( size_t i = 0; same && i < built.size(); ++i )
                            same = built[i].code == tile.boundaries[i].code && built[i].direction == tile.boundaries[i].direction;
                        for ( const H4Map::Boundary & saved : tile.boundaries ) {
                            const int32_t base = TerrainTransitionBuilder::categoryBase( cell( tile ), { saved.code & 0xFF, ( saved.code >> 8 ) & 1 } );
                            if ( saved.variation < base || saved.variation >= base + 5 )
                                ++categoriesOutside;
                        }
                        if ( same ) {
                            ++exact;
                            continue;
                        }
                        if ( shown++ < 12 ) {
                            std::cout << "tile " << level << ":" << row << "," << col << " own " << tile.terrainCode << " neighbours";
                            for ( const auto & n : neighbours )
                                std::cout << " " << ( n.type | n.variant << 8 );
                            std::cout << "\n  saved:";
                            for ( const H4Map::Boundary & b : tile.boundaries )
                                std::cout << " " << b.code << "/" << static_cast<int>( b.direction );
                            std::cout << "\n  built:";
                            for ( const H4Map::Boundary & b : built )
                                std::cout << " " << b.code << "/" << static_cast<int>( b.direction );
                            std::cout << std::endl;
                        }
                    }
                }
            }
            std::cout << exact << " of " << tiles << " tiles match; " << categoriesOutside << " saved categories outside their window" << std::endl;
            return tiles > 0 && exact == tiles ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--check-terrain-cache" ) {
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            return Game::checkTerrainCache( argv[2], 1280, 900 ) ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--bench-objects" ) {
            // Average time of one object pass (what the adventure map runs per animation change)
            // over a 1280x900 view at the map centre.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
            TerrainRenderer::Camera camera = TerrainRenderer::defaultCamera( map.dimension );
            camera.viewLeft = TerrainRenderer::tileTopX( camera, map.dimension, map.dimension / 2, map.dimension / 2 ) - 640;
            camera.viewTop = TerrainRenderer::tileTopY( camera, map.dimension, map.dimension / 2, map.dimension / 2 ) - 450;
            TerrainRaster::Surface surface;
            surface.resize( 1280, 900 );
            const ObjectRenderer::Scene scene = ObjectRenderer::prepare( map, 0 );
            constexpr int iterations = 50;
            const auto start = std::chrono::steady_clock::now();
            for ( int i = 0; i < iterations; ++i )
                ObjectRenderer::render( surface, scene, camera, static_cast<uint32_t>( i * 20 ) );
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - start ).count() / iterations;
            std::cout << "object pass: " << ms << " ms average over " << iterations << " frames" << std::endl;

            // Full terrain render of the same view (what every camera move currently costs).
            Game::benchTerrainRender( argv[2], camera, 1280, 900 );
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--dump-animation" ) {
            // Frame table of one adv_object resource, as FUN_007492B0 builds it.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            AdvObject::Model model;
            std::string error;
            if ( !AdvObject::parse( Assets::getRawResource( argv[2] ), model, error ) ) {
                std::cerr << "Parse failed: " << error << std::endl;
                return EXIT_FAILURE;
            }
            std::cout << "speed " << static_cast<int>( model.animationSpeed ) << " fps, frames " << model.frameCount() << ", cycle " << model.cycleLength()
                      << " ms, base_frame " << model.baseFrame << ", base_shadow " << model.baseShadow << ", background " << model.isBackground << ", bounds "
                      << model.boundsLeft << "," << model.boundsTop << ".." << model.boundsRight << "," << model.boundsBottom << ", offset " << model.offsetX << ","
                      << model.offsetY << "\n";
            for ( int32_t f = 0; f < model.frameCount(); ++f )
                std::cout << "  frame " << f << ": image " << model.frameImages[static_cast<size_t>( f )] << ", shadow "
                          << model.shadowImages[static_cast<size_t>( f )] << "\n";
            std::cout << "frame at t=0..2000 step 100 (offset 0):";
            for ( uint32_t t = 0; t <= 2000; t += 100 )
                std::cout << " " << model.frameAt( t, 0 );
            std::cout << std::endl;
            return EXIT_SUCCESS;
        }
        if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--dump-layers" ) {
            // <resource.h4d> [<out dir>]: each layer's name, size and offset, in file order; with a
            // directory, each layer is also saved there as <index>.bmp.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> data = Assets::getRawResource( argv[2] );
            std::vector<std::string> names;
            const std::vector<engine4heroes::Sprite> images = data.empty() ? std::vector<engine4heroes::Sprite>{} : File::getImages( argv[2], data, &names );
            for ( size_t i = 0; i < images.size(); ++i ) {
                std::cout << ( i < names.size() ? names[i] : std::string( "?" ) ) << "\t" << images[i].width() << "x" << images[i].height() << "\tat "
                          << images[i].x() << "," << images[i].y() << "\n";
                if ( argc == 4 && !images[i].empty() )
                    engine4heroes::save( images[i], std::string( argv[3] ) + "/" + std::to_string( i ) + ".bmp" );
            }
            std::cout << images.size() << " layers" << std::endl;
            return data.empty() ? EXIT_FAILURE : EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--dump-table" ) {
            // <table.name.h4d>: u32 row count, then per row a u16 column count and that many
            // u16-length strings. Prints one row a line, the cells tab-separated.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> data = Assets::getRawResource( argv[2] );
            size_t at = 4;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            const uint32_t rows = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
            for ( uint32_t row = 0; row < rows && at < data.size(); ++row ) {
                const int columns = u16();
                std::cout << row;
                for ( int column = 0; column < columns; ++column ) {
                    const int length = u16();
                    if ( at + static_cast<size_t>( length ) > data.size() )
                        break;
                    std::cout << "\t" << std::string( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                    at += static_cast<size_t>( length );
                }
                std::cout << "\n";
            }
            std::cout << rows << " rows" << std::endl;
            return data.empty() ? EXIT_FAILURE : EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--dump-flag" ) {
            // <colour 0-6>: the owner flag model as the renderer gets it (AdvActor::flagModel) -
            // its frame table, speed and a checksum per image, to see that it really animates.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const AdvObject::Model * flag = AdvActor::flagModel( static_cast<uint8_t>( std::atoi( argv[2] ) ) );
            if ( flag == nullptr ) {
                std::cerr << "No flag model." << std::endl;
                return EXIT_FAILURE;
            }
            std::cout << "speed " << static_cast<int>( flag->animationSpeed ) << " fps, frames " << flag->frameCount() << ", cycle " << flag->cycleLength() << " ms, images "
                      << flag->images.size() << "\n";
            for ( size_t i = 0; i < flag->images.size(); ++i ) {
                const AdvObject::Image & image = flag->images[i];
                uint32_t hash = 2166136261u;
                for ( const uint16_t c : image.color )
                    hash = ( hash ^ c ) * 16777619u;
                std::cout << "  image " << i << ": " << image.width << "x" << image.height << " at " << image.left << "," << image.top << " hash " << std::hex << hash
                          << std::dec << "\n";
            }
            std::cout << "frame at t=0..2000 step 100:";
            for ( uint32_t t = 0; t <= 2000; t += 100 )
                std::cout << " " << flag->frameAt( t, 0 );
            std::cout << std::endl;
            // The images side by side, 4x, as flag-frames.bmp (magenta where clear).
            constexpr int32_t zoom = 4;
            int32_t w = 0, h = 0;
            for ( const AdvObject::Image & image : flag->images ) {
                w += ( image.width + 2 ) * zoom;
                h = std::max( h, image.height * zoom );
            }
            engine4heroes::Image strip( w, h );
            strip.fill( 0xFFFF00FFu );
            int32_t x0 = 0;
            for ( const AdvObject::Image & image : flag->images ) {
                for ( int32_t y = 0; y < image.height * zoom; ++y )
                    for ( int32_t x = 0; x < image.width * zoom; ++x ) {
                        const size_t i = static_cast<size_t>( y / zoom ) * static_cast<size_t>( image.width ) + static_cast<size_t>( x / zoom );
                        if ( image.alpha[i] == 0 )
                            continue;
                        const uint16_t c = image.color[i];
                        const uint32_t r = ( ( c >> 11 ) & 0x1F ) * 255 / 31, g = ( ( c >> 5 ) & 0x3F ) * 255 / 63, b = ( c & 0x1F ) * 255 / 31;
                        strip.image()[static_cast<size_t>( y ) * static_cast<size_t>( w ) + static_cast<size_t>( x0 + x )] = 0xFF000000u | ( b << 16 ) | ( g << 8 ) | r;
                    }
                x0 += ( image.width + 2 ) * zoom;
            }
            engine4heroes::save( strip, "flag-frames.bmp" );
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--find-placeholder-art" ) {
            // <resource substring>: every matching adv_object whose art is mostly one flat colour
            // over a large area - how the "DELETE ME NOW!!!" placeholder objects in the archive
            // were found (ADVENTURE_MAP.md 39i).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            for ( const std::string & name : Assets::listResources( argv[2] ) ) {
                const AdvObject::Model * model = AdvObject::model( name );
                if ( model == nullptr || model->images.empty() )
                    continue;
                for ( const AdvObject::Image & image : model->images ) {
                    if ( image.name.rfind( "shadow", 0 ) == 0 || image.width < 64 || image.height < 64 )
                        continue;
                    std::map<uint16_t, int32_t> histogram;
                    int32_t opaque = 0;
                    for ( size_t i = 0; i < image.alpha.size(); ++i ) {
                        if ( image.alpha[i] == 0 )
                            continue;
                        ++opaque;
                        ++histogram[image.color[i]];
                    }
                    if ( opaque < 4000 )
                        continue;
                    // The placeholder art is flat magenta with yellow lettering - colours no
                    // landscape object uses. Count both, in RGB565.
                    int32_t magenta = 0, yellow = 0;
                    for ( size_t i = 0; i < image.alpha.size(); ++i ) {
                        if ( image.alpha[i] == 0 )
                            continue;
                        const uint16_t colour = image.color[i];
                        const int32_t red = ( ( colour >> 11 ) & 0x1F ) * 255 / 31;
                        const int32_t green = ( ( colour >> 5 ) & 0x3F ) * 255 / 63;
                        const int32_t blue = ( colour & 0x1F ) * 255 / 31;
                        if ( red > 100 && green < 70 && blue > 40 && blue < 150 )
                            ++magenta;
                        else if ( red > 200 && green > 170 && blue < 90 )
                            ++yellow;
                    }
                    if ( magenta * 100 / opaque >= 25 && yellow * 100 / opaque >= 2 ) {
                        std::cout << name << ": image \"" << image.name << "\" " << image.width << "x" << image.height << ", " << magenta * 100 / opaque
                                  << "% magenta, " << yellow * 100 / opaque << "% yellow" << std::endl;
                        break;
                    }
                }
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--list-footprints" ) {
            // <resource substring>: every matching adv_object resource with its footprint and
            // major/minor type - how the dwelling table's sizes were established (SKILLS.md 6e).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            for ( const std::string & name : Assets::listResources( argv[2] ) ) {
                const AdvObject::Model * model = AdvObject::model( name );
                if ( model == nullptr ) {
                    std::cout << name << ": no model" << std::endl;
                    continue;
                }
                std::cout << model->footprintHeight << "x" << model->footprintWidth << " " << model->majorType << "/" << model->minorType << "  " << name;
                // The blocked cells (dx,dy) and the entrances (outside -> inside), ADVENTURE_MAP.md 43j/43v.
                std::cout << "  blocked:";
                for ( int32_t dx = 0; dx < model->footprintHeight; ++dx )
                    for ( int32_t dy = 0; dy < model->footprintWidth; ++dy )
                        if ( model->blocksCell( dx, dy ) )
                            std::cout << " " << dx << "," << dy;
                std::cout << "  entrances:";
                for ( const AdvObject::Model::Entrance & e : model->entrances() )
                    std::cout << " " << e.outsideDx << "," << e.outsideDy << "->" << e.insideDx << "," << e.insideDy;
                std::cout << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 4 && std::string( argv[1] ) == "--survey-random" ) {
            // <maps dir> <games>: resolves every .h4c there with <games> different game seeds and
            // tallies what the random placeholders became - each rolled creature (split by the map's
            // expansion) and each rolled artifact - to check the rolls against heroes4.exe's rules
            // (SKILLS.md 6g) over thousands of samples rather than one map.
            const int32_t games = std::atoi( argv[3] );
            std::map<std::string, int32_t> creatures, artifacts;
            int32_t maps = 0, stacks = 0, mixed = 0;
            for ( const auto & entry : std::filesystem::recursive_directory_iterator( argv[2] ) ) {
                if ( entry.path().extension() != ".h4c" )
                    continue;
                for ( int32_t game = 0; game < games; ++game ) {
                    try {
                        const H4Map::MapData map = H4Map::parseFullMap( entry.path(), static_cast<uint32_t>( game ) * 2654435761u + 12345u );
                        if ( game == 0 )
                            ++maps;
                        // The rolled stacks are the ones the resolution appended after the placed ones.
                        const size_t firstRolled = [&]() {
                            size_t rolled = 0;
                            for ( const H4Map::PlacedObject & object : map.objects )
                                if ( object.resolvedFromRandom && ( object.majorType.rfind( "random_monster", 0 ) == 0 || object.majorType == "random_random_monster" ) )
                                    ++rolled;
                            return map.armies.size() >= rolled ? map.armies.size() - rolled : 0;
                        }();
                        for ( size_t i = firstRolled; i < map.armies.size(); ++i ) {
                            const H4Map::ArmyStack & army = map.armies[i];
                            ++stacks;
                            if ( army.creatures.size() > 1 )
                                ++mixed;
                            const H4Map::Tile & tile = map.levels[static_cast<size_t>( army.level )].at( army.row, army.col );
                            const char * ground = ( tile.terrainCode & 0xFF ) == 0 ? "water" : "land";
                            for ( const auto & [id, count] : army.creatures ) {
                                (void)count;
                                ++creatures["exp" + std::to_string( map.expansion ) + " " + ground + " " + AdvActor::creatureKeyword( id )];
                            }
                        }
                        for ( const H4Map::PlacedObject & object : map.objects )
                            if ( object.resolvedFromRandom && object.majorType == "artifact" )
                                ++artifacts[object.name];
                    }
                    catch ( const std::exception & ) {
                        break;
                    }
                }
            }
            std::cout << maps << " maps x " << games << " games: " << stacks << " rolled stacks, " << mixed << " with a second creature" << std::endl;
            for ( const auto & [name, count] : creatures )
                std::cout << "  creature " << name << " x" << count << std::endl;
            for ( const auto & [name, count] : artifacts )
                std::cout << "  artifact " << name << " x" << count << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--check-random-tables" ) {
            // Every name a random placeholder can roll - artifact, material pile, town - must have
            // art in the archive, or the roll produces an object that draws as nothing. Prints one
            // line per name that does not resolve, then a count.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            int32_t checked = 0, missing = 0, placeholder = 0, unpresentable = 0;
            for ( const std::string & name : H4Map::randomRollNames() ) {
                ++checked;
                const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( name ) );
                if ( model == nullptr ) {
                    std::cout << "  no model: \"" << name << "\" -> " << AdvObject::resourceName( name ) << std::endl;
                    ++missing;
                    continue;
                }
                // A model that loads is not enough: some objects in the archive are cut content
                // whose art is the magenta "DELETE ME NOW!!!" placeholder, and rolling one puts a
                // five-tile magenta box on the map (ADVENTURE_MAP.md 39i).
                if ( isPlaceholderArt( *model ) ) {
                    std::cout << "  PLACEHOLDER ART: \"" << name << "\" -> " << AdvObject::resourceName( name ) << std::endl;
                    ++placeholder;
                }
                // An artifact a treasure object can hold is shown in its message by name and icon.
                if ( name.rfind( "artifacts.", 0 ) == 0 ) {
                    const std::string problem = Game::artifactPresentationProblem( name );
                    if ( !problem.empty() ) {
                        std::cout << "  " << problem << ": \"" << name << "\"" << std::endl;
                        ++unpresentable;
                    }
                }
            }
            std::cout << checked << " rollable names, " << missing << " without a model, " << placeholder << " with placeholder art, " << unpresentable
                      << " artifacts without a table name or icon." << std::endl;
            return missing == 0 && placeholder == 0 && unpresentable == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 4 && std::string( argv[1] ) == "--shot-creature-preview" ) {
            // <creature keyword> <out.bmp>: the 171x171 recruit box with the animated figures as built.
            if ( !Assets::initializeResources() )
                return EXIT_FAILURE;
            return Game::shotCreaturePreview( argv[2], argv[3] ) ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 4 && std::string( argv[1] ) == "--find-text" ) {
            // <resource> <text>: every row of a text table (u32 row count, then per row a u16 cell count and
            // u16-length cells - strings.text.h4d, table.*.h4d) with a cell containing the text, any case.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> data = Assets::getRawResource( argv[2] );
            std::string needle = argv[3];
            std::transform( needle.begin(), needle.end(), needle.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            size_t at = 4;
            const auto u16 = [&data, &at]() {
                if ( at + 2 > data.size() )
                    return 0;
                const int value = data[at] | ( data[at + 1] << 8 );
                at += 2;
                return value;
            };
            const uint32_t count = data.size() >= 4 ? ( data[0] | ( data[1] << 8 ) | ( data[2] << 16 ) | ( static_cast<uint32_t>( data[3] ) << 24 ) ) : 0;
            for ( uint32_t row = 0; row < count && at < data.size(); ++row ) {
                const int columns = u16();
                std::vector<std::string> cells;
                for ( int column = 0; column < columns; ++column ) {
                    const int length = u16();
                    if ( at + static_cast<size_t>( length ) > data.size() )
                        break;
                    cells.emplace_back( reinterpret_cast<const char *>( data.data() + at ), static_cast<size_t>( length ) );
                    at += static_cast<size_t>( length );
                }
                std::string joined;
                for ( const std::string & cell : cells )
                    joined += ( joined.empty() ? "" : " | " ) + cell;
                std::string lower = joined;
                std::transform( lower.begin(), lower.end(), lower.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                if ( lower.find( needle ) != std::string::npos )
                    std::cout << row << ": " << joined << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--building-help" ) {
            // Every faction's buildings from 0x1B on (the special ones) with their help text (table.buildings).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            for ( int32_t faction = 0; faction < 6; ++faction )
                for ( int32_t b = 0; b < Game::Town::BUILDING_COUNT; ++b )
                    if ( const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, b ); info != nullptr && Game::Town::factionHas( faction, b ) )
                        std::cout << faction << " 0x" << std::hex << b << std::dec << " " << info->name << ": " << info->help << std::endl;
            // The visit texts of the once-per-hero buildings (heroes4.exe FUN_00894EF0: "<prefix>one_hero" /
            // "<prefix>several_heroes" in strings.text).
            for ( const char * prefix : { "battle_academy.", "training_grounds.", "arena_of_honor.", "sacred_grove." } )
                for ( const char * which : { "one_hero", "several_heroes" } )
                    std::cout << prefix << which << ": " << Game::Town::stringsText( std::string( prefix ) + which ) << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--dwelling-growth" ) {
            // Every creature's weekly growth and what an owned map dwelling of it adds in each of four weeks
            // (Game::Town::dwellingNewDay: FUN_0043CDB0, `growth` fourteenths a day), counted in whole creatures.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            for ( int32_t id = 0; id < 256; ++id ) {
                const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( id );
                if ( creature == nullptr )
                    continue;
                H4Map::PlacedObject dwelling;
                dwelling.dwellingPopulation = 0;
                std::cout << creature->name << ": growth " << creature->growth << ", weeks:";
                int32_t before = 0;
                for ( int32_t week = 0; week < 4; ++week ) {
                    for ( int32_t day = 0; day < 7; ++day )
                        dwelling.dwellingPopulation += creature->growth;
                    std::cout << " +" << dwelling.dwellingPopulation / 14 - before;
                    before = dwelling.dwellingPopulation / 14;
                }
                std::cout << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--check-creature-previews" ) {
            // Every creature id: does the animated preview (the army screen, the recruit and castle
            // windows, the split dialog - CreaturePreview) find its combat figure, and does that have
            // the SW sequences it measures and plays (walk, else base_frame, else wait; then wait)?
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            int32_t good = 0, bad = 0;
            for ( int32_t id = 0; id <= 83; ++id ) {
                const std::string keyword = AdvActor::creatureKeyword( id );
                if ( keyword.empty() || AdvActor::creatureResource( id ).empty() )
                    continue;
                const std::string resource = AdvActor::creatureCombatResource( id );
                const AdvActor::Model * model = resource.empty() ? nullptr : AdvActor::combatModel( resource );
                std::string problem;
                if ( resource.empty() )
                    problem = "no combat_actor resource";
                else if ( model == nullptr )
                    problem = "combat_actor does not parse";
                else {
                    const auto sw = [&]( const char * group ) -> const AdvActor::Sequence * {
                        const AdvActor::ActionGroup * found = model->group( group );
                        return found == nullptr || found->facings[AdvActor::SW].empty() ? nullptr : AdvActor::sequence( found->facings[AdvActor::SW] );
                    };
                    if ( sw( "walk" ) == nullptr && sw( "base_frame" ) == nullptr && sw( "wait" ) == nullptr )
                        problem = "no walk / base_frame / wait sequence facing SW";
                    else if ( sw( "wait" ) == nullptr )
                        problem = "no wait sequence facing SW (still picture only)";
                }
                if ( problem.empty() )
                    ++good;
                else {
                    ++bad;
                    std::cout << "  id " << id << " \"" << keyword << "\" (" << ( resource.empty() ? "-" : resource ) << "): " << problem << std::endl;
                }
            }
            std::cout << "creature previews: " << good << " fine, " << bad << " with problems" << std::endl;
            return bad == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--check-actors" ) {
            // Every creature id the .h4c can hold: does it resolve to an adv_actor, does its idle
            // group have all eight facings, and do the frames decode? One line per problem, then
            // a summary - so a missing or mis-anchored creature is found without a test map.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            int32_t resolved = 0, noArt = 0, broken = 0;
            std::map<std::pair<int32_t, int32_t>, int32_t> origins; // (offsetX, offsetY) -> count
            for ( int32_t id = 0; id <= 83; ++id ) {
                const std::string keyword = AdvActor::creatureKeyword( id );
                if ( keyword.empty() )
                    continue;
                const std::string resource = AdvActor::creatureResource( id );
                // A random monster may only roll a creature the table gives a strength to; that set
                // must be exactly the set with art, or a roll can land on a creature we cannot draw.
                const bool rollable = AdvActor::creatureStrength( id ) > 0;
                if ( resource.empty() != !rollable )
                    std::cout << "  MISMATCH: id " << id << " \"" << keyword << "\" art=" << ( resource.empty() ? "no" : "yes" )
                              << " strength=" << AdvActor::creatureStrength( id ) << " level=" << AdvActor::creatureLevel( id ) << std::endl;
                if ( resource.empty() ) {
                    std::cout << "  no art: id " << id << " \"" << keyword << "\"" << std::endl;
                    ++noArt;
                    continue;
                }
                const AdvActor::Model * actor = AdvActor::model( resource );
                const AdvActor::ActionGroup * idle = actor != nullptr ? actor->idleGroup() : nullptr;
                if ( idle == nullptr ) {
                    std::cout << "  BROKEN: id " << id << " \"" << keyword << "\" has no action group" << std::endl;
                    ++broken;
                    continue;
                }
                int32_t facingsWithFrames = 0;
                for ( int32_t facing = 0; facing < AdvActor::FacingCount; ++facing ) {
                    const AdvActor::Sequence * seq = AdvActor::sequence( idle->facings[static_cast<size_t>( facing )] );
                    if ( seq == nullptr || seq->frames.empty() )
                        continue;
                    ++facingsWithFrames;
                    ++origins[{ seq->offsetX, seq->offsetY }];
                }
                if ( facingsWithFrames == 0 ) {
                    std::cout << "  BROKEN: id " << id << " \"" << keyword << "\" group \"" << idle->name << "\" has no frames" << std::endl;
                    ++broken;
                    continue;
                }
                if ( facingsWithFrames != AdvActor::FacingCount )
                    std::cout << "  partial: id " << id << " \"" << keyword << "\" only " << facingsWithFrames << "/8 facings" << std::endl;
                if ( AdvActor::objectModel( resource, {}, AdvActor::S ) == nullptr )
                    std::cout << "  no S model: id " << id << " \"" << keyword << "\"" << std::endl;
                ++resolved;
            }
            std::cout << "creatures: " << resolved << " drawable, " << noArt << " without art, " << broken << " broken" << std::endl;

            // Heroes whose portrait carries a custom model (ADVENTURE_MAP.md 43s): the class passed
            // is one that has art, so an unresolved custom model shows up as the class actor.
            int32_t customHeroes = 0, customBroken = 0;
            for ( int32_t portrait = 0; !AdvActor::portraitKeyword( portrait ).empty(); ++portrait ) {
                const std::string resource = AdvActor::heroResource( 0, 1, portrait );
                if ( resource == AdvActor::heroResource( 0, 1, -1 ) )
                    continue;
                ++customHeroes;
                const AdvObject::Model * standing = AdvActor::objectModel( resource, {}, AdvActor::S );
                std::cout << "  hero portrait " << portrait << " \"" << AdvActor::portraitKeyword( portrait ) << "\" -> " << resource
                          << ( standing != nullptr ? "" : "  BROKEN (no S model)" ) << std::endl;
                if ( standing == nullptr )
                    ++customBroken;
            }
            std::cout << "custom hero models: " << customHeroes << ", " << customBroken << " broken" << std::endl;
            std::cout << "sequence origins seen:";
            for ( const auto & [origin, count] : origins )
                std::cout << " (" << origin.first << "," << origin.second << ")x" << count;
            std::cout << std::endl;
            return EXIT_SUCCESS;
        }
        if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--dump-actor" ) {
            // <adv_actor.NAME.h4d> [<dir>]: the actor's action groups, their frame rates and the
            // eight facings' sequence resources, with each sequence's frame count. With a
            // directory, saves the idle group's frames as <dir>/<facing>_<frame>.png.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const AdvActor::Model * actor = AdvActor::model( argv[2] );
            if ( actor == nullptr ) {
                AdvActor::Model probe;
                std::string why;
                AdvActor::parse( Assets::getRawResource( argv[2] ), probe, why );
                std::cerr << "Not an adventure actor, or malformed: " << argv[2] << " (" << why << ")" << std::endl;
                return EXIT_FAILURE;
            }
            static constexpr std::array<const char *, AdvActor::FacingCount> facingNames{ "ne", "e", "se", "s", "sw", "w", "nw", "n" };
            std::cout << argv[2] << ": type " << actor->fileType << ", format " << static_cast<int>( actor->fileFormat ) << ", headers " << actor->header1 << "/"
                      << actor->header2 << "/" << actor->header3 << ", " << actor->groups.size() << " action groups, drawOffset " << actor->drawOffsetX << ","
                      << actor->drawOffsetY << ", second " << actor->secondPointX << "," << actor->secondPointY << ", trailing " << actor->trailingBytes << std::endl;
            for ( const AdvActor::ActionGroup & group : actor->groups ) {
                std::cout << "  " << group.name << " @ " << group.fps << " fps" << std::endl;
                for ( int32_t i = 0; i < AdvActor::FacingCount; ++i ) {
                    const std::string & name = group.facings[static_cast<size_t>( i )];
                    if ( name.empty() ) {
                        std::cout << "    " << facingNames[static_cast<size_t>( i )] << ": (mirrored)" << std::endl;
                        continue;
                    }
                    const AdvActor::Sequence * seq = AdvActor::sequence( name );
                    std::cout << "    " << facingNames[static_cast<size_t>( i )] << ": " << name << " -> "
                              << ( seq != nullptr ? std::to_string( seq->frames.size() ) + " frames" : std::string( "MISSING" ) );
                    if ( seq != nullptr && !seq->frames.empty() ) {
                        const engine4heroes::Sprite & first = seq->frames.front();
                        std::cout << ", first " << first.width() << "x" << first.height() << " at " << first.x() << "," << first.y() << ", origin " << seq->offsetX << "," << seq->offsetY;
                    }
                    std::cout << std::endl;
                }
            }
            // Every group as the adventure map asks for it: the drawable model per action and
            // facing, which is what a walking hero switches between.
            for ( const AdvActor::ActionGroup & group : actor->groups ) {
                std::cout << "  drawable " << group.name << ":";
                for ( int32_t i = 0; i < AdvActor::FacingCount; ++i ) {
                    const AdvObject::Model * drawable = AdvActor::objectModel( argv[2], group.name, i );
                    std::cout << " " << facingNames[static_cast<size_t>( i )] << "="
                              << ( drawable == nullptr ? std::string( "-" ) : std::to_string( drawable->frameCount() ) );
                }
                std::cout << std::endl;
            }
            // The drawable model of the idle group facing S: how many frames and shadows it has,
            // and which frame it shows over the first second.
            if ( const AdvObject::Model * drawable = AdvActor::objectModel( argv[2], {}, AdvActor::S ); drawable != nullptr ) {
                std::cout << "  drawable (idle, facing S): " << drawable->images.size() << " images -> " << drawable->frameImages.size() << " frames, "
                          << drawable->shadowImages.size() << " shadows, " << static_cast<int>( drawable->animationSpeed ) << " fps, bounds "
                          << drawable->boundsLeft << "," << drawable->boundsTop << ".." << drawable->boundsRight << "," << drawable->boundsBottom << std::endl;
                std::cout << "    frame at 0,100,..,1000 ms:";
                for ( uint32_t t = 0; t <= 1000; t += 100 )
                    std::cout << " " << drawable->frameAt( t, 0 );
                std::cout << std::endl;
                std::cout << "    image names:";
                for ( const AdvObject::Image & image : drawable->images )
                    std::cout << " \"" << image.name << "\"";
                std::cout << std::endl;
            }
            if ( argc == 4 ) {
                const AdvActor::ActionGroup * idle = actor->idleGroup();
                if ( idle != nullptr ) {
                    for ( int32_t i = 0; i < AdvActor::FacingCount; ++i ) {
                        const AdvActor::Sequence * seq = AdvActor::sequence( idle->facings[static_cast<size_t>( i )] );
                        if ( seq == nullptr )
                            continue;
                        for ( size_t f = 0; f < seq->frames.size(); ++f ) {
                            engine4heroes::save( seq->frames[f],
                                                 std::string( argv[3] ) + "/" + facingNames[static_cast<size_t>( i )] + "_" + std::to_string( f ) + ".png" );
                        }
                    }
                }
            }
            return EXIT_SUCCESS;
        }
        if ( ( argc == 6 || argc == 7 ) && std::string( argv[1] ) == "--shot-town" ) {
            // <faction> <terrain> <width> <out.bmp> [start|all|<hex mask>]: renders the town screen
            // exactly as the game draws it (backdrop, buildings, panel, region markers filtered out)
            // onto an off-screen canvas; the buildings are the starting ones unless given.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            // The three screen sizes the town panel is drawn for: 800x600, 1024x768, 1280x1024.
            const int32_t width = std::atoi( argv[4] );
            engine4heroes::Image canvas( width, width == 1280 ? 1024 : width * 3 / 4 );
            Game::renderTownScreen( canvas, argv[2], argv[3], {}, Game::sampleTownBuildings( argv[2], argc == 7 ? argv[6] : "start" ) );
            engine4heroes::save( canvas, argv[5] );
            return EXIT_SUCCESS;
        }
        if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--town-names" ) {
            // <map.h4c> [game seed]: every town with the name the game shows - the map's own, or the
            // one Game::assignTownNames draws from the faction's list (TOWN_SCREEN.md 1a) - and every
            // portal, portal exit and ferry with its drawn name.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            H4Map::MapData map = argc == 4 ? H4Map::parseFullMap( argv[2], static_cast<uint32_t>( std::strtoul( argv[3], nullptr, 10 ) ) ) : H4Map::parseFullMap( argv[2] );
            std::vector<std::string> own;
            for ( const H4Map::PlacedObject & object : map.objects )
                own.push_back( object.townName );
            Game::assignTownNames( map );
            for ( size_t i = 0; i < map.objects.size(); ++i ) {
                const H4Map::PlacedObject & object = map.objects[i];
                if ( object.townName.empty() )
                    continue;
                std::cout << object.name << " at " << object.row + 1 << "," << object.col + 1 << " level " << object.level << ": \"" << object.townName << "\" ("
                          << ( own[i].empty() ? "random" : "map" ) << ")" << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc >= 3 && std::string( argv[1] ) == "--quests" ) {
            // <map.h4c>...: every seer's hut, quest gate and quest guard with its texts and scripts (H4Map::Quest),
            // one script node a line: name [target] values "texts" {artifacts}.
            const std::function<void( const H4Map::ScriptNode &, int )> show = [&show]( const H4Map::ScriptNode & node, const int depth ) {
                std::cout << std::string( static_cast<size_t>( depth ) * 2 + 4, ' ' ) << node.name;
                if ( node.target >= 0 )
                    std::cout << " [" << node.target << "]";
                for ( const int64_t value : node.values )
                    std::cout << " " << value;
                for ( const std::string & text : node.texts )
                    std::cout << " \"" << text << "\"";
                for ( const auto & [code, spell] : node.artifacts )
                    std::cout << " {" << code << ( spell != 0xFFFF ? "/" + std::to_string( spell ) : std::string() ) << "}";
                std::cout << std::endl;
                for ( const H4Map::ScriptNode & child : node.children )
                    show( child, depth + 1 );
            };
            for ( int i = 2; i < argc; ++i ) {
                try {
                    const H4Map::MapData map = H4Map::parseFullMap( argv[i] );
                    for ( const H4Map::PlacedObject & object : map.objects ) {
                        if ( !object.quest )
                            continue;
                        const H4Map::Quest & quest = *object.quest;
                        std::cout << argv[i] << ": " << object.majorType << " at " << object.row + 1 << "," << object.col + 1 << " level " << object.level << " \""
                                  << quest.siteName << "\"" << std::endl;
                        for ( const auto & [label, text] : { std::pair<const char *, const std::string *>{ "log", &quest.log },
                                                             { "proposal", &quest.proposal },
                                                             { "progress", &quest.progress },
                                                             { "completion", &quest.completion },
                                                             { "empty", &quest.empty } } )
                            if ( !text->empty() )
                                std::cout << "  " << label << ": " << *text << std::endl;
                        std::cout << "  triggered:" << std::endl;
                        show( quest.triggered, 0 );
                        std::cout << "  requirement:" << std::endl;
                        show( quest.requirement, 0 );
                        std::cout << "  reward:" << std::endl;
                        show( quest.reward, 0 );
                    }
                }
                catch ( const std::exception & error ) {
                    std::cout << argv[i] << ": " << error.what() << std::endl;
                }
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--check-town-moves" ) {
            // The garrison / visiting army moves (TOWN_SCREEN.md 4h) on sample armies.
            return Game::checkTownMoves() ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--town-buildings" ) {
            // <map.h4c>: every town's buildings once the game has set them up (Game::Town::
            // initializeTowns, TOWN_SCREEN.md 4a) - built, and the allowed ones not built - by name.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            H4Map::MapData map = H4Map::parseFullMap( argv[2] );
            std::vector<std::string> placedAs;
            for ( const H4Map::PlacedObject & object : map.objects )
                placedAs.push_back( object.name );
            Game::assignTownNames( map );
            Game::Town::initializeTowns( map );
            for ( size_t i = 0; i < map.objects.size(); ++i ) {
                const H4Map::PlacedObject & object = map.objects[i];
                if ( !object.townReady )
                    continue;
                const int32_t faction = Game::Town::factionIndex( Game::townFaction( object.name ) );
                // The model the town shows (Town::refreshModel, by its tier), and the map's own.
                std::cout << object.name << ( placedAs[i] != object.name ? " (placed as " + placedAs[i] + ")" : std::string() ) << " \"" << object.townName
                          << "\" at " << object.row + 1 << "," << object.col + 1 << " level " << object.level << " owner " << static_cast<int>( object.owner )
                          << ( object.townCustomBuildings ? " custom" : "" ) << "\n  built:";
                for ( int32_t b = 0; b < Game::Town::BUILDING_COUNT; ++b )
                    if ( ( object.townBuilt & Game::Town::bit( b ) ) != 0 ) {
                        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, b );
                        std::cout << " [" << ( info != nullptr ? info->name : std::to_string( b ) ) << "]";
                    }
                std::cout << "\n  banned:";
                for ( int32_t b = 0; b < Game::Town::BUILDING_COUNT; ++b )
                    if ( Game::Town::factionHas( faction, b ) && ( object.townAllowed & Game::Town::bit( b ) ) == 0 ) {
                        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, b );
                        std::cout << " [" << ( info != nullptr ? info->name : std::to_string( b ) ) << "]";
                    }
                // Not banned itself, but out of reach: a prerequisite banned, or ruled out by what is
                // built (FUN_00894B10 deep - the buy dialog greys these too).
                std::cout << "\n  out of reach:";
                for ( int32_t b = 0; b < Game::Town::BUILDING_COUNT; ++b )
                    if ( Game::Town::factionHas( faction, b ) && ( object.townBuilt & Game::Town::bit( b ) ) == 0 && ( object.townAllowed & Game::Town::bit( b ) ) != 0
                         && !Game::Town::canStillBuild( faction, object.townBuilt, object.townAllowed, b ) ) {
                        const Game::Town::BuildingInfo * info = Game::Town::buildingInfo( faction, b );
                        std::cout << " [" << ( info != nullptr ? info->name : std::to_string( b ) ) << "]";
                    }
                std::cout << "\n  creatures:";
                for ( int32_t b = Game::Town::DWELLING_FIRST; b <= Game::Town::DWELLING_LAST; ++b )
                    if ( Game::Town::available( object, b ) > 0 )
                        std::cout << " " << Game::Town::available( object, b ) << " " << Game::Town::dwellingCreature( faction, b );
                std::cout << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 6 && std::string( argv[1] ) == "--shot-town-dialog" ) {
            // <faction> <action|all> <width> <out prefix>: the town screen with one of its dialogs
            // open on top, as the town menu opens it (game_townscreen; TOWN_SCREEN.md 7) - "all"
            // writes one <out prefix><action>.bmp per dialog.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t width = std::atoi( argv[4] );
            const std::string which = argv[3];
            const std::vector<std::string> actions = which == "all" ? Game::townDialogActions() : std::vector<std::string>{ which };
            for ( const std::string & action : actions ) {
                engine4heroes::Image canvas( width, width == 1280 ? 1024 : width * 3 / 4 );
                Game::renderTownScreen( canvas, argv[2], "grass", {}, Game::sampleTownBuildings( argv[2], "start" ) );
                if ( !Game::renderTownDialog( canvas, argv[2], action ) ) {
                    std::cout << action << ": no dialog art" << std::endl;
                    continue;
                }
                engine4heroes::save( canvas, std::string( argv[5] ) + action + ".bmp" );
                std::cout << action << ": saved" << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc >= 6 && std::string( argv[1] ) == "--compose-layers" ) {
            // <w> <h> <out.bmp> <resource> [<resource> ...]: blits every image of each layers
            // resource at its own position onto a black w x h canvas, in the order given - for
            // looking at a screen layout (and what sits under it) without writing the screen.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            engine4heroes::Image canvas( std::atoi( argv[2] ), std::atoi( argv[3] ) );
            canvas.fill( 0xFF000000u );
            for ( int i = 5; i < argc; ++i ) {
                const std::vector<engine4heroes::Sprite> images = File::getImages( argv[i], Assets::getRawResource( argv[i] ) );
                std::cout << argv[i] << ": " << images.size() << " images" << std::endl;
                for ( const engine4heroes::Sprite & image : images )
                    engine4heroes::Blit( image, canvas, image.x(), image.y() );
            }
            engine4heroes::save( canvas, argv[4] );
            return EXIT_SUCCESS;
        }
        if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--layers-info" ) {
            // Lists the images of a "layers." resource (size and position), and with a third
            // argument saves each one as <dir>/<index>.png.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> data = Assets::getRawResource( argv[2] );
            if ( data.empty() ) {
                std::cerr << "Resource not found or empty: " << argv[2] << std::endl;
                return EXIT_FAILURE;
            }
            std::vector<std::string> names;
            const std::vector<engine4heroes::Sprite> images = File::getImages( argv[2], data, &names );
            std::cout << argv[2] << ": " << images.size() << " images" << std::endl;
            // An animation's trailer: its base image, frame time and frame order.
            if ( File::Animation animation; File::getAnimation( argv[2], data, animation ) ) {
                std::cout << "  base image " << animation.baseImage << ", " << animation.frameMs << " ms a frame, frames:";
                for ( const int32_t frame : animation.frames )
                    std::cout << " " << frame;
                std::cout << std::endl;
            }
            for ( size_t i = 0; i < images.size(); ++i ) {
                const engine4heroes::Sprite & sprite = images[i];
                std::cout << "  " << i << ": " << sprite.width() << "x" << sprite.height() << " at " << sprite.x() << "," << sprite.y() << "  \"" << ( i < names.size() ? names[i] : "" ) << "\"" << std::endl;
                if ( argc == 4 && !sprite.empty() )
                    engine4heroes::save( sprite, std::string( argv[3] ) + "/" + std::to_string( i ) + ".png" );
            }
            return EXIT_SUCCESS;
        }
        if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--preset-info" ) {
            // K9 (SKILLS.md 14): a battlefield_preset_map - its header (6 ints), the 4838-byte combat-grid mask's value counts, and its
            // images (a "layers." sprite after the mask; with a third argument each saved as <dir>/<index>.png).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> data = Assets::getRawResource( argv[2] );
            constexpr size_t maskSize = 4838;
            if ( data.size() < 24 + maskSize ) {
                std::cerr << "Resource not found or too short: " << argv[2] << std::endl;
                return EXIT_FAILURE;
            }
            const auto int32At = [&data]( const size_t at ) {
                return static_cast<int32_t>( data[at] | data[at + 1] << 8 | data[at + 2] << 16 | static_cast<uint32_t>( data[at + 3] ) << 24 );
            };
            std::cout << argv[2] << ": header";
            for ( size_t i = 0; i < 6; ++i )
                std::cout << " " << int32At( i * 4 );
            std::map<int32_t, int32_t> counts;
            for ( size_t i = 0; i < maskSize; ++i )
                ++counts[data[24 + i]];
            std::cout << std::endl << "  mask:";
            for ( const auto & [value, count] : counts )
                std::cout << " " << value << "x" << count;
            std::cout << std::endl;
            const std::vector<uint8_t> sprite( data.begin() + 24 + maskSize, data.end() );
            std::vector<std::string> names;
            const std::vector<engine4heroes::Sprite> images = File::getImages( std::string( "layers." ) + argv[2], sprite, &names ); // the image block is a layers object
            std::cout << "  " << images.size() << " images" << std::endl;
            for ( size_t i = 0; i < images.size(); ++i ) {
                std::cout << "  " << i << ": " << images[i].width() << "x" << images[i].height() << " at " << images[i].x() << "," << images[i].y() << "  \""
                          << ( i < names.size() ? names[i] : "" ) << "\"" << std::endl;
                if ( argc == 4 && !images[i].empty() )
                    engine4heroes::save( images[i], std::string( argv[3] ) + "/" + std::to_string( i ) + ".png" );
            }
            // The mask over the first image (<dir>/mask.png): a dot per combat-grid cell at its centre - red 0xFF, yellow 2, green 1, blue 0.
            // The rows are stored from the last to the first (FUN_00584400); cell (r, c) has its top corner at ((c - r) * 32 + 1180) / 2,
            // ((r - 102 + c) * 16 + 1024) / 2.
            if ( argc == 4 && !images.empty() ) {
                engine4heroes::Sprite overlay = images[0];
                const std::vector<std::pair<int32_t, int32_t>> grid = Battlefield::gridRows( Battlefield::fieldWidth, Battlefield::fieldHeight, 16, 102 );
                size_t at = 24;
                for ( int32_t r = static_cast<int32_t>( grid.size() ) - 1; r >= 0; --r )
                    for ( int32_t c = grid[static_cast<size_t>( r )].first; c < grid[static_cast<size_t>( r )].second; ++c, ++at ) {
                        const uint8_t value = data[at];
                        const uint32_t colour = value == 0xFF ? 0xFF0000FFu : value == 2 ? 0xFF00FFFFu : value == 1 ? 0xFF00C000u : 0xFFFF0000u;
                        const int32_t cx = ( ( c - r ) * 32 + 1180 ) / 2 - overlay.x(), cy = ( ( r - 102 + c ) * 16 + 1024 ) / 2 + 8 - overlay.y();
                        for ( int32_t dy = -1; dy <= 1; ++dy )
                            for ( int32_t dx = -2; dx <= 2; ++dx )
                                if ( cx + dx >= 0 && cy + dy >= 0 && cx + dx < overlay.width() && cy + dy < overlay.height() )
                                    overlay.image()[static_cast<size_t>( cy + dy ) * overlay.width() + cx + dx] = colour;
                    }
                engine4heroes::save( overlay, std::string( argv[3] ) + "/mask.png" );
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 4 && std::string( argv[1] ) == "--dump-cells" ) {
            // <map.h4c> <out.txt>: one line per existing tile of every level, for comparing with a
            // live capture of heroes4.exe's tile array (read_tiles.ps1, ADVENTURE_MAP.md 43n):
            // "level x y blocked armies heroes | object:dx,dy:bit ..." - zero-based game
            // coordinates; `blocked` is our passability bitmap (43j); each object covering the
            // cell with its footprint cell and bit.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
            std::map<std::tuple<int32_t, int32_t, int32_t>, std::string> covers;
            std::map<std::tuple<int32_t, int32_t, int32_t>, int32_t> blocked, armies, heroes;
            for ( const H4Map::PlacedObject & object : map.objects ) {
                const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
                const int32_t h = model != nullptr ? model->footprintHeight : 1, w = model != nullptr ? model->footprintWidth : 1;
                for ( int32_t dx = 0; dx < h; ++dx )
                    for ( int32_t dy = 0; dy < w; ++dy ) {
                        const auto key = std::make_tuple( object.level, object.row + dx, object.col + dy );
                        const bool bit = model != nullptr && model->blocksCell( dx, dy );
                        std::string name = object.name;
                        std::replace( name.begin(), name.end(), ' ', '_' );
                        covers[key] += " " + name + ":" + std::to_string( dx ) + "," + std::to_string( dy ) + ":" + ( model == nullptr ? "?" : bit ? "1" : "0" );
                        if ( bit )
                            blocked[key] = 1;
                    }
            }
            for ( const H4Map::ArmyStack & army : map.armies )
                ++( army.hasHero ? heroes : armies )[{ army.level, army.row - 1, army.col - 1 }];
            std::ofstream out( argv[3] );
            for ( int32_t level = 0; level < static_cast<int32_t>( map.levels.size() ); ++level ) {
                const H4Map::TileGrid & grid = map.levels[static_cast<size_t>( level )];
                for ( int32_t row = 1; row < grid.size(); ++row )
                    for ( int32_t col = 1; col < grid.size(); ++col ) {
                        if ( !grid.at( row, col ).exists )
                            continue;
                        const auto key = std::make_tuple( level, row - 1, col - 1 );
                        out << level << " " << row - 1 << " " << col - 1 << " " << blocked[key] << " " << armies[key] << " " << heroes[key] << " |"
                            << covers[key] << "\n";
                    }
            }
            std::cout << "wrote " << argv[3] << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc >= 3 && std::string( argv[1] ) == "--check-army-cells" ) {
            std::cout << "check-army-cells" << std::endl;
            // <map.h4c>...: which offset from the file's raw (row, col) puts heroes and army stacks
            // on cells no object blocks? Counts, per candidate offset, how many land on a blocked
            // object cell (passability bitmap, ADVENTURE_MAP.md 43j) - the right offset gives ~0.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::array<std::pair<int32_t, int32_t>, 9> offsets{
                { { -1, -1 }, { -1, 0 }, { 0, -1 }, { 0, 0 }, { 1, 1 }, { 1, 0 }, { 0, 1 }, { 2, 2 }, { -2, -2 } } };
            for ( int i = 2; i < argc; ++i ) {
                try {
                    const H4Map::MapData map = H4Map::parseFullMap( argv[i] );
                    // Footprint layout candidates: the anchor is the top cell (footprint grows +x/+y)
                    // or the bottom cell (grows -x/-y); the bitmap is column-major (bit dx + dy*h)
                    // or row-major (bit dy + dx*w). The right one has no two objects blocking the
                    // same cell - the editor does not allow it.
                    std::vector<std::set<std::tuple<int32_t, int32_t, int32_t>>> layouts( 4 ); // raw zero-based (x, y, level)
                    for ( int32_t layout = 0; layout < 4; ++layout ) {
                        const bool fromBottom = ( layout & 1 ) != 0, rowMajor = ( layout & 2 ) != 0;
                        int32_t overlap = 0, total = 0;
                        for ( const H4Map::PlacedObject & object : map.objects ) {
                            const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
                            if ( model == nullptr )
                                continue;
                            const int32_t h = model->footprintHeight, w = model->footprintWidth;
                            for ( int32_t dx = 0; dx < h; ++dx )
                                for ( int32_t dy = 0; dy < w; ++dy ) {
                                    const int32_t bit = rowMajor ? dy + dx * w : dx + dy * h;
                                    const size_t byte = static_cast<size_t>( bit / 8 );
                                    if ( byte >= model->masks.size() || ( ( model->masks[byte] >> ( bit % 8 ) ) & 1 ) == 0 )
                                        continue;
                                    const int32_t x = fromBottom ? object.row - ( h - 1 ) + dx : object.row + dx;
                                    const int32_t y = fromBottom ? object.col - ( w - 1 ) + dy : object.col + dy;
                                    ++total;
                                    if ( !layouts[static_cast<size_t>( layout )].insert( { x, y, object.level } ).second )
                                        ++overlap;
                                }
                        }
                        std::cout << "  layout " << layout << ( fromBottom ? " anchor=bottom" : " anchor=top" ) << ( rowMajor ? " row-major" : " col-major" )
                                  << ": blocked cells " << total << ", shared by two objects " << overlap << std::endl;
                    }
                    std::cout << argv[i] << ": " << map.armies.size() << " armies, " << map.heroes.size() << " heroes" << std::endl;
                    for ( const H4Map::ArmyStack & army : map.armies )
                        std::cout << "  ARMY raw " << army.row - 1 << "," << army.col - 1 << " level " << army.level << " creature " << ( army.creatures.empty() ? -1 : army.creatures.front().first ) << std::endl;
                    for ( const auto & [ox, oy] : offsets ) {
                        std::cout << "  raw + (" << ox << "," << oy << "): armies on blocked cells per layout";
                        for ( const auto & cells : layouts ) {
                            int32_t armiesHit = 0;
                            // ArmyStack holds raw + 1 (TileGrid); undo that, then apply the candidate.
                            for ( const H4Map::ArmyStack & army : map.armies )
                                armiesHit += cells.count( { army.row - 1 + ox, army.col - 1 + oy, army.level } ) != 0 ? 1 : 0;
                            std::cout << " " << armiesHit;
                        }
                        int32_t heroesHit = 0;
                        for ( const H4Map::Hero & hero : map.heroes )
                            heroesHit += layouts[0].count( { hero.row - 1 + ox, hero.col - 1 + oy, hero.level } ) != 0 ? 1 : 0;
                        int32_t swapped = 0;
                        for ( const H4Map::ArmyStack & army : map.armies )
                            swapped += layouts[0].count( { army.col - 1 + ox, army.row - 1 + oy, army.level } ) != 0 ? 1 : 0;
                        std::cout << " | swapped row/col (layout 0) " << swapped << " | heroes (layout 0) " << heroesHit << std::endl;
                    }
                }
                catch ( const std::exception & ex ) {
                    std::cout << argv[i] << ": " << ex.what() << "\n";
                }
            }
            return EXIT_SUCCESS;
        }
        if ( ( argc == 2 || argc == 3 ) && std::string( argv[1] ) == "--survey-masks" ) {
            // [name filter]: per adv_object resource, its footprint, bounds, the whole mask block in
            // hex and the first ceil(h*w/8) bytes drawn as a grid (row x down, col y across, bit
            // index x + y*h - H4RExplorer's column-major order), '#' = bit set. Ends with how many
            // resources of each major type have every / no / some cell bit set (ADVENTURE_MAP.md 43j).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::string filter = argc == 3 ? argv[2] : "";
            std::map<std::string, std::array<int, 3>> byType; // all set, none set, mixed
            for ( const std::string & name : Assets::listResources( "adv_object." ) ) {
                if ( name.rfind( "adv_object.", 0 ) != 0 || ( !filter.empty() && name.find( filter ) == std::string::npos ) )
                    continue;
                AdvObject::Model model;
                std::string error;
                if ( !AdvObject::parse( Assets::getRawResource( name ), model, error ) )
                    continue;
                const int32_t h = model.footprintHeight, w = model.footprintWidth;
                int32_t set = 0;
                std::string grid;
                for ( int32_t x = 0; x < h; ++x ) {
                    grid += "    ";
                    for ( int32_t y = 0; y < w; ++y ) {
                        const int32_t bit = x + y * h;
                        const bool on = static_cast<size_t>( bit / 8 ) < model.masks.size() && ( model.masks[static_cast<size_t>( bit / 8 )] >> ( bit % 8 ) & 1 ) != 0;
                        set += on ? 1 : 0;
                        grid += on ? '#' : '.';
                    }
                    grid += "\n";
                }
                ++byType[model.majorType][set == h * w ? 0 : ( set == 0 ? 1 : 2 )];
                char hex[4];
                std::string bytes;
                for ( const uint8_t b : model.masks ) {
                    std::snprintf( hex, sizeof( hex ), "%02x", b );
                    bytes += hex;
                }
                std::cout << name << " fmt=" << model.format << " type=" << model.majorType << " bg=" << model.isBackground << " deep=" << static_cast<int>( model.deep ) << " fp=" << h << "x" << w << " bounds=" << model.boundsLeft
                          << "," << model.boundsTop << ".." << model.boundsRight << "," << model.boundsBottom << " masks=" << bytes << " hofs="
                          << model.heightOffsets.size() << " frameX=" << [&model]() {
                                 // Horizontal extent of the non-shadow images, offset included.
                                 int32_t l = 1 << 30, r = -( 1 << 30 );
                                 for ( const auto & image : model.images ) {
                                     if ( image.empty() || image.name.rfind( "shadow", 0 ) == 0 || image.name.rfind( "base_shadow", 0 ) == 0 )
                                         continue;
                                     l = std::min( l, model.offsetX + image.left );
                                     r = std::max( r, model.offsetX + image.left + image.width );
                                 }
                                 return std::to_string( l ) + ".." + std::to_string( r );
                             }() << " offX=" << model.offsetX << ":" << [&model]() {
                                 std::string list;
                                 for ( const int16_t v : model.heightOffsets )
                                     list += std::to_string( v ) + ",";
                                 return list;
                             }() << "\n"
                          << grid;
            }
            for ( const auto & [type, counts] : byType )
                std::cout << "TYPE " << type << ": all=" << counts[0] << " none=" << counts[1] << " mixed=" << counts[2] << "\n";
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--survey-animations" ) {
            // One line per adv_object resource: header animation byte, unknown short, and the
            // image names in file order (frames of the same kind collapsed to "frame 001..NNN").
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            std::map<std::string, int> speedHistogram;
            for ( const std::string & name : Assets::listResources( "adv_object." ) ) {
                if ( name.rfind( "adv_object.", 0 ) != 0 )
                    continue;
                AdvObject::Model model;
                std::string error;
                if ( !AdvObject::parse( Assets::getRawResource( name ), model, error ) )
                    continue;
                int frames = 0, shadows = 0;
                std::string names;
                for ( const auto & image : model.images ) {
                    if ( image.name.rfind( "frame ", 0 ) == 0 )
                        ++frames;
                    else if ( image.name.rfind( "shadow ", 0 ) == 0 )
                        ++shadows;
                    names += " '" + image.name + "'";
                }
                ++speedHistogram["speed " + std::to_string( model.animationSpeed ) + " unk2 " + std::to_string( model.unknown2 )
                                 + ( frames > 1 ? " animated" : " static" )];
                std::cout << name << " speed=" << static_cast<int>( model.animationSpeed ) << " unk2=" << model.unknown2 << " frames=" << frames
                          << " shadows=" << shadows << " :" << names << "\n";
            }
            for ( const auto & [label, count] : speedHistogram )
                std::cout << "HIST " << label << ": " << count << "\n";
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--fit-mask-lengths" ) {
            // For every adv_object resource: which mask-block lengths (0..600) make the whole file
            // parse to exact EOF, grouped by (format, footprint height, width).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            std::map<std::tuple<int, int, int>, std::map<std::string, int>> fits;
            int total = 0, noFit = 0, defaultOk = 0;
            for ( const std::string & name : Assets::listResources( "adv_object." ) ) {
                if ( name.rfind( "adv_object.", 0 ) != 0 )
                    continue;
                const std::vector<uint8_t> data = Assets::getRawResource( name );
                if ( data.size() < 9 )
                    continue;
                ++total;
                const int format = static_cast<int16_t>( data[0] | ( data[1] << 8 ) );
                const int h = static_cast<int16_t>( data[5] | ( data[6] << 8 ) );
                const int w = static_cast<int16_t>( data[7] | ( data[8] << 8 ) );
                std::string lengths;
                for ( int32_t length = 0; length <= 600; ++length ) {
                    // Cheap pre-check: the mask block is followed by s16 code, s16 len, then len
                    // printable characters (the major type name).
                    const size_t at = 9 + static_cast<size_t>( length );
                    if ( at + 4 > data.size() )
                        break;
                    const int nameLength = data[at + 2] | ( data[at + 3] << 8 );
                    if ( nameLength < 1 || nameLength > 64 || at + 4 + nameLength > data.size() )
                        continue;
                    bool printable = true;
                    for ( int k = 0; k < nameLength && printable; ++k )
                        printable = data[at + 4 + k] >= 0x20 && data[at + 4 + k] < 0x7F;
                    if ( !printable )
                        continue;
                    AdvObject::Model model;
                    std::string error;
                    if ( AdvObject::parseWithMaskLength( data, model, error, length ) )
                        lengths += ( lengths.empty() ? "" : "|" ) + std::to_string( length );
                }
                if ( lengths.empty() ) {
                    ++noFit;
                    lengths = "none";
                    std::cout << "no fit: " << name << "\n";
                }
                ++fits[{ format, h, w }][lengths];
                {
                    AdvObject::Model model;
                    std::string error;
                    if ( AdvObject::parse( data, model, error ) )
                        ++defaultOk;
                    else
                        std::cout << "default table fails: " << name << " (" << error << ")\n";
                }
            }
            for ( const auto & [key, byLength] : fits ) {
                std::cout << "fmt " << std::get<0>( key ) << " " << std::get<1>( key ) << "x" << std::get<2>( key ) << ":";
                for ( const auto & [lengths, count] : byLength )
                    std::cout << " L=" << lengths << " (x" << count << ")";
                std::cout << "\n";
            }
            std::cout << "resources " << total << ", no fit " << noFit << ", parse with the built-in table " << defaultOk << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--check-object-models" ) {
            // Loads the adv_object model of every distinct placed-object name on a map and prints
            // parse status, format, footprint, image names and each image's extent relative to the
            // object's origin (offset + image rectangle).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                std::map<std::string, int> names;
                for ( const auto & object : map.objects )
                    ++names[object.name];
                int ok = 0, missing = 0, failed = 0;
                for ( const auto & [name, count] : names ) {
                    const std::string resource = AdvObject::resourceName( name );
                    const std::vector<uint8_t> data = Assets::getRawResource( resource );
                    std::cout << name << " x" << count << ": ";
                    if ( data.empty() ) {
                        ++missing;
                        std::cout << "MISSING " << resource << "\n";
                        continue;
                    }
                    AdvObject::Model model;
                    std::string error;
                    if ( !AdvObject::parse( data, model, error ) ) {
                        ++failed;
                        std::cout << "PARSE FAILED (" << error << ") format " << ( data.size() >= 2 ? data[0] | ( data[1] << 8 ) : -1 ) << "\n";
                        continue;
                    }
                    ++ok;
                    std::cout << "fmt " << model.format << " footprint " << model.footprintHeight << "x" << model.footprintWidth << " type " << model.majorType
                              << "/" << model.minorType << " bg " << model.isBackground << " images " << model.images.size();
                    for ( const auto & image : model.images ) {
                        if ( image.empty() )
                            continue;
                        if ( image.name.rfind( "frame", 0 ) == 0 && image.name != "frame 001" )
                            continue;
                        std::cout << " [" << image.name << " x " << model.offsetX + image.left << ".." << model.offsetX + image.left + image.width << " y "
                                  << model.offsetY + image.top << ".." << model.offsetY + image.top + image.height << "]";
                    }
                    std::cout << "\n";
                }
                std::cout << "distinct " << names.size() << ": ok " << ok << ", missing " << missing << ", parse failed " << failed << std::endl;
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 3 && std::string( argv[1] ) == "--check-wall-objects" ) {
            // Placed wall objects (internal.Walls.*) vs the tiles they stand on: how many sit on a
            // tile with rock bit 10 set, per flavour, plus bit-10 tiles with no wall object.
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                std::map<std::string, int> prefixes;
                std::map<std::string, int> wallTileCodes;
                std::set<std::tuple<int, int, int>> wallCells;
                int walls = 0;
                for ( const auto & object : map.objects ) {
                    const std::string lower = StringLower( object.name );
                    ++prefixes[lower.substr( 0, lower.find( '.', lower.find( '.' ) + 1 ) )];
                    if ( lower.rfind( "internal.walls.", 0 ) != 0 )
                        continue;
                    ++walls;
                    wallCells.emplace( object.row + 1, object.col + 1, object.level );
                    const auto & tile = map.levels[object.level].at( object.row + 1, object.col + 1 ); // objects use zero-based game coordinates
                    const std::string flavour = lower.substr( 15, lower.find( '.', 15 ) - 15 );
                    ++wallTileCodes[flavour + " on stoneCode " + std::to_string( tile.stoneCode ) + ( tile.exists ? "" : " (no tile)" )];
                }
                std::map<std::string, int> cornerHeights; // (left, top, right, bottom) under wall pieces
                for ( const auto & [r, c, l] : wallCells ) {
                    const int x = r - 1, y = c - 1;
                    const auto & v = map.vertices[l];
                    ++cornerHeights[std::to_string( v.height( x + 1, y ) ) + "," + std::to_string( v.height( x, y ) ) + "," + std::to_string( v.height( x, y + 1 ) )
                                    + "," + std::to_string( v.height( x + 1, y + 1 ) )];
                }
                std::cout << "wall corner heights (L,T,R,B):";
                for ( const auto & [label, count] : cornerHeights )
                    std::cout << " (" << label << ")x" << count;
                std::cout << "\n";
                std::cout << "objects=" << map.objects.size() << " walls=" << walls << "\n";
                for ( const auto & [label, count] : wallTileCodes )
                    std::cout << "  " << label << ": " << count << "\n";
                int unmatched = 0;
                for ( int level = 0; level < static_cast<int>( map.levels.size() ); ++level ) {
                    const auto & grid = map.levels[level];
                    for ( int32_t row = 0; row < grid.size(); ++row )
                        for ( int32_t col = 0; col < grid.size(); ++col ) {
                            const auto & tile = grid.at( row, col );
                            if ( tile.exists && ( tile.stoneCode & 0x100 ) != 0 && wallCells.count( { row, col, level } ) == 0 )
                                ++unmatched;
                        }
                }
                std::cout << "bit-10 tiles without a wall object: " << unmatched << "\nname prefixes:";
                for ( const auto & [prefix, count] : prefixes )
                    std::cout << " " << prefix << "x" << count;
                std::cout << std::endl;
                return EXIT_SUCCESS;
            }
            catch ( const std::exception & ex ) {
                std::cerr << "Parse failed: " << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 2 && std::string( argv[1] ) == "--dump-transitions" ) {
            // Lists transition.transitions.h4d as heroes4.exe reads it (FUN_008C4E70: u32 code,
            // u8 kind, then 160 or 544 bytes by kind) - see ADVENTURE_MAP.md 30e.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            std::string error;
            const auto sets = TerrainAssets::parseTransitions( Assets::getRawResource( "transition.transitions.h4d" ), error );
            for ( size_t s = 0; s < sets.size(); ++s ) {
                std::map<int, int> kinds;
                for ( const auto & entry : sets[s].entries )
                    ++kinds[entry.kind];
                std::cout << s << " \"" << sets[s].name << "\": " << sets[s].entries.size() << " entries, kinds";
                for ( const auto & [kind, count] : kinds )
                    std::cout << " " << kind << "x" << count;
                // Each entry's code: its corner pattern, four decimal digits (ADVENTURE_MAP.md 43w).
                std::cout << ", codes";
                for ( const auto & entry : sets[s].entries )
                    std::cout << " " << entry.code;
                std::cout << "\n";
            }
            if ( !error.empty() ) {
                std::cerr << "Parse error: " << error << std::endl;
                return EXIT_FAILURE;
            }
            std::cout << "parsed exactly to the end of the resource" << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 4 && std::string( argv[1] ) == "--dump-raw-resource" ) {
            // Temporary diagnostic: write one archive resource's bytes, exactly as
            // Assets::getRawResource() returns them (same updates.h4r-over-heroes4.h4r override
            // the renderer uses), so its binary layout can be checked against the original
            // executable's own deserializer rather than against our parser's assumptions.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> data = Assets::getRawResource( argv[2] );
            if ( data.empty() ) {
                std::cerr << "Resource not found or empty: " << argv[2] << std::endl;
                return EXIT_FAILURE;
            }
            std::ofstream out( argv[3], std::ios::binary );
            out.write( reinterpret_cast<const char *>( data.data() ), static_cast<std::streamsize>( data.size() ) );
            std::cout << "Wrote " << data.size() << " bytes of " << argv[2] << " to " << argv[3] << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 5 && std::string( argv[1] ) == "--dump-tile" ) {
            // Temporary diagnostic: decode a raw (gzip-wrapped) .h4d tile resource and save one
            // frame as an uncompressed 24-bit BMP, for visually verifying terrain variant mappings.
            std::ifstream input( argv[2], std::ios::binary );
            if ( !input ) {
                std::cerr << "Unable to open " << argv[2] << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> raw( std::istreambuf_iterator<char>( input ), {} );
            const std::vector<uint8_t> unpacked = Compression::unzipGzip( raw );
            const std::string resourceName = std::filesystem::path( argv[2] ).filename().string();
            const auto frames = File::getImages( resourceName, unpacked );
            const int frameIndex = std::atoi( argv[3] );
            if ( frameIndex < 0 || static_cast<size_t>( frameIndex ) >= frames.size() ) {
                std::cerr << "Frame " << frameIndex << " out of range (0.." << frames.size() - 1 << ")" << std::endl;
                std::cerr << "unpacked.size()=" << unpacked.size() << " first 32 bytes:";
                for ( size_t i = 0; i < std::min<size_t>( 32, unpacked.size() ); ++i ) {
                    char buf[4];
                    snprintf( buf, sizeof( buf ), " %02x", unpacked[i] );
                    std::cerr << buf;
                }
                std::cerr << std::endl;
                return EXIT_FAILURE;
            }
            const auto & sprite = frames[frameIndex];
            const int32_t w = sprite.width();
            const int32_t h = sprite.height();
            const int32_t rowBytes = ( w * 3 + 3 ) & ~3;
            const uint32_t pixelDataSize = static_cast<uint32_t>( rowBytes * h );
            const uint32_t fileSize = 54 + pixelDataSize;
            std::ofstream out( argv[4], std::ios::binary );
            const auto putU16 = [&out]( const uint16_t v ) { out.write( reinterpret_cast<const char *>( &v ), 2 ); };
            const auto putU32 = [&out]( const uint32_t v ) { out.write( reinterpret_cast<const char *>( &v ), 4 ); };
            out.put( 'B' );
            out.put( 'M' );
            putU32( fileSize );
            putU32( 0 );
            putU32( 54 );
            putU32( 40 );
            putU32( static_cast<uint32_t>( w ) );
            putU32( static_cast<uint32_t>( h ) );
            putU16( 1 );
            putU16( 24 );
            putU32( 0 );
            putU32( pixelDataSize );
            putU32( 2835 );
            putU32( 2835 );
            putU32( 0 );
            putU32( 0 );
            std::vector<uint8_t> row( rowBytes, 0 );
            const uint32_t * pixels = sprite.image();
            for ( int32_t y = h - 1; y >= 0; --y ) {
                for ( int32_t x = 0; x < w; ++x ) {
                    const uint32_t v = pixels[y * w + x];
                    row[x * 3 + 0] = static_cast<uint8_t>( ( v >> 16 ) & 0xFF ); // B
                    row[x * 3 + 1] = static_cast<uint8_t>( ( v >> 8 ) & 0xFF ); // G
                    row[x * 3 + 2] = static_cast<uint8_t>( v & 0xFF ); // R
                }
                out.write( reinterpret_cast<const char *>( row.data() ), rowBytes );
            }
            std::cout << "Wrote " << argv[4] << " (" << w << "x" << h << ", " << frames.size() << " frames total)" << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--find-shared-mark" ) {
            // Temporary diagnostic: decode every frame of a raw .h4d terrain resource and, among
            // those with near-maximal pixel coverage (the same "plain frame" heuristic used by the
            // engine), find pixel positions where color is suspiciously CONSISTENT across frames
            // (low variance) despite most positions varying randomly frame-to-frame - revealing a
            // shared baked-in mark's exact location instead of guessing.
            std::ifstream input( argv[2], std::ios::binary );
            if ( !input ) {
                std::cerr << "Unable to open " << argv[2] << std::endl;
                return EXIT_FAILURE;
            }
            const std::vector<uint8_t> raw( std::istreambuf_iterator<char>( input ), {} );
            const std::vector<uint8_t> unpacked = Compression::unzipGzip( raw );
            const std::string resourceName = std::filesystem::path( argv[2] ).filename().string();
            const auto frames = File::getImages( resourceName, unpacked );

            int32_t maxCount = 0;
            std::vector<int32_t> counts( frames.size(), 0 );
            for ( size_t f = 0; f < frames.size(); ++f ) {
                const auto & sprite = frames[f];
                const uint32_t * pixels = sprite.image();
                if ( pixels == nullptr )
                    continue;
                int32_t c = 0;
                for ( int32_t i = 0; i < sprite.width() * sprite.height(); ++i )
                    if ( ( pixels[i] >> 24 ) != 0 )
                        ++c;
                counts[f] = c;
                maxCount = std::max( maxCount, c );
            }

            std::vector<size_t> candidates;
            for ( size_t f = 0; f < frames.size(); ++f )
                if ( counts[f] >= ( maxCount * 97 ) / 100 )
                    candidates.push_back( f );
            std::cout << "candidates: " << candidates.size() << std::endl;

            constexpr int32_t w = 64;
            constexpr int32_t h = 34;
            for ( int32_t y = 0; y < h; ++y ) {
                for ( int32_t x = 0; x < w; ++x ) {
                    int64_t sumR = 0, sumG = 0, sumB = 0;
                    int64_t sumR2 = 0, sumG2 = 0, sumB2 = 0;
                    int32_t n = 0;
                    for ( const size_t f : candidates ) {
                        const auto & sprite = frames[f];
                        if ( x >= sprite.width() || y >= sprite.height() )
                            continue;
                        const uint32_t v = sprite.image()[y * sprite.width() + x];
                        if ( ( v >> 24 ) == 0 )
                            continue;
                        const int32_t r = v & 0xFF, g = ( v >> 8 ) & 0xFF, b = ( v >> 16 ) & 0xFF;
                        sumR += r;
                        sumG += g;
                        sumB += b;
                        sumR2 += r * r;
                        sumG2 += g * g;
                        sumB2 += b * b;
                        ++n;
                    }
                    if ( n < static_cast<int32_t>( candidates.size() ) * 9 / 10 )
                        continue; // most candidates must actually have a pixel here
                    const double meanR = static_cast<double>( sumR ) / n;
                    const double varR = static_cast<double>( sumR2 ) / n - meanR * meanR;
                    const double meanG = static_cast<double>( sumG ) / n;
                    const double varG = static_cast<double>( sumG2 ) / n - meanG * meanG;
                    const double meanB = static_cast<double>( sumB ) / n;
                    const double varB = static_cast<double>( sumB2 ) / n - meanB * meanB;
                    const double totalVar = varR + varG + varB;
                    std::cout << x << "," << y << "," << n << "," << totalVar << "," << meanR << "," << meanG << "," << meanB << "\n";
                }
            }
            return EXIT_SUCCESS;
        }
        if ( argc >= 3 && std::string( argv[1] ) == "--scan-family-pairs" ) {
            // Temporary diagnostic: parse every .h4c map given on the command line and tally, per
            // (ownFamily, neighborFamily) pair, how often each unk1 value occurs across every real
            // terrain boundary record found - to empirically determine whether unk1 correlates
            // with specific family pairs (revealing the true "land 1/2/3" variant-selection rule)
            // rather than guessing from a single screenshot.
            std::map<std::pair<int32_t, int32_t>, std::map<int32_t, int64_t>> tally;
            for ( int i = 2; i < argc; ++i ) {
                try {
                    const H4Map::MapData map = H4Map::parseFullMap( argv[i] );
                    for ( const auto & grid : map.levels ) {
                        for ( int32_t row = 0; row < grid.size(); ++row ) {
                            for ( int32_t col = 0; col < grid.size(); ++col ) {
                                const auto & tile = grid.at( row, col );
                                if ( !tile.exists )
                                    continue;
                                const int32_t ownFamily = tile.terrainCode & 0xFF;
                                for ( const auto & b : tile.boundaries ) {
                                    const int32_t neighborFamily = b.code & 0xFF;
                                    const int32_t lo = std::min( ownFamily, neighborFamily );
                                    const int32_t hi = std::max( ownFamily, neighborFamily );
                                    ++tally[{ lo, hi }][b.unk1];
                                }
                            }
                        }
                    }
                    std::cout << "scanned " << argv[i] << std::endl;
                }
                catch ( const std::exception & ex ) {
                    std::cerr << "skip " << argv[i] << ": " << ex.what() << std::endl;
                }
            }

            static const char * familyNames[] = { "water", "grass", "rough", "swamp", "lava", "snow", "sand", "dirt", "subterranean" };
            std::cout << "\n=== family-pair -> unk1 distribution ===\n";
            for ( const auto & [pair, counts] : tally ) {
                const auto famName = [&]( const int32_t f ) { return ( f >= 0 && f < 9 ) ? familyNames[f] : "?"; };
                std::cout << famName( pair.first ) << "(" << pair.first << ") <-> " << famName( pair.second ) << "(" << pair.second << "): ";
                for ( const auto & [unk1, count] : counts )
                    std::cout << "unk1=" << unk1 << ":" << count << " ";
                std::cout << "\n";
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--dump-all-terrains" ) {
            // Extracts every frame of every terrain resource into "<outDir>/<terrain name>/frame_NNN.bmp",
            // for visually inspecting the raw source art directly (outside of any of our own
            // rendering/blending code) - see project history for why this was needed.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }

            struct TerrainEntry
            {
                int32_t id;
                const char * name;
            };
            static const TerrainEntry terrains[] = {
                { ImageId::TERRAIN_WATER_1, "water_1" },
                { ImageId::TERRAIN_WATER_1_ALT, "water_1_alt" },
                { ImageId::TERRAIN_WATER_2, "water_2" },
                { ImageId::TERRAIN_WATER_2_ALT, "water_2_alt" },
                { ImageId::TERRAIN_GRASS_1, "grass_1" },
                { ImageId::TERRAIN_GRASS_1_ALT, "grass_1_alt" },
                { ImageId::TERRAIN_GRASS_2, "grass_2" },
                { ImageId::TERRAIN_GRASS_2_ALT, "grass_2_alt" },
                { ImageId::TERRAIN_ROUGH_1, "rough_1" },
                { ImageId::TERRAIN_ROUGH_1_ALT, "rough_1_alt" },
                { ImageId::TERRAIN_ROUGH_2, "rough_2" },
                { ImageId::TERRAIN_ROUGH_2_ALT, "rough_2_alt" },
                { ImageId::TERRAIN_SWAMP_1, "swamp_1" },
                { ImageId::TERRAIN_SWAMP_1_ALT, "swamp_1_alt" },
                { ImageId::TERRAIN_SWAMP_2, "swamp_2" },
                { ImageId::TERRAIN_SWAMP_2_ALT, "swamp_2_alt" },
                { ImageId::TERRAIN_LAVA_1, "lava_1" },
                { ImageId::TERRAIN_LAVA_1_ALT, "lava_1_alt" },
                { ImageId::TERRAIN_LAVA_2, "lava_2" },
                { ImageId::TERRAIN_LAVA_2_ALT, "lava_2_alt" },
                { ImageId::TERRAIN_SNOW_1, "snow_1" },
                { ImageId::TERRAIN_SNOW_1_ALT, "snow_1_alt" },
                { ImageId::TERRAIN_SNOW_2, "snow_2" },
                { ImageId::TERRAIN_SNOW_2_ALT, "snow_2_alt" },
                { ImageId::TERRAIN_SAND_1, "sand_1" },
                { ImageId::TERRAIN_SAND_1_ALT, "sand_1_alt" },
                { ImageId::TERRAIN_SAND_2, "sand_2" },
                { ImageId::TERRAIN_SAND_2_ALT, "sand_2_alt" },
                { ImageId::TERRAIN_DIRT_1, "dirt_1" },
                { ImageId::TERRAIN_DIRT_1_ALT, "dirt_1_alt" },
                { ImageId::TERRAIN_DIRT_2, "dirt_2" },
                { ImageId::TERRAIN_DIRT_2_ALT, "dirt_2_alt" },
                { ImageId::TERRAIN_SUBTERRANEAN_1, "subterranean_1" },
                { ImageId::TERRAIN_SUBTERRANEAN_1_ALT, "subterranean_1_alt" },
                { ImageId::TERRAIN_SUBTERRANEAN_2, "subterranean_2" },
                { ImageId::TERRAIN_SUBTERRANEAN_2_ALT, "subterranean_2_alt" },
                { ImageId::TERRAIN_RIVER_WATER, "river_water" },
                { ImageId::TERRAIN_RIVER_LAVA, "river_lava" },
                { ImageId::TERRAIN_RIVER_ICE, "river_ice" },
                { ImageId::TERRAIN_MAGIC_ALL, "magic_all" },
                { ImageId::TERRAIN_MAGIC_CHAOS_1, "magic_chaos_1" },
                { ImageId::TERRAIN_MAGIC_CHAOS_2, "magic_chaos_2" },
                { ImageId::TERRAIN_MAGIC_DEATH_1, "magic_death_1" },
                { ImageId::TERRAIN_MAGIC_DEATH_2, "magic_death_2" },
                { ImageId::TERRAIN_MAGIC_LIFE, "magic_life" },
                { ImageId::TERRAIN_MAGIC_NATURE_1, "magic_nature_1" },
                { ImageId::TERRAIN_MAGIC_NATURE_2, "magic_nature_2" },
                { ImageId::TERRAIN_MAGIC_ORDER, "magic_order" },
            };

            const std::filesystem::path outDir( argv[2] );
            const auto writeBmp = [&]( const engine4heroes::Sprite & sprite, const std::filesystem::path & path ) {
                const int32_t w = sprite.width();
                const int32_t h = sprite.height();
                const int32_t rowBytes = ( w * 3 + 3 ) & ~3;
                const uint32_t pixelDataSize = static_cast<uint32_t>( rowBytes * h );
                const uint32_t fileSize = 54 + pixelDataSize;
                std::ofstream out( path, std::ios::binary );
                const auto putU16 = [&out]( const uint16_t v ) { out.write( reinterpret_cast<const char *>( &v ), 2 ); };
                const auto putU32 = [&out]( const uint32_t v ) { out.write( reinterpret_cast<const char *>( &v ), 4 ); };
                out.put( 'B' );
                out.put( 'M' );
                putU32( fileSize );
                putU32( 0 );
                putU32( 54 );
                putU32( 40 );
                putU32( static_cast<uint32_t>( w ) );
                putU32( static_cast<uint32_t>( h ) );
                putU16( 1 );
                putU16( 24 );
                putU32( 0 );
                putU32( pixelDataSize );
                putU32( 2835 );
                putU32( 2835 );
                putU32( 0 );
                putU32( 0 );
                std::vector<uint8_t> row_( rowBytes, 0 );
                const uint32_t * pixels = sprite.image();
                for ( int32_t y = h - 1; y >= 0; --y ) {
                    for ( int32_t x = 0; x < w; ++x ) {
                        const uint32_t v = pixels[y * w + x];
                        const bool opaque = ( v >> 24 ) != 0;
                        row_[x * 3 + 0] = opaque ? static_cast<uint8_t>( ( v >> 16 ) & 0xFF ) : 255;
                        row_[x * 3 + 1] = opaque ? static_cast<uint8_t>( ( v >> 8 ) & 0xFF ) : 0;
                        row_[x * 3 + 2] = opaque ? static_cast<uint8_t>( v & 0xFF ) : 255;
                    }
                    out.write( reinterpret_cast<const char *>( row_.data() ), rowBytes );
                }
            };

            for ( const TerrainEntry & entry : terrains ) {
                const uint32_t frameCount = Assets::getImageFrameCount( entry.id );
                if ( frameCount == 0 ) {
                    std::cout << "Skipping " << entry.name << " (no frames)" << std::endl;
                    continue;
                }
                const std::filesystem::path terrainDir = outDir / entry.name;
                std::filesystem::create_directories( terrainDir );
                for ( uint32_t i = 0; i < frameCount; ++i ) {
                    const auto & sprite = Assets::getImage( entry.id, i );
                    if ( sprite.empty() )
                        continue;
                    char fileName[32];
                    std::snprintf( fileName, sizeof( fileName ), "frame_%03u.bmp", i );
                    writeBmp( sprite, terrainDir / fileName );
                }
                std::cout << "Wrote " << frameCount << " frames to " << terrainDir.string() << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 5 && std::string( argv[1] ) == "--shot-army" ) {
            // <creature id> <facing 0-7> <out.bmp>: one tile's diamond (outline), its top vertex
            // marked blue, and the neutral ring and the creature's standing model drawn exactly
            // as the renderer places them relative to that vertex (ADVENTURE_MAP.md 43o) - for
            // checking that a ring sits under the creature's feet.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const std::string resource = AdvActor::creatureResource( std::atoi( argv[2] ) );
            const AdvObject::Model * actor = AdvActor::objectModel( resource, {}, std::atoi( argv[3] ) );
            const AdvObject::Model * ring = AdvActor::neutralRingModel();
            if ( actor == nullptr || ring == nullptr ) {
                std::cerr << "no model for " << resource << std::endl;
                return EXIT_FAILURE;
            }
            constexpr int32_t size = 200, vx = 100, vy = 90; // canvas, top vertex position
            engine4heroes::Image canvas( size, size );
            canvas.fill( 0xFF304030u );
            for ( int32_t i = 0; i <= 32; ++i ) { // the tile diamond: top, left, bottom, right
                const int32_t dx = i * 2;
                canvas.image()[static_cast<size_t>( vy + i ) * size + static_cast<size_t>( vx - dx )] = 0xFF808080u;
                canvas.image()[static_cast<size_t>( vy + i ) * size + static_cast<size_t>( vx + dx )] = 0xFF808080u;
                canvas.image()[static_cast<size_t>( vy + 32 - i ) * size + static_cast<size_t>( vx - dx )] = 0xFF808080u;
                canvas.image()[static_cast<size_t>( vy + 32 - i ) * size + static_cast<size_t>( vx + dx )] = 0xFF808080u;
            }
            const auto blit = [&]( const AdvObject::Model & model, const int32_t index ) {
                const AdvObject::Image * image = model.image( index );
                if ( image == nullptr )
                    return;
                for ( int32_t y = 0; y < image->height; ++y )
                    for ( int32_t x = 0; x < image->width; ++x ) {
                        const size_t at = static_cast<size_t>( y ) * static_cast<size_t>( image->width ) + static_cast<size_t>( x );
                        const int32_t px = vx + model.offsetX + image->left + x, py = vy + model.offsetY + image->top + y;
                        if ( image->alpha[at] == 0 || px < 0 || py < 0 || px >= size || py >= size )
                            continue;
                        const uint16_t c = image->color[at];
                        canvas.image()[static_cast<size_t>( py ) * size + static_cast<size_t>( px )]
                            = 0xFF000000u | ( ( c >> 11 & 31u ) << 19 ) | ( ( c >> 5 & 63u ) << 10 ) | ( ( c & 31u ) << 3 );
                    }
                std::cout << "  image " << index << " " << image->width << "x" << image->height << " at " << model.offsetX + image->left << ","
                          << model.offsetY + image->top << std::endl;
            };
            std::cout << "ring:" << std::endl;
            blit( *ring, ring->frameImages.empty() ? 0 : ring->frameImages.front() );
            std::cout << resource << " facing " << argv[3] << ":" << std::endl;
            blit( *actor, actor->baseFrame );
            blit( *actor, actor->frameImages.empty() ? 0 : actor->frameImages.front() );
            canvas.image()[static_cast<size_t>( vy ) * size + vx] = 0xFF0000FFu;
            canvas.image()[static_cast<size_t>( vy + 16 ) * size + vx] = 0xFFFF0000u; // tile centre
            engine4heroes::save( canvas, argv[4] );
            return EXIT_SUCCESS;
        }
        if ( argc >= 5 && std::string( argv[1] ) == "--shot-objects" ) {
            // <cell> <columns> <out.bmp> <adv_object resource...>: draws each object's first frame
            // in its own <cell>x<cell> box of a grid, in the order given, with the box's centre on
            // the object's anchor - for looking at small object art (the movement arrows) and at
            // where it sits relative to the tile it is placed on.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t cell = std::atoi( argv[2] );
            const int32_t columns = std::max( 1, std::atoi( argv[3] ) );
            const int32_t count = argc - 5;
            const int32_t rows = ( count + columns - 1 ) / columns;
            engine4heroes::Image canvas( cell * columns, cell * rows );
            canvas.fill( 0xFF202020u );
            for ( int32_t i = 0; i < count; ++i ) {
                const int32_t boxX = ( i % columns ) * cell;
                const int32_t boxY = ( i / columns ) * cell;
                // A one-pixel grid line and a cross at the anchor point.
                engine4heroes::Fill( canvas, boxX, boxY, cell, 1, 0xFF404040u );
                engine4heroes::Fill( canvas, boxX, boxY, 1, cell, 0xFF404040u );
                engine4heroes::Fill( canvas, boxX + cell / 2 - 4, boxY + cell / 2, 9, 1, 0xFF0000FFu );
                engine4heroes::Fill( canvas, boxX + cell / 2, boxY + cell / 2 - 4, 1, 9, 0xFF0000FFu );
                AdvObject::Model model;
                std::string error;
                if ( !AdvObject::parse( Assets::getRawResource( argv[5 + i] ), model, error ) ) {
                    std::cerr << argv[5 + i] << ": " << error << std::endl;
                    continue;
                }
                std::cout << argv[5 + i] << ": " << model.images.size() << " images, bounds " << model.boundsLeft << "," << model.boundsTop << ".."
                          << model.boundsRight << "," << model.boundsBottom << ", offset " << model.offsetX << "," << model.offsetY << std::endl;
                for ( const AdvObject::Image & image : model.images ) {
                    std::cout << "    \"" << image.name << "\" " << image.width << "x" << image.height << " at " << image.left << "," << image.top << std::endl;
                }
                if ( model.images.empty() )
                    continue;
                const AdvObject::Image & image = model.images.front();
                for ( int32_t y = 0; y < image.height; ++y ) {
                    for ( int32_t x = 0; x < image.width; ++x ) {
                        const uint8_t alpha = image.alpha[static_cast<size_t>( y ) * static_cast<size_t>( image.width ) + static_cast<size_t>( x )];
                        if ( alpha == 0 )
                            continue;
                        const int32_t px = boxX + cell / 2 + model.offsetX + image.left + x;
                        const int32_t py = boxY + cell / 2 + model.offsetY + image.top + y;
                        if ( px < boxX || px >= boxX + cell || py < boxY || py >= boxY + cell )
                            continue;
                        const uint16_t colour = image.color[static_cast<size_t>( y ) * static_cast<size_t>( image.width ) + static_cast<size_t>( x )];
                        canvas.image()[static_cast<size_t>( py ) * static_cast<size_t>( canvas.width() ) + static_cast<size_t>( px )]
                            = TerrainRaster::rgb565ToImagePixel( colour );
                    }
                }
            }
            engine4heroes::save( canvas, argv[4] );
            return EXIT_SUCCESS;
        }
        if ( argc == 5 && std::string( argv[1] ) == "--dump-raw-frame" ) {
            // Temporary diagnostic: dump one raw resource frame exactly as returned by
            // Assets::getImage(), with none of our blending/mirroring/dilation applied - to check
            // whether an artifact seen in a rendered screenshot already exists in the source art.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t imageId = std::atoi( argv[2] );
            const uint32_t frameIndex = static_cast<uint32_t>( std::atoi( argv[3] ) );
            const auto & sprite = Assets::getImage( imageId, frameIndex );
            if ( sprite.empty() ) {
                std::cerr << "Empty sprite for imageId=" << imageId << " frameIndex=" << frameIndex << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t w = sprite.width();
            const int32_t h = sprite.height();
            const int32_t rowBytes = ( w * 3 + 3 ) & ~3;
            const uint32_t pixelDataSize = static_cast<uint32_t>( rowBytes * h );
            const uint32_t fileSize = 54 + pixelDataSize;
            std::ofstream out( argv[4], std::ios::binary );
            const auto putU16 = [&out]( const uint16_t v ) { out.write( reinterpret_cast<const char *>( &v ), 2 ); };
            const auto putU32 = [&out]( const uint32_t v ) { out.write( reinterpret_cast<const char *>( &v ), 4 ); };
            out.put( 'B' );
            out.put( 'M' );
            putU32( fileSize );
            putU32( 0 );
            putU32( 54 );
            putU32( 40 );
            putU32( static_cast<uint32_t>( w ) );
            putU32( static_cast<uint32_t>( h ) );
            putU16( 1 );
            putU16( 24 );
            putU32( 0 );
            putU32( pixelDataSize );
            putU32( 2835 );
            putU32( 2835 );
            putU32( 0 );
            putU32( 0 );
            std::vector<uint8_t> row_( rowBytes, 0 );
            const uint32_t * pixels = sprite.image();
            for ( int32_t y = h - 1; y >= 0; --y ) {
                for ( int32_t x = 0; x < w; ++x ) {
                    const uint32_t v = pixels[y * w + x];
                    const bool opaque = ( v >> 24 ) != 0;
                    row_[x * 3 + 0] = opaque ? static_cast<uint8_t>( ( v >> 16 ) & 0xFF ) : 255; // B (magenta bg for transparent)
                    row_[x * 3 + 1] = opaque ? static_cast<uint8_t>( ( v >> 8 ) & 0xFF ) : 0; // G
                    row_[x * 3 + 2] = opaque ? static_cast<uint8_t>( v & 0xFF ) : 255; // R
                }
                out.write( reinterpret_cast<const char *>( row_.data() ), rowBytes );
            }
            std::cout << "Wrote " << argv[4] << " (" << w << "x" << h << ")" << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--dump-terrain-patches" ) {
            Game::dumpTerrainPatchesForTesting( argv[2], std::cout );
            return EXIT_SUCCESS;
        }
        if ( argc == 6 && std::string( argv[1] ) == "--dump-synthetic-terrain" ) {
            // Temporary diagnostic: render a widthxheight mosaic of a single terrain resource's
            // patch layers only, on a flat map with no boundaries, through the same 16-bit
            // pipeline as the adventure map. Takes the .h4c terrainCode (e.g. 1 = grass).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const int16_t terrainCode = static_cast<int16_t>( std::atoi( argv[2] ) );
            const int32_t variant = ( terrainCode >> 8 ) & 1;
            if ( TerrainAssets::terrainResource( terrainCode & 0xFF, variant, 0 ) == nullptr ) {
                std::cerr << "Unrecognized terrainCode=" << terrainCode << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t width = std::atoi( argv[3] );
            const int32_t height = std::atoi( argv[4] );
            const engine4heroes::Image image = Game::renderSyntheticTerrainForTesting( terrainCode, width, height );
            if ( image.empty() ) {
                std::cerr << "Unable to render synthetic terrain." << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t w = image.width();
            const int32_t h = image.height();
            const int32_t rowBytes = ( w * 3 + 3 ) & ~3;
            const uint32_t pixelDataSize = static_cast<uint32_t>( rowBytes * h );
            const uint32_t fileSize = 54 + pixelDataSize;
            std::ofstream out( argv[5], std::ios::binary );
            const auto putU16 = [&out]( const uint16_t v ) { out.write( reinterpret_cast<const char *>( &v ), 2 ); };
            const auto putU32 = [&out]( const uint32_t v ) { out.write( reinterpret_cast<const char *>( &v ), 4 ); };
            out.put( 'B' );
            out.put( 'M' );
            putU32( fileSize );
            putU32( 0 );
            putU32( 54 );
            putU32( 40 );
            putU32( static_cast<uint32_t>( w ) );
            putU32( static_cast<uint32_t>( h ) );
            putU16( 1 );
            putU16( 24 );
            putU32( 0 );
            putU32( pixelDataSize );
            putU32( 2835 );
            putU32( 2835 );
            putU32( 0 );
            putU32( 0 );
            std::vector<uint8_t> row_( rowBytes, 0 );
            const uint32_t * pixels = image.image();
            for ( int32_t y = h - 1; y >= 0; --y ) {
                for ( int32_t x = 0; x < w; ++x ) {
                    const uint32_t v = pixels[y * w + x];
                    row_[x * 3 + 0] = static_cast<uint8_t>( ( v >> 16 ) & 0xFF );
                    row_[x * 3 + 1] = static_cast<uint8_t>( ( v >> 8 ) & 0xFF );
                    row_[x * 3 + 2] = static_cast<uint8_t>( v & 0xFF );
                }
                out.write( reinterpret_cast<const char *>( row_.data() ), rowBytes );
            }
            std::cout << "Wrote " << argv[5] << " (" << w << "x" << h << ")" << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 7 && std::string( argv[1] ) == "--dump-region-blend" ) {
            // Temporary diagnostic: render a square region of tiles (with blending) exactly as
            // the adventure map screen does, into an offscreen image, and save it as an
            // uncompressed 24-bit BMP - for comparing against real reference screenshots without
            // needing to click through a live window.
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t centerRow = std::atoi( argv[3] );
            const int32_t centerCol = std::atoi( argv[4] );
            const int32_t radius = std::atoi( argv[5] );
            const engine4heroes::Image image = Game::renderRegionForTesting( argv[2], centerRow, centerCol, radius );
            if ( image.empty() ) {
                std::cerr << "Unable to render region." << std::endl;
                return EXIT_FAILURE;
            }
            const int32_t w = image.width();
            const int32_t h = image.height();
            const int32_t rowBytes = ( w * 3 + 3 ) & ~3;
            const uint32_t pixelDataSize = static_cast<uint32_t>( rowBytes * h );
            const uint32_t fileSize = 54 + pixelDataSize;
            std::ofstream out( argv[6], std::ios::binary );
            const auto putU16 = [&out]( const uint16_t v ) { out.write( reinterpret_cast<const char *>( &v ), 2 ); };
            const auto putU32 = [&out]( const uint32_t v ) { out.write( reinterpret_cast<const char *>( &v ), 4 ); };
            out.put( 'B' );
            out.put( 'M' );
            putU32( fileSize );
            putU32( 0 );
            putU32( 54 );
            putU32( 40 );
            putU32( static_cast<uint32_t>( w ) );
            putU32( static_cast<uint32_t>( h ) );
            putU16( 1 );
            putU16( 24 );
            putU32( 0 );
            putU32( pixelDataSize );
            putU32( 2835 );
            putU32( 2835 );
            putU32( 0 );
            putU32( 0 );
            std::vector<uint8_t> row_( rowBytes, 0 );
            const uint32_t * pixels = image.image();
            for ( int32_t y = h - 1; y >= 0; --y ) {
                for ( int32_t x = 0; x < w; ++x ) {
                    const uint32_t v = pixels[y * w + x];
                    row_[x * 3 + 0] = static_cast<uint8_t>( ( v >> 16 ) & 0xFF ); // B
                    row_[x * 3 + 1] = static_cast<uint8_t>( ( v >> 8 ) & 0xFF ); // G
                    row_[x * 3 + 2] = static_cast<uint8_t>( v & 0xFF ); // R
                }
                out.write( reinterpret_cast<const char *>( row_.data() ), rowBytes );
            }
            std::cout << "Wrote " << argv[6] << " (" << w << "x" << h << ")" << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--validate-h4s" ) {
            GameSave::State state;
            const bool success = GameSave::loadFile( argv[2], state );
            std::cout << ( success ? "Valid H4S save: " : "Invalid H4S save: " ) << argv[2] << std::endl;
            return success ? EXIT_SUCCESS : EXIT_FAILURE;
        }

        InitConfigDir();
        ReadConfigs();

        const engine4heroes::HardwareInitializer hardwareInitializer;
        Logging::InitLog();

        COUT( GetCaption() )

        const std::set<engine4heroes::SystemInitializationComponent> coreComponents{ engine4heroes::SystemInitializationComponent::Audio,
                                                                                     engine4heroes::SystemInitializationComponent::Video };

        const engine4heroes::CoreInitializer coreInitializer( coreComponents );

        const DisplayInitializer displayInitializer;

        if ( !Assets::initializeResources() ) {
            ERROR_LOG( "Startup stopped: game resources could not be loaded (see the message above)." )
            return EXIT_FAILURE;
        }

        if ( argc == 2 && std::string( argv[1] ) == "--dialog-resource-info" ) {
            for ( const int32_t id : { ImageId::LAYERS_NEW_GAME, ImageId::LAYERS_LOAD_GAME, ImageId::LAYERS_LARGE_BUTTON, ImageId::LAYERS_VERTICAL_SCROLL, ImageId::LAYERS_DIALOG_GENERIC, ImageId::LAYERS_BUTTON_OK, ImageId::LAYERS_BUTTON_CANCEL, ImageId::LAYERS_DIALOG_TITLE, ImageId::LAYERS_DIALOG_TITLE_SCROLL,
                                      ImageId::LAYERS_DIALOG_OPTIONS, ImageId::LAYERS_BUTTON_CHECKBOX, ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL,
                                      ImageId::LAYERS_OPTIONS_MENU, ImageId::LAYERS_OPTIONS, ImageId::LAYERS_CURL_SCROLL,
                                      ImageId::LAYERS_DIALOG_SCROLL_MENU, ImageId::LAYERS_SCROLL_MENU, ImageId::LAYERS_LOAD_GAME, ImageId::LAYERS_LARGE_BUTTON, ImageId::LAYERS_VERTICAL_SCROLL, ImageId::LAYERS_NEW_GAME } ) {
                std::cout << Assets::getImageString( id ) << std::endl;
                for ( uint32_t index = 0;; ++index ) {
                    const auto & image = Assets::getImage( id, index );
                    if ( image.empty() )
                        break;
                    std::cout << "  " << index << ": " << image.width() << 'x' << image.height() << " @ " << image.x() << ',' << image.y() << std::endl;
                    engine4heroes::save( image, std::string( Assets::getImageString( id ) ) + "." + std::to_string( index ) + ".png" );
                }
            }
            return EXIT_SUCCESS;
        }

        const AudioManager::AudioInitializer audioInitializer;
        if ( argc == 2 && std::string( argv[1] ) == "--probe-music-ramp" ) {
            // Plays the grass terrain music with the adventure map's fades (no fade-in, 15 s crossfade),
            // opens a town at 5 s (its music, 3 s crossfade), leaves it at 12 s (grass back, 3 s) and
            // switches to snow at 18 s, printing the streamed music's loudness (the voices' combined power as a
            // gain; 0 when the music is off the faded stream) and the loudest decoded sample every second.
            AudioManager::PlayMusicAsync( AudioId::TERRAIN_GRASS, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE, 0, 15000 );
            for ( int second = 0; second < 36; ++second ) {
                if ( second == 5 )
                    AudioManager::PlayMusicAsync( AudioId::TOWN_LIFE, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE, 0, Game::townMusicCrossfadeMs );
                if ( second == 12 )
                    AudioManager::PlayMusicAsync( AudioId::TERRAIN_GRASS, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE, 0, Game::townMusicCrossfadeMs );
                if ( second == 18 )
                    AudioManager::PlayMusicAsync( AudioId::TERRAIN_SNOW, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE, 0, 15000 );
                std::this_thread::sleep_for( std::chrono::seconds( 1 ) );
                std::cout << second + 1 << " s: gain " << Music::currentGain() << ", decoded peak " << Music::decodedPeak() << ( Music::isPlaying() ? "" : " (not playing)" ) << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--probe-pickup-sounds" ) {
            // Plays the pickup sounds one by one over the grass music (a channel of -1 means the sound
            // did not load), then holds the music as a visit's dialog does and prints its gain.
            AudioManager::PlayMusicAsync( AudioId::TERRAIN_GRASS, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE, 0, 12500 );
            std::this_thread::sleep_for( std::chrono::seconds( 2 ) );
            for ( int id = AudioId::MISCELLANEOUS_PICK_UP_01; id <= AudioId::DIALOGUE_EXPERIENCE; ++id ) {
                std::cout << Assets::getAudioString( id ) << ": channel " << AudioManager::PlaySound( id ) << std::endl;
                std::this_thread::sleep_for( std::chrono::milliseconds( id >= AudioId::DIALOGUE_TREASURE ? 4000 : 1200 ) );
            }
            std::cout << "music gain " << Music::currentGain() << std::endl;
            {
                const AudioManager::MusicPause musicPause;
                std::this_thread::sleep_for( std::chrono::seconds( 1 ) );
                std::cout << "paused: gain " << Music::currentGain() << std::endl;
            }
            std::this_thread::sleep_for( std::chrono::seconds( 1 ) );
            std::cout << "resumed: gain " << Music::currentGain() << ", decoded peak " << Music::decodedPeak() << std::endl;
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-scenario-dialog" ) {
            Game::previewScenarioDialog();
            return EXIT_SUCCESS;
        }
        if ( ( argc == 2 || ( argc == 3 && std::string( argv[2] ) == "interactive" ) ) && std::string( argv[1] ) == "--preview-choice-dialog" ) {
            Game::previewChoiceDialog( argc == 3 );
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-materials-dialog" ) {
            Game::previewMaterialsDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-artifact-dialog" ) {
            Game::previewArtifactDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 5 && std::string( argv[1] ) == "--check-path" ) {
            // <map.h4c> <row,col> <row,col>: the land path between two TileGrid tiles of level 0,
            // step by step with its plane (bridges, ADVENTURE_MAP.md 57).
            if ( !Assets::initializeResources() ) {
                std::cerr << "Unable to initialize game resources." << std::endl;
                return EXIT_FAILURE;
            }
            try {
                const H4Map::MapData map = H4Map::parseFullMap( argv[2] );
                const auto coord = []( const char * text ) {
                    const char * comma = std::strchr( text, ',' );
                    return std::make_pair( std::atoi( text ), comma != nullptr ? std::atoi( comma + 1 ) : 0 );
                };
                const auto from = coord( argv[3] );
                const auto to = coord( argv[4] );
                return Game::checkPath( map, 0, from.first, from.second, to.first, to.second ) ? EXIT_SUCCESS : EXIT_FAILURE;
            }
            catch ( const std::exception & ex ) {
                std::cerr << ex.what() << std::endl;
                return EXIT_FAILURE;
            }
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-object-dialogs" ) {
            // The portal picker and the skill teachers' dialogs, saved as <name>-dialog-preview.png.
            Game::previewObjectDialogs();
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-stat-dialog" ) {
            // An adventure message with every hero-statistic icon, saved as materials-dialog-preview.png.
            Game::previewStatDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-question-dialog" ) {
            // A vein's build question (Okay / Cancel), saved as question-dialog-preview.png.
            Game::previewQuestionDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-wagon-dialog" ) {
            Game::previewWagonDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--preview-setup-dialog" ) {
            // <map.h4c>: the new-game setup screen for that map, saved as setup-preview.png.
            Game::previewScenarioSetupDialog( argv[2] );
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--scenario-resource-info" ) {
            for ( const int32_t id : { ImageId::SCENARIO_DIFFICULTY, ImageId::SCENARIO_VERSION } ) {
                for ( uint32_t index = 0;; ++index ) {
                    const auto & sprite = Assets::getImage( id, index );
                    if ( sprite.empty() ) break;
                    std::cout << Assets::getImageString( id ) << " " << index << " " << sprite.width() << "x" << sprite.height() << std::endl;
                    engine4heroes::save( sprite, std::string( Assets::getImageString( id ) ) + "." + std::to_string( index ) + ".png" );
                }
            }
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-load-dialog" ) {
            Game::previewLoadGameDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-save-dialog" ) {
            Game::previewSaveGameDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 3 && std::string( argv[1] ) == "--preview-info-dialog" ) {
            // <text>: the plain message box over the main menu, saved as quit-popup-preview.png.
            Game::previewInformationMessage( argv[2] );
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-quit-dialog" ) {
            Game::previewQuitDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-options-dialog" ) {
            Game::previewOptionsDialog();
            return EXIT_SUCCESS;
        }
        if ( argc == 2 && std::string( argv[1] ) == "--preview-options-scroll-menu" ) {
            Game::previewOptionsScrollMenu();
            return EXIT_SUCCESS;
        }

        const CursorRestorer cursorRestorer( true, Cursor::POINTER );

        engine4heroes::cursor().enableSoftwareEmulation( true );

        LocalEvent & eventHandler = LocalEvent::Get();
        eventHandler.setGlobalMouseMotionEventHook( Cursor::updateCursorPosition );
        eventHandler.setGlobalKeyDownEventHook( Game::globalKeyDownEvent );

        Game::HotKeysLoad( Configuration::getLastFoundFile( "", "engine4heroes.key" ) );

        try {
            if ( ( argc == 5 || argc == 6 ) && std::string( argv[1] ) == "--shot-map" ) {
                // <map.h4c> <topleft|topright|bottomleft|bottomright> <out.bmp>: opens the
                // adventure map, scrolls straight into that corner and saves the screen, so the
                // map edge, the map frame and the objects on the boundary rows can be checked
                // without driving the window by hand.
                Game::setAdventureCapture( argv[3], argv[4], argc == 6 ? std::atoi( argv[5] ) : 0 );
                Game::showAdventureMap( argv[2] );
                return EXIT_SUCCESS;
            }
            if ( argc == 7 && std::string( argv[1] ) == "--shot-setup" ) {
                // <map.h4c> <game seed> <colour 0-5> <view> <out.bmp>: like --shot-map, but the game
                // starts as the setup screen would with that colour human (its hero is the one played)
                // and that seed (the random towns/heroes of a logged game).
                Game::GameSetup setup;
                Game::PlayerSetup human;
                human.color = static_cast<uint8_t>( std::atoi( argv[4] ) );
                human.human = true;
                setup.players.push_back( human );
                Game::setAdventureCapture( argv[5], argv[6], 0 );
                Game::showAdventureMap( argv[2], static_cast<uint32_t>( std::strtoul( argv[3], nullptr, 10 ) ), &setup );
                return EXIT_SUCCESS;
            }
            if ( argc == 5 && std::string( argv[1] ) == "--check-map-release" ) {
                // <map.h4c> <view> <out prefix>: opens the map, captures, leaves (which releases the
                // art caches - Game::showAdventureMap's MapResourceReleaser), then opens it again in
                // the same process and captures the same view. The two screens must be identical:
                // anything still pointing into a released cache would crash or draw garbage.
                const std::string first = std::string( argv[4] ) + "-1.bmp", second = std::string( argv[4] ) + "-2.bmp";
                Game::setAdventureCapture( argv[3], first, 0 );
                Game::showAdventureMap( argv[2] );
                Game::setAdventureCapture( argv[3], second, 0 );
                Game::showAdventureMap( argv[2] );
                std::ifstream a( first, std::ios::binary ), b( second, std::ios::binary );
                const std::vector<char> bytesA( ( std::istreambuf_iterator<char>( a ) ), std::istreambuf_iterator<char>() );
                const std::vector<char> bytesB( ( std::istreambuf_iterator<char>( b ) ), std::istreambuf_iterator<char>() );
                const bool same = !bytesA.empty() && bytesA == bytesB;
                std::cout << ( same ? "reopened map renders identically" : "MISMATCH after reopening the map" ) << std::endl;
                return same ? EXIT_SUCCESS : EXIT_FAILURE;
            }
            if ( ( argc == 3 || argc == 4 ) && std::string( argv[1] ) == "--play-map" ) {
                // <map.h4c> [<game seed>]: skips the menus and starts a game on that map directly -
                // a new world each time, or, with the seed a game logged at its start, that same one.
                Game::showAdventureMap( argv[2], argc == 4 ? static_cast<uint32_t>( std::strtoul( argv[3], nullptr, 10 ) ) : Game::newGameSeed() );
                return EXIT_SUCCESS;
            }
            Game::openMainMenu();
        }
        catch ( const engine4heroes::InvalidDataResources & ex ) {
            ERROR_LOG( ex.what() )
            // displayMissingResourceWindow();
            return EXIT_FAILURE;
        }
    }
    catch ( const std::exception & ex ) {
        ERROR_LOG( "Exception '" << ex.what() << "' occurred during application runtime." )
        return EXIT_FAILURE;
    }
    catch ( ... ) {
        ERROR_LOG( "An unknown exception occurred during application runtime." )
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
