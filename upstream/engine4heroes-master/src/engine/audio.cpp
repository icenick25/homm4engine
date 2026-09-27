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

#include "audio.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <ostream>
#include <utility>
#include <variant>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic push

#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wswitch-default"
#endif

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3_mixer/SDL_mixer.h>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

#include "core.h"
#include "logging.h"
#include "system.h"
#include "thread.h"
#include "timing.h"

namespace
{
    // The volume settings keep SDL2_mixer's scale: 0 to 128 (MIX_MAX_VOLUME), applied linearly.
    // SDL3_mixer takes the same thing as a gain, volume / maxVolume.
    constexpr int maxVolume = 128;

    // SDL2_mixer's default number of mixing channels (MIX_CHANNELS).
    constexpr int defaultChannelCount = 8;

    struct AudioSpec
    {
        // Notice: Value 22050 causes music distortion on Windows.
        int frequency = 44100;
        // Signed 16-bit samples with platform-dependent byte order
        SDL_AudioFormat format = SDL_AUDIO_S16;
        // Stereo audio support
        int channels = 2;
    };

    std::atomic<bool> isInitialized{ false };

    std::atomic<int> mixerChannelCount{ 0 };

    bool isMuted{ false };
    // The volumes the settings ask for, in SDL2_mixer units [0..maxVolume]; muting does not change them.
    int soundVolume{ maxVolume };
    int musicVolume{ maxVolume };

    int musicFadeInMs{ 0 };

    // This mutex protects all operations with audio. In order to avoid deadlocks, it shouldn't
    // be acquired in any callback functions that can be called by SDL_Mixer.
    std::recursive_mutex audioMutex;

    MIX_Mixer * mixer{ nullptr };
    // One track per mixing channel: the channel ID is the track's index.
    std::vector<MIX_Track *> soundTracks;
    // SDL_Mixer's own music.
    MIX_Track * musicTrack{ nullptr };
    // The faded music stream (see playStreamMusic()), fed on demand through streamSource.
    MIX_Track * streamTrack{ nullptr };
    SDL_AudioStream * streamSource{ nullptr };

    float gainOfVolume( const int volume )
    {
        return static_cast<float>( volume ) / static_cast<float>( maxVolume );
    }

    void applySoundGain( MIX_Track * track )
    {
        if ( !MIX_SetTrackGain( track, isMuted ? 0.0f : gainOfVolume( soundVolume ) ) ) {
            ERROR_LOG( "Failed to set the volume of a sound channel. The error: " << SDL_GetError() )
        }
    }

    void applyGains()
    {
        for ( MIX_Track * track : soundTracks ) {
            applySoundGain( track );
        }

        if ( !MIX_SetTrackGain( musicTrack, isMuted ? 0.0f : gainOfVolume( musicVolume ) ) ) {
            ERROR_LOG( "Failed to set the music volume. The error: " << SDL_GetError() )
        }
    }

    // Grows or shrinks the pool of sound channels. Channels beyond the new count are halted, as
    // Mix_AllocateChannels() did.
    void allocateSoundTracks( const int count )
    {
        while ( static_cast<int>( soundTracks.size() ) > count ) {
            MIX_DestroyTrack( soundTracks.back() );
            soundTracks.pop_back();
        }

        while ( static_cast<int>( soundTracks.size() ) < count ) {
            MIX_Track * track = MIX_CreateTrack( mixer );
            if ( track == nullptr ) {
                ERROR_LOG( "Failed to create a sound channel. The error: " << SDL_GetError() )
                break;
            }

            applySoundGain( track );
            soundTracks.push_back( track );
        }

        mixerChannelCount = static_cast<int>( soundTracks.size() );
    }

    MIX_Track * getSoundTrack( const int channelId )
    {
        if ( channelId < 0 || channelId >= static_cast<int>( soundTracks.size() ) ) {
            return nullptr;
        }

        return soundTracks[static_cast<size_t>( channelId )];
    }

    // Paused tracks count as busy, like paused channels in SDL2_mixer.
    bool isTrackBusy( MIX_Track * track )
    {
        return MIX_TrackPlaying( track ) || MIX_TrackPaused( track );
    }

    // SDL2_mixer's Mix_SetPosition() on a stereo output, as per-side gains: the side away from the
    // angle is attenuated (fully at 90 or 270 degrees), past 180 degrees the sides are exchanged,
    // and everything is scaled by ( 255 - distance ) / 255. SDL2_mixer exchanged the two channels
    // themselves; exchanging the gains is the same for the mono samples the game plays. No value
    // is returned for angle 0 and distance 0, which SDL2_mixer treated as no position at all.
    std::optional<MIX_StereoGains> getPositionGains( const int16_t angle, const uint8_t distance )
    {
        int normalizedAngle = angle % 360;
        if ( normalizedAngle < 0 ) {
            normalizedAngle += 360;
        }

        if ( normalizedAngle == 0 && distance == 0 ) {
            return std::nullopt;
        }

        int left = 255;
        int right = 255;

        if ( normalizedAngle < 90 ) {
            left = 255 - static_cast<int>( 255.0f * ( static_cast<float>( normalizedAngle ) / 89.0f ) );
        }
        else if ( normalizedAngle < 180 ) {
            left = static_cast<int>( 255.0f * ( static_cast<float>( normalizedAngle - 90 ) / 89.0f ) );
        }
        else if ( normalizedAngle < 270 ) {
            right = 255 - static_cast<int>( 255.0f * ( static_cast<float>( normalizedAngle - 180 ) / 89.0f ) );
        }
        else {
            right = static_cast<int>( 255.0f * ( static_cast<float>( normalizedAngle - 270 ) / 89.0f ) );
        }

        const float distanceGain = static_cast<float>( 255 - distance ) / 255.0f;

        MIX_StereoGains gains{ static_cast<float>( left ) / 255.0f * distanceGain, static_cast<float>( right ) / 255.0f * distanceGain };
        if ( normalizedAngle > 180 ) {
            std::swap( gains.left, gains.right );
        }

        return gains;
    }

