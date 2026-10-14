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

#include "adv_object_model.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>

#include "game_assets.h"
#include "terrain_raster.h"
#include "tools.h"

namespace
{
    class Reader
    {
    public:
        explicit Reader( const std::vector<uint8_t> & data )
            : _data( data )
        {}

        uint8_t u8()
        {
            need( 1 );
            return _data[_pos++];
        }

        int16_t s16()
        {
            need( 2 );
            const auto value = static_cast<int16_t>( _data[_pos] | ( _data[_pos + 1] << 8 ) );
            _pos += 2;
            return value;
        }

        int32_t s32()
        {
            need( 4 );
            const auto value = static_cast<int32_t>( static_cast<uint32_t>( _data[_pos] ) | ( static_cast<uint32_t>( _data[_pos + 1] ) << 8 )
                                                     | ( static_cast<uint32_t>( _data[_pos + 2] ) << 16 ) | ( static_cast<uint32_t>( _data[_pos + 3] ) << 24 ) );
            _pos += 4;
            return value;
        }

        std::string string16()
        {
            const int16_t length = s16();
            if ( length < 0 )
                throw std::runtime_error( "negative string length" );
            need( static_cast<size_t>( length ) );
            std::string value( reinterpret_cast<const char *>( _data.data() + _pos ), static_cast<size_t>( length ) );
            _pos += static_cast<size_t>( length );
            return value;
        }

        const uint8_t * take( const size_t count )
        {
            need( count );
            const uint8_t * at = _data.data() + _pos;
            _pos += count;
            return at;
        }

        bool atEnd() const
        {
            return _pos == _data.size();
        }

    private:
        void need( const size_t count ) const
        {
            if ( _data.size() - _pos < count )
                throw std::runtime_error( "unexpected end of resource" );
        }

        const std::vector<uint8_t> & _data;
        size_t _pos{ 0 };
    };

    // Byte length of the passability/interactivity mask block after the footprint size. Measured
    // on every one of the game's 2,798 adv_object resources (--fit-mask-lengths: the only length
    // that parses each file to exact EOF; ADVENTURE_MAP.md 39h). Symmetric in
    // height/width. -1 for a footprint no game resource uses.
    int32_t maskLength( const int16_t format, const int16_t height, const int16_t width )
    {
        const int32_t small = std::min( height, width );
        const int32_t large = std::max( height, width );
        if ( format != 6 )
            return ( small == 3 && large == 5 ) ? 10 : 5;
        static const std::map<std::pair<int32_t, int32_t>, int32_t> lengths{
            { { 1, 1 }, 11 }, { { 1, 2 }, 13 }, { { 1, 3 }, 16 }, { { 2, 2 }, 18 }, { { 2, 3 }, 23 }, { { 2, 4 }, 28 }, { { 3, 3 }, 30 },
            { { 3, 4 }, 36 }, { { 3, 5 }, 44 }, { { 4, 4 }, 45 }, { { 4, 5 }, 55 }, { { 5, 5 }, 66 }, { { 5, 6 }, 76 }, { { 6, 6 }, 90 },
            { { 7, 7 }, 115 }, { { 9, 9 }, 183 } };
        const auto found = lengths.find( { small, large } );
        return found != lengths.end() ? found->second : -1;
    }

