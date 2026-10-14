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

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Adventure-map object models: the "adv_object.*.h4d" resources (layout in
// ADVENTURE_MAP.md 39d, verified to exact EOF on every wall piece).
namespace AdvObject
{
    // One sprite of a model, decoded to RGB565 with a 4-bit alpha per pixel (0 = not drawn).
    struct Image
    {
        std::string name; // "frame 001", "shadow 001", ...
        int32_t left{ 0 };
        int32_t top{ 0 };
        int32_t width{ 0 };
        int32_t height{ 0 };
        std::vector<uint16_t> color;
        std::vector<uint8_t> alpha;

        bool empty() const
        {
            return width <= 0 || height <= 0;
        }
    };

    struct Model
    {
        int16_t format{ 0 };
        uint8_t animationSpeed{ 0 }; // header byte 2: animation frames per second (FUN_00412C70, ADVENTURE_MAP.md 40a)
        int16_t unknown2{ 0 };
        int16_t footprintHeight{ 1 };
        int16_t footprintWidth{ 1 };
        // The mask block after the footprint size, kept whole (ADVENTURE_MAP.md 39h/43j).
        std::vector<uint8_t> masks;

        // Whether footprint cell (dx along x/row, dy along y/col, from the anchor = the top cell)
        // stops movement. The mask block opens with a bitmap of ceil(h*w/8) bytes, column-major:
        // bit dx + dy*h, SET = BLOCKED (every path_arrow/event_trigger is all clear, every town,
        // mine and tree all set; ADVENTURE_MAP.md 43j).
        bool blocksCell( const int32_t dx, const int32_t dy ) const
        {
            if ( dx < 0 || dy < 0 || dx >= footprintHeight || dy >= footprintWidth )
                return false;
            const int32_t bit = dx + dy * footprintHeight;
            const size_t byte = static_cast<size_t>( bit / 8 );
            return byte < masks.size() && ( ( masks[byte] >> ( bit % 8 ) ) & 1 ) != 0;
        }
        // Where the object can be entered (visited): a step across one of its trigger edges into
        // the footprint. After the bitmap come two edge masks (H4RExplorer's "interactivity"):
        // "column" edges, (w+1)*h bits, bit j + i*h = the edge between cells (j, i-1) and (j, i);
        // then "row" edges, (h+1)*w bits, bit l*w + k = the edge between cells (l-1, k) and (l, k).
        // heroes4.exe counts them into tile bytes +0x1A / +0x1F and FUN_004D7300 accepts a step
        // into the object only across such an edge (ADVENTURE_MAP.md 43v). A town sets two edges
        // in front of its gate. Only the edges on the footprint's rim are entrances; each is
        // returned as the outside cell and the footprint cell it leads into (dx along x/row, dy
        // along y/col, from the anchor).
        struct Entrance
        {
            int32_t outsideDx;
            int32_t outsideDy;
            int32_t insideDx;
            int32_t insideDy;
        };
        std::vector<Entrance> entrances() const
        {
            std::vector<Entrance> result;
            const int32_t h = footprintHeight, w = footprintWidth;
            const auto bit = [this]( const size_t offset, const int32_t index ) {
                const size_t byte = offset + static_cast<size_t>( index / 8 );
                return byte < masks.size() && ( ( masks[byte] >> ( index % 8 ) ) & 1 ) != 0;
            };
            const size_t columnOffset = static_cast<size_t>( ( h * w + 7 ) / 8 );
            const size_t rowOffset = columnOffset + static_cast<size_t>( ( ( w + 1 ) * h + 7 ) / 8 );
            for ( int32_t j = 0; j < h; ++j ) {
                if ( bit( columnOffset, j ) )
                    result.push_back( { j, -1, j, 0 } );
                if ( bit( columnOffset, j + w * h ) )
                    result.push_back( { j, w, j, w - 1 } );
            }
            for ( int32_t k = 0; k < w; ++k ) {
                if ( bit( rowOffset, k ) )
                    result.push_back( { -1, k, 0, k } );
                if ( bit( rowOffset, h * w + k ) )
                    result.push_back( { h, k, h - 1, k } );
            }
            return result;
        }
        // Format 6 goes on after the trigger edges (heroes4.exe FUN_0044CEA0, ADVENTURE_MAP.md 57):
        // the per-plane edges - "column" 2*(w+1)*h bits, bit (x + y*h)*2 + flag = the edge between
        // (x, y-1) and (x, y) (model +0x2C, vtable +0x1C); "row" 2*(h+1)*w bits, bit (y + x*w)*2 +
        // flag = the edge between (x-1, y) and (x, y) (+0x58, vtable +0x24); flag 1 is the ground
        // plane, 0 the bridge deck - then (h+1)*(w+1) corner heights, byte y + x*(w+1) (+0x80,
        // vtable +0x0C): a bridge's deck height in pixels at each corner.
        size_t planeEdgeOffset() const
        {
            const int32_t h = footprintHeight, w = footprintWidth;
            return static_cast<size_t>( ( h * w + 7 ) / 8 + ( ( w + 1 ) * h + 7 ) / 8 + ( ( h + 1 ) * w + 7 ) / 8 );
        }
        bool planeEdge( const bool column, const int32_t x, const int32_t y, const int32_t flag ) const
        {
            const int32_t h = footprintHeight, w = footprintWidth;
            size_t offset = planeEdgeOffset();
            int32_t index = 0;
            if ( column ) {
                if ( x < 0 || x >= h || y < 0 || y > w )
                    return false;
                index = ( x + y * h ) * 2 + flag;
            }
            else {
                if ( x < 0 || x > h || y < 0 || y >= w )
                    return false;
                offset += static_cast<size_t>( ( 2 * ( w + 1 ) * h + 7 ) / 8 );
                index = ( y + x * w ) * 2 + flag;
            }
            const size_t byte = offset + static_cast<size_t>( index / 8 );
            return byte < masks.size() && ( ( masks[byte] >> ( index % 8 ) ) & 1 ) != 0;
        }
        int32_t cornerHeight( const int32_t x, const int32_t y ) const
        {
            const int32_t h = footprintHeight, w = footprintWidth;
            if ( x < 0 || x > h || y < 0 || y > w )
                return 0;
            const size_t byte = planeEdgeOffset() + static_cast<size_t>( ( 2 * ( w + 1 ) * h + 7 ) / 8 + ( 2 * ( h + 1 ) * w + 7 ) / 8 )
                                + static_cast<size_t>( y + x * ( w + 1 ) );
            return byte < masks.size() ? masks[byte] : 0;
        }
        std::string majorType;
        std::string minorType;
        std::string subType;
        // Where an owner's flag flies (heroes4.exe's type record +0x24 / +0x14 / +0x18,
        // ADVENTURE_MAP.md 44): in the same pixel space as the images' left / top.
        bool hasFlag{ false };
        int32_t flagX{ 0 };
        int32_t flagY{ 0 };
        bool isBackground{ false };
        uint8_t deep{ 0 }; // header byte after the type strings (format > 3); meaning not traced
        std::vector<Image> images;
        // Added to an image's own left/top to place it relative to the object's origin: the TOP
        // vertex of its tile (every wall piece then stands on that tile's diamond, base at y ~32).
        int32_t offsetX{ 0 };
        int32_t offsetY{ 0 };
        std::vector<int16_t> heightOffsets;

        // Per-screen-column draw depth (ADVENTURE_MAP.md 43m). The drawn images are cut into 32 px
        // columns on the grid of the anchor's top vertex; column k spans x = 32*(columnFirst+k)
        // .. +32 relative to it. columnDepth[k] is how many diagonals in front of the anchor that
        // slice sorts: the file's -heightOffsets[k] (whose count is exactly the column count),
        // or, with no list (actors, background objects), the footprint's front diagonal in that
        // column + 1 - the value the file itself holds for 1,977 of 2,569 objects.
        int32_t columnFirst{ 0 };
        std::vector<int32_t> columnDepth;

        // Animation (ADVENTURE_MAP.md 40a, FUN_007492B0): per frame, the index into
        // `images` of its frame / shadow image (-1 = nothing), and the static base images drawn
        // under every frame.
        std::vector<int32_t> frameImages;
        std::vector<int32_t> shadowImages;
        int32_t baseFrame{ -1 };
        int32_t baseShadow{ -1 };

        // Union of every image rectangle relative to the object origin (offset included), for culling.
        int32_t boundsLeft{ 0 };
        int32_t boundsTop{ 0 };
        int32_t boundsRight{ 0 };
        int32_t boundsBottom{ 0 };

        int32_t frameCount() const
        {
            return static_cast<int32_t>( frameImages.size() );
        }

        // The animation frame shown at `timeMs` for an object whose phase is `timeOffset`:
        // (uint32)((timeOffset + time) * speed) / 1000 % frameCount, as the game computes it.
        int32_t frameAt( uint32_t timeMs, uint32_t timeOffset ) const;

        // Length of one full cycle in ms as the game sizes the random phase: (1000 / speed) * frames.
        uint32_t cycleLength() const;

        const Image * image( const int32_t index ) const
        {
            return index >= 0 && index < static_cast<int32_t>( images.size() ) && !images[static_cast<size_t>( index )].empty()
                       ? &images[static_cast<size_t>( index )]
                       : nullptr;
        }

        // First image whose name starts with `prefix`, or nullptr.
        const Image * find( const std::string & prefix ) const;
    };

    // Parses a whole decompressed resource. Returns false (with a reason) unless it ends exactly at EOF.
    bool parse( const std::vector<uint8_t> & data, Model & model, std::string & error );

    // Rebuilds a model's animation tables from its images' names ("frame 001 007", "shadow 002",
    // "base_frame"). Exposed because adventure ACTORS name their images the same way.
    void buildFrameTable( Model & model );

    // Fills columnFirst/columnDepth from the drawn (non-shadow) images, offsetX, the footprint and
    // heightOffsets. Call once the images and offsets are final.
    void buildColumns( Model & model );

    // Diagnostic: the same, with the mask block length forced (-1 = the normal table).
    bool parseWithMaskLength( const std::vector<uint8_t> & data, Model & model, std::string & error, int32_t forcedMaskLength );

    // Cached by resource name ("adv_object.internal.walls.cavern.07d.h4d"); nullptr if the resource
    // is missing or does not parse.
    const Model * model( const std::string & resourceName );

    // Frees every model model() loaded; every pointer it returned dangles afterwards. Only for
    // when the adventure map is left (Game::showAdventureMap).
    void clearCache();

    // The resource of a placed object's saved name: "adv_object." + lower-cased name + ".h4d".
    std::string resourceName( const std::string & objectName );

    // The header of a battlefield object ("combat_object.*.h4d", COMBAT.md 9b), as heroes4.exe's
    // FUN_00606AA0 reads it; the same records fill combat_header_table_cache.
    struct CombatHeader
    {
        int32_t version{ 0 };
        int32_t width{ 1 }; // +0x20: footprint rows, and the object's size on the combat grid
        int32_t height{ 1 }; // +0x24: footprint columns
        int32_t unknown08{ 0 }; // +0x08: trees 60-90, cracks 0 - a height?
        int32_t fps{ 0 }; // +0x0C
        bool flat{ false }; // +0x1C: walked over (FUN_00877440)
        bool blocking{ false }; // +0x04 (FUN_00877400)
        std::array<uint8_t, 4> unknown{}; // +0x05, +0x06, +0x07, +0x10
        int32_t type{ 37 }; // +0x18, the obstacle type (37 "special" when the file has none)
        std::string typeName; // overrides the type when it names another one
    };

    // Reads one header at data[pos], moving pos past it; false when the data runs out.
    bool readCombatHeader( const uint8_t * data, size_t size, size_t & pos, CombatHeader & header );

    // A whole combat object: the header, `u16 mode` (3: `u16 count` and that many s32), the images
    // as an adventure object's and the draw offset - the images' left / top plus the offset place
    // them around the top corner of the object's anchor cell. Fails unless it ends at EOF.
    bool parseCombat( const std::vector<uint8_t> & data, CombatHeader & header, Model & model, std::string & error );
}