    void applyPosition( MIX_Track * track, const std::optional<std::pair<int16_t, uint8_t>> & position )
    {
        const std::optional<MIX_StereoGains> gains = position ? getPositionGains( position->first, position->second ) : std::nullopt;

        if ( !MIX_SetTrackStereo( track, gains ? &*gains : nullptr ) ) {
            ERROR_LOG( "Failed to set the position of a sound channel. The error: " << SDL_GetError() )
        }
    }

    class MusicInfo
    {
    public:
        explicit MusicInfo( std::vector<uint8_t> v )
            : _source( std::move( v ) )
        {
            // Do nothing
        }

        explicit MusicInfo( std::string file )
            : _source( std::move( file ) )
        {
            // Do nothing
        }

        MusicInfo( const MusicInfo & ) = delete;

        ~MusicInfo() = default;

        MusicInfo & operator=( const MusicInfo & ) = delete;

        // The track's data for the music track to play. It is kept compressed and decoded while it
        // plays; every playback gets its own decoder.
        std::unique_ptr<MIX_Audio, void ( * )( MIX_Audio * )> createMusic() const
        {
            if ( std::holds_alternative<std::vector<uint8_t>>( _source ) ) {
                const std::vector<uint8_t> & v = std::get<std::vector<uint8_t>>( _source );

                SDL_IOStream * io = SDL_IOFromConstMem( v.data(), v.size() );
                if ( io == nullptr ) {
                    ERROR_LOG( "Failed to create a music track from memory. The error: " << SDL_GetError() )

                    return { nullptr, MIX_DestroyAudio };
                }

                // SDL_Mixer copies the data and closes the stream, on failure too.
                std::unique_ptr<MIX_Audio, void ( * )( MIX_Audio * )> result( MIX_LoadAudio_IO( mixer, io, false, true ), MIX_DestroyAudio );
                if ( !result ) {
                    ERROR_LOG( "Failed to create a music track from memory. The error: " << SDL_GetError() )
                }

                return result;
            }

            if ( std::holds_alternative<std::string>( _source ) ) {
                const std::string & file = std::get<std::string>( _source );

                std::unique_ptr<MIX_Audio, void ( * )( MIX_Audio * )> result( MIX_LoadAudio( mixer, System::encLocalToUTF8( file ).c_str(), false ),
                                                                              MIX_DestroyAudio );
                if ( !result ) {
                    ERROR_LOG( "Failed to create a music track from file " << file << ". The error: " << SDL_GetError() )
                }

                return result;
            }

            assert( 0 );

            return { nullptr, MIX_DestroyAudio };
        }

        double getPosition() const
        {
            return _position;
        }

        void setPosition( const double pos )
        {
            _position = pos;
        }

    private:
        const std::variant<std::vector<uint8_t>, std::string> _source;
        double _position{ 0 };
    };

    class MusicTrackManager
    {
    public:
        MusicTrackManager() = default;
        MusicTrackManager( const MusicTrackManager & ) = delete;

        ~MusicTrackManager() = default;

        MusicTrackManager & operator=( const MusicTrackManager & ) = delete;

        bool isTrackInMusicDB( const uint64_t musicUID ) const
        {
            return ( _musicDB.find( musicUID ) != _musicDB.end() );
        }

        std::shared_ptr<MusicInfo> getTrackFromMusicDB( const uint64_t musicUID ) const
        {
            const auto iter = _musicDB.find( musicUID );
            assert( iter != _musicDB.end() );

            return iter->second;
        }

        void addTrackToMusicDB( const uint64_t musicUID, const std::shared_ptr<MusicInfo> & track )
        {
            const auto res = _musicDB.try_emplace( musicUID, track );
            if ( !res.second ) {
                assert( 0 );
            }
        }

        void clearMusicDB()
        {
            _musicDB.clear();
        }

        std::weak_ptr<MusicInfo> getCurrentTrack() const
        {
            return _currentTrack;
        }

        uint64_t getCurrentTrackUID() const
        {
            return _currentTrackUID;
        }

        Music::PlaybackMode getCurrentTrackPlaybackMode() const
        {
            return _currentTrackPlaybackMode;
        }

        bool isCurrentTrackBeingHalted() const
        {
            return _isCurrentTrackBeingHalted;
        }

        // This method can be called from the SDL_Mixer callback (without acquiring the audioMutex)
        uint64_t getCurrentTrackChangeCounter() const
        {
            return _currentTrackChangeCounter;
        }

        double getCurrentTrackPosition() const
        {
            return _currentTrackTimer.getS();
        }

        void updateCurrentTrack( const uint64_t musicUID, const Music::PlaybackMode trackPlaybackMode )
        {
            _currentTrack = getTrackFromMusicDB( musicUID );

            _currentTrackUID = musicUID;
            _currentTrackPlaybackMode = trackPlaybackMode;
            _isCurrentTrackBeingHalted = false;

            ++_currentTrackChangeCounter;
        }

        void resetCurrentTrack()
        {
            _currentTrack = {};

            _currentTrackUID = 0;
            _currentTrackPlaybackMode = Music::PlaybackMode::PLAY_ONCE;
            _isCurrentTrackBeingHalted = false;

            ++_currentTrackChangeCounter;
        }

        void prepareToHaltCurrentTrack()
        {
            _isCurrentTrackBeingHalted = true;
        }

        void resetTimer()
        {
            _currentTrackTimer.reset();
        }

    private:
        std::map<uint64_t, std::shared_ptr<MusicInfo>> _musicDB;

        std::weak_ptr<MusicInfo> _currentTrack;

        uint64_t _currentTrackUID{ 0 };
        Music::PlaybackMode _currentTrackPlaybackMode{ Music::PlaybackMode::PLAY_ONCE };
        bool _isCurrentTrackBeingHalted{ false };

