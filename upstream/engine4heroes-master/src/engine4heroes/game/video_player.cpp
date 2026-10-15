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
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the        *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/

#include "video_player.h"

#include <algorithm>
#include <cstring>

#if defined( _MSC_VER )
#pragma warning( push, 0 )
#endif
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#if defined( _MSC_VER )
#pragma warning( pop )
#endif

#include "game_assets.h"

namespace Video
{
    namespace
    {
        // A memory buffer as libavformat's input.
        struct MemoryFile
        {
            std::vector<uint8_t> data;
            size_t position{ 0 };
        };

        int readMemory( void * opaque, uint8_t * buffer, int size )
        {
            MemoryFile & file = *static_cast<MemoryFile *>( opaque );
            if ( file.position >= file.data.size() )
                return AVERROR_EOF;
            const size_t count = std::min( static_cast<size_t>( size ), file.data.size() - file.position );
            std::memcpy( buffer, file.data.data() + file.position, count );
            file.position += count;
            return static_cast<int>( count );
        }

        int64_t seekMemory( void * opaque, int64_t offset, int whence )
        {
            MemoryFile & file = *static_cast<MemoryFile *>( opaque );
            if ( whence == AVSEEK_SIZE )
                return static_cast<int64_t>( file.data.size() );
            int64_t target = offset;
            switch ( whence & ~AVSEEK_FORCE ) {
            case SEEK_CUR:
                target = static_cast<int64_t>( file.position ) + offset;
                break;
            case SEEK_END:
                target = static_cast<int64_t>( file.data.size() ) + offset;
                break;
            default:
                break;
            }
            if ( target < 0 || target > static_cast<int64_t>( file.data.size() ) )
                return -1;
            file.position = static_cast<size_t>( target );
            return target;
        }
    }

    struct Player::Impl
    {
        MemoryFile file;
        AVFormatContext * format{ nullptr };
        AVIOContext * io{ nullptr };
        AVCodecContext * videoCodec{ nullptr };
        AVCodecContext * audioCodec{ nullptr };
        SwsContext * scaler{ nullptr };
        SwrContext * resampler{ nullptr };
        AVPacket * packet{ nullptr };
        AVFrame * frame{ nullptr };
        int videoStream{ -1 };
        int audioStream{ -1 };
        double timeBase{ 0 };
        double fps{ 15 };
        int32_t sampleRate{ 22050 };
        int32_t pictureCount{ 0 };
        std::vector<int16_t> audio;

        ~Impl()
        {
            if ( packet != nullptr )
                av_packet_free( &packet );
            if ( frame != nullptr )
                av_frame_free( &frame );
            if ( scaler != nullptr )
                sws_freeContext( scaler );
            if ( resampler != nullptr )
                swr_free( &resampler );
            if ( videoCodec != nullptr )
                avcodec_free_context( &videoCodec );
            if ( audioCodec != nullptr )
                avcodec_free_context( &audioCodec );
            if ( format != nullptr )
                avformat_close_input( &format );
            if ( io != nullptr ) {
                av_freep( &io->buffer );
                avio_context_free( &io );
            }
        }

        void takeAudioFrame()
        {
            if ( resampler == nullptr )
                return;
            const int outSamples = swr_get_out_samples( resampler, frame->nb_samples );
            if ( outSamples <= 0 )
                return;
            const size_t before = audio.size();
            audio.resize( before + static_cast<size_t>( outSamples ) * 2 );
            uint8_t * out = reinterpret_cast<uint8_t *>( audio.data() + before );
            const int converted = swr_convert( resampler, &out, outSamples, const_cast<const uint8_t **>( frame->extended_data ), frame->nb_samples );
            audio.resize( before + static_cast<size_t>( std::max( converted, 0 ) ) * 2 );
        }
    };

    Player::Player()
        : _impl( new Impl )
    {}

    Player::~Player() = default;

