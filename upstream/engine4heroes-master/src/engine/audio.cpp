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
#include <type_traits>
#include <utility>
#include <variant>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic push

#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wswitch-default"
#endif

#include <SDL_audio.h>
#include <SDL_error.h>
#include <SDL_mixer.h>
#include <SDL_rwops.h>
#include <SDL_stdinc.h>
#include <SDL_loadso.h>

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
    struct AudioSpec
    {
        // Notice: Value 22050 causes music distortion on Windows.
        int frequency = 44100;
        // Signed 16-bit samples with platform-dependent byte order
        uint16_t format = AUDIO_S16SYS;
        // Stereo audio support
        int channels = 2;
#if defined( ANDROID ) || defined( __IPHONEOS__ )
        // Value greater than 1024 causes audio distortion on Android and on iOS.
        int chunkSize = 1024;
#elif defined( __EMSCRIPTEN__ )
        // When a WebAssembly app is running in a browser, no background threads (emulated by the web workers) have
        // access to the audio. The audio can only be accessed (and feeded) from the main thread (when yielding to
        // the browser's event loop). The chunk size should be large enough to avoid playback issues caused by other
        // activities performed on the main thread. On the other hand, it shouldn't be too big, because it is possible
        // to stop the audio playback only after the current chunk has been completely played.
        int chunkSize = 8192;
#else
        int chunkSize = 2048;
#endif
    };

    std::atomic<bool> isInitialized{ false };

    std::atomic<int> mixerChannelCount{ 0 };

    bool isMuted{ false };
    int savedMixerVolume{ 0 };
    int savedMusicVolume{ 0 };

    int musicFadeInMs{ 0 };

    // This mutex protects all operations with audio. In order to avoid deadlocks, it shouldn't
    // be acquired in any callback functions that can be called by SDL_Mixer.
    std::recursive_mutex audioMutex;

    class SoundSampleManager
    {
    public:
        SoundSampleManager() = default;
        SoundSampleManager( const SoundSampleManager & ) = delete;

        ~SoundSampleManager()
        {
            // Make sure that all sound samples have been eventually freed
            assert( std::all_of( _channelSamples.begin(), _channelSamples.end(), []( const auto & item ) {
                static const decltype( item.second ) nullQueue{ nullptr, nullptr };

                return item.second == nullQueue;
            } ) );
        }

        SoundSampleManager & operator=( const SoundSampleManager & ) = delete;

        void channelStarted( const int channelId, Mix_Chunk * sample )
        {
            assert( channelId >= 0 && sample != nullptr );

            const auto iter = _channelSamples.find( channelId );

            if ( iter != _channelSamples.end() ) {
                auto & sampleQueue = iter->second;

                if ( sampleQueue.first == nullptr ) {
                    sampleQueue.first = sample;
                }
                else if ( sampleQueue.second == nullptr ) {
                    sampleQueue.second = sample;
                }
                else {
                    // The sample queue is already full, this shouldn't happen
                    assert( 0 );
                }

                return;
            }

            const auto res = _channelSamples.try_emplace( channelId, std::make_pair( sample, nullptr ) );
            if ( !res.second ) {
                assert( 0 );
            }
        }

        // This method can be called from the SDL_Mixer callback (without acquiring the audioMutex)
        void channelFinished( const int channelId )
        {
            assert( channelId >= 0 );

            const std::scoped_lock<std::mutex> lock( _channelsToCleanupMutex );

            _channelsToCleanup.push_back( channelId );
        }

        void clearFinishedSamples()
        {
            std::vector<int> channelsToCleanup;

            {
                const std::scoped_lock<std::mutex> lock( _channelsToCleanupMutex );

                std::swap( channelsToCleanup, _channelsToCleanup );
            }

            for ( const int channel : channelsToCleanup ) {
                const auto iter = _channelSamples.find( channel );
                assert( iter != _channelSamples.end() );

                auto & sampleQueue = iter->second;
                assert( sampleQueue.first != nullptr );

                Mix_FreeChunk( sampleQueue.first );

                // Shift the sample queue
                sampleQueue.first = sampleQueue.second;
                sampleQueue.second = nullptr;
            }
        }

    private:
        std::map<int, std::pair<Mix_Chunk *, Mix_Chunk *>> _channelSamples;

        std::vector<int> _channelsToCleanup;
        // This mutex protects operations with _channelsToCleanup
        std::mutex _channelsToCleanupMutex;
    };

    SoundSampleManager soundSampleManager;

    // This is the callback function set by Mix_ChannelFinished(). As a rule, it is called from
    // a SDL_Mixer internal thread. Calls of any SDL_Mixer functions are not allowed in callbacks.
    void SDLCALL channelFinished( const int channelId )
    {
        // This callback function should never be called if audio is not initialized
        assert( isInitialized );

        soundSampleManager.channelFinished( channelId );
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

        // Mix_Music objects should never be cached because they store the state of the music decoder's backend,
        // and should be passed to functions like Mix_PlayMusic() only once, otherwise weird things can happen.
        std::unique_ptr<Mix_Music, void ( * )( Mix_Music * )> createMusic() const
        {
            if ( std::holds_alternative<std::vector<uint8_t>>( _source ) ) {
                const std::vector<uint8_t> & v = std::get<std::vector<uint8_t>>( _source );

                std::unique_ptr<SDL_RWops, void ( * )( SDL_RWops * )> rwops( SDL_RWFromConstMem( v.data(), static_cast<int>( v.size() ) ), SDL_FreeRW );
                if ( !rwops ) {
                    ERROR_LOG( "Failed to create a music track from memory. The error: " << SDL_GetError() )

                    return { nullptr, Mix_FreeMusic };
                }

                // Music is streamed after this function returns. SDL_mixer must
                // own the RWops until Mix_FreeMusic, including failure cleanup.
                std::unique_ptr<Mix_Music, void ( * )( Mix_Music * )> result( Mix_LoadMUS_RW( rwops.release(), 1 ), Mix_FreeMusic );
                if ( !result ) {
                    ERROR_LOG( "Failed to create a music track from memory. The error: " << Mix_GetError() )
                }

                return result;
            }

            if ( std::holds_alternative<std::string>( _source ) ) {
                const std::string & file = std::get<std::string>( _source );

                std::unique_ptr<Mix_Music, void ( * )( Mix_Music * )> result( Mix_LoadMUS( System::encLocalToUTF8( file ).c_str() ), Mix_FreeMusic );
                if ( !result ) {
                    ERROR_LOG( "Failed to create a music track from file " << file << ". The error: " << Mix_GetError() )
                }

                return result;
            }

            assert( 0 );

            return { nullptr, Mix_FreeMusic };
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

        ~MusicTrackManager()
        {
            // Make sure that all music tracks have been eventually freed
            assert( _musicQueue == nullptr );
        }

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

        void musicStarted( Mix_Music * mus )
        {
            // If the _musicQueue is not nullptr, then the music queue (consisting of only one music
            // track) is already full, this shouldn't happen
            assert( _musicQueue == nullptr );

            _musicQueue = mus;
        }

        void clearFinishedMusic()
        {
            // This queue consists of only one music track
            if ( _musicQueue == nullptr ) {
                return;
            }

            Mix_FreeMusic( _musicQueue );

            _musicQueue = nullptr;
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

        Mix_Music * _musicQueue{ nullptr };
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

    // This is the callback function set by Mix_HookMusicFinished(). As a rule, it is called from
    // a SDL_Mixer internal thread. Calls of any SDL_Mixer functions are not allowed in callbacks.
    void SDLCALL musicFinished()
    {
        // This callback function should never be called if audio is not initialized
        assert( isInitialized );

        musicRestartManager.restartCurrentMusicTrack();
    }

    void playMusic( const uint64_t musicUID, const Music::PlaybackMode playbackMode, const int fadeInMs )
    {
        // This function should never be called if a music track is currently playing.
        // Thus we have a guarantee that the Mix_HookMusicFinished()'s callback will
        // not be called while we are modifying the current track information.
        assert( !Music::isPlaying() );

        musicTrackManager.clearFinishedMusic();

        const std::shared_ptr<MusicInfo> track = musicTrackManager.getTrackFromMusicDB( musicUID );
        assert( track );

        std::unique_ptr<Mix_Music, void ( * )( Mix_Music * )> mus = track->createMusic();
        if ( !mus ) {
            musicTrackManager.resetCurrentTrack();

            return;
        }

        // Update the current track information while the music playback is not yet started, so the
        // Mix_HookMusicFinished()'s callback cannot be called
        musicTrackManager.updateCurrentTrack( musicUID, playbackMode );

        int returnCode = -1;

        // Resume the music only if at least 1 second of the track has been played.
        if ( playbackMode == Music::PlaybackMode::RESUME_AND_PLAY_INFINITE && track->getPosition() > 1 ) {
            returnCode = Mix_FadeInMusicPos( mus.get(), 0, fadeInMs, track->getPosition() );

            if ( returnCode != 0 ) {
                ERROR_LOG( "Failed to resume the music track. The error: " << Mix_GetError() )
            }
        }

        // Either there is no need to resume music playback, or the resumption failed. Let's try to
        // start the playback from the beginning.
        if ( returnCode != 0 ) {
            track->setPosition( 0 );

            returnCode = Mix_FadeInMusic( mus.get(), 0, fadeInMs );

            if ( returnCode != 0 ) {
                ERROR_LOG( "Failed to play the music track. The error: " << Mix_GetError() )
            }
        }

        if ( returnCode != 0 ) {
            // Since the music playback failed, the Mix_HookMusicFinished()'s callback cannot be called
            // here, so we can safely reset the current track information
            musicTrackManager.resetCurrentTrack();

            return;
        }

        // For better accuracy reset the timer right after the actual playback starts
        musicTrackManager.resetTimer();

        // There can be no more than one element in the music queue - the current track, the previous
        // one should already be freed
        musicTrackManager.musicStarted( mus.release() );
    }

    // Streamed music with a smooth fade. SDL_Mixer can only fade by its music volume, whole steps
    // of 0-128: at a quiet setting (16% is 6 of them) a fade is a handful of audible jumps, and its
    // own 20 s Mix_FadeInMusic stayed silent here until the volume was set again. So a request that
    // asks for a fade (Music::SetRampMs) is decoded here instead, with libmpg123 (the mpg123 library
    // SDL_Mixer itself uses, loaded at run time), and played through Mix_HookMusic with a gain
    // applied to every sample: the fade is smooth whatever the volume setting, and the setting only
    // scales the result, along the same law as normalizeToSDLVolume but without its rounding.
    // A change of track crossfades (see the voices below); a track played before resumes where it
    // was (its decoder is kept). Everything else stays on SDL_Mixer's own music.
    void stopMusicTrack();

    int musicVolume{ MIX_MAX_VOLUME }; // the volume the settings ask for, in SDL units
    int musicRampInMs{ 0 };
    int musicCrossfadeMs{ 0 };

    // The settings' music volume as a gain (normalizeToSDLVolume / MIX_MAX_VOLUME, unrounded), and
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

    // The few libmpg123 functions used, looked up at run time (no import library is needed).
    struct Mpg123
    {
        bool loaded{ false };
        void * library{ nullptr };
        int( SDLCALL * init )() = nullptr;
        void *( SDLCALL * create )( const char *, int * ) = nullptr;
        void( SDLCALL * destroy )( void * ) = nullptr;
        int( SDLCALL * param )( void *, int, long, double ) = nullptr;
        int( SDLCALL * formatNone )( void * ) = nullptr;
        int( SDLCALL * format )( void *, long, int, int ) = nullptr;
        int( SDLCALL * openFeed )( void * ) = nullptr;
        int( SDLCALL * feed )( void *, const unsigned char *, size_t ) = nullptr;
        int( SDLCALL * read )( void *, void *, size_t, size_t * ) = nullptr;
        int( SDLCALL * close )( void * ) = nullptr;
    };

    // mpg123.h values.
    constexpr int mpg123Ok = 0;
    constexpr int mpg123NewFormat = -11;
    constexpr int mpg123AddFlags = 2;
    constexpr long mpg123Quiet = 0x20;
    constexpr int mpg123Stereo = 2;
    constexpr int mpg123EncodingSigned16 = 0xD0;

    Mpg123 & mpg123()
    {
        static Mpg123 api = []() {
            Mpg123 result;
#if defined( _WIN32 )
            result.library = SDL_LoadObject( "mpg123.dll" );
#else
            result.library = SDL_LoadObject( "libmpg123.so.0" );
#endif
            if ( result.library == nullptr )
                return result;
            const auto bind = [&result]( auto & function, const char * name ) {
                function = reinterpret_cast<std::remove_reference_t<decltype( function )>>( SDL_LoadFunction( result.library, name ) );
                return function != nullptr;
            };
            result.loaded = bind( result.init, "mpg123_init" ) && bind( result.create, "mpg123_new" ) && bind( result.destroy, "mpg123_delete" )
                            && bind( result.param, "mpg123_param" ) && bind( result.formatNone, "mpg123_format_none" ) && bind( result.format, "mpg123_format" )
                            && bind( result.openFeed, "mpg123_open_feed" ) && bind( result.feed, "mpg123_feed" ) && bind( result.read, "mpg123_read" )
                            && bind( result.close, "mpg123_close" );
            if ( result.loaded )
                result.init();
            else
                ERROR_LOG( "libmpg123 could not be loaded: long music fades fall back to SDL_Mixer" )
            return result;
        }();
        return api;
    }

    // One track's decoder, at the output's format. It holds the whole MP3 and starts it over at its
    // end, so the track loops.
    struct StreamDecoder
    {
        void * handle{ nullptr };
        std::vector<uint8_t> mp3;

        StreamDecoder() = default;
        StreamDecoder( const StreamDecoder & ) = delete;
        StreamDecoder & operator=( const StreamDecoder & ) = delete;
        ~StreamDecoder()
        {
            if ( handle != nullptr )
                mpg123().destroy( handle );
        }

        bool restart()
        {
            Mpg123 & api = mpg123();
            api.close( handle );
            return api.openFeed( handle ) == mpg123Ok && api.feed( handle, mp3.data(), mp3.size() ) == mpg123Ok;
        }

        // Fills `bytes` of `out` with the track's samples, looping at its end; silence if it fails.
        void decode( uint8_t * out, const size_t bytes )
        {
            size_t filled = 0;
            int emptyReads = 0;
            while ( filled < bytes ) {
                size_t got = 0;
                const int result = mpg123().read( handle, out + filled, bytes - filled, &got );
                filled += got;
                if ( result == mpg123Ok || result == mpg123NewFormat )
                    continue;
                // The end of the data (or a broken frame): from the top, unless that gives nothing.
                if ( got == 0 && ( ++emptyReads > 1 || !restart() ) )
                    break;
            }
            std::fill( out + filled, out + bytes, static_cast<uint8_t>( 0 ) );
        }
    };

    std::unique_ptr<StreamDecoder> openStreamDecoder( const std::vector<uint8_t> & mp3, const int frequency )
    {
        Mpg123 & api = mpg123();
        if ( !api.loaded || mp3.empty() )
            return {};
        auto decoder = std::make_unique<StreamDecoder>();
        int error = 0;
        decoder->handle = api.create( nullptr, &error );
        if ( decoder->handle == nullptr )
            return {};
        decoder->mp3 = mp3;
        api.param( decoder->handle, mpg123AddFlags, mpg123Quiet, 0.0 );
        // Only the output's format: libmpg123 converts the rate and channels itself.
        if ( api.formatNone( decoder->handle ) != mpg123Ok || api.format( decoder->handle, frequency, mpg123Stereo, mpg123EncodingSigned16 ) != mpg123Ok
             || api.openFeed( decoder->handle ) != mpg123Ok || api.feed( decoder->handle, decoder->mp3.data(), decoder->mp3.size() ) != mpg123Ok )
            return {};
        return decoder;
    }

    // What the mixing callback plays, protected by streamMutex. That mutex is never held while an
    // SDL function is called: the callback runs under SDL's audio lock and takes streamMutex.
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

    std::atomic<double> streamGainNow{ 0.0 }; // for Music::currentGain(): the voices' combined power, as a gain
    std::atomic<int> streamDecodedPeak{ 0 }; // the loudest decoded sample of the last block, before the gain

    int streamFrequency{ 44100 };
    // Whether Mix_HookMusic() plays the stream (protected by audioMutex).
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

    // Mix_HookMusic()'s callback: signed 16-bit stereo, as playStreamMusic() checked.
    void SDLCALL mixStreamMusic( void * /* userData */, Uint8 * stream, int length )
    {
        const std::scoped_lock<std::mutex> lock( streamMutex );

        int16_t * samples = reinterpret_cast<int16_t *>( stream );
        const size_t frames = static_cast<size_t>( length ) / 4;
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

    // Plays musicUID as a stream: a crossfade from what is sounding, or a fade-in from silence;
    // `mp3` is needed only the first time a track is streamed. False if it cannot be streamed (the
    // caller uses SDL_Mixer). Called with audioMutex held.
    bool playStreamMusic( const uint64_t musicUID, const std::vector<uint8_t> * mp3 )
    {
        int frequency = 0;
        uint16_t format = 0;
        int channels = 0;
        if ( Mix_QuerySpec( &frequency, &format, &channels ) == 0 || format != AUDIO_S16SYS || channels != 2 )
            return false;

        bool known = false;
        {
            const std::scoped_lock<std::mutex> lock( streamMutex );
            known = streamDecoders.count( musicUID ) != 0;
        }
        if ( !known ) {
            if ( mp3 == nullptr )
                return false;
            // Only this thread adds decoders, so the track is still missing after the unlock.
            std::unique_ptr<StreamDecoder> opened = openStreamDecoder( *mp3, frequency );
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
                streamFrequency = frequency;
            }
            Mix_HookMusic( mixStreamMusic, nullptr );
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
        Mix_HookMusic( nullptr, nullptr );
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
    // This function maps sound volumes in percents to SDL units with values [0..MIX_MAX_VOLUME] by exponential law.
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
            return MIX_MAX_VOLUME * 50 / 53;
        }

        // MIX_MAX_VOLUME is divided by 10.6, not 10 to reserve an extra 0.5 dB for possible sound overloads in SDL_mixer.
        // Round instead of truncating and reserve SDL volume zero exclusively for the explicit
        // 0% setting. Previously 1%, 2% and 3% all truncated to zero, so audio appeared broken
        // until the slider reached 4%.
        const int normalized = static_cast<int>( std::lround( std::expm1( std::log( 11.0 ) * volumePercentage / 100.0 ) / 10.6 * MIX_MAX_VOLUME ) );
        return std::max( 1, normalized );
    }

    // Synchronizes the volume settings of all active mixer channels
    void syncChannelsVolume()
    {
        if ( Mix_AllocateChannels( -1 ) < 2 ) {
            return;
        }

        Mix_Volume( -1, Mix_Volume( 0, -1 ) );
    }

#ifndef NDEBUG
    // Checks whether the volume settings of all active mixer channels are synchronized
    bool checkChannelsVolumeSync()
    {
        const int channelsCount = Mix_AllocateChannels( -1 );
        if ( channelsCount < 2 ) {
            return true;
        }

        const int vol = Mix_Volume( 0, -1 );

        for ( int i = 1; i < channelsCount; ++i ) {
            if ( Mix_Volume( i, -1 ) != vol ) {
                return false;
            }
        }

        return true;
    }
#endif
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

    const int initializationFlags = MIX_INIT_FLAC | MIX_INIT_MP3 | MIX_INIT_OGG | MIX_INIT_MID;
    const int initializedFlags = Mix_Init( initializationFlags );
    if ( ( initializedFlags & initializationFlags ) != initializationFlags ) {
        DEBUG_LOG( DBG_ENGINE, DBG_WARN,
                   "Expected music initialization flags as " << initializationFlags << " but received " << ( initializedFlags & initializationFlags ) )

        if ( ( initializedFlags & MIX_INIT_FLAC ) == 0 ) {
            DEBUG_LOG( DBG_ENGINE, DBG_WARN, "FLAC module failed to be initialized" )
        }

        if ( ( initializedFlags & MIX_INIT_MP3 ) == 0 ) {
            DEBUG_LOG( DBG_ENGINE, DBG_WARN, "MP3 module failed to be initialized" )
        }

        if ( ( initializedFlags & MIX_INIT_OGG ) == 0 ) {
            DEBUG_LOG( DBG_ENGINE, DBG_WARN, "OGG module failed to be initialized" )
        }

        if ( ( initializedFlags & MIX_INIT_MID ) == 0 ) {
            DEBUG_LOG( DBG_ENGINE, DBG_WARN, "MID module failed to be initialized" )
        }
    }

    const AudioSpec audioSpec;

    // Always stereo: Mix_OpenAudio() lets SDL_Mixer take the device's own channel count (8 on a 7.1
    // output), and the faded music stream (playStreamMusic) mixes stereo only - on such a device every
    // crossfade fell back to SDL_Mixer's plain switch. SDL maps the stereo mix onto the device itself.
    if ( Mix_OpenAudioDevice( audioSpec.frequency, audioSpec.format, audioSpec.channels, audioSpec.chunkSize, nullptr, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE ) != 0 ) {
        ERROR_LOG( "Failed to initialize an audio device. The error: " << Mix_GetError() )
        return;
    }

    int frequency = 0;
    uint16_t format = 0;
    int channels = 0;

    const int deviceInitCount = Mix_QuerySpec( &frequency, &format, &channels );
    if ( deviceInitCount == 0 ) {
        ERROR_LOG( "Failed to query an audio device specs. The error: " << Mix_GetError() )
    }

    if ( deviceInitCount != 1 ) {
        // The device must be opened only once.
        assert( 0 );
        ERROR_LOG( "Trying to initialize an audio system that has been already initialized." )
    }

    if ( audioSpec.frequency != frequency ) {
        // At least on Windows the standard frequency is 48000 Hz. Sounds in the game are 22500 Hz frequency.
        // However, resampling is done inside SDL so this is not exactly an error.
        DEBUG_LOG( DBG_ENGINE, DBG_WARN, "Audio frequency is initialized as " << frequency << " instead of " << audioSpec.frequency )
    }

    if ( audioSpec.format != format ) {
        ERROR_LOG( "Audio format is initialized as " << format << " instead of " << audioSpec.format )
    }

    if ( audioSpec.channels != channels ) {
        ERROR_LOG( "Number of audio channels is initialized as " << channels << " instead of " << audioSpec.channels )
    }

    // Make sure that all mixer channels have the same volume settings.
    syncChannelsVolume();

    // By default this value should be MIX_CHANNELS.
    mixerChannelCount = Mix_AllocateChannels( -1 );

    isMuted = false;
    streamMuted = false;
    streamPaused = false;
    savedMixerVolume = 0;
    savedMusicVolume = 0;

    musicRestartManager.createWorker();

    Mix_ChannelFinished( channelFinished );
    Mix_HookMusicFinished( musicFinished );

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

        Mix_ChannelFinished( nullptr );
        Mix_HookMusicFinished( nullptr );

        soundSampleManager.clearFinishedSamples();

        musicTrackManager.clearFinishedMusic();
        musicTrackManager.clearMusicDB();

        Mix_CloseAudio();
        Mix_Quit();

        mixerChannelCount = 0;

        isInitialized = false;
    }

    // We can't hold the audioMutex here because if MusicRestartManager's working
    // thread is already waiting on it, then there will be a deadlock while waiting
    // for it to join. The Mix_HookMusicFinished()'s callback can no longer be called
    // at the moment because it has been already unregistered.
    musicRestartManager.stopWorker();
}

void Audio::Mute()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( isMuted || !isInitialized ) {
        return;
    }

    assert( Mix_AllocateChannels( -1 ) > 0 && checkChannelsVolumeSync() );

    isMuted = true;
    streamMuted = true;

    // Mix_Volume( -1, X ) returns the average of all channels' volumes, but since they all have to have the same volume (and we just checked that their volume settings
    // are in sync) it is safe to use its result here.
    savedMixerVolume = Mix_Volume( -1, 0 );
    savedMusicVolume = Mix_VolumeMusic( 0 );
}