        // This counter should be incremented every time the current track or its playback mode changes
        std::atomic<uint64_t> _currentTrackChangeCounter{ 0 };

        engine4heroes::Time _currentTrackTimer;
    };

    MusicTrackManager musicTrackManager;

    // fadeInMs: SDL_Mixer's own fade-in, normally musicFadeInMs.
    void playMusic( const uint64_t musicUID, Music::PlaybackMode playbackMode, const int fadeInMs );

    class MusicRestartManager final : public MultiThreading::AsyncManager
    {
    public:
        void restartCurrentMusicTrack()
        {
            const std::scoped_lock<std::mutex> lock( _mutex );

            _trackChangeCounter = musicTrackManager.getCurrentTrackChangeCounter();

            notifyWorker();
        }

    private:
        // This method is called by the worker thread and is protected by _mutex
        bool prepareTask() override
        {
            // Make a copy for the worker thread to ensure that this counter will
            // not be changed by another thread in the middle of executeTask()
            _taskTrackChangeCounter = _trackChangeCounter;

            return false;
        }

        // This method is called by the worker thread, but is not protected by _mutex
        void executeTask() override
        {
            const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

            if ( !isInitialized ) {
                return;
            }

            // The current track managed to change during the start of this task
            if ( _taskTrackChangeCounter != musicTrackManager.getCurrentTrackChangeCounter() ) {
                return;
            }

            // The current track has been intentionally halted and should not be restarted
            if ( musicTrackManager.isCurrentTrackBeingHalted() ) {
                return;
            }

            if ( musicTrackManager.getCurrentTrackPlaybackMode() == Music::PlaybackMode::PLAY_ONCE ) {
                return;
            }

            const std::shared_ptr<MusicInfo> currentTrack = musicTrackManager.getCurrentTrack().lock();
            assert( currentTrack );

            currentTrack->setPosition( 0 );

            playMusic( musicTrackManager.getCurrentTrackUID(), musicTrackManager.getCurrentTrackPlaybackMode(), musicFadeInMs );
        }

        // This variable can be accessed by multiple threads and it is protected by _mutex
        uint64_t _trackChangeCounter{ 0 };
        // This variable can be accessed only by the worker thread
        uint64_t _taskTrackChangeCounter{ 0 };
    };

    MusicRestartManager musicRestartManager;

    // The music track's stopped callback. It is called from a SDL_Mixer internal thread with the
    // mixer locked, so it must not wait for the audioMutex. It is detached before the music track is
    // stopped on purpose (stopMusicTrack()), so it only reports a track that played to its end.
    void SDLCALL musicFinished( void * /* userData */, MIX_Track * /* track */ )
    {
        // This callback function should never be called if audio is not initialized
        assert( isInitialized );

        musicRestartManager.restartCurrentMusicTrack();
    }

    bool startMusicTrack( const int fadeInMs, const double startPositionS )
    {
        const SDL_PropertiesID options = SDL_CreateProperties();
        SDL_SetNumberProperty( options, MIX_PROP_PLAY_LOOPS_NUMBER, 0 );
        if ( fadeInMs > 0 ) {
            SDL_SetNumberProperty( options, MIX_PROP_PLAY_FADE_IN_MILLISECONDS_NUMBER, fadeInMs );
        }
        if ( startPositionS > 0 ) {
            SDL_SetNumberProperty( options, MIX_PROP_PLAY_START_MILLISECOND_NUMBER, std::llround( startPositionS * 1000.0 ) );
        }

        const bool result = MIX_PlayTrack( musicTrack, options );
        SDL_DestroyProperties( options );

        return result;
    }

    void playMusic( const uint64_t musicUID, const Music::PlaybackMode playbackMode, const int fadeInMs )
    {
        // This function should never be called if a music track is currently playing.
        // Thus we have a guarantee that the music track's stopped callback will
        // not be called while we are modifying the current track information.
        assert( !Music::isPlaying() );

        const std::shared_ptr<MusicInfo> track = musicTrackManager.getTrackFromMusicDB( musicUID );
        assert( track );

        std::unique_ptr<MIX_Audio, void ( * )( MIX_Audio * )> mus = track->createMusic();
        if ( !mus ) {
            musicTrackManager.resetCurrentTrack();

            return;
        }

        // The music track keeps its own reference to the audio.
        if ( !MIX_SetTrackAudio( musicTrack, mus.get() ) ) {
            ERROR_LOG( "Failed to set up the music track. The error: " << SDL_GetError() )
            musicTrackManager.resetCurrentTrack();

            return;
        }

        mus.reset();

        // Update the current track information while the music playback is not yet started, so the
        // stopped callback cannot be called
        musicTrackManager.updateCurrentTrack( musicUID, playbackMode );

        MIX_SetTrackStoppedCallback( musicTrack, musicFinished, nullptr );

        bool isStarted = false;

        // Resume the music only if at least 1 second of the track has been played.
        if ( playbackMode == Music::PlaybackMode::RESUME_AND_PLAY_INFINITE && track->getPosition() > 1 ) {
            isStarted = startMusicTrack( fadeInMs, track->getPosition() );

            if ( !isStarted ) {
                ERROR_LOG( "Failed to resume the music track. The error: " << SDL_GetError() )
            }
        }

        // Either there is no need to resume music playback, or the resumption failed. Let's try to
        // start the playback from the beginning.
        if ( !isStarted ) {
            track->setPosition( 0 );

            isStarted = startMusicTrack( fadeInMs, 0 );

            if ( !isStarted ) {
                ERROR_LOG( "Failed to play the music track. The error: " << SDL_GetError() )
            }
        }

        if ( !isStarted ) {
            // Since the music playback failed, the stopped callback cannot be called here, so we can
            // safely reset the current track information
            MIX_SetTrackStoppedCallback( musicTrack, nullptr, nullptr );
            MIX_SetTrackAudio( musicTrack, nullptr );
            musicTrackManager.resetCurrentTrack();

            return;
        }

        // For better accuracy reset the timer right after the actual playback starts
        musicTrackManager.resetTimer();
    }