    // One standard H4D image (the same layout image_tool.cpp's decodeH4DSprite reads).
    AdvObject::Image readImage( Reader & in )
    {
        AdvObject::Image image;
        const int16_t paletteSize = in.s16();
        const int16_t firstOpaque = in.s16();
        if ( paletteSize <= 0 || paletteSize > 256 )
            throw std::runtime_error( "bad palette size" );
        std::array<uint16_t, 256> palette{};
        const uint8_t * bgr = in.take( static_cast<size_t>( paletteSize ) * 3 );
        for ( int32_t i = 0; i < paletteSize; ++i )
            palette[i] = TerrainRaster::toRgb565( bgr[i * 3 + 2], bgr[i * 3 + 1], bgr[i * 3] );

        image.name = in.string16();
        const uint8_t type = in.u8();
        const int32_t x0 = in.s32();
        const int32_t y0 = in.s32();
        const int32_t x1 = in.s32();
        const int32_t y1 = in.s32();
        if ( x0 == 0 && y0 == 0 && x1 == 0 && y1 == 0 )
            return image;
        if ( x1 < x0 || y1 < y0 )
            throw std::runtime_error( "bad image rectangle" );

        image.left = x0;
        image.top = y0;
        image.width = x1 - x0;
        image.height = y1 - y0;

        struct Row
        {
            int16_t begin;
            int16_t end;
        };
        std::vector<Row> rows( static_cast<size_t>( image.height ) );
        for ( Row & row : rows ) {
            row.begin = in.s16();
            row.end = in.s16();
            in.s32(); // offset of the row's first pixel (always the running total)
            if ( row.begin < 0 || row.end < row.begin || row.end > image.width )
                throw std::runtime_error( "bad image row" );
        }

        const size_t pixelCount = static_cast<size_t>( image.width ) * static_cast<size_t>( image.height );
        image.color.assign( pixelCount, 0 );
        image.alpha.assign( pixelCount, 0 );

        size_t total = 0;
        std::vector<size_t> drawn; // image index of every stored pixel, in storage order
        for ( int32_t y = 0; y < image.height; ++y ) {
            const Row & row = rows[static_cast<size_t>( y )];
            const uint8_t * indices = in.take( static_cast<size_t>( row.end - row.begin ) );
            for ( int32_t x = row.begin; x < row.end; ++x ) {
                const uint8_t index = indices[x - row.begin];
                const size_t at = static_cast<size_t>( y ) * static_cast<size_t>( image.width ) + static_cast<size_t>( x );
                drawn.push_back( at );
                if ( index < firstOpaque || index >= paletteSize )
                    continue;
                image.color[at] = palette[index];
                image.alpha[at] = 15;
            }
            total += static_cast<size_t>( row.end - row.begin );
        }

        if ( type == 4 ) {
            // 4-bit alpha per stored pixel, low nibble first; then an unknown trailing block.
            const uint8_t * nibbles = in.take( ( total + 1 ) / 2 );
            for ( size_t i = 0; i < total; ++i ) {
                const uint8_t a = ( i & 1 ) ? ( nibbles[i / 2] >> 4 ) : ( nibbles[i / 2] & 0x0F );
                if ( image.alpha[drawn[i]] != 0 )
                    image.alpha[drawn[i]] = a;
            }
            if ( firstOpaque > 0 )
                in.take( ( total + 131 ) / 128 );
        }
        else if ( type != 0 && type != 1 ) {
            throw std::runtime_error( "unknown image type " + std::to_string( type ) );
        }
        return image;
    }

    bool startsWithNoCase( const std::string & text, const char * prefix )
    {
        for ( size_t i = 0; prefix[i] != '\0'; ++i ) {
            if ( i >= text.size() || std::tolower( static_cast<unsigned char>( text[i] ) ) != std::tolower( static_cast<unsigned char>( prefix[i] ) ) )
                return false;
        }
        return true;
    }