    std::unique_ptr<Player> Player::open( const std::string & name )
    {
        std::vector<uint8_t> bytes = Assets::getRawResource( "bink." + name + ".h4d" );
        if ( bytes.size() < 16 )
            return nullptr;

        std::unique_ptr<Player> player( new Player );
        Impl & impl = *player->_impl;
        impl.file.data = std::move( bytes );

        constexpr int bufferSize = 1 << 16;
        uint8_t * buffer = static_cast<uint8_t *>( av_malloc( bufferSize ) );
        if ( buffer == nullptr )
            return nullptr;
        impl.io = avio_alloc_context( buffer, bufferSize, 0, &impl.file, readMemory, nullptr, seekMemory );
        if ( impl.io == nullptr ) {
            av_free( buffer );
            return nullptr;
        }
        impl.format = avformat_alloc_context();
        if ( impl.format == nullptr )
            return nullptr;
        impl.format->pb = impl.io;
        if ( avformat_open_input( &impl.format, nullptr, nullptr, nullptr ) < 0 )
            return nullptr;
        if ( avformat_find_stream_info( impl.format, nullptr ) < 0 )
            return nullptr;

        for ( unsigned int i = 0; i < impl.format->nb_streams; ++i ) {
            const AVCodecParameters * parameters = impl.format->streams[i]->codecpar;
            if ( parameters->codec_type == AVMEDIA_TYPE_VIDEO && impl.videoStream < 0 )
                impl.videoStream = static_cast<int>( i );
            else if ( parameters->codec_type == AVMEDIA_TYPE_AUDIO && impl.audioStream < 0 )
                impl.audioStream = static_cast<int>( i );
        }
        if ( impl.videoStream < 0 )
            return nullptr;

        const auto openCodec = []( const AVStream * stream ) -> AVCodecContext * {
            const AVCodec * codec = avcodec_find_decoder( stream->codecpar->codec_id );
            if ( codec == nullptr )
                return nullptr;
            AVCodecContext * context = avcodec_alloc_context3( codec );
            if ( context == nullptr )
                return nullptr;
            if ( avcodec_parameters_to_context( context, stream->codecpar ) < 0 || avcodec_open2( context, codec, nullptr ) < 0 ) {
                avcodec_free_context( &context );
                return nullptr;
            }
            return context;
        };
        const AVStream * video = impl.format->streams[impl.videoStream];
        impl.videoCodec = openCodec( video );
        if ( impl.videoCodec == nullptr )
            return nullptr;
        impl.timeBase = av_q2d( video->time_base );
        if ( video->avg_frame_rate.num > 0 && video->avg_frame_rate.den > 0 )
            impl.fps = av_q2d( video->avg_frame_rate );

        if ( impl.audioStream >= 0 ) {
            impl.audioCodec = openCodec( impl.format->streams[impl.audioStream] );
            if ( impl.audioCodec != nullptr ) {
                impl.sampleRate = impl.audioCodec->sample_rate > 0 ? impl.audioCodec->sample_rate : 22050;
                AVChannelLayout stereo;
                av_channel_layout_default( &stereo, 2 );
                if ( swr_alloc_set_opts2( &impl.resampler, &stereo, AV_SAMPLE_FMT_S16, impl.sampleRate, &impl.audioCodec->ch_layout, impl.audioCodec->sample_fmt,
                                          impl.audioCodec->sample_rate, 0, nullptr )
                         < 0
                     || swr_init( impl.resampler ) < 0 )
                    swr_free( &impl.resampler );
            }
        }
        impl.packet = av_packet_alloc();
        impl.frame = av_frame_alloc();
        if ( impl.packet == nullptr || impl.frame == nullptr )
            return nullptr;
        return player;
    }

    int32_t Player::width() const
    {
        return _impl->videoCodec->width;
    }

    int32_t Player::height() const
    {
        return _impl->videoCodec->height;
    }

    double Player::framesPerSecond() const
    {
        return _impl->fps;
    }

    int32_t Player::audioRate() const
    {
        return _impl->sampleRate;
    }

    std::vector<int16_t> Player::takeAudio()
    {
        std::vector<int16_t> result;
        result.swap( _impl->audio );
        return result;
    }