    // Streamed music with a smooth fade. SDL_Mixer's own fade-in only runs from the start of a track,
    // and a change of track would stop one track before starting the next. So a request that asks
    // for a fade (Music::SetRampMs) is decoded here instead, with SDL_Mixer's audio decoders, and
    // played through a track of its own fed on demand, with a gain applied to every sample: the fade
    // is smooth whatever the volume setting, and the setting only scales the result, along the same
    // law as normalizeToSDLVolume but without its rounding. A change of track crossfades (see the
    // voices below); a track played before resumes where it was (its decoder is kept). Everything
    // else stays on SDL_Mixer's own music.
    void stopMusicTrack();

    int musicRampInMs{ 0 };
    int musicCrossfadeMs{ 0 };

    // The settings' music volume as a gain (normalizeToSDLVolume / maxVolume, unrounded), and
    // whether audio is muted; read by the mixing callback.
    std::atomic<double> streamVolumeGain{ 50.0 / 53.0 };
    std::atomic<bool> streamMuted{ false };
    // Music::Pause(): the stream stays silent and its decoders stay where they are.
    std::atomic<bool> streamPaused{ false };

    double volumeGainOfPercent( const int percent )
    {
        if ( percent <= 0 )
            return 0.0;
        if ( percent >= 100 )
            return 50.0 / 53.0;
        return std::expm1( std::log( 11.0 ) * percent / 100.0 ) / 10.6;
    }

    // The format the stream is decoded and mixed in: signed 16-bit stereo at the mixer's rate.
    int streamFrequency{ 44100 };

    SDL_AudioSpec getStreamSpec()
    {
        return { SDL_AUDIO_S16, 2, streamFrequency };
    }

    // One track's decoder, at the stream's format. It holds the whole file and starts it over at its
    // end, so the track loops.
    struct StreamDecoder
    {
        MIX_AudioDecoder * handle{ nullptr };
        std::vector<uint8_t> data;
        SDL_AudioSpec spec{};

        StreamDecoder() = default;
        StreamDecoder( const StreamDecoder & ) = delete;
        StreamDecoder & operator=( const StreamDecoder & ) = delete;
        ~StreamDecoder()
        {
            MIX_DestroyAudioDecoder( handle );
        }

        bool restart()
        {
            MIX_DestroyAudioDecoder( handle );
            handle = nullptr;

            SDL_IOStream * io = SDL_IOFromConstMem( data.data(), data.size() );
            if ( io == nullptr )
                return false;
            handle = MIX_CreateAudioDecoder_IO( io, true, 0 );
            return handle != nullptr;
        }

        // Fills `bytes` of `out` with the track's samples, looping at its end; silence if it fails.
        void decode( uint8_t * out, const size_t bytes )
        {
            size_t filled = 0;
            int emptyReads = 0;
            while ( filled < bytes && handle != nullptr ) {
                const int got = MIX_DecodeAudio( handle, out + filled, static_cast<int>( bytes - filled ), &spec );
                if ( got > 0 ) {
                    filled += static_cast<size_t>( got );
                    continue;
                }
                // The end of the data (or a broken frame): from the top, unless that gives nothing.
                if ( ++emptyReads > 1 || !restart() )
                    break;
            }
            std::fill( out + filled, out + bytes, static_cast<uint8_t>( 0 ) );
        }
    };

    std::unique_ptr<StreamDecoder> openStreamDecoder( const std::vector<uint8_t> & data )
    {
        if ( data.empty() )
            return {};
        auto decoder = std::make_unique<StreamDecoder>();
        decoder->data = data;
        // Only the output's format: SDL_Mixer converts the rate and channels itself.
        decoder->spec = getStreamSpec();
        if ( !decoder->restart() ) {
            ERROR_LOG( "Failed to open a music track for streaming. The error: " << SDL_GetError() )
            return {};
        }
        return decoder;
    }

    // What the stream's feeding callback plays, protected by streamMutex. That mutex is never held
    // while a function that locks the mixer or the stream is called: the feeding callback runs with
    // both locked and takes streamMutex.
    //
    // Every sounding track is a voice with a level from 0 to 1 that moves in a straight line
    // towards its target (1 for the requested track, 0 for the others) and is dropped at 0. A
    // change of track is a crossfade: the new voice rises while the old one falls, over the same
    // time, with equal-power gains (sine and cosine of the level), so the music never stops and
    // its loudness stays the same through the change. A track that starts from silence (nothing
    // else sounding) rises over the longer fade-in instead, with the level cubed as its gain - close
    // to an even change in decibels, from true silence.
    std::mutex streamMutex;
    std::map<uint64_t, std::unique_ptr<StreamDecoder>> streamDecoders;

    struct StreamVoice
    {
        uint64_t uid{ 0 };
        StreamDecoder * decoder{ nullptr };
        double level{ 0.0 };
        double target{ 1.0 };
        double stepPerFrame{ 0.0 }; // how far the level moves in one frame
        bool equalPower{ false }; // the gain curve: sine (a crossfade) or cube (from silence)
    };
    std::vector<StreamVoice> streamVoices;
    std::vector<int16_t> streamVoiceBuffer;
    std::vector<int32_t> streamMixBuffer;
    // Used only by the feeding callback.
    std::vector<int16_t> streamOutputBuffer;

    std::atomic<double> streamGainNow{ 0.0 }; // for Music::currentGain(): the voices' combined power, as a gain
    std::atomic<int> streamDecodedPeak{ 0 }; // the loudest decoded sample of the last block, before the gain

    // Whether the stream track plays (protected by audioMutex).
    bool streamHooked{ false };

    constexpr double halfPi = 1.5707963267948966;

    double voiceGain( const StreamVoice & voice, const double level )
    {
        return voice.equalPower ? std::sin( level * halfPi ) : level * level * level;
    }