    void buildFrameTableImpl( AdvObject::Model & model )
    {
        struct Parsed
        {
            int32_t kind{ -1 }; // 0 frame, 1 shadow
            std::vector<int32_t> frames; // zero-based
        };
        std::vector<Parsed> parsed( model.images.size() );
        int32_t count = 0;
        for ( size_t i = 0; i < model.images.size(); ++i ) {
            const std::string & name = model.images[i].name;
            size_t at = 0;
            if ( startsWithNoCase( name, "frame " ) ) {
                parsed[i].kind = 0;
                at = 6;
            }
            else if ( startsWithNoCase( name, "shadow " ) ) {
                parsed[i].kind = 1;
                at = 7;
            }
            else {
                continue;
            }
            while ( at < name.size() ) {
                while ( at < name.size() && std::isspace( static_cast<unsigned char>( name[at] ) ) )
                    ++at;
                const size_t begin = at;
                while ( at < name.size() && !std::isspace( static_cast<unsigned char>( name[at] ) ) )
                    ++at;
                if ( at > begin ) {
                    const int32_t number = std::atoi( name.substr( begin, at - begin ).c_str() );
                    if ( number > 0 ) {
                        parsed[i].frames.push_back( number - 1 );
                        count = std::max( count, number );
                    }
                }
            }
            if ( parsed[i].frames.empty() )
                parsed[i].kind = -1; // the game ignores a name with no frame number
        }

        model.frameImages.assign( static_cast<size_t>( count ), -1 );
        model.shadowImages.assign( static_cast<size_t>( count ), -1 );
        for ( size_t i = 0; i < model.images.size(); ++i ) {
            if ( parsed[i].kind < 0 ) {
                if ( startsWithNoCase( model.images[i].name, "base_shadow" ) )
                    model.baseShadow = static_cast<int32_t>( i );
                if ( startsWithNoCase( model.images[i].name, "base_frame" ) )
                    model.baseFrame = static_cast<int32_t>( i );
                continue;
            }
            std::vector<int32_t> & slots = parsed[i].kind == 0 ? model.frameImages : model.shadowImages;
            for ( const int32_t frame : parsed[i].frames ) {
                if ( slots[static_cast<size_t>( frame )] != -1 )
                    throw std::runtime_error( "animation frame assigned twice" ); // the game rejects the model too
                slots[static_cast<size_t>( frame )] = static_cast<int32_t>( i );
            }
        }
    }
}

namespace AdvObject
{
    // FUN_007492B0 / FUN_00748FC0: "frame " / "shadow " names list the (1-based) animation frames
    // the image is used in; base_frame / base_shadow are drawn under every frame. Actors use the
    // same naming, so adv_actor_model.cpp builds its models with this too.
    void buildFrameTable( Model & model )
    {
        buildFrameTableImpl( model );
    }

    void buildColumns( Model & model )
    {
        // Horizontal extent of what is drawn - frames and the base frame, not shadows. Measured:
        // ceil(right / 32) - floor(left / 32) equals the heightOffsets count on all 2,569
        // resources that have one (ADVENTURE_MAP.md 43m).
        const auto floorDiv = []( const int32_t a ) { return a >= 0 ? a / 32 : -( ( -a + 31 ) / 32 ); };
        int32_t left = std::numeric_limits<int32_t>::max(), right = std::numeric_limits<int32_t>::min();
        const auto extend = [&]( const int32_t index ) {
            const Image * image = model.image( index );
            if ( image == nullptr )
                return;
            left = std::min( left, model.offsetX + image->left );
            right = std::max( right, model.offsetX + image->left + image->width );
        };
        extend( model.baseFrame );
        for ( const int32_t index : model.frameImages )
            extend( index );
        model.columnDepth.clear();
        if ( left >= right ) {
            model.columnFirst = 0;
            return;
        }
        model.columnFirst = floorDiv( left );
        const int32_t count = -floorDiv( -right ) - model.columnFirst;
        if ( static_cast<int32_t>( model.heightOffsets.size() ) == count ) {
            for ( const int16_t offset : model.heightOffsets )
                model.columnDepth.push_back( -offset );
            return;
        }
        // No list: the front edge of the footprint in each column, + 1. Footprint cell (dx, dy)
        // covers columns dy - dx - 1 and dy - dx; columns beyond the footprint take the nearest
        // footprint column's value.
        const int32_t h = std::max<int32_t>( 1, model.footprintHeight ), w = std::max<int32_t>( 1, model.footprintWidth );
        for ( int32_t k = 0; k < count; ++k ) {
            const int32_t column = std::clamp( model.columnFirst + k, -h, w - 1 );
            int32_t front = 0;
            for ( int32_t dx = 0; dx < h; ++dx )
                for ( int32_t dy = 0; dy < w; ++dy )
                    if ( column == dy - dx - 1 || column == dy - dx )
                        front = std::max( front, dx + dy );
            model.columnDepth.push_back( front + 1 );
        }
    }

