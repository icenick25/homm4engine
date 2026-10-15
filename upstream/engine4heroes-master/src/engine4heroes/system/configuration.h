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

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dir.h"
#include "screen.h"

class Configuration
{
public:
    static constexpr const char * configFileName = "homm4engine.cfg";

    static Configuration & instance();

    static std::string getVersion();

    static const std::vector<std::string> & getRootDirs();

    static ListFiles findFiles( const std::string & prefixDir, const std::string & fileNameFilter, const bool exactMatch );

    static std::string getLastFoundFile( const std::string & prefix, const std::string & name );

    bool save() const
    {
        return save( configFileName );
    }

    bool save( const std::string_view fileName ) const;

    bool load()
    {
        return load( configFileName );
    }

    bool load( const std::string_view fileName );

    void setProgramPath( const char * path )
    {
        if ( path == nullptr ) {
            return;
        }

        _programPath = path;
    }

    int32_t getSoundVolume() const
    {
        return _soundVolume;
    }

    void setSoundVolume( const int32_t volume )
    {
        _soundVolume = std::clamp( volume, 0, 100 );
    }

    int32_t getMusicVolume() const
    {
        return _musicVolume;
    }

    void setMusicVolume( const int32_t volume )
    {
        _musicVolume = std::clamp( volume, 0, 100 );
    }

    bool is3DAudioEnabled() const
    {
        return _is3DAudioEnabled;
    }

    void set3DAudio( const bool enable )
    {
        _is3DAudioEnabled = enable;
    }

    const std::string & getGameLanguage() const
    {
        return _gameLanguage;
    }

    bool setGameLanguage( std::string language )
    {
        _gameLanguage = std::move( language );

        // TODO: load a translation for this language.
        return true;
    }

    bool isFullScreen() const
    {
        return _isFullScreen;
    }

    void setFullScreen( const bool enable );

    void setTextSupportMode( const bool enable );

    bool isTextSupportModeEnabled() const
    {
        return _isTextSupportModeEnabled;
    }

    void setSystemInfo( const bool enable );

    bool isSystemInfoEnabled() const
    {
        return _isSystemInfoEnabled;
    }

    bool isCursorSoftwareRenderingEnabled() const
    {
        return _isCursorSoftwareRenderingEnabled;
    }

    void setNearestScreenScaling( const bool enable );

    bool isScreenScalingNearest() const
    {
        return _isScreenScalingNearest;
    }

    const engine4heroes::ResolutionInfo & getResolutionInfo() const
    {
        return _resolutionInfo;
    }

    void setResolutionInfo( const engine4heroes::ResolutionInfo & info )
    {
        _resolutionInfo = info;
    }

    // Army Speed is kept as the options slider's position, -2..6 as in heroes4.exe (FUN_007CB800
    // builds that slider with min -2, max 6). The game itself stores the percentage the position
    // stands for; armySpeedPercent() converts (UI.md, army speed).
    int32_t getArmySpeed() const { return _armySpeed; }
    // heroes4.exe FUN_006EBEC0: round( 100 * 2^(position / 2) ) - 50, 71, 100, 141, 200, 283, 400,
    // 566, 800. How fast the player's own armies move on the adventure map, 100 being the art's own
    // frame rate.
    int32_t armySpeedPercent() const;
    // Combat Speed: the same -2..6 slider (FUN_006EC340 builds it with min -2, max 6) and conversion; heroes4.exe keeps the
    // percentage (DAT_00A7564C, getter FUN_007C8EA0, default 150) and times every battle animation frame by
    // 100000 / (fps x percent) ms (COMBAT.md 12f, "Combat speed").
    int32_t getCombatSpeed() const { return _combatSpeed; }
    int32_t combatSpeedPercent() const;
    int32_t getEnemySpeed() const { return _enemySpeed; }
    void setArmySpeed( const int32_t value ) { _armySpeed = std::clamp( value, -2, 6 ); }
    void setCombatSpeed( const int32_t value ) { _combatSpeed = std::clamp( value, -2, 6 ); }
    void setEnemySpeed( const int32_t value ) { _enemySpeed = std::clamp( value, -2, 5 ); }

    bool isQuickCombatEnabled() const { return _quickCombat; }
    bool isShroudEnabled() const { return _shroud; }
    void setShroud( const bool value ) { _shroud = value; }
    bool isShowCoordinatesEnabled() const { return _showCoordinates; }
    bool isMovementReminderEnabled() const { return _movementReminder; }
    bool isShowMovementPathEnabled() const { return _showMovementPath; }
    bool isShowAnimationsEnabled() const { return _showAnimations; }
    bool isHighFpsEnabled() const { return _highFps; }
    bool isVSyncEnabled() const { return _vsync; }
    void setQuickCombat( const bool value ) { _quickCombat = value; }
    void setShowCoordinates( const bool value ) { _showCoordinates = value; }
    void setMovementReminder( const bool value ) { _movementReminder = value; }
    void setShowMovementPath( const bool value ) { _showMovementPath = value; }
    void setShowAnimations( const bool value ) { _showAnimations = value; }
    void setHighFps( const bool value ) { _highFps = value; }
    // Presents wait for the monitor refresh (no tearing). Applied to the renderer at once.
    void setVSync( bool enable );

    bool isFirstGameRun() const
    {
        return _isFirstGameRun;
    }

private:
    std::string _programPath;

    std::string _gameLanguage;

    int32_t _soundVolume{ 50 };
    int32_t _musicVolume{ 50 };
    int32_t _armySpeed{ 1 }; // heroes4.exe's default is 150%, i.e. position 1
    int32_t _combatSpeed{ 1 }; // heroes4.exe's default is 150%, i.e. position 1
    int32_t _enemySpeed{ 5 };

    engine4heroes::ResolutionInfo _resolutionInfo{ engine4heroes::Display::DEFAULT_WIDTH, engine4heroes::Display::DEFAULT_HEIGHT };

    bool _is3DAudioEnabled{ false };
    bool _isFullScreen{ false };
    bool _isTextSupportModeEnabled{ false };
    bool _isSystemInfoEnabled{ false };
    bool _isCursorSoftwareRenderingEnabled{ false };
    bool _isScreenScalingNearest{ false };
    bool _isFirstGameRun{ true };
    bool _quickCombat{ false };
    bool _shroud{ true };
    bool _showCoordinates{ false };
    bool _movementReminder{ true };
    bool _showMovementPath{ true };
    bool _showAnimations{ true };
    bool _highFps{ false };
    bool _vsync{ false };

    Configuration() = default;
    ~Configuration() = default;

    std::string generateConfigFile() const;
};