    // Switches a voice to the equal-power curve without a jump in its gain.
    void makeEqualPower( StreamVoice & voice )
    {
        if ( voice.equalPower )
            return;
        const double gain = voice.level * voice.level * voice.level;
        voice.level = std::asin( std::clamp( gain, 0.0, 1.0 ) ) / halfPi;
        voice.equalPower = true;
    }

    // Mixes `frames` stereo frames of the voices into `samples`. Called with streamMutex held.
    void mixStreamMusic( int16_t * samples, const size_t frames )
    {
        if ( streamPaused ) {
            std::fill( samples, samples + frames * 2, int16_t{ 0 } );
            streamGainNow = 0.0;
            return;
        }
        const double volume = streamMuted ? 0.0 : streamVolumeGain.load();

        streamMixBuffer.assign( frames * 2, 0 );
        streamVoiceBuffer.resize( frames * 2 );
        double gainSum = 0.0;
        int peak = 0;

        for ( StreamVoice & voice : streamVoices ) {
            voice.decoder->decode( reinterpret_cast<uint8_t *>( streamVoiceBuffer.data() ), frames * 4 );
            for ( const int16_t sample : streamVoiceBuffer )
                peak = std::max( peak, std::abs( static_cast<int>( sample ) ) );

            // The gain moves sample by sample across the block.
            const double levelFrom = voice.level;
            const double move = voice.stepPerFrame * static_cast<double>( frames );
            const double levelTo = voice.target > voice.level ? std::min( voice.target, voice.level + move ) : std::max( voice.target, voice.level - move );
            const double gainFrom = voiceGain( voice, levelFrom );
            const double gainTo = voiceGain( voice, levelTo );
            for ( size_t i = 0; i < frames; ++i ) {
                const double gain = volume * ( gainFrom + ( gainTo - gainFrom ) * static_cast<double>( i ) / static_cast<double>( frames ) );
                streamMixBuffer[i * 2] += static_cast<int32_t>( streamVoiceBuffer[i * 2] * gain );
                streamMixBuffer[i * 2 + 1] += static_cast<int32_t>( streamVoiceBuffer[i * 2 + 1] * gain );
            }
            voice.level = levelTo;
            gainSum += ( volume * gainTo ) * ( volume * gainTo );
        }

        // A voice faded all the way out is done; its decoder keeps its place for a later return.
        streamVoices.erase( std::remove_if( streamVoices.begin(), streamVoices.end(),
                                            []( const StreamVoice & voice ) { return voice.target <= 0.0 && voice.level <= 0.0; } ),
                            streamVoices.end() );

        for ( size_t i = 0; i < frames * 2; ++i )
            samples[i] = static_cast<int16_t>( std::clamp( streamMixBuffer[i], -32768, 32767 ) );
        streamGainNow = std::sqrt( gainSum );
        streamDecodedPeak = peak;
    }

    // The stream's get callback: SDL_Mixer asks for more of the stream as it mixes the stream track.
    void SDLCALL feedStreamMusic( void * /* userData */, SDL_AudioStream * stream, const int additionalAmount, const int /* totalAmount */ )
    {
        if ( additionalAmount <= 0 )
            return;

        // Whole signed 16-bit stereo frames.
        const size_t frames = ( static_cast<size_t>( additionalAmount ) + 3 ) / 4;
        streamOutputBuffer.resize( frames * 2 );

        {
            const std::scoped_lock<std::mutex> lock( streamMutex );
            mixStreamMusic( streamOutputBuffer.data(), frames );
        }

        SDL_PutAudioStreamData( stream, streamOutputBuffer.data(), static_cast<int>( frames * 4 ) );
    }

    // Plays musicUID as a stream: a crossfade from what is sounding, or a fade-in from silence;
    // `data` is needed only the first time a track is streamed. False if it cannot be streamed (the
    // caller uses SDL_Mixer's own music). Called with audioMutex held.
    bool playStreamMusic( const uint64_t musicUID, const std::vector<uint8_t> * data )
    {
        bool known = false;
        {
            const std::scoped_lock<std::mutex> lock( streamMutex );
            known = streamDecoders.count( musicUID ) != 0;
        }
        if ( !known ) {
            if ( data == nullptr )
                return false;
            // Only this thread adds decoders, so the track is still missing after the unlock.
            std::unique_ptr<StreamDecoder> opened = openStreamDecoder( *data );
            if ( !opened )
                return false;
            const std::scoped_lock<std::mutex> lock( streamMutex );
            streamDecoders[musicUID] = std::move( opened );
        }

        // SDL_Mixer's own music gives way to the stream.
        if ( !streamHooked ) {
            stopMusicTrack();
            {
                const std::scoped_lock<std::mutex> lock( streamMutex );
                streamVoices.clear();
            }
            // Drop whatever the stream still holds from the last time it played.
            SDL_ClearAudioStream( streamSource );

            const SDL_PropertiesID options = SDL_CreateProperties();
            // The stream never runs dry, but if it ever does the track waits for it instead of stopping.
            SDL_SetBooleanProperty( options, MIX_PROP_PLAY_HALT_WHEN_EXHAUSTED_BOOLEAN, false );
            const bool isStarted = MIX_PlayTrack( streamTrack, options );
            SDL_DestroyProperties( options );

            if ( !isStarted ) {
                ERROR_LOG( "Failed to play the music stream. The error: " << SDL_GetError() )
                return false;
            }
            streamHooked = true;
        }

        const std::scoped_lock<std::mutex> lock( streamMutex );
        const double fadeInFrames = std::max( 1.0, static_cast<double>( musicRampInMs ) * streamFrequency / 1000.0 );
        const double crossfadeFrames = std::max( 1.0, static_cast<double>( musicCrossfadeMs ) * streamFrequency / 1000.0 );

        const auto requested = std::find_if( streamVoices.begin(), streamVoices.end(), [musicUID]( const StreamVoice & voice ) { return voice.uid == musicUID; } );
        if ( requested != streamVoices.end() && requested->target >= 1.0 )
            return true; // already the track that is sounding, or rising

        // Is anything audible to crossfade from?
        const bool crossfade = std::any_of( streamVoices.begin(), streamVoices.end(), []( const StreamVoice & voice ) { return voice.level > 0.0; } );
        for ( StreamVoice & voice : streamVoices ) {
            if ( voice.uid == musicUID )
                continue;
            makeEqualPower( voice );
            voice.target = 0.0;
            voice.stepPerFrame = 1.0 / crossfadeFrames;
        }
        if ( requested != streamVoices.end() ) {
            // Back to a track still fading out: it rises again from where it is.
            makeEqualPower( *requested );
            requested->target = 1.0;
            requested->stepPerFrame = 1.0 / crossfadeFrames;
            return true;
        }
        StreamVoice voice;
        voice.uid = musicUID;
        voice.decoder = streamDecoders[musicUID].get();
        voice.level = 0.0;
        voice.target = 1.0;
        voice.equalPower = crossfade;
        voice.stepPerFrame = 1.0 / ( crossfade ? crossfadeFrames : fadeInFrames );
        streamVoices.push_back( voice );
        return true;
    }