    int32_t Model::frameAt( const uint32_t timeMs, const uint32_t timeOffset ) const
    {
        const int32_t frames = frameCount();
        if ( frames <= 1 )
            return 0;
        const uint32_t scaled = ( timeOffset + timeMs ) * static_cast<uint32_t>( animationSpeed ); // 32-bit, wraps like the game
        return static_cast<int32_t>( ( scaled / 1000u ) % static_cast<uint32_t>( frames ) );
    }

    uint32_t Model::cycleLength() const
    {
        if ( animationSpeed == 0 || frameCount() <= 0 )
            return 1;
        return ( 1000u / animationSpeed ) * static_cast<uint32_t>( frameCount() );
    }

    const Image * Model::find( const std::string & prefix ) const
    {
        for ( const Image & image : images )
            if ( image.name.rfind( prefix, 0 ) == 0 && !image.empty() )
                return &image;
        return nullptr;
    }

    bool parse( const std::vector<uint8_t> & data, Model & model, std::string & error )
    {
        return parseWithMaskLength( data, model, error, -1 );
    }

    bool parseWithMaskLength( const std::vector<uint8_t> & data, Model & model, std::string & error, const int32_t forcedMaskLength )
    {
        try {
            Reader in( data );
            model = Model{};
            model.format = in.s16();
            model.animationSpeed = in.u8();
            model.unknown2 = in.s16();
            model.footprintHeight = in.s16();
            model.footprintWidth = in.s16();
            const int32_t masks = forcedMaskLength >= 0 ? forcedMaskLength : maskLength( model.format, model.footprintHeight, model.footprintWidth );
            if ( masks < 0 )
                throw std::runtime_error( "no mask length known for this footprint" );
            {
                const uint8_t * block = in.take( static_cast<size_t>( masks ) );
                model.masks.assign( block, block + masks );
            }

            in.s16();
            model.majorType = in.string16();
            in.s16();
            model.minorType = in.string16();
            in.s16();
            model.subType = in.string16();
            if ( model.format > 3 )
                model.deep = in.u8(); // "deep"
            if ( model.format > 4 && in.u8() == 1 ) {
                model.hasFlag = true;
                model.flagX = in.s32();
                model.flagY = in.s32();
            }
            model.isBackground = in.u8() != 0;
            const int16_t elevationsFormat = in.s16();
            if ( elevationsFormat == 1 || elevationsFormat == 2 ) {
                in.s16();
                if ( in.s16() == 3 ) {
                    in.s16();
                    in.s16();
                    in.s16();
                }
            }

            const int16_t imageCount = in.s16();
            for ( int16_t i = 0; i < imageCount; ++i )
                model.images.push_back( readImage( in ) );
            buildFrameTableImpl( model );

            model.offsetX = in.s32();
            model.offsetY = in.s32();
            {
                bool first = true;
                for ( const Image & image : model.images ) {
                    if ( image.empty() )
                        continue;
                    const int32_t l = model.offsetX + image.left, t = model.offsetY + image.top;
                    const int32_t r = l + image.width, b = t + image.height;
                    model.boundsLeft = first ? l : std::min( model.boundsLeft, l );
                    model.boundsTop = first ? t : std::min( model.boundsTop, t );
                    model.boundsRight = first ? r : std::max( model.boundsRight, r );
                    model.boundsBottom = first ? b : std::max( model.boundsBottom, b );
                    first = false;
                }
            }
            if ( model.format == 3 )
                in.s16();
            if ( !model.isBackground ) {
                const int32_t count = in.s32();
                for ( int32_t i = 0; i < count; ++i )
                    model.heightOffsets.push_back( in.s16() );
            }
            if ( !in.atEnd() )
                throw std::runtime_error( "trailing bytes" );
            buildColumns( model );
            return true;
        }
        catch ( const std::exception & ex ) {
            error = ex.what();
            return false;
        }
    }