    int32_t Player::next( engine4heroes::Image & image )
    {
        Impl & impl = *_impl;
        for ( ;; ) {
            // A picture already waiting in the decoder.
            const int received = avcodec_receive_frame( impl.videoCodec, impl.frame );
            if ( received == 0 ) {
                const int width = impl.frame->width;
                const int height = impl.frame->height;
                if ( image.width() != width || image.height() != height )
                    image.resize( width, height );
                impl.scaler = sws_getCachedContext( impl.scaler, width, height, static_cast<AVPixelFormat>( impl.frame->format ), width, height, AV_PIX_FMT_RGBA, SWS_BILINEAR,
                                                    nullptr, nullptr, nullptr );
                if ( impl.scaler == nullptr )
                    return -1;
                uint8_t * destination[4]{ reinterpret_cast<uint8_t *>( image.image() ), nullptr, nullptr, nullptr };
                const int stride[4]{ width * 4, 0, 0, 0 };
                sws_scale( impl.scaler, impl.frame->data, impl.frame->linesize, 0, height, destination, stride );
                const int64_t pts = impl.frame->best_effort_timestamp != AV_NOPTS_VALUE ? impl.frame->best_effort_timestamp : impl.frame->pts;
                const int32_t ms = pts != AV_NOPTS_VALUE ? static_cast<int32_t>( pts * impl.timeBase * 1000.0 + 0.5 )
                                                         : static_cast<int32_t>( impl.pictureCount * 1000.0 / impl.fps + 0.5 );
                ++impl.pictureCount;
                av_frame_unref( impl.frame );
                return ms;
            }
            if ( received != AVERROR( EAGAIN ) )
                return -1; // the end (or an error)
            // It needs more packets: video ones go to the decoder, audio ones are decoded and kept.
            const int read = av_read_frame( impl.format, impl.packet );
            if ( read < 0 ) {
                avcodec_send_packet( impl.videoCodec, nullptr );
                continue;
            }
            if ( impl.packet->stream_index == impl.videoStream ) {
                avcodec_send_packet( impl.videoCodec, impl.packet );
            }
            else if ( impl.packet->stream_index == impl.audioStream && impl.audioCodec != nullptr ) {
                if ( avcodec_send_packet( impl.audioCodec, impl.packet ) == 0 ) {
                    while ( avcodec_receive_frame( impl.audioCodec, impl.frame ) == 0 ) {
                        impl.takeAudioFrame();
                        av_frame_unref( impl.frame );
                    }
                }
            }
            av_packet_unref( impl.packet );
        }
    }

    void Player::rewind()
    {
        Impl & impl = *_impl;
        av_seek_frame( impl.format, -1, 0, AVSEEK_FLAG_BACKWARD );
        avcodec_flush_buffers( impl.videoCodec );
        if ( impl.audioCodec != nullptr )
            avcodec_flush_buffers( impl.audioCodec );
        impl.audio.clear();
        impl.pictureCount = 0;
    }
}

#include <SDL3/SDL_audio.h>

namespace Video
{
    struct Speaker::Impl
    {
        SDL_AudioStream * stream{ nullptr };
        int32_t rate{ 0 };
    };

    Speaker::Speaker()
        : _impl( new Impl )
    {}

    Speaker::~Speaker()
    {
        if ( _impl->stream != nullptr )
            SDL_DestroyAudioStream( _impl->stream );
    }

    void Speaker::queue( const std::vector<int16_t> & samples, const int32_t rate )
    {
        if ( samples.empty() )
            return;
        Impl & impl = *_impl;
        if ( impl.stream == nullptr || impl.rate != rate ) {
            if ( impl.stream != nullptr )
                SDL_DestroyAudioStream( impl.stream );
            SDL_AudioSpec spec{};
            spec.format = SDL_AUDIO_S16;
            spec.channels = 2;
            spec.freq = rate;
            impl.stream = SDL_OpenAudioDeviceStream( SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr );
            impl.rate = rate;
            if ( impl.stream == nullptr )
                return;
            SDL_ResumeAudioStreamDevice( impl.stream );
        }
        SDL_PutAudioStreamData( impl.stream, samples.data(), static_cast<int>( samples.size() * sizeof( int16_t ) ) );
    }

    void Speaker::clear()
    {
        if ( _impl->stream != nullptr )
            SDL_ClearAudioStream( _impl->stream );
    }
}
