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

#include "terrain_raster.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace
{
    // RGB565 channel masks. Everything below is derived from these with the game's own formulas
    // rather than hard-coded, so each constant's provenance stays visible.
    constexpr uint32_t redMask = 0xF800;
    constexpr uint32_t greenMask = 0x07E0;
    constexpr uint32_t blueMask = 0x001F;

    // FUN_0063BE00: masks of the bits that survive a right shift by 1..4 without borrowing into
    // the channel below (each channel's own top bit is excluded, repeatedly).
    constexpr uint32_t shiftSafe1 = ( ( redMask * 2 ) & redMask ) + ( ( greenMask * 2 ) & greenMask ) + ( ( blueMask * 2 ) & blueMask ); // DAT_00AAF0E0
    constexpr uint32_t shiftSafe2 = ( shiftSafe1 * 2 ) & shiftSafe1; // DAT_00AAF0E4
    constexpr uint32_t shiftSafe3 = ( shiftSafe1 * 4 ) & shiftSafe2; // DAT_00AAF0E8
    constexpr uint32_t shiftSafe4 = ( shiftSafe1 * 8 ) & shiftSafe3; // DAT_00AAF0EC
    constexpr uint32_t half = shiftSafe1 >> 1;
    constexpr uint32_t quarter = shiftSafe2 >> 2;
    constexpr uint32_t eighth = shiftSafe3 >> 3;
    constexpr uint32_t sixteenth = shiftSafe4 >> 4;

    // FUN_007073D0 / FUN_00707480: brightening saturation.
    constexpr uint32_t blueOverflow = ~blueMask & ( blueMask * 2 ); // DAT_00ABA610
    constexpr uint32_t greenOverflow = ~greenMask & ( greenMask * 2 ); // DAT_00ABA608
    constexpr uint32_t redOverflow = ~redMask & ( redMask * 2 ); // DAT_00ABA600
    constexpr uint32_t anyOverflow = redOverflow | greenOverflow | blueOverflow; // DAT_00ABA5F8
    constexpr uint32_t channelLowBits = ( ~( redMask * 2 ) & redMask ) | ( ~( greenMask * 2 ) & greenMask ) | ( ~( blueMask * 2 ) & blueMask ); // DAT_00ABA5F4
    constexpr uint32_t withoutLowBits = ~channelLowBits; // DAT_00ABA5F0

    // FUN_0063BE00: the two interleaved alpha groups and their x16 headroom copies.
    constexpr uint32_t alphaGroupRedBlue = redMask | blueMask; // DAT_00AAF0DC
    constexpr uint32_t alphaGroupGreen = greenMask; // DAT_00AAF104
    constexpr uint32_t alphaGroupRedBlueX16 = ( redMask << 4 ) | ( blueMask << 4 ); // DAT_00AAF0D8
    constexpr uint32_t alphaGroupGreenX16 = greenMask << 4; // DAT_00AAF0F4

    static_assert( shiftSafe1 == 0xF7DE && shiftSafe2 == 0xE79C && shiftSafe3 == 0xC718 && shiftSafe4 == 0x8610, "RGB565 shift-safe masks" );
    static_assert( half == 0x7BEF && quarter == 0x39E7 && eighth == 0x18E3 && sixteenth == 0x0861, "RGB565 fractional masks" );
    static_assert( anyOverflow == 0x10820 && channelLowBits == 0x0821, "RGB565 saturation masks" );

    // DAT_009977D0: per-column byte offsets into a transition entry's mask blob. Entries 0..63 are
    // for kind 1 (1 bit per source pixel: ceil(columnHeight/8) bytes each), 64..127 for kind 4
    // (4 bits per source pixel: ceil(columnHeight/2) bytes each). Read verbatim from heroes4.exe.
    constexpr std::array<uint16_t, 64> stencilColumnOffsets{ 0,   1,   2,   3,   4,   5,   6,   7,   8,   10,  12,  14,  16,  18,  20,  22,
                                                             24,  27,  30,  33,  36,  39,  42,  45,  48,  52,  56,  60,  64,  68,  72,  76,
                                                             80,  84,  88,  92,  96,  100, 104, 108, 112, 115, 118, 121, 124, 127, 130, 133,
                                                             136, 138, 140, 142, 144, 146, 148, 150, 152, 153, 154, 155, 156, 157, 158, 159 };
    constexpr std::array<uint16_t, 64> alphaColumnOffsets{ 0,   1,   2,   4,   6,   9,   12,  16,  20,  25,  30,  36,  42,  49,  56,  64,
                                                           72,  81,  90,  100, 110, 121, 132, 144, 156, 169, 182, 196, 210, 225, 240, 256,
                                                           272, 288, 304, 319, 334, 348, 362, 375, 388, 400, 412, 423, 434, 444, 454, 463,
                                                           472, 480, 488, 495, 502, 508, 514, 519, 524, 528, 532, 535, 538, 540, 542, 543 };

    // The compiler's signed division by 32, `(v + ((v >> 31) & 31)) >> 5`: truncation toward zero.
    int32_t div32( const int32_t v )
    {
        return ( v + ( ( v >> 31 ) & 31 ) ) >> 5;
    }

    // Light level (0..32) applied to one RGB565 colour: FUN_0070BB20's switch, in closed form.
    // Darkening subtracts the fractions named by the bits of (16 - level); brightening adds the
    // fractions named by the bits of (level - 16) with per-channel saturation. Bits: 8 = 1/2,
    // 4 = 1/4, 2 = 1/8, 1 = 1/16. (See section 32e for the case-by-case derivation.)
    uint16_t applyLight( const uint16_t pixel, const int32_t level )
    {
        const uint32_t px = pixel;
        if ( level <= 0 )
            return 0;
        if ( level == 16 )
            return pixel;

        const auto fractions = [px]( const int32_t bits ) {
            uint32_t sum = 0;
            if ( bits & 8 )
                sum += ( px >> 1 ) & half;
            if ( bits & 4 )
                sum += ( px >> 2 ) & quarter;
            if ( bits & 2 )
                sum += ( px >> 3 ) & eighth;
            if ( bits & 1 )
                sum += ( px >> 4 ) & sixteenth;
            return sum;
        };

        if ( level < 16 )
            return static_cast<uint16_t>( px - fractions( 16 - level ) );

        const uint32_t add = level >= 32 ? px : fractions( level - 16 );
        uint32_t sum = ( px & withoutLowBits ) + ( add & withoutLowBits );
        if ( sum & anyOverflow ) {
            if ( sum & blueOverflow )
                sum = ( sum & ~blueOverflow ) | blueMask;
            if ( sum & greenOverflow )
                sum = ( sum & ~greenOverflow ) | greenMask;
            if ( sum & redOverflow )
                sum = ( sum & ~redOverflow ) | redMask;
        }
        return static_cast<uint16_t>( ( px & channelLowBits ) | ( sum & 0xFFFF ) );
    }

    // The light level for one destination pixel: integer part of the accumulator plus the 2x2
    // ordered dither on its two fractional bits (identical in every rasteriser).
    int32_t ditheredLevel( const int32_t levelAccumulator, const bool rowParity, const bool columnParity )
    {
        int32_t level = levelAccumulator >> 11;
        switch ( ( levelAccumulator >> 9 ) & 3 ) {
        case 1:
            return level + ( ( rowParity && columnParity ) ? 1 : 0 );
        case 2:
            return level + ( ( rowParity != columnParity ) ? 1 : 0 );
        case 3:
            return level + ( ( rowParity || columnParity ) ? 1 : 0 );
        default:
            return level;
        }
    }

    // FUN_00707A90's blend of a lit source colour over the destination with 4-bit alpha `a`.
    uint16_t blendAlpha( const uint16_t destination, const uint16_t source, const uint32_t a )
    {
        const uint32_t weight = a + ( a >> 3 ); // 15 -> 16: fully opaque
        const uint32_t dstG = destination & alphaGroupGreen;
        const uint32_t dstRB = destination & alphaGroupRedBlue;
        const uint32_t g = ( ( ( source & alphaGroupGreen ) - dstG ) * weight + dstG * 16 ) & alphaGroupGreenX16;
        const uint32_t rb = ( ( ( source & alphaGroupRedBlue ) - dstRB ) * weight + dstRB * 16 ) & alphaGroupRedBlueX16;
        return static_cast<uint16_t>( ( g + rb ) >> 4 );
    }

    // The light model's slope term (FUN_00414390), evaluated once per height difference. Only 511
    // inputs exist; all were checked against a live capture (section 32b).
    const std::array<int32_t, 511> & lightTable()
    {
        static const std::array<int32_t, 511> table = []() {
            std::array<int32_t, 511> t{};
            uint64_t piBits = 0x400921FB54442D18ULL;
            double pi = 0;
            std::memcpy( &pi, &piBits, sizeof( pi ) );
            const double quarterTurn = pi * 0.5; // 0x00A8D9F0
            const double fullTurn = pi + pi; // 0x00A8D9E8
            const double vertexStep = 64.0 / std::sqrt( 2.0 ); // 0x00A8D9E0
            for ( int32_t dh = -255; dh <= 255; ++dh ) {
                double angle = std::atan2( static_cast<double>( dh ), vertexStep ) + pi * 0.75;
                if ( angle > pi )
                    angle = fullTurn - angle;
                angle -= quarterTurn;
                t[static_cast<size_t>( dh + 255 )] = angle <= 0.0 ? 0x1555 : 0x1555 - static_cast<int32_t>( angle * -54614.0 / quarterTurn );
            }
            return t;
        }();
        return table;
    }

    int32_t slopeLight( const int32_t a, const int32_t b )
    {
        return lightTable()[static_cast<size_t>( std::clamp( a - b, -255, 255 ) + 255 )];
    }

    struct Column
    {
        const uint8_t * source{ nullptr };
        const uint8_t * sourceEnd{ nullptr };
        int32_t destX{ 0 };
        int32_t top{ 0 };
        int32_t bottom{ 0 };
        int32_t clipTop{ 0 };
        int32_t clipBottom{ 0 };
        int32_t lightTop{ 0 };
        int32_t lightBottom{ 0 };
        int32_t sourceHeight{ 0 };
        int32_t parityOrigin{ 0 };
        bool columnParity{ false };
        TerrainRaster::Mask mask{ TerrainRaster::Mask::None };
        uint32_t stencil{ 0 };
        const uint8_t * alpha{ nullptr };
    };

    // One destination column: the shared inner loop of FUN_0070A4D0 / FUN_0070BB20 / FUN_00707A90.
    // The caller guarantees top < clipBottom, clipTop < bottom and bottom > top.
    void drawColumn( TerrainRaster::Surface & surface, const uint16_t * palette, const Column & c )
    {
        using TerrainRaster::Mask;
        const int32_t destH = c.bottom - c.top;
        const int32_t srcH = c.sourceHeight;
        const int32_t lightStep = ( c.lightBottom - c.lightTop ) / destH;

        const uint8_t * src = c.source;
        // The RLE runs sum to exactly srcH (verified on every column of real resources), and the
        // DDA consumes exactly destH rows over them, so this guard should never trigger.
        const auto nextRun = [&src, &c]() -> int32_t { return src < c.sourceEnd ? *src++ : 0; };

        uint32_t stencil = c.stencil;
        const uint8_t * alpha = c.alpha;
        int32_t nibble = 0; // 0 = low nibble, 4 = high nibble
        const auto advanceAlpha = [&alpha, &nibble]( const int32_t count ) {
            alpha += count >> 1;
            if ( count & 1 ) {
                nibble = 4 - nibble;
                if ( nibble == 0 )
                    ++alpha;
            }
        };

        bool skipping = true;
        int32_t run = nextRun();
        int32_t accumulator = destH;
        int32_t light = c.lightTop;
        int32_t start = c.top;

        if ( c.top <= c.clipTop ) {
            // Clipped at the top: fast-forward to the first visible row (the block after
            // LAB_0070BE9B's guard, and its twins in the other two functions).
            const int32_t skippedRows = c.clipTop - c.top;
            const int32_t scaled = skippedRows * srcH;
            int32_t skippedSource = scaled / destH;
            const int32_t nextSource = skippedSource + 1;
            if ( c.mask == Mask::Stencil ) {
                stencil >>= ( skippedSource & 31 );
                if ( stencil == 0 )
                    return;
            }
            else if ( c.mask == Mask::Alpha ) {
                advanceAlpha( skippedSource );
            }
            bool skip = true;
            while ( run <= skippedSource ) {
                if ( !skip )
                    src += run;
                skippedSource -= run;
                run = nextRun();
                skip = !skip;
            }
            if ( !skip )
                src += skippedSource;
            run -= skippedSource;
            skipping = skip;
            start = c.clipTop;
            accumulator = nextSource * destH - scaled;
            light = skippedRows * lightStep + c.lightTop;
        }

        bool rowParity = ( ( start - c.parityOrigin ) & 1 ) != 0;
        int32_t remaining = std::min( c.bottom, c.clipBottom ) - start;
        uint16_t * dst = surface.pixels.data() + static_cast<ptrdiff_t>( start ) * surface.width + c.destX;
        const ptrdiff_t pitch = surface.width;

        for ( ;; ) {
            if ( skipping ) {
                if ( c.mask == Mask::Stencil )
                    stencil >>= ( run & 31 );
                else if ( c.mask == Mask::Alpha )
                    advanceAlpha( run );
                accumulator += run * destH;
                if ( destH < accumulator ) {
                    const int32_t rows = ( ( accumulator - destH ) - 1 + srcH ) / srcH;
                    if ( rows > 0 ) {
                        accumulator -= rows * srcH;
                        dst += pitch * rows;
                        light += rows * lightStep;
                        rowParity = ( ( rows + ( rowParity ? 1 : 0 ) ) & 1 ) != 0;
                        remaining -= rows;
                    }
                }
            }
            else {
                for ( ; run > 0; --run ) {
                    if ( accumulator > 0 ) {
                        int32_t levelAccumulator = light + 0x100;
                        do {
                            if ( c.mask != Mask::Stencil || ( stencil & 1 ) != 0 ) {
                                int32_t level = levelAccumulator >> 11;
                                switch ( ( levelAccumulator >> 9 ) & 3 ) {
                                case 1:
                                    level += ( rowParity && c.columnParity ) ? 1 : 0;
                                    break;
                                case 2:
                                    level += ( rowParity != c.columnParity ) ? 1 : 0;
                                    break;
                                case 3:
                                    level += ( rowParity || c.columnParity ) ? 1 : 0;
                                    break;
                                default:
                                    break;
                                }
                                const uint16_t lit = applyLight( palette[*src], level );
                                if ( c.mask == Mask::Alpha ) {
                                    const uint32_t a = ( *alpha >> nibble ) & 0xF;
                                    if ( a != 0 )
                                        *dst = blendAlpha( *dst, lit, a );
                                }
                                else {
                                    *dst = lit;
                                }
                            }
                            if ( --remaining < 1 )
                                return;
                            dst += pitch;
                            light += lightStep;
                            levelAccumulator += lightStep;
                            rowParity = !rowParity;
                            accumulator -= srcH;
                        } while ( accumulator > 0 );
                    }
                    if ( remaining < 1 )
                        return;
                    ++src;
                    if ( c.mask == Mask::Stencil )
                        stencil >>= 1;
                    else if ( c.mask == Mask::Alpha )
                        advanceAlpha( 1 );
                    accumulator += destH;
                }
            }
            if ( remaining < 1 )
                return;
            if ( c.mask == Mask::Stencil && stencil == 0 )
                return;
            run = nextRun();
            skipping = !skipping;
        }
    }

    // Source column height: left half 31-2*((31-c)/2), right half 31-2*((c-32)/2) - 1,1,3,3,...,31,31
    // then back down. Every frame column's RLE runs sum to exactly this (section 32c).
    constexpr int32_t sourceHeightOf( const int32_t column )
    {
        return column < 32 ? 31 - 2 * ( ( 31 - column ) / 2 ) : 31 - 2 * ( ( column - 32 ) / 2 );
    }

    // DAT_00ABA4EC, the scratch tile's column starts (built by FUN_00709F10 on first use):
    // cumulative source heights, 1024 pixels in all.
    constexpr std::array<int32_t, 65> scratchColumnOffsets = []() {
        std::array<int32_t, 65> offsets{};
        for ( int32_t c = 0; c < 64; ++c )
            offsets[static_cast<size_t>( c ) + 1] = offsets[static_cast<size_t>( c )] + sourceHeightOf( c );
        return offsets;
    }();
    static_assert( scratchColumnOffsets[2] == 2 && scratchColumnOffsets[3] == 5 && scratchColumnOffsets[32] == 512 && scratchColumnOffsets[64] == 1024,
                   "scratch layout must match DAT_00ABA4EC" );

    // One destination column's geometry, as all four rasterisers compute it.
    struct ColumnGeometry
    {
        int32_t column{ 0 };
        int32_t destX{ 0 };
        int32_t top{ 0 };
        int32_t bottom{ 0 };
        int32_t clipTop{ 0 };
        int32_t clipBottom{ 0 };
        int32_t lightTop{ 0 };
        int32_t lightBottom{ 0 };
        int32_t sourceHeight{ 0 };
        int32_t parityOrigin{ 0 };
        bool columnParity{ false };
    };

    // The per-half column walk shared by FUN_0070A4D0 / FUN_0070BB20 / FUN_00707A90 / FUN_0070D2E0
    // (section 32d). `baseParityQuirk` selects FUN_0070A4D0's left-half dither origin. `clip` must
    // already be clamped to the surface.
    template <typename ColumnFn>
    void forEachColumn( const TerrainRaster::ClipRect & clip, const int32_t x, const int32_t y, const TerrainRaster::Corners & corners, const bool baseParityQuirk,
                        ColumnFn && fn )
    {
        const auto & h = corners.height;
        const auto & l = corners.light;
        const int32_t yTop = y - h[1];
        const int32_t yLeft = y - h[0] + 16;
        const int32_t yRight = y - h[2] + 16;
        const int32_t yBottom = y - h[3] + 32;

        // Left half: columns 0..31, top edge yTop..yLeft, bottom edge yLeft..yBottom.
        {
            const int32_t minTop = std::min( yTop, yLeft );
            const int32_t maxBottom = std::max( yLeft, yBottom );
            if ( x < clip.right && clip.left < x + 32 && minTop < clip.bottom && clip.top < maxBottom ) {
                ColumnGeometry g;
                g.clipBottom = std::min( maxBottom, clip.bottom );
                g.clipTop = std::max( minTop, clip.top );
                const int32_t firstX = std::max( clip.left, x );
                const int32_t endColumn = std::min( x + 32, clip.right ) - x;
                int32_t column = firstX - x;
                const int32_t topLightStep = div32( l[1] - l[0] );
                const int32_t bottomLightStep = div32( l[3] - l[0] );
                int32_t topLight = topLightStep * column + l[0];
                int32_t bottomLight = bottomLightStep * column + l[0];
                bool columnParity = ( ( firstX - x ) & 1 ) != 0;
                // Section 32d: only the BASE rasteriser's left half takes its dither phase from its
                // clip-adjusted top bound instead of the tile's y.
                g.parityOrigin = baseParityQuirk ? g.clipTop : y;
                for ( ; column < endColumn; ++column ) {
                    g.column = column;
                    g.destX = x + column;
                    g.top = div32( ( yLeft - yTop ) * ( 31 - column ) ) + yTop;
                    g.bottom = div32( ( yBottom - yLeft ) * column ) + yLeft;
                    g.sourceHeight = sourceHeightOf( column );
                    g.lightTop = topLight;
                    g.lightBottom = bottomLight;
                    g.columnParity = columnParity;
                    fn( g );
                    topLight += topLightStep;
                    bottomLight += bottomLightStep;
                    columnParity = !columnParity;
                }
            }
        }

        // Right half: columns 32..63, top edge yTop..yRight, bottom edge yBottom..yRight.
        {
            const int32_t minTop = std::min( yTop, yRight );
            const int32_t maxBottom = std::max( yBottom, yRight );
            if ( x + 32 < clip.right && clip.left < x + 64 && minTop < clip.bottom && clip.top < maxBottom ) {
                ColumnGeometry g;
                g.clipBottom = std::min( maxBottom, clip.bottom );
                g.clipTop = std::max( minTop, clip.top );
                g.parityOrigin = y;
                const int32_t firstX = std::max( clip.left, x + 32 );
                const int32_t endJ = std::min( x + 64, clip.right ) - x - 32;
                int32_t j = firstX - x - 32;
                const int32_t topLightStep = div32( l[2] - l[1] );
                const int32_t bottomLightStep = div32( l[2] - l[3] );
                int32_t topLight = topLightStep * j + l[1];
                int32_t bottomLight = bottomLightStep * j + l[3];
                bool columnParity = ( ( firstX - x ) & 1 ) != 0;
                for ( ; j < endJ; ++j ) {
                    g.column = 32 + j;
                    g.destX = x + 32 + j;
                    g.top = div32( ( yRight - yTop ) * j ) + yTop;
                    g.bottom = div32( ( yBottom - yRight ) * ( 31 - j ) ) + yRight;
                    g.sourceHeight = sourceHeightOf( 32 + j );
                    g.lightTop = topLight;
                    g.lightBottom = bottomLight;
                    g.columnParity = columnParity;
                    fn( g );
                    topLight += topLightStep;
                    bottomLight += bottomLightStep;
                    columnParity = !columnParity;
                }
            }
        }
    }

    uint32_t readStencilWord( const uint8_t * blob, const int32_t column )
    {
        const uint8_t * p = blob + stencilColumnOffsets[static_cast<size_t>( column )];
        if ( column >= 61 )
            return p[0]; // the last columns read one byte, so the read stays inside the blob
        return static_cast<uint32_t>( p[0] ) | ( static_cast<uint32_t>( p[1] ) << 8 ) | ( static_cast<uint32_t>( p[2] ) << 16 )
               | ( static_cast<uint32_t>( p[3] ) << 24 );
    }
}