    // Back to SDL_Mixer's own music (or silence). Called with audioMutex held.
    void stopStreamMusic()
    {
        if ( !streamHooked )
            return;
        MIX_StopTrack( streamTrack, 0 );
        streamHooked = false;
        const std::scoped_lock<std::mutex> lock( streamMutex );
        streamVoices.clear();
        streamGainNow = 0.0;
    }

    bool streamRequested()
    {
        return musicRampInMs > 0 || musicCrossfadeMs > 0;
    }

    // Replaces the current track with musicUID (already in the music database) on SDL_Mixer's music.
    void beginMusicTrack( const uint64_t musicUID, const Music::PlaybackMode playbackMode )
    {
        stopStreamMusic();
        stopMusicTrack();
        playMusic( musicUID, playbackMode, musicFadeInMs );
    }

    // By the Weber-Fechner law, humans subjective sound sensation is proportional logarithm of sound intensity.
    // So for linear changing sound intensity we have to change the volume exponential.
    // There is a good explanation at https://www.dr-lex.be/info-stuff/volumecontrols.html.
    // This function maps sound volumes in percents to SDL units with values [0..maxVolume] by exponential law.
    int normalizeToSDLVolume( const int volumePercentage )
    {
        if ( volumePercentage < 0 ) {
            // Why are you passing a negative volume value?
            assert( 0 );
            return 0;
        }

        if ( volumePercentage == 0 )
            return 0;

        if ( volumePercentage >= 100 ) {
            // Reserve an extra 0.5 dB for possible sound overloads in SDL_mixer, multiplying max volume by 50/53.
            return maxVolume * 50 / 53;
        }

        // maxVolume is divided by 10.6, not 10 to reserve an extra 0.5 dB for possible sound overloads in SDL_mixer.
        // Round instead of truncating and reserve SDL volume zero exclusively for the explicit
        // 0% setting. Previously 1%, 2% and 3% all truncated to zero, so audio appeared broken
        // until the slider reached 4%.
        const int normalized = static_cast<int>( std::lround( std::expm1( std::log( 11.0 ) * volumePercentage / 100.0 ) / 10.6 * maxVolume ) );
        return std::max( 1, normalized );
    }
}

void Audio::Init()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( isInitialized ) {
        // If this assertion blows up you are trying to initialize an already initialized system.
        assert( 0 );
        return;
    }

    if ( !engine4heroes::isComponentInitialized( engine4heroes::SystemInitializationComponent::Audio ) ) {
        ERROR_LOG( "The audio subsystem was not initialized." )
        return;
    }

    if ( !MIX_Init() ) {
        ERROR_LOG( "Failed to initialize SDL_Mixer. The error: " << SDL_GetError() )
        return;
    }

    const AudioSpec audioSpec;

    // Always stereo, so the positional sounds and the faded music stream keep to the front speakers.
    // SDL maps the stereo mix onto the device itself.
    const SDL_AudioSpec requestedSpec{ audioSpec.format, audioSpec.channels, audioSpec.frequency };
    mixer = MIX_CreateMixerDevice( SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &requestedSpec );
    if ( mixer == nullptr ) {
        ERROR_LOG( "Failed to initialize an audio device. The error: " << SDL_GetError() )
        MIX_Quit();
        return;
    }

    SDL_AudioSpec spec{};
    if ( !MIX_GetMixerFormat( mixer, &spec ) ) {
        ERROR_LOG( "Failed to query an audio device specs. The error: " << SDL_GetError() )
        spec = requestedSpec;
    }

    if ( audioSpec.frequency != spec.freq ) {
        // At least on Windows the standard frequency is 48000 Hz. Sounds in the game are 22500 Hz frequency.
        // However, resampling is done inside SDL so this is not exactly an error.
        DEBUG_LOG( DBG_ENGINE, DBG_WARN, "Audio frequency is initialized as " << spec.freq << " instead of " << audioSpec.frequency )
    }

    if ( audioSpec.channels != spec.channels ) {
        DEBUG_LOG( DBG_ENGINE, DBG_WARN, "Number of audio channels is initialized as " << spec.channels << " instead of " << audioSpec.channels )
    }

    streamFrequency = spec.freq > 0 ? spec.freq : audioSpec.frequency;

    musicTrack = MIX_CreateTrack( mixer );
    streamTrack = MIX_CreateTrack( mixer );

    const SDL_AudioSpec streamSpec = getStreamSpec();
    streamSource = SDL_CreateAudioStream( &streamSpec, &streamSpec );

    if ( musicTrack == nullptr || streamTrack == nullptr || streamSource == nullptr || !SDL_SetAudioStreamGetCallback( streamSource, feedStreamMusic, nullptr )
         || !MIX_SetTrackAudioStream( streamTrack, streamSource ) ) {
        ERROR_LOG( "Failed to set up the music tracks. The error: " << SDL_GetError() )

        // Destroying the mixer destroys its tracks.
        MIX_DestroyMixer( mixer );
        mixer = nullptr;
        musicTrack = nullptr;
        streamTrack = nullptr;

        SDL_DestroyAudioStream( streamSource );
        streamSource = nullptr;

        MIX_Quit();
        return;
    }

    isMuted = false;
    streamMuted = false;
    streamPaused = false;
    soundVolume = maxVolume;
    musicVolume = maxVolume;

    allocateSoundTracks( defaultChannelCount );
    applyGains();

    musicRestartManager.createWorker();

    isInitialized = true;
}

