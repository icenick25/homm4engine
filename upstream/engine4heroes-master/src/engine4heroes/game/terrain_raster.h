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
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Pixel-exact port of heroes4.exe's terrain rasteriser, rendering into a 16-bit RGB565 surface
// exactly as the original does (the user chose exact parity with the game's 16-bit output - see
// ADVENTURE_MAP.md sections 30-32 for the reverse-engineering behind every rule
// here, with the addresses each one was read from).
//
// One routine, three variants, matching the game's three functions:
//   Mask::None    - FUN_0070A4D0, the base terrain
//   Mask::Stencil - FUN_0070BB20, transition entries of kind 1 (1 bit per source pixel)
//   Mask::Alpha   - FUN_00707A90, transition entries of kind 4 (4-bit alpha per source pixel)
//
// A tile is a 64-column diamond. Its four corner vertices (v0=(x+1,y) left, v1=(x,y) top,
// v2=(x,y+1) right, v3=(x+1,y+1) bottom) each carry a height, which moves that corner up by that
// many pixels, and a light value (0x8000 = unchanged brightness).
namespace TerrainRaster
{
    struct Surface
    {
        int32_t width{ 0 };
        int32_t height{ 0 };
        std::vector<uint16_t> pixels; // RGB565, row-major

        void resize( int32_t w, int32_t h );
    };

    // Half-open: [left, right) x [top, bottom).
    struct ClipRect
    {
        int32_t left{ 0 };
        int32_t top{ 0 };
        int32_t right{ 0 };
        int32_t bottom{ 0 };
    };

    // One frame of a terrain resource, as stored: 64 per-column byte offsets into `data`, each
    // column being RLE `[skip][draw][draw x palette index]...` (see section 32c).
    struct Frame
    {
        const uint8_t * data{ nullptr };
        size_t size{ 0 };
        const uint32_t * columnOffsets{ nullptr }; // 64 entries
    };

    struct Corners
    {
        std::array<int32_t, 4> height{}; // v0..v3
        std::array<int32_t, 4> light{}; // v0..v3
    };

    enum class Mask
    {
        None,
        Stencil,
        Alpha
    };

    // 24-bit colour -> RGB565, by truncation (FUN_00886AB0 / FUN_00886B10).
    uint16_t toRgb565( uint8_t red, uint8_t green, uint8_t blue );

    // RGB565 -> 32-bit 0xAARRGGBB-in-memory ARGB as used by engine4heroes::Image (red in the low
    // byte), expanding each channel by bit replication. This is display-side only; exactness is
    // defined on the RGB565 values.
    uint32_t rgb565ToImagePixel( uint16_t pixel );

    // The game's 4-bit alpha blend (FUN_00707A90): alpha 0..15, 15 = opaque source.
    uint16_t blendAlpha4( uint16_t destination, uint16_t source, uint32_t alpha );

    // Draws one tile layer at tile screen position (x, y). `maskBlob` is the transition entry's
    // data (after its kind byte) for Stencil/Alpha, ignored for None.
    void drawTile( Surface & surface, const ClipRect & clip, const Frame & frame, const uint16_t * palette, int32_t x, int32_t y, const Corners & corners,
                   Mask mask, const uint8_t * maskBlob );

    // heroes4.exe's scratch tile (DAT_00AD3F80, created by FUN_007097B0): one tile's source pixels
    // already converted to 16-bit, packed column by column in source space (column c starts at the
    // sum of the source heights of the columns before it; 1024 pixels in all). The game creates it
    // zero-filled once and never clears it, so it is kept alive across calls here too.
    struct Scratch
    {
        std::array<uint16_t, 1024> pixels{};
    };

    // FUN_00709F10: copies columns [columnFrom, columnTo) of an RLE frame into the scratch tile,
    // unlit. Draw runs overwrite, skip runs leave what is already there, so successive calls stack
    // patch layers front-over-back.
    void copyToScratch( Scratch & scratch, const Frame & frame, const uint16_t * palette, int32_t columnFrom, int32_t columnTo );

    // FUN_0070D2E0: draws the scratch tile with lighting and a kind-4 (4-bit alpha) transition
    // mask. Unlike the RLE rasterisers its resampling is destination-driven: one source pixel per
    // destination row, stepping the source with an accumulator.
    void drawScratchAlpha( Surface & surface, const ClipRect & clip, const Scratch & scratch, int32_t x, int32_t y, const Corners & corners,
                           const uint8_t * alphaBlob );

    // FUN_0058A4D0: fills a tile's (elevated) diamond with one solid colour - no texture, light or
    // dither. heroes4.exe uses it with colour 0 for stone tiles.
    void fillTile( Surface & surface, const ClipRect & clip, int32_t x, int32_t y, const Corners & corners, uint16_t colour );
    // The same diamond filled with `pattern` tiled across the surface, its pixel (0, 0) at surface pixel
    // (-patternX, -patternY) - the starfield behind the map on stone tiles.
    void fillTile( Surface & surface, const ClipRect & clip, int32_t x, int32_t y, const Corners & corners, const Surface & pattern, int32_t patternX,
                   int32_t patternY );

    // A transition entry's per-column mask word as the game reads it: 32 bits for columns below 61,
    // one byte after that, from the kind-appropriate column table (DAT_009977D0).
    uint32_t maskWord( uint8_t kind, const uint8_t * blob, int32_t column );

    // FUN_0070A070 (kind 1) / FUN_00707550 (kind 4): copies columns [columnFrom, columnTo) of an
    // RLE frame into a scratch tile, unlit, through a transition mask - bit-selected for kind 1,
    // alpha-blended per source pixel otherwise.
    void copyToScratchMasked( Scratch & scratch, const Frame & frame, const uint16_t * palette, int32_t columnFrom, int32_t columnTo, uint8_t kind,
                              const uint8_t * blob );

    // FUN_0070A280 (kind 1) / FUN_007077E0 (kind 4): merges `source` into `destination`, both
    // scratch tiles, through a transition mask.
    void blendScratch( const Scratch & source, Scratch & destination, int32_t columnFrom, int32_t columnTo, uint8_t kind, const uint8_t * blob );

    // FUN_0070E8C0: draws a scratch tile lit and opaque wherever its per-column coverage bits
    // (one per source pixel) are set - how heroes4.exe draws a composited road.
    void drawScratchCoverage( Surface & surface, const ClipRect & clip, const Scratch & scratch, int32_t x, int32_t y, const Corners & corners,
                              const std::array<uint32_t, 64> & coverage );

    // The vertex light model (FUN_00406890 / FUN_00414390), verified bit-exact against a live
    // capture of 94,238 vertices (section 32b). `previous`/`next` are the neighbouring heights
    // along the vertex row; pass -1 when that neighbour lies outside the row.
    int32_t vertexLight( int32_t previous, int32_t current, int32_t next );

    // Runs internal consistency checks (masks, light table, known values); returns false and
    // fills `error` on the first failure.
    bool selfTest( std::vector<std::string> & errors );
}