namespace TerrainRaster
{
    void Surface::resize( const int32_t w, const int32_t h )
    {
        width = w;
        height = h;
        pixels.assign( static_cast<size_t>( std::max( 0, w ) ) * static_cast<size_t>( std::max( 0, h ) ), 0 );
    }

    uint16_t toRgb565( const uint8_t red, const uint8_t green, const uint8_t blue )
    {
        return static_cast<uint16_t>( ( ( static_cast<uint32_t>( red ) << 8 ) & redMask ) | ( ( static_cast<uint32_t>( green ) << 3 ) & greenMask )
                                      | ( static_cast<uint32_t>( blue ) >> 3 ) );
    }

    uint16_t blendAlpha4( const uint16_t destination, const uint16_t source, const uint32_t alpha )
    {
        return blendAlpha( destination, source, alpha );
    }

    uint32_t rgb565ToImagePixel( const uint16_t pixel )
    {
        const uint32_t r5 = ( pixel >> 11 ) & 0x1F;
        const uint32_t g6 = ( pixel >> 5 ) & 0x3F;
        const uint32_t b5 = pixel & 0x1F;
        const uint32_t r = ( r5 << 3 ) | ( r5 >> 2 );
        const uint32_t g = ( g6 << 2 ) | ( g6 >> 4 );
        const uint32_t b = ( b5 << 3 ) | ( b5 >> 2 );
        return 0xFF000000u | ( b << 16 ) | ( g << 8 ) | r;
    }