void Audio::Quit()
{
    {
        const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

        if ( !isInitialized ) {
            // Nothing to do.
            return;
        }

        if ( !engine4heroes::isComponentInitialized( engine4heroes::SystemInitializationComponent::Audio ) ) {
            // Something wrong with the logic! The component must be initialized.
            assert( 0 );
            return;
        }

        Music::Stop();
        Mixer::Stop();
        {
            const std::scoped_lock<std::mutex> streamLock( streamMutex );
            streamDecoders.clear();
        }

        MIX_SetTrackStoppedCallback( musicTrack, nullptr, nullptr );

        musicTrackManager.clearMusicDB();

        // Destroying the mixer destroys all its tracks, so nothing reads the stream afterwards.
        MIX_DestroyMixer( mixer );
        mixer = nullptr;
        soundTracks.clear();
        musicTrack = nullptr;
        streamTrack = nullptr;

        SDL_DestroyAudioStream( streamSource );
        streamSource = nullptr;

        MIX_Quit();

        mixerChannelCount = 0;

        isInitialized = false;
    }

    // We can't hold the audioMutex here because if MusicRestartManager's working
    // thread is already waiting on it, then there will be a deadlock while waiting
    // for it to join. The music track's stopped callback can no longer be called
    // at the moment because the mixer has been already destroyed.
    musicRestartManager.stopWorker();
}

void Audio::Mute()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( isMuted || !isInitialized ) {
        return;
    }

    isMuted = true;
    streamMuted = true;

    applyGains();
}

void Audio::Unmute()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isMuted || !isInitialized ) {
        return;
    }

    isMuted = false;
    streamMuted = false;

    applyGains();
}

bool Audio::isValid()
{
    return isInitialized;
}

void Mixer::SetChannels( const int num )
{
    if ( num <= 0 ) {
        // Zero channels would leave no way to play a sound.
        assert( 0 );
        return;
    }

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    allocateSoundTracks( num );
    if ( num != mixerChannelCount ) {
        ERROR_LOG( "Failed to allocate the requested number of audio channels. The requested number of channels is " << num << ", the actual allocated number is "
                                                                                                                     << mixerChannelCount )
    }

    assert( mixerChannelCount > 0 );
}

int Mixer::getChannelCount()
{
    return mixerChannelCount;
}

int Mixer::Play( const uint8_t * ptr, const uint32_t size, const bool loop, const std::optional<std::pair<int16_t, uint8_t>> position /* = {} */ )
{
    if ( ptr == nullptr || size == 0 ) {
        // You are trying to play an empty sound. Check your logic!
        assert( 0 );
        return -1;
    }

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return -1;
    }

    // The first free channel, as Mix_PlayChannel( -1, ... ) picked.
    const auto freeTrack = std::find_if( soundTracks.begin(), soundTracks.end(), []( MIX_Track * track ) { return !isTrackBusy( track ); } );
    if ( freeTrack == soundTracks.end() ) {
        ERROR_LOG( "Failed to play the audio chunk. The error: No free channels available" )
        return -1;
    }

    MIX_Track * track = *freeTrack;
    const int channel = static_cast<int>( freeTrack - soundTracks.begin() );

    SDL_IOStream * io = SDL_IOFromConstMem( ptr, size );
    if ( io == nullptr ) {
        ERROR_LOG( "Failed to create an audio chunk from memory. The error: " << SDL_GetError() )
        return -1;
    }

    // Decoded right away (like Mix_LoadWAV_RW()); the stream is closed on failure too.
    MIX_Audio * sample = MIX_LoadAudio_IO( mixer, io, true, true );
    if ( sample == nullptr ) {
        ERROR_LOG( "Failed to create an audio chunk from memory. The error: " << SDL_GetError() )
        return -1;
    }

    // The track keeps its own reference to the sample and releases it when it is done with it.
    const bool isAssigned = MIX_SetTrackAudio( track, sample );
    MIX_DestroyAudio( sample );

    if ( !isAssigned ) {
        ERROR_LOG( "Failed to play the audio chunk. The error: " << SDL_GetError() )
        return -1;
    }

    // A channel's position did not outlive the sound in SDL2_mixer, so a sound without one plays unpositioned.
    // Everything is set up before the playback starts.
    applySoundGain( track );
    applyPosition( track, position );

    const SDL_PropertiesID options = SDL_CreateProperties();
    SDL_SetNumberProperty( options, MIX_PROP_PLAY_LOOPS_NUMBER, loop ? -1 : 0 );
    const bool isStarted = MIX_PlayTrack( track, options );
    SDL_DestroyProperties( options );

    if ( !isStarted ) {
        ERROR_LOG( "Failed to play the audio chunk. The error: " << SDL_GetError() )
        return -1;
    }

    return channel;
}

void Mixer::setPosition( const int channelId, const int16_t angle, const uint8_t distance )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    MIX_Track * track = getSoundTrack( channelId );
    if ( track == nullptr ) {
        ERROR_LOG( "Failed to set the position of channel " << channelId << ". The error: Invalid channel" )
        return;
    }

    applyPosition( track, std::make_pair( angle, distance ) );
}