    // File scope rather than a function static so clearCache() can release it.
    static std::map<std::string, std::unique_ptr<Model>> modelCache;

    void clearCache()
    {
        modelCache.clear();
    }

    const Model * model( const std::string & resourceName )
    {
        const auto found = modelCache.find( resourceName );
        if ( found != modelCache.end() )
            return found->second.get();

        std::unique_ptr<Model> loaded;
        const std::vector<uint8_t> data = Assets::getRawResource( resourceName );
        if ( !data.empty() ) {
            auto candidate = std::make_unique<Model>();
            std::string error;
            if ( parse( data, *candidate, error ) )
                loaded = std::move( candidate );
        }
        const Model * result = loaded.get();
        modelCache.emplace( resourceName, std::move( loaded ) );
        return result;
    }

    std::string resourceName( const std::string & objectName )
    {
        return "adv_object." + StringLower( objectName ) + ".h4d";
    }

    bool readCombatHeader( const uint8_t * data, const size_t size, size_t & pos, CombatHeader & header )
    {
        // FUN_00606AA0. Versions above 2 are refused, as the game does.
        const auto u8 = [&]( uint8_t & value ) {
            if ( pos + 1 > size )
                return false;
            value = data[pos++];
            return true;
        };
        const auto s16 = [&]( int32_t & value ) {
            if ( pos + 2 > size )
                return false;
            value = static_cast<int16_t>( data[pos] | ( data[pos + 1] << 8 ) );
            pos += 2;
            return true;
        };
        header = CombatHeader{};
        uint8_t a = 0, b = 0, c = 0, d = 0;
        if ( !s16( header.version ) || header.version < 0 || header.version > 2 )
            return false;
        if ( header.version < 2 ) {
            if ( !u8( a ) )
                return false;
            header.width = header.height = a;
        }
        else {
            if ( !u8( a ) || !u8( b ) )
                return false;
            header.width = a;
            header.height = b;
        }
        if ( !u8( a ) || !u8( b ) || !u8( c ) )
            return false;
        header.unknown08 = a;
        header.fps = b;
        header.flat = c != 0;
        if ( header.version >= 1 ) {
            if ( !u8( a ) || !u8( b ) || !u8( c ) || !u8( d ) || !u8( header.unknown[3] ) )
                return false;
            header.blocking = a != 0;
            header.unknown[0] = b;
            header.unknown[1] = c;
            header.unknown[2] = d;
            int32_t length = 0;
            if ( !s16( header.type ) || !s16( length ) || length < 0 || pos + static_cast<size_t>( length ) > size )
                return false;
            if ( header.type < 0 || header.type > 37 )
                header.type = 37;
            header.typeName.assign( reinterpret_cast<const char *>( data + pos ), static_cast<size_t>( length ) );
            pos += static_cast<size_t>( length );
        }
        return true;
    }

    bool parseCombat( const std::vector<uint8_t> & data, CombatHeader & header, Model & model, std::string & error )
    {
        try {
            size_t pos = 0;
            if ( !readCombatHeader( data.data(), data.size(), pos, header ) )
                throw std::runtime_error( "bad combat object header" );
            Reader in( data );
            in.take( pos );
            model = Model{};
            model.footprintHeight = static_cast<int16_t>( header.width );
            model.footprintWidth = static_cast<int16_t>( header.height );
            model.animationSpeed = static_cast<uint8_t>( header.fps );
            if ( in.s16() == 3 ) {
                const int16_t count = in.s16();
                for ( int16_t i = 0; i < count; ++i )
                    in.s32();
            }
            const int16_t imageCount = in.s16();
            for ( int16_t i = 0; i < imageCount; ++i )
                model.images.push_back( readImage( in ) );
            buildFrameTableImpl( model );
            model.offsetX = in.s32();
            model.offsetY = in.s32();
            if ( !in.atEnd() )
                throw std::runtime_error( "trailing bytes" );
            return true;
        }
        catch ( const std::exception & ex ) {
            error = ex.what();
            return false;
        }
    }
}