    int32_t vertexLight( const int32_t previous, const int32_t current, const int32_t next )
    {
        // FUN_00406890: first in row, last in row, or the truncating average of both slopes.
        if ( previous < 0 )
            return slopeLight( current, next < 0 ? current : next );
        if ( next < 0 )
            return slopeLight( previous, current );
        return ( slopeLight( previous, current ) + slopeLight( current, next ) ) / 2;
    }

    void drawTile( Surface & surface, const ClipRect & requestedClip, const Frame & frame, const uint16_t * palette, const int32_t x, const int32_t y,
                   const Corners & corners, const Mask mask, const uint8_t * maskBlob )
    {
        if ( frame.data == nullptr || frame.columnOffsets == nullptr || palette == nullptr || surface.pixels.empty() )
            return;
        if ( mask != Mask::None && maskBlob == nullptr )
            return;

        // Never let a caller's clip rectangle reach outside the surface.
        ClipRect clip = requestedClip;
        clip.left = std::max( clip.left, 0 );
        clip.top = std::max( clip.top, 0 );
        clip.right = std::min( clip.right, surface.width );
        clip.bottom = std::min( clip.bottom, surface.height );
        if ( clip.left >= clip.right || clip.top >= clip.bottom )
            return;

        forEachColumn( clip, x, y, corners, mask == Mask::None, [&]( const ColumnGeometry & g ) {
            Column c;
            const uint32_t from = frame.columnOffsets[g.column];
            const uint32_t to = g.column + 1 < 64 ? frame.columnOffsets[g.column + 1] : static_cast<uint32_t>( frame.size );
            c.source = frame.data + std::min<size_t>( from, frame.size );
            c.sourceEnd = frame.data + std::min<size_t>( std::max( from, to ), frame.size );
            c.destX = g.destX;
            c.top = g.top;
            c.bottom = g.bottom;
            c.clipTop = g.clipTop;
            c.clipBottom = g.clipBottom;
            c.lightTop = g.lightTop;
            c.lightBottom = g.lightBottom;
            c.sourceHeight = g.sourceHeight;
            c.parityOrigin = g.parityOrigin;
            c.columnParity = g.columnParity;
            c.mask = mask;
            if ( mask == Mask::Stencil ) {
                c.stencil = readStencilWord( maskBlob, g.column );
                if ( c.stencil == 0 )
                    return; // FUN_0070BB20 skips the whole column
            }
            else if ( mask == Mask::Alpha ) {
                c.alpha = maskBlob + alphaColumnOffsets[static_cast<size_t>( g.column )];
            }
            if ( g.top < g.clipBottom && g.clipTop < g.bottom && g.bottom - g.top > 0 )
                drawColumn( surface, palette, c );
        } );
    }

