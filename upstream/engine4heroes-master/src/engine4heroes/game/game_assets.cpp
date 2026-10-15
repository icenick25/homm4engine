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

#include "game_assets.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <system_error>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "configuration.h"
#include "dir.h"
#include "h4d_file.h"
#include "h4r_file.h"
#include "image.h"
#include "logging.h"
#include "resource_id.h"
#include "tools.h"
#include "zzlib.h"

namespace
{
    // std::map is a not a 'stable' container which preserves objects while resizing unlike std::array.
    // Therefore, all the entries in the below variables are unique pointers
    std::array<std::vector<engine4heroes::Sprite>, ImageId::COUNT> imageCache;
    std::array<std::vector<uint8_t>, AudioId::COUNT> audioCache;

    const engine4heroes::Sprite emptyImage;
    const std::vector<uint8_t> emptyAudioTrack;

    // Every resource archive, in heroes4.exe's mount order (FUN_0073CE40, ADVENTURE_MAP.md 43r):
    //   new, x2_updates, x2_override, storm_updates, storm_override, updates, text, music,
    //   movies, x2, storm, heroes4.
    // The first archive holding a name wins. That is what lets updates.h4r replace base art, and
    // the expansions' *_override archives replace updates.h4r in turn: updates.h4r carries only
    // stand-ins for the expansion creatures and heroes (one east-facing pose, no animation, 1.x
    // patch era), the real eight-facing art is in storm_override (The Gathering Storm) and
    // x2_override (Winds of War, a superset of storm_override). The entry timestamps must NOT
    // decide it: the stand-ins are newer than the real art. movies.h4r holds only the Bink cut scenes
    // (Video::Player); res_mod.h4r is not mounted by the game.
    struct Archive
    {
        const char * name;
        bool required;
    };

    constexpr std::array<Archive, 12> archiveOrder{ { { "new.h4r", false },
                                                      { "x2_updates.h4r", false },
                                                      { "x2_override.h4r", false },
                                                      { "storm_updates.h4r", false },
                                                      { "storm_override.h4r", false },
                                                      { "updates.h4r", false },
                                                      { "text.h4r", false },
                                                      { "music.h4r", true },
                                                      { "movies.h4r", false },
                                                      { "x2.h4r", false },
                                                      { "storm.h4r", false },
                                                      { "heroes4.h4r", true } } };

    // Open archives only, highest priority first. unique_ptr: an H4RFile owns an open stream.
    std::vector<std::unique_ptr<File::H4RFile>> archives;

    // The archive that holds `name`, or nullptr.
    File::H4RFile * findArchive( const std::string & name )
    {
        for ( const std::unique_ptr<File::H4RFile> & archive : archives ) {
            if ( archive->getFileEntries().find( name ) != archive->getFileEntries().end() )
                return archive.get();
        }
        return nullptr;
    }

    std::string getValidH4RFileName( const std::string & filename, const ListFiles & candidates )
    {
        for ( const std::string & path : candidates ) {
            if ( path.size() < filename.size() ) {
                // Obviously this is not a correct file.
                continue;
            }

            const std::string tempPath = StringLower( path );

            if ( tempPath.compare( tempPath.size() - filename.size(), filename.size(), filename ) != 0 ) {
                continue;
            }

            // The whole file name, not a suffix of it: "updates.h4r" must not pick up
            // "x2_updates.h4r" or "storm_updates.h4r".
            const size_t start = tempPath.size() - filename.size();
            if ( start == 0 || tempPath[start - 1] == '/' || tempPath[start - 1] == '\\' ) {
                return path;
            }
        }

        return {};
    }
}