void Mixer::setVolume( const int volumePercentage )
{
    const int volume = normalizeToSDLVolume( volumePercentage );

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    soundVolume = volume;

    for ( MIX_Track * track : soundTracks ) {
        applySoundGain( track );
    }
}

void Mixer::Stop( const int channelId /* = -1 */ )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    if ( channelId < 0 ) {
        for ( MIX_Track * track : soundTracks ) {
            MIX_StopTrack( track, 0 );
        }

        return;
    }

    MIX_Track * track = getSoundTrack( channelId );
    if ( track == nullptr || !MIX_StopTrack( track, 0 ) ) {
        ERROR_LOG( "Failed to halt channel " << channelId << ". The error: " << ( track == nullptr ? "Invalid channel" : SDL_GetError() ) )
    }
}

bool Mixer::isPlaying( const int channelId )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return false;
    }

    if ( channelId < 0 ) {
        return std::any_of( soundTracks.begin(), soundTracks.end(), isTrackBusy );
    }

    MIX_Track * track = getSoundTrack( channelId );
    return track != nullptr && isTrackBusy( track );
}

bool Music::Play( const uint64_t musicUID, const PlaybackMode playbackMode )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return false;
    }

    // A faded request streams; a track not streamed before needs its data (the other Play()).
    if ( streamRequested() ) {
        return playStreamMusic( musicUID, nullptr );
    }

    if ( musicTrackManager.isTrackInMusicDB( musicUID ) ) {
        beginMusicTrack( musicUID, playbackMode );

        return true;
    }

    return false;
}

void Music::Play( const uint64_t musicUID, const std::vector<uint8_t> & v, const PlaybackMode playbackMode )
{
    if ( v.empty() ) {
        return;
    }

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    if ( streamRequested() && playStreamMusic( musicUID, &v ) )
        return;

    // A faded request for a track SDL_Mixer played before gets here too (Play() without data
    // declines so the stream can have the data); when streaming fails, reuse the known track.
    if ( !musicTrackManager.isTrackInMusicDB( musicUID ) ) {
        musicTrackManager.addTrackToMusicDB( musicUID, std::make_shared<MusicInfo>( v ) );
    }

    beginMusicTrack( musicUID, playbackMode );
}

void Music::Play( const uint64_t musicUID, const std::string & file, const PlaybackMode playbackMode )
{
    if ( file.empty() ) {
        // Nothing to play, the file name is empty.
        return;
    }

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    if ( !musicTrackManager.isTrackInMusicDB( musicUID ) ) {
        musicTrackManager.addTrackToMusicDB( musicUID, std::make_shared<MusicInfo>( file ) );
    }

    beginMusicTrack( musicUID, playbackMode );
}

void Music::SetFadeInMs( const int timeMs )
{
    if ( timeMs < 0 ) {
        // Why are you even setting a negative value?
        assert( 0 );
        return;
    }

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    musicFadeInMs = timeMs;
}

void Music::setVolume( const int volumePercentage )
{
    const int volume = normalizeToSDLVolume( volumePercentage );

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    musicVolume = volume;
    // A streamed track follows the setting from its next samples.
    streamVolumeGain = volumeGainOfPercent( volumePercentage );

    applyGains();
}

void Music::SetRampMs( const int fadeInMs, const int crossfadeMs )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    musicRampInMs = std::max( 0, fadeInMs );
    musicCrossfadeMs = std::max( 0, crossfadeMs );
}

void Music::Stop()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    stopStreamMusic();
    stopMusicTrack();
}

namespace
{
    void stopMusicTrack()
    {
        const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

        if ( !isInitialized ) {
            return;
        }

        if ( musicTrackManager.getCurrentTrack().expired() ) {
            // Nothing to do.
            return;
        }

        // Notify that this track will be intentionally stopped and should not be restarted, in case
        // its stopped callback has already been called for its end.
        musicTrackManager.prepareToHaltCurrentTrack();

        // A deliberate stop is not the end of the track: detach the stopped callback first, so the
        // track is not restarted and the callback is not called while we are modifying the current
        // track information.
        MIX_SetTrackStoppedCallback( musicTrack, nullptr, nullptr );
        MIX_StopTrack( musicTrack, 0 );

        const std::shared_ptr<MusicInfo> currentTrack = musicTrackManager.getCurrentTrack().lock();
        assert( currentTrack );

        // We can and should reliably calculate the current playback position, let's remember it
        if ( musicTrackManager.getCurrentTrackPlaybackMode() == Music::PlaybackMode::RESUME_AND_PLAY_INFINITE ) {
            currentTrack->setPosition( currentTrack->getPosition() + musicTrackManager.getCurrentTrackPosition() );
        }
        // We either shouldn't (PLAY_ONCE) or can't (REWIND_AND_PLAY_INFINITE) reliably calculate the
        // current playback position, let's reset it to zero
        else {
            currentTrack->setPosition( 0 );
        }

        musicTrackManager.resetCurrentTrack();
    }
}

void Music::Pause()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    streamPaused = true;
    if ( MIX_TrackPlaying( musicTrack ) ) {
        MIX_PauseTrack( musicTrack );
    }
}

void Music::Resume()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    streamPaused = false;
    if ( MIX_TrackPaused( musicTrack ) ) {
        MIX_ResumeTrack( musicTrack );
    }
}

bool Music::isPlaying()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return false;
    }
    if ( streamHooked ) {
        const std::scoped_lock<std::mutex> streamLock( streamMutex );
        return !streamVoices.empty();
    }
    // A paused track still counts, as Mix_PlayingMusic() did.
    return isTrackBusy( musicTrack );
}

double Music::currentGain()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return 0.0;
    }
    return streamHooked ? streamGainNow.load() : ( isMuted ? 0.0 : gainOfVolume( musicVolume ) );
}

int Music::decodedPeak()
{
    return streamDecodedPeak;
}