    void copyToScratch( Scratch & scratch, const Frame & frame, const uint16_t * palette, const int32_t columnFrom, const int32_t columnTo )
    {
        if ( frame.data == nullptr || frame.columnOffsets == nullptr || palette == nullptr )
            return;
        for ( int32_t column = std::max( columnFrom, 0 ); column < std::min( columnTo, 64 ); ++column ) {
            const uint32_t from = frame.columnOffsets[column];
            const uint32_t to = column + 1 < 64 ? frame.columnOffsets[column + 1] : static_cast<uint32_t>( frame.size );
            const uint8_t * src = frame.data + std::min<size_t>( from, frame.size );
            const uint8_t * srcEnd = frame.data + std::min<size_t>( std::max( from, to ), frame.size );
            uint16_t * dst = scratch.pixels.data() + scratchColumnOffsets[static_cast<size_t>( column )];
            int32_t remaining = sourceHeightOf( column );
            bool skipping = true;
            if ( src >= srcEnd )
                continue;
            int32_t run = *src;
            for ( ;; ) {
                ++src;
                const int32_t count = std::min( run, remaining );
                if ( skipping ) {
                    dst += count;
                }
                else {
                    for ( int32_t i = 0; i < count && src < srcEnd; ++i )
                        *dst++ = palette[*src++];
                }
                remaining -= count;
                if ( remaining < 1 || src >= srcEnd )
                    break;
                run = *src;
                skipping = !skipping;
            }
        }
    }

