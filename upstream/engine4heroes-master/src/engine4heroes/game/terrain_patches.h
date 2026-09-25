#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

// Port of the independently runtime-validated terrain_patch_reference.py.
// Coordinates here are ZERO based, unlike H4Map::TileGrid's map coordinates.
namespace TerrainPatches
{
    struct Block
    {
        int x{}, y{}, level{}, priority{};
        std::array<std::array<uint32_t, 2>, 19> picks{};
        std::array<uint32_t, 3> roads{};
        int offset{};
        std::array<std::vector<int>, 16> layers;
    };

    class Grid
    {
    public:
        void build( uint32_t seed, const std::vector<std::pair<int, int>> & spans, int levels )
        {
            _spans = spans;
            _levels = levels;
            _starts.clear();
            _blocks.clear();
            _stride = 0;
            for ( const auto & span : spans ) {
                if ( span.first < 0 || span.second < span.first )
                    throw std::invalid_argument( "Invalid terrain patch span" );
                _starts.push_back( _stride - span.first );
                _stride += span.second - span.first;
            }
            if ( levels < 1 || levels > 2 )
                throw std::invalid_argument( "Invalid terrain patch levels" );
            std::vector<int> priorities( static_cast<size_t>( _stride ) * levels );
            for ( size_t i = 0; i < priorities.size(); ++i )
                priorities[i] = static_cast<int>( i );
            const auto draw = [&seed]() { seed = seed * 214013u + 2531011u; return ( seed >> 16 ) & 0x7fffu; };
            for ( size_t i = 1; i < priorities.size(); ++i )
                std::swap( priorities[i], priorities[draw() % i] ); // NOT i+1!
            for ( int z = 0; z < levels; ++z ) {
                for ( int x = 0; x < static_cast<int>( spans.size() ); ++x ) {
                    for ( int y = spans[x].first; y < spans[x].second; ++y ) {
                        Block b;
                        b.x = x; b.y = y; b.level = z;
                        b.priority = priorities[_blocks.size()];
                        for ( int t = 0; t < 19; ++t ) {
                            const uint32_t slots = ( t >= 12 && t <= 14 ) ? 1u : 2u;
                            for ( int v = 0; v < ( t < 9 ? 2 : 1 ); ++v )
                                b.picks[t][v] = draw() % slots;
                        }
                        for ( auto & road : b.roads ) road = draw() % 2;
                        draw(); // composed two-step LCG: first output discarded
                        b.offset = static_cast<int>( draw() % 3 );
                        _blocks.push_back( std::move( b ) );
                    }
                }
            }
            struct Candidate { int index; bool full; };
            for ( int i = 0; i < static_cast<int>( _blocks.size() ); ++i ) {
                Block & b = _blocks[i];
                for ( int sy = 0; sy < 4; ++sy ) {
                    for ( int sx = 0; sx < 4; ++sx ) {
                        std::vector<Candidate> candidates{ { i, true } };
                        for ( int dx = -1; dx <= 1; ++dx ) {
                            for ( int dy = -1; dy <= 1; ++dy ) {
                                if ( dx == 0 && dy == 0 ) continue;
                                const int j = index( b.x + dx, b.y + dy, b.level );
                                if ( j < 0 || _blocks[j].priority <= b.priority ) continue;
                                const int offset = _blocks[j].offset;
                                const auto coverage = [offset]( int p, int d ) -> std::pair<bool, bool> {
                                    if ( d < 0 ) return { p < offset + 2, p < offset };
                                    if ( d > 0 ) return { offset <= p, offset + 2 <= p };
                                    return { true, true };
                                };
                                const auto cx = coverage( sx, dx ), cy = coverage( sy, dy );
                                if ( cx.first && cy.first ) candidates.push_back( { j, cx.second && cy.second } );
                            }
                        }
                        std::sort( candidates.begin(), candidates.end(), [this]( const Candidate & a, const Candidate & c ) {
                            return _blocks[a.index].priority > _blocks[c.index].priority;
                        } );
                        auto end = std::find_if( candidates.begin(), candidates.end(), []( const Candidate & c ) { return c.full; } ) + 1;
                        auto & layers = b.layers[sx + sy * 4];
                        while ( end != candidates.begin() ) layers.push_back( ( --end )->index );
                    }
                }
            }
        }

        int index( int x, int y, int level ) const
        {
            if ( x < 0 || x >= static_cast<int>( _spans.size() ) || level < 0 || level >= _levels
                 || y < _spans[x].first || y >= _spans[x].second ) return -1;
            return level * _stride + _starts[x] + y;
        }
        const std::vector<int> & layers( int x, int y, int level ) const
        {
            static const std::vector<int> empty;
            if ( x < 0 || y < 0 ) return empty;
            const int i = index( x / 4, y / 4, level );
            return i < 0 ? empty : _blocks[i].layers[( x & 3 ) + ( y & 3 ) * 4];
        }
        const std::vector<Block> & blocks() const { return _blocks; }
        static int frame( const Block & b, int x, int y, int terrain )
        {
            const int offset = terrain >= 12 && terrain <= 14 ? 1 : b.offset;
            return x - 4 * b.x + 4 - offset + 10 * ( y - 4 * b.y + 4 - offset );
        }
    private:
        std::vector<std::pair<int, int>> _spans;
        std::vector<int> _starts;
        std::vector<Block> _blocks;
        int _stride{}, _levels{};
    };
}
