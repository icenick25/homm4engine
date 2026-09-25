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

namespace engine4heroes
{
    class Sprite;
}

namespace Assets
{
    // This function must be called at the very beginning to make sure that we have access to game resources.
    bool initializeResources();

    const engine4heroes::Sprite & getImage( const int32_t id, const uint32_t imageIndex );

    // Total frame count for an image resource (loads/caches it first if necessary). Returns 0 for
    // an invalid id or a resource that failed to load.
    uint32_t getImageFrameCount( const int32_t id );

    const std::vector<uint8_t> & getAudioStream( const int32_t id );

    // Fetches and gzip-decompresses a raw (non-image) resource by its exact archive entry name, e.g.
    // "transition.transitions.h4d". Returns an empty vector if the resource cannot be found.
    std::vector<uint8_t> getRawResource( const std::string & name );

    // Names of every resource in any mounted archive containing `substring` (sorted,
    // de-duplicated). Diagnostic use.
    std::vector<std::string> listResources( const std::string & substring );
}