    void drawScratchAlpha( Surface & surface, const ClipRect & requestedClip, const Scratch & scratch, const int32_t x, const int32_t y, const Corners & corners,
                           const uint8_t * alphaBlob )
    {
        if ( alphaBlob == nullptr || surface.pixels.empty() )
            return;
        ClipRect clip = requestedClip;
        clip.left = std::max( clip.left, 0 );
        clip.top = std::max( clip.top, 0 );
        clip.right = std::min( clip.right, surface.width );
        clip.bottom = std::min( clip.bottom, surface.height );
        if ( clip.left >= clip.right || clip.top >= clip.bottom )
            return;

        forEachColumn( clip, x, y, corners, false, [&]( const ColumnGeometry & g ) {
            const int32_t destH = g.bottom - g.top;
            if ( !( g.top < g.clipBottom && g.clipTop < g.bottom && destH > 0 ) )
                return;
            const int32_t srcH = g.sourceHeight;
            const int32_t lightStep = ( g.lightBottom - g.lightTop ) / destH;
            const uint16_t * src = scratch.pixels.data() + scratchColumnOffsets[static_cast<size_t>( g.column )];
            const uint8_t * alpha = alphaBlob + alphaColumnOffsets[static_cast<size_t>( g.column )];
            int32_t nibble = 0;
            int32_t accumulator = 0;
            int32_t light = g.lightTop;
            int32_t start = g.top;
            if ( g.top <= g.clipTop ) {
                // Clipped at the top: jump straight to the source pixel of the first visible row.
                const int32_t scaled = ( g.clipTop - g.top ) * srcH;
                const int32_t skipped = scaled / destH;
                accumulator = scaled % destH;
                light = ( g.clipTop - g.top ) * lightStep + g.lightTop;
                src += skipped;
                alpha += skipped >> 1;
                if ( skipped & 1 )
                    nibble = 4;
                start = g.clipTop;
            }
            bool rowParity = ( ( start - g.parityOrigin ) & 1 ) != 0;
            int32_t remaining = std::min( g.bottom, g.clipBottom ) - start;
            uint16_t * dst = surface.pixels.data() + static_cast<ptrdiff_t>( start ) * surface.width + g.destX;
            int32_t levelAccumulator = light + 0x100;
            for ( ;; ) {
                int32_t level = levelAccumulator >> 11;
                switch ( ( levelAccumulator >> 9 ) & 3 ) {
                case 1:
                    level += ( rowParity && g.columnParity ) ? 1 : 0;
                    break;
                case 2:
                    level += ( rowParity != g.columnParity ) ? 1 : 0;
                    break;
                case 3:
                    level += ( rowParity || g.columnParity ) ? 1 : 0;
                    break;
                default:
                    break;
                }
                const uint16_t lit = applyLight( *src, level );
                const uint32_t a = ( *alpha >> nibble ) & 0xF;
                if ( a != 0 )
                    *dst = blendAlpha( *dst, lit, a );
                if ( --remaining < 1 )
                    return;
                levelAccumulator += lightStep;
                dst += surface.width;
                rowParity = !rowParity;
                for ( accumulator += srcH; destH <= accumulator; accumulator -= destH ) {
                    ++src;
                    nibble = 4 - nibble;
                    if ( nibble == 0 )
                        ++alpha;
                }
            }
        } );
    }