void Audio::Unmute()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isMuted || !isInitialized ) {
        return;
    }

    assert( Mix_AllocateChannels( -1 ) > 0 && savedMixerVolume >= 0 && savedMusicVolume >= 0 );

    isMuted = false;
    streamMuted = false;

    Mix_Volume( -1, savedMixerVolume );
    Mix_VolumeMusic( savedMusicVolume );
}

bool Audio::isValid()
{
    return isInitialized;
}

void Mixer::SetChannels( const int num )
{
    if ( num <= 0 ) {
        // When trying to allocate zero channels, an attempt to call Mix_Volume( -1, X ) results in division by zero when calculating the average volume
        assert( 0 );
        return;
    }

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    assert( checkChannelsVolumeSync() );

    mixerChannelCount = Mix_AllocateChannels( num );
    if ( num != mixerChannelCount ) {
        ERROR_LOG( "Failed to allocate the requested number of audio channels. The requested number of channels is " << num << ", the actual allocated number is "
                                                                                                                     << mixerChannelCount )
    }

    assert( mixerChannelCount > 0 );

    if ( isMuted ) {
        // Make sure that all mixer channels (including the ones that have just been allocated) are muted.
        Mix_Volume( -1, 0 );
    }
    else {
        // Make sure that all mixer channels (including the ones that have just been allocated) have the same volume settings.
        syncChannelsVolume();
    }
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

    soundSampleManager.clearFinishedSamples();

    const std::unique_ptr<SDL_RWops, void ( * )( SDL_RWops * )> rwops( SDL_RWFromConstMem( ptr, static_cast<int>( size ) ), SDL_FreeRW );
    if ( !rwops ) {
        ERROR_LOG( "Failed to create an audio chunk from memory. The error: " << SDL_GetError() )
        return -1;
    }

    std::unique_ptr<Mix_Chunk, void ( * )( Mix_Chunk * )> sample( Mix_LoadWAV_RW( rwops.get(), 0 ), Mix_FreeChunk );
    if ( !sample ) {
        ERROR_LOG( "Failed to create an audio chunk from memory. The error: " << Mix_GetError() )
        return -1;
    }

    // SDL itself maintains all internal channel bookkeeping, so when using the "first free channel"
    // for playback, it is not known in advance which channel will be used. If additional channel
    // setup is needed, then, to avoid arbitrary volume fluctuations, we will temporarily mute the
    // audio chunk itself until we can properly adjust the channel parameters.
    const int chunkVolume = position ? Mix_VolumeChunk( sample.get(), 0 ) : 0;
    if ( chunkVolume < 0 ) {
        ERROR_LOG( "Failed to mute the audio chunk. The error: " << Mix_GetError() )
        return -1;
    }

    const int channel = Mix_PlayChannel( -1, sample.get(), loop ? -1 : 0 );
    if ( channel < 0 ) {
        ERROR_LOG( "Failed to play the audio chunk. The error: " << Mix_GetError() )
        return channel;
    }

    if ( position ) {
        // Immediately pause the channel so as not to continue playing while it is being set up
        Mix_Pause( channel );

        setPosition( channel, position->first, position->second );

        // When restoring the volume of an audio chunk, the only correct result of the call is zero,
        // because this is exactly what the volume of the muted chunk should be
        if ( Mix_VolumeChunk( sample.get(), chunkVolume ) != 0 ) {
            ERROR_LOG( "Failed to restore the volume of the audio chunk for channel " << channel << ". The error: " << Mix_GetError() )
        }

        // Resume the channel as soon as all its parameters are settled
        Mix_Resume( channel );
    }

    // There can be a maximum of two items in the sample queue for a channel:
    // the previous sample (if it hasn't been freed yet) and the current one
    soundSampleManager.channelStarted( channel, sample.release() );

    return channel;
}

