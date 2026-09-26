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

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.h"

namespace File
{
    // `names`, when given, receives each image's embedded name for a "layers.*" resource (the
    // original looks panel pieces up by these names, e.g. UI.md "map_frame").
    std::vector<engine4heroes::Sprite> getImages( const std::string & entryName, const std::vector<uint8_t> & data, std::vector<std::string> * names = nullptr );

    // An "actor_sequence.*.h4d" with its trailer: the two int32 offsets that follow the images
    // (ADVENTURE_MAP.md 43). Returns false if the resource is not an actor sequence or is
    // malformed; the offsets are left untouched then.
    bool getActorSequence( const std::string & entryName, const std::vector<uint8_t> & data, std::vector<engine4heroes::Sprite> & images, int32_t & offsetX,
                           int32_t & offsetY, std::vector<std::string> * names = nullptr );

    // An "animation.*.h4d": its images, then the trailer H4RExplorer's H4DAnimationParser reads
    // (int16 base image, int16 milliseconds per frame, int32 count and that many int32 image indices
    // - the frame order; TOWN_SCREEN.md 5c). False if it is not an animation or is malformed.
    struct Animation
    {
        std::vector<engine4heroes::Sprite> images;
        int32_t baseImage{ -1 };
        int32_t frameMs{ 100 };
        std::vector<int32_t> frames;
    };
    bool getAnimation( const std::string & entryName, const std::vector<uint8_t> & data, Animation & animation );

    std::vector<uint8_t> getAudioStream( const std::string & entryName, const std::vector<uint8_t> & data );

    bool processH4DFile( const std::string & entryName, const std::vector<uint8_t> & data );
}