    void fillTile( Surface & surface, const ClipRect & requestedClip, const int32_t x, const int32_t y, const Corners & corners, const uint16_t colour )
    {
        if ( surface.pixels.empty() )
            return;
        ClipRect clip = requestedClip;
        clip.left = std::max( clip.left, 0 );
        clip.top = std::max( clip.top, 0 );
        clip.right = std::min( clip.right, surface.width );
        clip.bottom = std::min( clip.bottom, surface.height );
        if ( clip.left >= clip.right || clip.top >= clip.bottom )
            return;

        forEachColumn( clip, x, y, corners, false, [&]( const ColumnGeometry & g ) {
            if ( !( g.top < g.clipBottom && g.clipTop < g.bottom && g.bottom - g.top > 0 ) )
                return;
            const int32_t from = std::max( g.top, g.clipTop );
            const int32_t to = std::min( g.bottom, g.clipBottom );
            uint16_t * dst = surface.pixels.data() + static_cast<ptrdiff_t>( from ) * surface.width + g.destX;
            for ( int32_t row = from; row < to; ++row, dst += surface.width )
                *dst = colour;
        } );
    }

    void fillTile( Surface & surface, const ClipRect & requestedClip, const int32_t x, const int32_t y, const Corners & corners, const Surface & pattern,
                   const int32_t patternX, const int32_t patternY )
    {
        if ( surface.pixels.empty() || pattern.pixels.empty() )
            return;
        ClipRect clip = requestedClip;
        clip.left = std::max( clip.left, 0 );
        clip.top = std::max( clip.top, 0 );
        clip.right = std::min( clip.right, surface.width );
        clip.bottom = std::min( clip.bottom, surface.height );
        if ( clip.left >= clip.right || clip.top >= clip.bottom )
            return;

        forEachColumn( clip, x, y, corners, false, [&]( const ColumnGeometry & g ) {
            if ( !( g.top < g.clipBottom && g.clipTop < g.bottom && g.bottom - g.top > 0 ) )
                return;
            const int32_t from = std::max( g.top, g.clipTop );
            const int32_t to = std::min( g.bottom, g.clipBottom );
            const int32_t column = ( ( g.destX + patternX ) % pattern.width + pattern.width ) % pattern.width;
            int32_t patternRow = ( ( from + patternY ) % pattern.height + pattern.height ) % pattern.height;
            uint16_t * dst = surface.pixels.data() + static_cast<ptrdiff_t>( from ) * surface.width + g.destX;
            for ( int32_t row = from; row < to; ++row, dst += surface.width ) {
                *dst = pattern.pixels[static_cast<size_t>( patternRow ) * pattern.width + column];
                if ( ++patternRow == pattern.height )
                    patternRow = 0;
            }
        } );
    }

    uint32_t maskWord( const uint8_t kind, const uint8_t * blob, const int32_t column )
    {
        const uint8_t * p = blob + ( kind == 4 ? alphaColumnOffsets : stencilColumnOffsets )[static_cast<size_t>( column )];
        if ( column >= 61 )
            return p[0];
        return static_cast<uint32_t>( p[0] ) | ( static_cast<uint32_t>( p[1] ) << 8 ) | ( static_cast<uint32_t>( p[2] ) << 16 )
               | ( static_cast<uint32_t>( p[3] ) << 24 );
    }

