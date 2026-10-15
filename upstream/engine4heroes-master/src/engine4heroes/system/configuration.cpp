/***************************************************************************
 *   engine4heroes: https://github.com/ihhub/engine4heroes                 *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2021 - 2022                                             *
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

#include "configuration.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

#if defined( MACOS_APP_BUNDLE )
#include <CoreFoundation/CoreFoundation.h>
#endif

#include "logging.h"
#include "render_processor.h"
#include "serialize.h"
#include "system.h"
#include "tinyconfig.h"
#include "version.h"

#define STRINGIFY( DEF ) #DEF
#define EXPANDDEF( DEF ) STRINGIFY( DEF )

namespace
{
    const std::string optionResolution{ "resolution" };
    const std::string optionFullscreen{ "fullscreen" };
    const std::string optionDebug{ "debug" };
    const std::string optionLanguage{ "lang" };
    const std::string optionSystemInfo{ "system info" };
    const std::string option3DAudio{ "3d audio" };
    const std::string optionMusicVolume{ "music volume" };
    const std::string optionSoundVolume{ "sound volume" };
    const std::string optionTextSupportMode{ "text support mode" };
    const std::string optionCursorSoftwareRendering{ "cursor soft rendering" };
    const std::string optionScreenScalingType{ "screen scaling type" };
    const std::string optionFirstRun{ "first time game run" };
    const std::string optionArmySpeed{ "army_speed" };
    const std::string optionCombatSpeed{ "combat_speed" };
    const std::string optionEnemySpeed{ "enemy_speed" };
    const std::string optionQuickCombat{ "quick_combat" };
    // The shroud over the adventure map (heroes4.exe's "enable_shroud", DAT_00A75650; F10 toggles it).
    const std::string optionShroud{ "enable_shroud" };
    const std::string optionShowCoordinates{ "show_coordinates" };
    const std::string optionMovementReminder{ "army_movement_reminder" };
    const std::string optionShowMovementPath{ "show_move_path" };
    const std::string optionShowAnimations{ "adventure_animations" };
    const std::string optionHighFps{ "high_fps" };
    const std::string optionVSync{ "vsync" };
}

Configuration & Configuration::instance()
{
    static Configuration conf;
    return conf;
}

std::string Configuration::getVersion()
{
    return std::to_string( MAJOR_VERSION ) + '.' + std::to_string( MINOR_VERSION ) + '.' + std::to_string( INTERMEDIATE_VERSION );
}

int32_t Configuration::combatSpeedPercent() const
{
    return static_cast<int32_t>( std::lround( 100.0 * std::pow( 2.0, _combatSpeed / 2.0 ) ) );
}

int32_t Configuration::armySpeedPercent() const
{
    return static_cast<int32_t>( std::lround( 100.0 * std::pow( 2.0, _armySpeed / 2.0 ) ) );
}

const std::vector<std::string> & Configuration::getRootDirs()
{
    static const std::vector<std::string> rootDirs = []() {
        std::vector<std::string> result;

#ifdef ENGINE4HEROES_DATA
        // Macro-defined path.
        result.emplace_back( EXPANDDEF( ENGINE4HEROES_DATA ) );
#endif

#if defined( __IPHONEOS__ )
        // IOS application should have all resources within the application folder.
        result.emplace_back( "." );
#endif

        // Environment variable.
        const char * dataEnvPath = getenv( "ENGINE4HEROES_DATA" );
        if ( dataEnvPath != nullptr && std::find( result.begin(), result.end(), dataEnvPath ) == result.end() ) {
            result.emplace_back( dataEnvPath );
        }

        // The location of the application.
        std::string appPath = System::GetParentDirectory( Configuration::instance()._programPath );
        if ( std::find( result.begin(), result.end(), appPath ) == result.end() ) {
            result.emplace_back( std::move( appPath ) );
        }

#if defined( MACOS_APP_BUNDLE )
        // macOS app bundle Resources directory
        char resourcePath[PATH_MAX];

        CFURLRef resourcesURL = CFBundleCopyResourcesDirectoryURL( CFBundleGetMainBundle() );
        if ( CFURLGetFileSystemRepresentation( resourcesURL, TRUE, reinterpret_cast<UInt8 *>( resourcePath ), PATH_MAX )
             && std::find( result.begin(), result.end(), resourcePath ) == result.end() ) {
            result.emplace_back( resourcePath );
        }
        else {
            ERROR_LOG( "Unable to get app bundle path" )
        }
        CFRelease( resourcesURL );
#endif

        // User config directory.
        std::string configPath = System::GetConfigDirectory( "homm4engine" );
        if ( std::find( result.begin(), result.end(), configPath ) == result.end() ) {
            result.emplace_back( std::move( configPath ) );
        }

        // User data directory.
        std::string dataPath = System::GetDataDirectory( "homm4engine" );
        if ( std::find( result.begin(), result.end(), dataPath ) == result.end() ) {
            result.emplace_back( std::move( dataPath ) );
        }

        // Remove all paths that are not directories. Empty path should not be removed because it in fact means the current directory.
        result.erase( std::remove_if( result.begin(), result.end(), []( const std::string & path ) { return !path.empty() && !System::IsDirectory( path ); } ),
                      result.end() );

        return result;
    }();

    return rootDirs;
}

ListFiles Configuration::findFiles( const std::string & prefixDir, const std::string & fileNameFilter, const bool exactMatch )
{
    ListFiles res;

    for ( const std::string & dir : getRootDirs() ) {
        const std::string path = !prefixDir.empty() ? System::concatPath( dir, prefixDir ) : dir;

        if ( System::IsDirectory( path ) ) {
            if ( exactMatch ) {
                res.FindFileInDir( path, fileNameFilter );
            }
            else {
                res.ReadDir( path, fileNameFilter );
            }
        }
    }

    return res;
}

std::string Configuration::getLastFoundFile( const std::string & prefix, const std::string & name )
{
    const ListFiles & files = findFiles( prefix, name, true );
    return files.empty() ? name : files.back();
}

bool Configuration::save( const std::string_view fileName ) const
{
    if ( fileName.empty() ) {
        return false;
    }

    StreamFile fileStream;
    if ( !fileStream.open( System::concatPath( System::GetConfigDirectory( "homm4engine" ), fileName ), "w" ) ) {
        return false;
    }

    const std::string data = generateConfigFile();

    fileStream.putRaw( data.data(), data.size() );

    return true;
}

bool Configuration::load( const std::string_view fileName )
{
    TinyConfig config( '=', '#' );

    if ( !config.Load( std::string( fileName ) ) ) {
        return false;
    }

    if ( config.Exists( optionFullscreen ) ) {
        setFullScreen( config.StrParams( optionFullscreen ) == "on" );
    }

    if ( config.Exists( optionSystemInfo ) ) {
        setSystemInfo( config.StrParams( optionSystemInfo ) == "on" );
    }

    if ( config.Exists( optionCursorSoftwareRendering ) ) {
        _isCursorSoftwareRenderingEnabled = ( config.StrParams( optionCursorSoftwareRendering ) == "on" );
        engine4heroes::cursor().enableSoftwareEmulation( _isCursorSoftwareRenderingEnabled );
    }

    if ( config.Exists( optionScreenScalingType ) ) {
        setNearestScreenScaling( config.StrParams( optionScreenScalingType ) == "nearest" );
    }

    if ( config.Exists( optionTextSupportMode ) ) {
        setTextSupportMode( config.StrParams( optionTextSupportMode ) == "on" );
    }

    if ( config.Exists( optionMusicVolume ) ) {
        setMusicVolume( config.IntParams( optionMusicVolume ) );
    }

    if ( config.Exists( optionSoundVolume ) ) {
        setSoundVolume( config.IntParams( optionSoundVolume ) );
    }

    if ( config.Exists( option3DAudio ) ) {
        set3DAudio( config.StrParams( option3DAudio ) == "on" );
    }

    if ( config.Exists( optionResolution ) ) {
        _resolutionInfo = config.ResolutionParams( optionResolution, { engine4heroes::Display::DEFAULT_WIDTH, engine4heroes::Display::DEFAULT_HEIGHT } );
    }

    if ( config.Exists( optionFirstRun ) && config.StrParams( optionFirstRun ) == "off" ) {
        _isFirstGameRun = false;
    }

    if ( config.Exists( optionArmySpeed ) ) setArmySpeed( config.IntParams( optionArmySpeed ) );
    if ( config.Exists( optionCombatSpeed ) ) setCombatSpeed( config.IntParams( optionCombatSpeed ) );
    if ( config.Exists( optionEnemySpeed ) ) setEnemySpeed( config.IntParams( optionEnemySpeed ) );
    if ( config.Exists( optionQuickCombat ) ) setQuickCombat( config.IntParams( optionQuickCombat ) != 0 );
    if ( config.Exists( optionShroud ) ) setShroud( config.IntParams( optionShroud ) != 0 );
    if ( config.Exists( optionShowCoordinates ) ) setShowCoordinates( config.IntParams( optionShowCoordinates ) != 0 );
    if ( config.Exists( optionMovementReminder ) ) setMovementReminder( config.IntParams( optionMovementReminder ) != 0 );
    if ( config.Exists( optionShowMovementPath ) ) setShowMovementPath( config.IntParams( optionShowMovementPath ) != 0 );
    if ( config.Exists( optionShowAnimations ) ) setShowAnimations( config.IntParams( optionShowAnimations ) != 0 );
    if ( config.Exists( optionHighFps ) ) setHighFps( config.IntParams( optionHighFps ) != 0 );
    if ( config.Exists( optionVSync ) ) setVSync( config.IntParams( optionVSync ) != 0 );

    return true;
}

void Configuration::setFullScreen( const bool enable )
{
    if ( enable != engine4heroes::engine().isFullScreen() ) {
        engine4heroes::engine().toggleFullScreen();
        engine4heroes::Display::instance().render();

        _isFullScreen = !_isFullScreen;
    }
}

void Configuration::setVSync( const bool enable )
{
    _vsync = enable;
    engine4heroes::engine().setVSync( enable );
}

void Configuration::setTextSupportMode( const bool enable )
{
    _isTextSupportModeEnabled = enable;

    Logging::setTextSupportMode( _isTextSupportModeEnabled );
}

void Configuration::setSystemInfo( const bool enable )
{
    _isSystemInfoEnabled = enable;
    if ( _isSystemInfoEnabled ) {
        engine4heroes::RenderProcessor::instance().enableRenderers();
    }
    else {
        engine4heroes::RenderProcessor::instance().disableRenderers();
    }
}

void Configuration::setNearestScreenScaling( const bool enable )
{
    _isScreenScalingNearest = enable;

    auto & engine = engine4heroes::engine();
    if ( _isScreenScalingNearest != engine.isNearestScaling() ) {
        engine.setNearestScaling( enable );
    }
}

std::string Configuration::generateConfigFile() const
{
    std::ostringstream os;

    os << "# engine4heroes configuration file (saved by version " << getVersion() << ")" << std::endl;
    os << std::endl
       << "# !!! WARNING !!!" << std::endl
       << "# Only modify this file if you are absolutely sure of what you are doing!" << std::endl
       << "# !!! WARNING !!!" << std::endl;

    os << std::endl << "# Resolution: in-game width x height : on-screen width x height" << std::endl;
    os << optionResolution << " = " << _resolutionInfo.gameWidth << "x" << _resolutionInfo.gameHeight << ":" << _resolutionInfo.screenWidth << "x"
       << _resolutionInfo.screenHeight << std::endl;

    os << std::endl << "# Sound volume: 0 - 100" << std::endl;
    os << optionSoundVolume << " = " << _soundVolume << std::endl;

    os << std::endl << "# Music volume: 0 - 100" << std::endl;
    os << optionMusicVolume << " = " << _musicVolume << std::endl;

    os << std::endl << "# Toggle fullscreen mode: on/off" << std::endl;
    os << optionFullscreen << " = " << ( _isFullScreen ? "on" : "off" ) << std::endl;

    os << std::endl << "# Print debug messages (only for development, see src/engine/logging.h for possible values)" << std::endl;
    os << optionDebug << " = " << Logging::getDebugLevel() << std::endl;

    os << std::endl << "# Game language (an empty value means English)" << std::endl;
    os << optionLanguage << " = " << _gameLanguage << std::endl;

    os << std::endl << "# Enable text support mode that outputs extra information in console window: on/off" << std::endl;
    os << optionTextSupportMode << " = " << ( _isTextSupportModeEnabled ? "on" : "off" ) << std::endl;

    os << std::endl << "# Enable 3D audio for objects on Adventure Map: on/off" << std::endl;
    os << option3DAudio << " = " << ( _is3DAudioEnabled ? "on" : "off" ) << std::endl;

    os << std::endl << "# Display system information: on/off" << std::endl;
    os << optionSystemInfo << " = " << ( _isSystemInfoEnabled ? "on" : "off" ) << std::endl;

    os << std::endl << "# Enable cursor software rendering: on/off" << std::endl;
    os << optionCursorSoftwareRendering << " = " << ( _isCursorSoftwareRenderingEnabled ? "on" : "off" ) << std::endl;

    os << std::endl << "# Screen scaling type: nearest or linear" << std::endl;
    os << optionScreenScalingType << " = " << ( _isScreenScalingNearest ? "nearest" : "linear" ) << std::endl;

    os << std::endl << "# First time game run (show additional hints): on/off" << std::endl;
    os << optionFirstRun << " = " << ( _isFirstGameRun ? "on" : "off" ) << std::endl;

    os << std::endl << "# Heroes IV gameplay options" << std::endl;
    os << optionArmySpeed << " = " << _armySpeed << std::endl;
    os << optionCombatSpeed << " = " << _combatSpeed << std::endl;
    os << optionEnemySpeed << " = " << _enemySpeed << std::endl;
    os << optionQuickCombat << " = " << ( _quickCombat ? 1 : 0 ) << std::endl;
    os << optionShroud << " = " << ( _shroud ? 1 : 0 ) << std::endl;
    os << optionShowCoordinates << " = " << ( _showCoordinates ? 1 : 0 ) << std::endl;
    os << optionMovementReminder << " = " << ( _movementReminder ? 1 : 0 ) << std::endl;
    os << optionShowMovementPath << " = " << ( _showMovementPath ? 1 : 0 ) << std::endl;
    os << optionShowAnimations << " = " << ( _showAnimations ? 1 : 0 ) << std::endl;
    os << optionHighFps << " = " << ( _highFps ? 1 : 0 ) << std::endl;
    os << optionVSync << " = " << ( _vsync ? 1 : 0 ) << std::endl;

    return os.str();
}
