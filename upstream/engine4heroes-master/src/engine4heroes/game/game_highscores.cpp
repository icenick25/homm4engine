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

#include "game_highscores.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

#include <zlib.h>

#include "adv_actor_model.h"
#include "game_town.h"
#include "save_manager.h"
#include "zzlib.h"

namespace
{
    namespace fs = std::filesystem;

    fs::path engineFile()
    {
        return fs::path( GameSave::directory() ) / "high_scores.dat";
    }

    // The original game's Data\high_scores.dat beside the project (read only).
    fs::path originalFile()
    {
        return fs::path( GameSave::directory() ).parent_path().parent_path() / "original game files" / "Data" / "high_scores.dat";
    }

    std::vector<uint8_t> gzip( const std::vector<uint8_t> & input )
    {
        if ( input.empty() || input.size() > std::numeric_limits<uInt>::max() )
            return {};
        z_stream stream{};
        if ( deflateInit2( &stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY ) != Z_OK )
            return {};
        stream.next_in = const_cast<Bytef *>( input.data() );
        stream.avail_in = static_cast<uInt>( input.size() );
        std::vector<uint8_t> output( deflateBound( &stream, static_cast<uLong>( input.size() ) ) );
        stream.next_out = output.data();
        stream.avail_out = static_cast<uInt>( output.size() );
        const int result = deflate( &stream, Z_FINISH );
        const size_t size = stream.total_out;
        deflateEnd( &stream );
        if ( result != Z_STREAM_END )
            return {};
        output.resize( size );
        return output;
    }

    struct Reader
    {
        const std::vector<uint8_t> & bytes;
        size_t at{ 0 };
        bool ok{ true };
        uint32_t u( const size_t size )
        {
            if ( at + size > bytes.size() ) {
                ok = false;
                return 0;
            }
            uint32_t value = 0;
            for ( size_t i = 0; i < size; ++i )
                value |= static_cast<uint32_t>( bytes[at + i] ) << ( 8 * i );
            at += size;
            return value;
        }
        std::string text()
        {
            const size_t length = u( 2 );
            if ( !ok || at + length > bytes.size() ) {
                ok = false;
                return {};
            }
            std::string value( reinterpret_cast<const char *>( bytes.data() + at ), length );
            at += length;
            return value;
        }
    };

    void putU( std::vector<uint8_t> & out, const uint32_t value, const size_t size )
    {
        for ( size_t i = 0; i < size; ++i )
            out.push_back( static_cast<uint8_t>( value >> ( 8 * i ) ) );
    }

    void putText( std::vector<uint8_t> & out, const std::string & text )
    {
        const size_t length = std::min<size_t>( text.size(), 0xFFFF );
        putU( out, static_cast<uint32_t>( length ), 2 );
        out.insert( out.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>( length ) );
    }

    bool read( const fs::path & path, HighScores::Tables & tables )
    {
        std::ifstream input( path, std::ios::binary );
        if ( !input )
            return false;
        const std::vector<uint8_t> packed( ( std::istreambuf_iterator<char>( input ) ), std::istreambuf_iterator<char>() );
        const std::vector<uint8_t> bytes = Compression::unzipGzip( packed );
        Reader reader{ bytes };
        if ( reader.u( 2 ) != 0 || !reader.ok )
            return false;
        HighScores::Tables loaded;
        for ( std::array<HighScores::Entry, 10> * table : { &loaded.standard, &loaded.campaign } )
            for ( HighScores::Entry & entry : *table ) {
                const int32_t rank = static_cast<int32_t>( reader.u( 4 ) );
                entry.rank = rank < -1 || rank > 0x49 ? -1 : rank;
                entry.days = reader.text();
                entry.score = reader.text();
                entry.playerName = reader.text();
                entry.mapName = reader.text();
            }
        if ( !reader.ok )
            return false;
        tables = loaded;
        return true;
    }
}