    void copyToScratchMasked( Scratch & scratch, const Frame & frame, const uint16_t * palette, const int32_t columnFrom, const int32_t columnTo,
                              const uint8_t kind, const uint8_t * blob )
    {
        if ( frame.data == nullptr || frame.columnOffsets == nullptr || palette == nullptr || blob == nullptr )
            return;
        for ( int32_t column = std::max( columnFrom, 0 ); column < std::min( columnTo, 64 ); ++column ) {
            const uint32_t from = frame.columnOffsets[column];
            const uint32_t to = column + 1 < 64 ? frame.columnOffsets[column + 1] : static_cast<uint32_t>( frame.size );
            const uint8_t * src = frame.data + std::min<size_t>( from, frame.size );
            const uint8_t * srcEnd = frame.data + std::min<size_t>( std::max( from, to ), frame.size );
            uint16_t * dst = scratch.pixels.data() + scratchColumnOffsets[static_cast<size_t>( column )];
            int32_t remaining = sourceHeightOf( column );
            if ( src >= srcEnd )
                continue;

            if ( kind == 1 ) {
                // FUN_0070A070: bit-selected copy; the column is skipped if its mask is empty.
                uint32_t mask = maskWord( kind, blob, column );
                if ( mask == 0 )
                    continue;
                bool skipping = true;
                int32_t run = *src;
                for ( ;; ) {
                    ++src;
                    const int32_t count = std::min( run, remaining );
                    if ( skipping ) {
                        dst += count;
                        mask >>= ( count & 31 );
                    }
                    else {
                        for ( int32_t i = 0; i < count && src < srcEnd; ++i ) {
                            if ( mask & 1 )
                                *dst = palette[*src];
                            ++dst;
                            ++src;
                            mask >>= 1;
                        }
                    }
                    if ( mask == 0 )
                        break;
                    remaining -= count;
                    if ( remaining < 1 || src >= srcEnd )
                        break;
                    run = *src;
                    skipping = !skipping;
                }
                continue;
            }

            // FUN_00707550: alpha blend of each drawn source pixel into the scratch tile.
            const uint8_t * alpha = blob + alphaColumnOffsets[static_cast<size_t>( column )];
            int32_t nibble = 0;
            bool skipping = true;
            int32_t run = *src;
            for ( ;; ) {
                ++src;
                const int32_t count = std::min( run, remaining );
                if ( skipping ) {
                    dst += count;
                    alpha += count >> 1;
                    if ( count & 1 ) {
                        nibble = 4 - nibble;
                        if ( nibble == 0 )
                            ++alpha;
                    }
                }
                else {
                    for ( int32_t i = 0; i < count && src < srcEnd; ++i ) {
                        const uint32_t a = ( *alpha >> nibble ) & 0xF;
                        if ( a != 0 )
                            *dst = blendAlpha( *dst, palette[*src], a );
                        ++dst;
                        ++src;
                        nibble = 4 - nibble;
                        if ( nibble == 0 )
                            ++alpha;
                    }
                }
                remaining -= count;
                if ( remaining < 1 || src >= srcEnd )
                    break;
                run = *src;
                skipping = !skipping;
            }
        }
    }

    void blendScratch( const Scratch & source, Scratch & destination, const int32_t columnFrom, const int32_t columnTo, const uint8_t kind,
                       const uint8_t * blob )
    {
        if ( blob == nullptr )
            return;
        for ( int32_t column = std::max( columnFrom, 0 ); column < std::min( columnTo, 64 ); ++column ) {
            const uint16_t * src = source.pixels.data() + scratchColumnOffsets[static_cast<size_t>( column )];
            uint16_t * dst = destination.pixels.data() + scratchColumnOffsets[static_cast<size_t>( column )];
            int32_t height = sourceHeightOf( column );

            if ( kind == 1 ) {
                // FUN_0070A280: pairs by mask bits 0/1. The final odd pixel is copied if ANY mask
                // bit remains - not specifically bit 0 - which is the original's behaviour.
                uint32_t mask = maskWord( kind, blob, column );
                if ( mask == 0 )
                    continue;
                for ( ; height > 1; height -= 2 ) {
                    if ( mask & 1 )
                        dst[0] = src[0];
                    if ( mask & 2 )
                        dst[1] = src[1];
                    dst += 2;
                    src += 2;
                    mask >>= 2;
                    if ( mask == 0 )
                        break;
                }
                if ( height > 0 && mask != 0 )
                    dst[0] = src[0];
                continue;
            }

            // FUN_007077E0: two pixels per mask byte (low nibble, then high), then a last low nibble.
            const uint8_t * alpha = blob + alphaColumnOffsets[static_cast<size_t>( column )];
            if ( height > 1 ) {
                int32_t pairs = height >> 1;
                height -= pairs * 2;
                do {
                    const uint32_t low = *alpha & 0xF;
                    if ( low != 0 )
                        dst[0] = blendAlpha( dst[0], src[0], low );
                    const uint32_t high = *alpha >> 4;
                    if ( high != 0 )
                        dst[1] = blendAlpha( dst[1], src[1], high );
                    src += 2;
                    dst += 2;
                    ++alpha;
                } while ( --pairs != 0 );
            }
            if ( height > 0 ) {
                const uint32_t low = *alpha & 0xF;
                if ( low != 0 )
                    dst[0] = blendAlpha( dst[0], src[0], low );
            }
        }
    }

