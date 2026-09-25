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

#include "terrain_assets.h"

#include <map>
#include <memory>

#include "game_assets.h"
#include "resource_id.h"

namespace
{
    // Bounds-checked little-endian reader: a malformed resource sets `ok` instead of reading
    // past the end.
    struct Reader
    {
        const std::vector<uint8_t> & data;
        size_t pos{ 0 };
        bool ok{ true };

        bool has( const size_t count ) const
        {
            return ok && pos + count <= data.size();
        }

        uint32_t u8()
        {
            if ( !has( 1 ) ) {
                ok = false;
                return 0;
            }
            return data[pos++];
        }

        uint32_t u16()
        {
            const uint32_t lo = u8();
            return lo | ( u8() << 8 );
        }

        uint32_t u32()
        {
            const uint32_t lo = u16();
            return lo | ( u16() << 16 );
        }

        std::vector<uint8_t> bytes( const size_t count )
        {
            if ( !has( count ) ) {
                ok = false;
                return {};
            }
            std::vector<uint8_t> out( data.begin() + static_cast<std::ptrdiff_t>( pos ), data.begin() + static_cast<std::ptrdiff_t>( pos + count ) );
            pos += count;
            return out;
        }
    };

    // heroes4.exe's category table (20 pointers at 0x00A86E88). The category chooser rolls
    // rand()%5 inside one of four groups, so each group is five slots over the named sets -
    // weighted, not one set per index (section 30d).
    constexpr std::array<const char *, 20> categoryNames{ "water_to_land 1", "water_to_land 1", "water_to_land 2", "water_to_land 2", "water_to_land 3",
                                                          "land_to_water 1", "land_to_water 1", "land_to_water 2", "land_to_water 2", "land_to_water 3",
                                                          "road 1",          "road 1",          "road 2",          "road 2",          "road 2",
                                                          "land 1",          "land 2",          "land 2",          "land 3",          "land 3" };

    // FUN_008C4E70 reads DAT_009978CC[(kind == 4) * 64] + 1 bytes: the last column offset + 1.
    size_t blobSize( const uint8_t kind )
    {
        return kind == 4 ? 544 : 160;
    }
}

namespace TerrainAssets
{
    TerrainRaster::Frame TerrainResource::frame( const int32_t index ) const
    {
        TerrainRaster::Frame f;
        if ( index < 0 || index >= static_cast<int32_t>( frames.size() ) )
            return f;
        const FrameData & d = frames[static_cast<size_t>( index )];
        f.data = d.data.data();
        f.size = d.data.size();
        f.columnOffsets = d.columnOffsets.data();
        return f;
    }

    int32_t terrainImageId( const int32_t type, const int32_t variant, const int32_t pick )
    {
        const int32_t slot = pick != 0 ? 1 : 0;
        if ( type >= 0 && type <= 8 )
            return ImageId::TERRAIN_WATER_1 + type * 4 + ( variant != 0 ? 2 : 0 ) + slot;
        switch ( type ) {
        case 9:
            return slot ? ImageId::TERRAIN_RIVER_WATER_ALT : ImageId::TERRAIN_RIVER_WATER;
        case 10:
            return slot ? ImageId::TERRAIN_RIVER_LAVA_ALT : ImageId::TERRAIN_RIVER_LAVA;
        case 11:
            return slot ? ImageId::TERRAIN_RIVER_ICE_ALT : ImageId::TERRAIN_RIVER_ICE;
        case 12:
            return ImageId::TERRAIN_MAGIC_ALL;
        case 13:
            return ImageId::TERRAIN_MAGIC_LIFE;
        case 14:
            return ImageId::TERRAIN_MAGIC_ORDER;
        case 15:
            return slot ? ImageId::TERRAIN_MAGIC_DEATH_2 : ImageId::TERRAIN_MAGIC_DEATH_1;
        case 16:
            return slot ? ImageId::TERRAIN_MAGIC_CHAOS_2 : ImageId::TERRAIN_MAGIC_CHAOS_1;
        case 17:
            return slot ? ImageId::TERRAIN_MAGIC_NATURE_2 : ImageId::TERRAIN_MAGIC_NATURE_1;
        case 18:
            // Field of Glory: "special.personal_combat" .1/.2 in the game's terrain-name table.
            return slot ? ImageId::TERRAIN_FIELD_OF_GLORY_2 : ImageId::TERRAIN_FIELD_OF_GLORY_1;
        default:
            return ImageId::NONE;
        }
    }

    bool isFixedTerrain( const int32_t type )
    {
        return type >= 12 && type <= 14;
    }