namespace HighScores
{
    int32_t rankCreature( const int32_t total, const int32_t expansion )
    {
        std::vector<int32_t> creatures;
        for ( int32_t id = 0; id < 0x4A; ++id )
            if ( Game::Town::creatureInfoById( id ) != nullptr && AdvActor::creatureExpansion( id ) <= expansion )
                creatures.push_back( id );
        std::stable_sort( creatures.begin(), creatures.end(), []( const int32_t a, const int32_t b ) {
            const int32_t ea = Game::Town::creatureInfoById( a )->experience, eb = Game::Town::creatureInfoById( b )->experience;
            return ea != eb ? ea < eb : a < b;
        } );
        if ( creatures.empty() )
            return -1;
        const uint32_t index = static_cast<uint32_t>( ( static_cast<int64_t>( creatures.size() ) - 1 ) * std::max( 0, total ) + 500 ) / 1000u;
        return creatures[std::min<size_t>( index, creatures.size() - 1 )];
    }

    Tables defaults()
    {
        static constexpr std::array<int32_t, 10> days{ 15, 22, 21, 37, 41, 29, 51, 44, 38, 55 }; // 0x00A6F810
        static constexpr std::array<int32_t, 10> scores{ 294, 278, 249, 228, 215, 186, 177, 156, 130, 118 }; // 0x00A6F838
        Tables tables;
        for ( size_t i = 0; i < 10; ++i ) {
            const std::string n = std::to_string( i + 1 );
            for ( const bool campaign : { false, true } ) {
                Entry & entry = campaign ? tables.campaign[i] : tables.standard[i];
                entry.days = std::to_string( days[i] );
                entry.score = std::to_string( scores[i] );
                entry.rank = rankCreature( scores[i] );
                entry.playerName = Game::Town::stringsText( ( campaign ? "player_name_campaign_" : "player_name_" ) + n + ".high_score" );
                entry.mapName = Game::Town::stringsText( "map_name_" + n + ".high_score" );
            }
        }
        return tables;
    }

    Tables load()
    {
        Tables tables;
        if ( read( engineFile(), tables ) || read( originalFile(), tables ) )
            return tables;
        return defaults();
    }

    bool save( const Tables & tables )
    {
        std::vector<uint8_t> bytes;
        putU( bytes, 0, 2 );
        for ( const std::array<Entry, 10> * table : { &tables.standard, &tables.campaign } )
            for ( const Entry & entry : *table ) {
                putU( bytes, static_cast<uint32_t>( entry.rank ), 4 );
                putText( bytes, entry.days );
                putText( bytes, entry.score );
                putText( bytes, entry.playerName );
                putText( bytes, entry.mapName );
            }
        const std::vector<uint8_t> packed = gzip( bytes );
        if ( packed.empty() )
            return false;
        std::ofstream output( engineFile(), std::ios::binary | std::ios::trunc );
        output.write( reinterpret_cast<const char *>( packed.data() ), static_cast<std::streamsize>( packed.size() ) );
        return static_cast<bool>( output );
    }

    int32_t insert( Tables & tables, const bool campaign, const int32_t days, const int32_t score, const std::string & playerName, const std::string & mapName,
                    const int32_t rank )
    {
        std::array<Entry, 10> & table = campaign ? tables.campaign : tables.standard;
        for ( Entry & entry : tables.standard )
            entry.fresh = false;
        for ( Entry & entry : tables.campaign )
            entry.fresh = false;
        size_t place = 0;
        while ( place < table.size() && std::atoi( table[place].score.c_str() ) >= score )
            ++place;
        if ( place >= table.size() )
            return -1;
        for ( size_t i = table.size() - 1; i > place; --i )
            table[i] = table[i - 1];
        Entry & entry = table[place];
        entry.days = std::to_string( days );
        entry.score = std::to_string( score );
        entry.playerName = playerName;
        entry.mapName = mapName;
        entry.rank = rank < -1 || rank > 0x49 ? -1 : rank;
        entry.fresh = true;
        return static_cast<int32_t>( place );
    }
}