void Mixer::setPosition( const int channelId, const int16_t angle, const uint8_t distance )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    if ( Mix_SetPosition( channelId, angle, distance ) == 0 ) {
        ERROR_LOG( "Failed to set the position of channel " << channelId << ". The error: " << Mix_GetError() )
    }
}

void Mixer::setVolume( const int volumePercentage )
{
    const int volume = normalizeToSDLVolume( volumePercentage );

    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    assert( Mix_AllocateChannels( -1 ) > 0 && checkChannelsVolumeSync() );

    if ( isMuted ) {
        savedMixerVolume = volume;
        return;
    }

    Mix_Volume( -1, volume );
}

void Mixer::Stop( const int channelId /* = -1 */ )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    if ( Mix_HaltChannel( channelId ) != 0 ) {
        ERROR_LOG( "Failed to halt channel " << channelId << ". The error: " << Mix_GetError() )
    }
}

bool Mixer::isPlaying( const int channelId )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    return isInitialized && Mix_Playing( channelId ) > 0;
}

bool Music::Play( const uint64_t musicUID, const PlaybackMode playbackMode )
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return false;
    }

    // A faded request streams; a track not streamed before needs its data (the other Play()).
    if ( streamRequested() ) {
        if ( playStreamMusic( musicUID, nullptr ) )
            return true;
        if ( mpg123().loaded )
            return false;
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

    if ( isMuted ) {
        savedMusicVolume = volume;
        return;
    }

    Mix_VolumeMusic( volume );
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

        // Some platforms (such as WebAssembly) may not support background threads. In this case,
        // the Mix_HookMusicFinished()'s callback can trigger an immediate restart of playback of
        // the stopped track. This is not what we want, so we should notify that this track will
        // be intentionally stopped and should not be restarted.
        musicTrackManager.prepareToHaltCurrentTrack();

        // Always returns 0. After this call we have a guarantee that the Mix_HookMusicFinished()'s
        // callback will not be called while we are modifying the current track information.
        Mix_HaltMusic();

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
    Mix_PauseMusic();
}

void Music::Resume()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return;
    }

    streamPaused = false;
    Mix_ResumeMusic();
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
    return Mix_PlayingMusic();
}

double Music::currentGain()
{
    const std::scoped_lock<std::recursive_mutex> lock( audioMutex );

    if ( !isInitialized ) {
        return 0.0;
    }
    return streamHooked ? streamGainNow.load() : Mix_VolumeMusic( -1 ) / static_cast<double>( MIX_MAX_VOLUME );
}

int Music::decodedPeak()
{
    return streamDecodedPeak;
}