    bool parseTerrainResource( const std::vector<uint8_t> & data, TerrainResource & resource, std::string & error )
    {
        Reader in{ data };
        for ( size_t i = 0; i < resource.frames.size(); ++i ) {
            TerrainResource::FrameData & frame = resource.frames[i];
            const uint32_t length = in.u32();
            frame.data = in.bytes( length );
            for ( uint32_t & offset : frame.columnOffsets )
                offset = in.u32();
            if ( !in.ok ) {
                error = "truncated at frame " + std::to_string( i );
                return false;
            }
            for ( const uint32_t offset : frame.columnOffsets ) {
                if ( offset > length ) {
                    error = "column offset past frame data in frame " + std::to_string( i );
                    return false;
                }
            }
        }
        const uint32_t numColors = in.u16();
        in.u16(); // first opaque colour index: transparency is carried by the RLE skip runs instead
        for ( uint32_t i = 0; i < numColors; ++i ) {
            const uint8_t blue = static_cast<uint8_t>( in.u8() );
            const uint8_t green = static_cast<uint8_t>( in.u8() );
            const uint8_t red = static_cast<uint8_t>( in.u8() );
            if ( i < resource.palette.size() )
                resource.palette[i] = TerrainRaster::toRgb565( red, green, blue );
        }
        if ( !in.ok ) {
            error = "truncated palette";
            return false;
        }
        return true;
    }

    // File scope rather than function statics so clearCache() can release them.
    static std::map<int32_t, std::unique_ptr<TerrainResource>> terrainCache;
    static std::map<std::string, std::unique_ptr<TerrainResource>> roadCache;

    void clearCache()
    {
        terrainCache.clear();
        roadCache.clear();
    }

    const TerrainResource * terrainResource( const int32_t type, const int32_t variant, const int32_t pick )
    {
        const int32_t imageId = terrainImageId( type, variant, pick );
        if ( imageId == ImageId::NONE )
            return nullptr;

        const auto found = terrainCache.find( imageId );
        if ( found != terrainCache.end() )
            return found->second.get();

        std::unique_ptr<TerrainResource> resource = std::make_unique<TerrainResource>();
        std::string error;
        if ( !parseTerrainResource( Assets::getRawResource( Assets::getImageString( imageId ) ), *resource, error ) )
            resource.reset();
        return ( terrainCache[imageId] = std::move( resource ) ).get();
    }

    const TerrainResource * roadResource( const int32_t roadType, const int32_t pick )
    {
        // The order heroes4.exe registers them in (FUN_00799990), grouped per type by FUN_0079A6D0;
        // matches the community editor's road enum (1 Stone, 2 Dirt, 3 Cobble). Section 38.
        static constexpr std::array<const char *, 3> names{ "gravel", "dirt", "cobblestone" };
        if ( roadType < 1 || roadType > 3 )
            return nullptr;
        const std::string name
            = std::string( "terrain.road." ) + names[static_cast<size_t>( roadType - 1 )] + "." + std::to_string( pick != 0 ? 2 : 1 ) + ".h4d";

        const auto found = roadCache.find( name );
        if ( found != roadCache.end() )
            return found->second.get();

        std::unique_ptr<TerrainResource> resource = std::make_unique<TerrainResource>();
        std::string error;
        if ( !parseTerrainResource( Assets::getRawResource( name ), *resource, error ) )
            resource.reset();
        return ( roadCache[name] = std::move( resource ) ).get();
    }

    std::vector<TransitionSet> parseTransitions( const std::vector<uint8_t> & data, std::string & error )
    {
        std::vector<TransitionSet> sets;
        Reader in{ data };
        const uint32_t numSets = in.u8();
        for ( uint32_t s = 0; s < numSets && in.ok; ++s ) {
            TransitionSet set;
            const uint32_t nameLength = in.u16();
            const std::vector<uint8_t> name = in.bytes( nameLength );
            set.name.assign( name.begin(), name.end() );
            const uint32_t numEntries = in.u32();
            for ( uint32_t e = 0; e < numEntries && in.ok; ++e ) {
                TransitionEntry entry;
                entry.code = in.u32();
                entry.kind = static_cast<uint8_t>( in.u8() );
                entry.blob = in.bytes( blobSize( entry.kind ) );
                set.entries.push_back( std::move( entry ) );
            }
            sets.push_back( std::move( set ) );
        }
        if ( !in.ok )
            error = "truncated transitions resource";
        else if ( in.pos != data.size() )
            error = "transitions resource has " + std::to_string( data.size() - in.pos ) + " unexpected trailing bytes";
        return sets;
    }

    const TransitionSet * transitionCategory( const int32_t categoryIndex )
    {
        static const std::vector<TransitionSet> sets = []() {
            std::string error;
            std::vector<TransitionSet> parsed = parseTransitions( Assets::getRawResource( "transition.transitions.h4d" ), error );
            if ( !error.empty() )
                parsed.clear();
            return parsed;
        }();
        if ( categoryIndex < 0 || categoryIndex >= static_cast<int32_t>( categoryNames.size() ) )
            return nullptr;
        const std::string name = categoryNames[static_cast<size_t>( categoryIndex )];
        for ( const TransitionSet & set : sets )
            if ( set.name == name )
                return &set;
        return nullptr;
    }
}