    void drawScratchCoverage( Surface & surface, const ClipRect & requestedClip, const Scratch & scratch, const int32_t x, const int32_t y, const Corners & corners,
                              const std::array<uint32_t, 64> & coverage )
    {
        if ( surface.pixels.empty() )
            return;
        ClipRect clip = requestedClip;
        clip.left = std::max( clip.left, 0 );
        clip.top = std::max( clip.top, 0 );
        clip.right = std::min( clip.right, surface.width );
        clip.bottom = std::min( clip.bottom, surface.height );
        if ( clip.left >= clip.right || clip.top >= clip.bottom )
            return;

        forEachColumn( clip, x, y, corners, false, [&]( const ColumnGeometry & g ) {
            uint32_t cover = coverage[static_cast<size_t>( g.column )];
            if ( cover == 0 )
                return;
            const int32_t destH = g.bottom - g.top;
            if ( !( g.top < g.clipBottom && g.clipTop < g.bottom && destH > 0 ) )
                return;
            const int32_t srcH = g.sourceHeight;
            const int32_t lightStep = ( g.lightBottom - g.lightTop ) / destH;
            const uint16_t * src = scratch.pixels.data() + scratchColumnOffsets[static_cast<size_t>( g.column )];
            int32_t accumulator = 0;
            int32_t light = g.lightTop;
            int32_t start = g.top;
            if ( g.top <= g.clipTop ) {
                const int32_t scaled = ( g.clipTop - g.top ) * srcH;
                const int32_t skipped = scaled / destH;
                light = ( g.clipTop - g.top ) * lightStep + g.lightTop;
                cover >>= ( skipped & 31 );
                if ( cover == 0 )
                    return;
                accumulator = scaled % destH;
                src += skipped;
                start = g.clipTop;
            }
            bool rowParity = ( ( start - y ) & 1 ) != 0;
            int32_t remaining = std::min( g.bottom, g.clipBottom ) - start;
            uint16_t * dst = surface.pixels.data() + static_cast<ptrdiff_t>( start ) * surface.width + g.destX;
            int32_t levelAccumulator = light + 0x100;
            do {
                if ( cover & 1 )
                    *dst = applyLight( *src, ditheredLevel( levelAccumulator, rowParity, g.columnParity ) );
                if ( --remaining < 1 )
                    return;
                levelAccumulator += lightStep;
                dst += surface.width;
                rowParity = !rowParity;
                for ( accumulator += srcH; destH <= accumulator; accumulator -= destH ) {
                    ++src;
                    cover >>= 1;
                }
            } while ( cover != 0 );
        } );
    }

    bool selfTest( std::vector<std::string> & errors )
    {
        const auto expect = [&errors]( const bool ok, const std::string & what ) {
            if ( !ok )
                errors.push_back( what );
        };

        // Light table: values measured from the live game (section 32b) and the model's extremes.
        expect( slopeLight( 0, 0 ) == 32768, "f(0) must be 32768 (live capture)" );
        expect( slopeLight( 1, 0 ) == 33536, "f(+1) == 33536" );
        expect( slopeLight( 0, 1 ) == 31999, "f(-1) == 31999" );
        expect( slopeLight( 0, 255 ) == 0x1555, "f(-255) == 0x1555 (full shadow)" );
        expect( slopeLight( 255, 0 ) == 38874, "f(+255) == 38874" );
        int32_t brightest = 0;
        for ( int32_t dh = -255; dh <= 255; ++dh )
            brightest = std::max( brightest, lightTable()[static_cast<size_t>( dh + 255 )] );
        expect( brightest == 59976, "brightest achievable light (dh=+45, just under 45 degrees; 60075 is only the continuous peak) must be 59976, got " + std::to_string( brightest ) );
        expect( vertexLight( 33, 33, 33 ) == 32768, "flat interior vertex == 32768" );
        expect( vertexLight( 34, 33, 34 ) == 32767, "(f(+1)+f(-1))/2 truncates to 32767 - observed 647x live" );

        // Flat ground carries no dither: 0x8000 + 0x100 has zero fractional bits.
        expect( ( ( ( 0x8000 + 0x100 ) >> 9 ) & 3 ) == 0 && ( ( 0x8000 + 0x100 ) >> 11 ) == 16, "flat light is exactly level 16" );

        // Light levels.
        for ( const uint16_t px : { uint16_t( 0xFFFF ), uint16_t( 0x1234 ), uint16_t( 0xF800 ), uint16_t( 0x07E0 ), uint16_t( 0x001F ) } ) {
            expect( applyLight( px, 16 ) == px, "level 16 leaves the colour unchanged" );
            expect( applyLight( px, 0 ) == 0, "level 0 is black" );
        }
        expect( applyLight( 0xFFFF, 31 ) == 0xFFFF && applyLight( 0xFFFF, 32 ) == 0xFFFF, "white saturates when brightened" );
        expect( applyLight( 0xF800, 8 ) == 0x8000, "level 8: red 31 - 31/2 = 16" );

        // Alpha: 0 leaves the destination alone (handled by the caller), 15 is fully opaque.
        expect( blendAlpha( 0x0000, 0xFFFF, 15 ) == 0xFFFF, "alpha 15 -> fully opaque" );
        expect( blendAlpha( 0xFFFF, 0x0000, 15 ) == 0x0000, "alpha 15 -> fully opaque (darker source)" );
        expect( blendAlpha( 0x1234, 0xABCD, 1 ) != 0xABCD, "alpha 1 is not opaque" );

        expect( toRgb565( 0xFF, 0xFF, 0xFF ) == 0xFFFF && toRgb565( 0x07, 0x03, 0x07 ) == 0x0000, "24->16 truncates" );
        expect( div32( -1 ) == 0 && div32( -33 ) == -1 && div32( 33 ) == 1, "div32 truncates toward zero" );
        return errors.empty();
    }
}