namespace Assets
{
    bool initializeResources()
    {
        const ListFiles fileCandidates = Configuration::findFiles( "data", ".h4r", false );
        if ( fileCandidates.empty() ) {
            std::string searched;
            for ( const std::string & dir : Configuration::getRootDirs() ) {
                searched += " [" + dir + "]";
                // Per-step detail, to see which part of the search fails.
                const std::filesystem::path dataPath = std::filesystem::path( dir ) / "data";
                std::error_code ec;
                const bool isDir = std::filesystem::is_directory( dataPath, ec );
                searched += " data: is_directory=" + std::to_string( isDir ) + " (" + ec.message() + ")";
                if ( isDir ) {
                    int entries = 0;
                    std::error_code iterEc;
                    for ( const auto & entry : std::filesystem::directory_iterator( dataPath, iterEc ) ) {
                        (void)entry;
                        ++entries;
                    }
                    searched += " entries=" + std::to_string( entries ) + " (" + iterEc.message() + ")";
                }
            }
            ERROR_LOG( "No .h4r archives found in a 'data' folder under any of:" << searched )
            return false;
        }

        archives.clear();
        for ( const Archive & archive : archiveOrder ) {
            const std::string fileName = getValidH4RFileName( archive.name, fileCandidates );
            auto file = std::make_unique<File::H4RFile>();
            if ( fileName.empty() || !file->open( fileName ) ) {
                if ( archive.required ) {
                    ERROR_LOG( "Unable to open " << archive.name << " ('" << fileName << "'), errno " << errno )
                    return false;
                }
                continue;
            }
            archives.push_back( std::move( file ) );
        }
        return true;
    }

    const engine4heroes::Sprite & getImage( const int32_t id, const uint32_t imageIndex )
    {
        if ( id < 0 || static_cast<size_t>( id ) >= imageCache.size() ) {
            return emptyImage;
        }

        if ( imageCache[id].empty() ) {
            const std::string name = getImageString( id );

            File::H4RFile * source = findArchive( name );
            if ( source == nullptr ) {
                return emptyImage;
            }

            const auto data = source->getFileEntryData( name );
            if ( data.empty() ) {
                return emptyImage;
            }

            const auto unpacked = Compression::unzipGzip( data );
            if ( unpacked.empty() ) {
                assert( 0 );
                return emptyImage;
            }

            imageCache[id] = File::getImages( getImageString( id ), unpacked );
        }

        if ( imageIndex >= imageCache[id].size() ) {
            return emptyImage;
        }

        return imageCache[id][imageIndex];
    }

    uint32_t getImageFrameCount( const int32_t id )
    {
        getImage( id, 0 ); // force the resource to load/cache if it hasn't been already
        if ( id < 0 || static_cast<size_t>( id ) >= imageCache.size() )
            return 0;
        return static_cast<uint32_t>( imageCache[id].size() );
    }

    const std::vector<uint8_t> & getAudioStream( const int32_t id )
    {
        if ( id < 0 || static_cast<size_t>( id ) >= audioCache.size() ) {
            return emptyAudioTrack;
        }

        if ( audioCache[id].empty() ) {
            const std::string name = getAudioString( id );

            File::H4RFile * source = findArchive( name );
            const std::vector<uint8_t> data = source != nullptr ? source->getFileEntryData( name ) : std::vector<uint8_t>();

            if ( data.empty() ) {
                return emptyAudioTrack;
            }

            const auto unpacked = Compression::unzipGzip( data );
            if ( unpacked.empty() ) {
                assert( 0 );
                return emptyAudioTrack;
            }

            audioCache[id] = File::getAudioStream( name, unpacked );
        }

        return audioCache[id];
    }

    std::vector<std::string> listResources( const std::string & substring )
    {
        std::vector<std::string> names;
        for ( const std::unique_ptr<File::H4RFile> & source : archives ) {
            for ( const auto & entry : source->getFileEntries() )
                if ( entry.first.find( substring ) != std::string::npos )
                    names.push_back( entry.first );
        }
        std::sort( names.begin(), names.end() );
        names.erase( std::unique( names.begin(), names.end() ), names.end() );
        return names;
    }

    std::vector<uint8_t> getRawResource( const std::string & requestedName )
    {
        // An entry may be an alias ("reference") of another entry, possibly in a chain.
        std::string name = requestedName;
        File::H4RFile * source = nullptr;
        for ( int hops = 0;; ++hops ) {
            source = findArchive( name );
            if ( source == nullptr || hops > 8 ) {
                return {};
            }
            const auto iter = source->getFileEntries().find( name );
            if ( iter == source->getFileEntries().end() ) {
                return {};
            }
            if ( iter->second.reference.empty() ) {
                break;
            }
            name = iter->second.reference;
        }

        const auto data = source->getFileEntryData( name );
        if ( data.empty() ) {
            return {};
        }

        // The Bink videos of movies.h4r are stored as they are.
        if ( data.size() < 2 || data[0] != 0x1F || data[1] != 0x8B )
            return data;

        return Compression::unzipGzip( data );
    }
}
