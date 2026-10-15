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

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "image.h"

// Cut scenes (COMBAT.md 22): the original game's Bink 1 videos (movies.h4r, "bink.<name>.h4d" - plain BIKi files, 640x480,
// 15 fps, with audio) decoded with FFmpeg's libavformat / libavcodec (an LGPL shared build, tools/fetch-ffmpeg-packages.ps1).
namespace Video
{
    class Player
    {
    public:
        // Opens the video `name` ("win_battle_loop" for bink.win_battle_loop.h4d) from the mounted archives; empty when it is
        // not there or cannot be decoded.
        static std::unique_ptr<Player> open( const std::string & name );

        ~Player();

        int32_t width() const;
        int32_t height() const;
        double framesPerSecond() const;

        // Decodes the next picture into `frame` (resized when needed) and returns its time in milliseconds from the start; -1
        // at the end of the video.
        int32_t next( engine4heroes::Image & frame );

        // Back to the first picture (for the loops).
        void rewind();

        // The video's audio decoded so far as interleaved 16-bit stereo at `audioRate()`; each `next` adds what belongs to the
        // pictures it passed. Taken (and cleared) by the caller.
        int32_t audioRate() const;
        std::vector<int16_t> takeAudio();

    private:
        Player();

        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}

namespace Video
{
    // The cut scene's sound: a stream on the default playback device (SDL3), fed with what Player::takeAudio hands over.
    class Speaker
    {
    public:
        Speaker();
        ~Speaker();

        // Queues interleaved 16-bit stereo samples (frames x 2 values) at `rate`.
        void queue( const std::vector<int16_t> & samples, int32_t rate );

        // Throws away what has not played yet.
        void clear();

    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}
