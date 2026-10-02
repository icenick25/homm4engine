/***************************************************************************
 *   engine4heroes: https://github.com/ihhub/engine4heroes                 *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2022 - 2025                                             *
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

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Music
{
    enum class PlaybackMode : uint8_t;
}

namespace AudioManager
{
    class AudioInitializer
    {
    public:
        AudioInitializer();

        ~AudioInitializer();
    };

    // Useful for restoring background music after playing short-term music effects.
    // Please note that this class will attempt to restore playback of the music track
    // that was last requested to play at the time of initialization of an instance of
    // this class, which is not necessarily the same music track that was actually
    // playing at the time. With a crossfade (fadeInMs / crossfadeMs as PlayMusicAsync) the track
    // comes back through the faded stream, so later crossfades still have something to fade from.
    class MusicRestorer
    {
    public:
        MusicRestorer();
        MusicRestorer( const int fadeInMs, const int crossfadeMs );
        MusicRestorer( const MusicRestorer & ) = delete;

        ~MusicRestorer();

        MusicRestorer & operator=( const MusicRestorer & ) = delete;

    private:
        const int _music;
        const int _fadeInMs{ -1 };
        const int _crossfadeMs{ -1 };
    };

    // Holds the music, silent, while an instance lives: heroes4.exe's message dialogs stop the music
    // (FUN_007A41B0 / FUN_007A4620), play their own sound and restore the music afterwards
    // (FUN_007A4390). The track carries on from where it was.
    class MusicPause
    {
    public:
        MusicPause();
        MusicPause( const MusicPause & ) = delete;

        ~MusicPause();

        MusicPause & operator=( const MusicPause & ) = delete;
    };

    struct AudioLoopEffectInfo
    {
        AudioLoopEffectInfo() = default;

        AudioLoopEffectInfo( const int16_t angle_, const uint8_t distance_ )
            : angle( angle_ )
            , distance( distance_ )
        {
            // Do nothing.
        }

        bool operator==( const AudioLoopEffectInfo & other ) const
        {
            return other.angle == angle && other.distance == distance;
        }

        int16_t angle{ 0 };
        uint8_t distance{ 0 };
    };

    void playLoopSoundsAsync( std::map<int, std::vector<AudioLoopEffectInfo>> soundEffects );

    // Returns the ID of the channel occupied by the sound being played, or a negative value (-1) in case of failure.
    int PlaySound( const int soundType );
    void PlaySoundAsync( const int soundType );
    // Plays a sound once by its resource name ("sound.skeleton.die.h4d"): the channel, or -1.
    int playSoundResource( const std::string & resource );

    void PlayMusic( const int trackId, const Music::PlaybackMode playbackMode );
    // fadeInMs: how long this track fades in from silence, crossfadeMs: how long it crossfades with
    // the track playing; negative for neither (the usual short fade-in and an immediate switch).
    void PlayMusicAsync( const int trackId, const Music::PlaybackMode playbackMode, const int fadeInMs = -1, const int crossfadeMs = -1 );

    // Assumes that the current music track is looped and should be resumed.
    //
    // TODO: Is subject to a (minor) race condition when called while the playback
    // TODO: of a new music track is being started in the AsyncSoundManager's worker
    // TODO: thread. In this case, the wrong music track (the one that is actually
    // TODO: being played at the moment, and not the one that is being prepared by
    // TODO: the worker thread for playback) may be played.
    void PlayCurrentMusic();

    // One adventure-map object's ambient loop (ADVENTURE_MAP.md 43y): `key` names the object,
    // `resource` its sound ("sound.adv_object.campfire.h4d"), `gain` its volume, 0-1, before the
    // sound volume setting.
    struct AmbientSound
    {
        uint64_t key{ 0 };
        std::string resource;
        double gain{ 0.0 };
    };

    // Makes exactly these ambient loops play: starts the new ones, sets the volume of the others and
    // stops those no longer listed. An empty list stops them all.
    void setAmbientSounds( const std::vector<AmbientSound> & sounds );


    // The sound of the played army moving (heroes4.exe FUN_00545AC0 picks it, "hero ship.walk" for a
    // ship - ADVENTURE_MAP.md 58b): looped from the moment the army sets off until it stands.
    // `resource` names the sound; an empty one, or stopMoveSound(), ends it.
    void setMoveSound( const std::string & resource );
    void stopMoveSound();
    void stopSounds();
    void ResetAudio();
}
