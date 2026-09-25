#include "save_manager.h"
#include "zzlib.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>
#include <zlib.h>

namespace
{
    namespace fs = std::filesystem;
    constexpr std::array<uint8_t, 13> h4sMagic{ 'H', '4', '_', 'S', 'A', 'V', 'E', '_', 'G', 'A', 'M', 'E', 0 };
    constexpr std::array<uint8_t, 4> engineMarker{ 'E', '4', 'O', 'E' };
    constexpr uint32_t h4sVersion = 58;
    constexpr uint32_t engineSchema = 1;
    constexpr uint32_t maxScenarioSize = 4096;
    constexpr uint32_t maxPayloadSize = 256U * 1024U * 1024U;
    std::string saveDirectory;
    std::string savedGamesDirectory;

    void put32( std::vector<uint8_t> & data, const uint32_t value )
    {
        for ( uint32_t shift = 0; shift < 32; shift += 8 )
            data.push_back( static_cast<uint8_t>( value >> shift ) );
    }

    bool get32( const std::vector<uint8_t> & data, size_t & offset, uint32_t & value )
    {
        if ( offset > data.size() || data.size() - offset < 4 )
            return false;
        value = 0;
        for ( uint32_t shift = 0; shift < 32; shift += 8 )
            value |= static_cast<uint32_t>( data[offset++] ) << shift;
        return true;
    }

    std::string safeName( const std::string & name )
    {
        std::string result;
        for ( const unsigned char value : name ) {
            if ( std::isalnum( value ) || value == '-' || value == '_' || value == ' ' )
                result.push_back( static_cast<char>( value ) );
            if ( result.size() == 64 )
                break;
        }
        return result.empty() ? "save" : result;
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

    bool readBytes( const fs::path & path, std::vector<uint8_t> & bytes )
    {
        std::ifstream input( path, std::ios::binary );
        if ( !input )
            return false;
        bytes.assign( std::istreambuf_iterator<char>( input ), {} );
        return !bytes.empty();
    }

    bool atomicWrite( const fs::path & path, const std::vector<uint8_t> & bytes )
    {
        const fs::path temporary = path.string() + ".tmp";
        std::ofstream output( temporary, std::ios::binary | std::ios::trunc );
        if ( !output || !output.write( reinterpret_cast<const char *>( bytes.data() ), static_cast<std::streamsize>( bytes.size() ) ) )
            return false;
        output.close();
        std::error_code error;
        fs::remove( path, error );
        error.clear();
        fs::rename( temporary, path, error );
        if ( error ) {
            fs::remove( temporary, error );
            return false;
        }
        return true;
    }

    std::vector<uint8_t> encode( const GameSave::State & state )
    {
        if ( state.scenarioId.size() > maxScenarioSize || state.payload.size() > maxPayloadSize )
            return {};
        std::vector<uint8_t> body( h4sMagic.begin(), h4sMagic.end() );
        put32( body, h4sVersion );
        body.insert( body.end(), engineMarker.begin(), engineMarker.end() );
        put32( body, engineSchema );
        put32( body, state.turn );
        put32( body, state.activePlayer );
        put32( body, static_cast<uint32_t>( state.scenarioId.size() ) );
        put32( body, static_cast<uint32_t>( state.payload.size() ) );
        body.insert( body.end(), state.scenarioId.begin(), state.scenarioId.end() );
        body.insert( body.end(), state.payload.begin(), state.payload.end() );
        return gzip( body );
    }

    bool decode( const fs::path & path, GameSave::State & state )
    {
        std::vector<uint8_t> packed;
        if ( !readBytes( path, packed ) )
            return false;
        const std::vector<uint8_t> body = Compression::unzipGzip( packed );
        if ( body.size() < 17 || !std::equal( h4sMagic.begin(), h4sMagic.end(), body.begin() ) )
            return false;
        size_t offset = h4sMagic.size();
        uint32_t formatVersion = 0;
        if ( !get32( body, offset, formatVersion ) || formatVersion < 12 || formatVersion > h4sVersion )
            return false;

        // Original H4S object graphs are accepted and preserved as opaque bytes
        // until their remaining fields have been mapped.
        if ( body.size() < offset + engineMarker.size()
             || !std::equal( engineMarker.begin(), engineMarker.end(), body.begin() + static_cast<ptrdiff_t>( offset ) ) ) {
            state = {};
            state.scenarioId = "legacy-h4s";
            state.payload = body;
            return true;
        }

        offset += engineMarker.size();
        uint32_t schema = 0, scenarioSize = 0, payloadSize = 0;
        GameSave::State loaded;
        if ( !get32( body, offset, schema ) || !get32( body, offset, loaded.turn ) || !get32( body, offset, loaded.activePlayer )
             || !get32( body, offset, scenarioSize ) || !get32( body, offset, payloadSize ) || schema != engineSchema || scenarioSize > maxScenarioSize
             || payloadSize > maxPayloadSize || offset + scenarioSize + payloadSize != body.size() )
            return false;
        loaded.scenarioId.assign( reinterpret_cast<const char *>( body.data() + offset ), scenarioSize );
        offset += scenarioSize;
        loaded.payload.assign( body.begin() + static_cast<ptrdiff_t>( offset ), body.end() );
        state = std::move( loaded );
        return true;
    }

    bool writeState( const fs::path & path, const GameSave::State & state )
    {
        const std::vector<uint8_t> encoded = encode( state );
        return !encoded.empty() && atomicWrite( path, encoded );
    }

    fs::path findProjectRoot( fs::path executable )
    {
        std::error_code error;
        executable = fs::absolute( std::move( executable ), error ).parent_path();
        for ( fs::path current = executable; !current.empty(); current = current.parent_path() ) {
            if ( fs::is_directory( current / "upstream", error ) && fs::is_directory( current / "tools", error ) )
                return current;
            if ( current == current.root_path() )
                break;
        }
        return executable;
    }
}

namespace GameSave
{
    bool initialize( const char * programPath )
    {
        if ( !programPath || !*programPath )
            return false;
        std::error_code error;
        const fs::path folder = findProjectRoot( programPath ) / "save";
        fs::create_directories( folder, error );
        if ( error || !fs::is_directory( folder ) )
            return false;
        saveDirectory = folder.string();
        const fs::path originalGames = folder.parent_path().parent_path() / "original game files" / "games";
        if ( fs::is_directory( originalGames, error ) )
            savedGamesDirectory = originalGames.string();
        else
            savedGamesDirectory = saveDirectory;
        return true;
    }

    const std::string & directory() { return saveDirectory; }

    const std::string & loadDirectory() { return savedGamesDirectory; }

    bool saveManual( const std::string & slot, const State & state )
    {
        return !saveDirectory.empty() && writeState( fs::path( saveDirectory ) / ( safeName( slot ) + ".h4s" ), state );
    }

    bool saveTurnSnapshot( const State & state )
    {
        if ( saveDirectory.empty() || state.turn == 0 )
            return false;
        const fs::path current = fs::path( saveDirectory ) / "Autosave This Turn.h4s";
        const fs::path previous = fs::path( saveDirectory ) / "Autosave Last Turn.h4s";
        State validation;
        if ( fs::is_regular_file( current ) && decode( current, validation ) ) {
            std::vector<uint8_t> existing;
            if ( !readBytes( current, existing ) || !atomicWrite( previous, existing ) )
                return false;
        }
        return writeState( current, state );
    }

    bool loadManual( const std::string & slot, State & state )
    {
        return !saveDirectory.empty() && decode( fs::path( saveDirectory ) / ( safeName( slot ) + ".h4s" ), state );
    }

    bool loadFile( const std::string & path, State & state )
    {
        return decode( fs::path( path ), state );
    }

    bool loadLatest( State & state )
    {
        if ( saveDirectory.empty() )
            return false;
        bool found = false;
        fs::file_time_type newest{};
        std::error_code error;
        for ( const auto & entry : fs::directory_iterator( saveDirectory, error ) ) {
            if ( error || !entry.is_regular_file() || entry.path().extension() != ".h4s" )
                continue;
            State candidate;
            if ( !decode( entry.path(), candidate ) )
                continue;
            const auto time = entry.last_write_time( error );
            if ( !error && ( !found || time > newest ) ) {
                found = true;
                newest = time;
                state = std::move( candidate );
            }
            error.clear();
        }
        return found;
    }

    bool loadLastTurn( const uint32_t currentTurn, State & state )
    {
        (void)currentTurn;
        return !saveDirectory.empty() && decode( fs::path( saveDirectory ) / "Autosave Last Turn.h4s", state );
    }

    bool runSelfTest( const char * programPath )
    {
        if ( !initialize( programPath ) )
            return false;
        const std::string normalDirectory = saveDirectory;
        saveDirectory = ( fs::path( normalDirectory ) / ".self-test" ).string();
        std::error_code error;
        fs::create_directories( saveDirectory, error );
        const State first{ 1, 0, "self-test", { 1, 2, 3 } };
        const State second{ 2, 1, "self-test", { 4, 5, 6 } };
        State loaded;
        const bool success = !error && saveTurnSnapshot( first ) && saveTurnSnapshot( second ) && saveManual( "manual", second )
                             && loadManual( "manual", loaded ) && loaded.turn == 2 && loaded.payload == second.payload && loadLastTurn( 2, loaded )
                             && loaded.turn == 1 && loaded.payload == first.payload;
        fs::remove_all( saveDirectory, error );
        saveDirectory = normalDirectory;
        return success;
    }
}
