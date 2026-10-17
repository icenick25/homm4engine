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

#include "object_renderer.h"

#include <algorithm>
#include <string>
#include <vector>

#include "adv_object_model.h"
#include "adv_actor_model.h"
#include "h4c_map_data.h"

namespace
{
    // `opacity` (0..15, the game's scale) scales every pixel's own alpha; 15 draws the image as is.
    void drawImage( TerrainRaster::Surface & surface, const TerrainRaster::ClipRect & clip, const AdvObject::Image & image, const int32_t left, const int32_t top,
                    const int32_t opacity = 15 )
    {
        const int32_t x0 = std::max( clip.left - left, 0 );
        const int32_t y0 = std::max( clip.top - top, 0 );
        const int32_t x1 = std::min( image.width, clip.right - left );
        const int32_t y1 = std::min( image.height, clip.bottom - top );
        for ( int32_t y = y0; y < y1; ++y ) {
            const size_t row = static_cast<size_t>( y ) * static_cast<size_t>( image.width );
            const uint8_t * alpha = image.alpha.data() + row;
            const uint16_t * color = image.color.data() + row;
            uint16_t * dst = surface.pixels.data() + static_cast<size_t>( top + y ) * static_cast<size_t>( surface.width ) + left;
            for ( int32_t x = x0; x < x1; ++x ) {
                const uint8_t a = opacity >= 15 ? alpha[x] : static_cast<uint8_t>( alpha[x] * opacity / 15 );
                if ( a == 0 )
                    continue;
                dst[x] = a >= 15 ? color[x] : TerrainRaster::blendAlpha4( dst[x], color[x], a );
            }
        }
    }

    uint32_t phaseSeed( const uint32_t objectIndex )
    {
        uint32_t h = objectIndex * 0x9E3779B1u + 0x7F4A7C15u;
        h ^= h >> 15;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12;
        return h;
    }

    int32_t slot( const std::vector<int32_t> & slots, const int32_t frame )
    {
        return frame >= 0 && frame < static_cast<int32_t>( slots.size() ) ? slots[static_cast<size_t>( frame )] : -1;
    }
}

namespace ObjectRenderer
{
    uint32_t timeOffset( const size_t objectIndex, const AdvObject::Model & model )
    {
        return phaseSeed( static_cast<uint32_t>( objectIndex ) ) % model.cycleLength();
    }

    bool Scene::framesChanged( const uint32_t fromMs, const uint32_t toMs ) const
    {
        for ( const Entry & entry : entries ) {
            if ( entry.model->frameCount() > 1 && entry.model->frameAt( fromMs, entry.phase ) != entry.model->frameAt( toMs, entry.phase ) )
                return true;
            if ( entry.flag != nullptr && entry.flag->frameAt( fromMs, entry.flagPhase ) != entry.flag->frameAt( toMs, entry.flagPhase ) )
                return true;
        }
        return false;
    }

    void Scene::changedRects( const TerrainRenderer::Camera & camera, const int32_t width, const int32_t height, const uint32_t fromMs, const uint32_t toMs,
                              std::vector<TerrainRaster::ClipRect> & rects ) const
    {
        for ( const Entry & e : entries ) {
            const AdvObject::Model & m = *e.model;
            const int32_t originX = TerrainRenderer::tileTopX( camera, mapSize, e.x, e.y ) - camera.viewLeft + e.pixelX;
            const int32_t originY = TerrainRenderer::tileTopY( camera, mapSize, e.x, e.y ) - camera.viewTop - e.height + e.pixelY;
            // A waving flag redraws its own rectangle (with the object under it, as a full redraw of
            // that area does).
            if ( e.flag != nullptr && e.flag->frameAt( fromMs, e.flagPhase ) != e.flag->frameAt( toMs, e.flagPhase ) ) {
                const int32_t flagX = originX + m.flagX;
                const int32_t flagY = originY + m.flagY;
                const TerrainRaster::ClipRect r{ std::max( flagX + e.flag->boundsLeft, 0 ), std::max( flagY + e.flag->boundsTop, 0 ),
                                                 std::min( flagX + e.flag->boundsRight, width ), std::min( flagY + e.flag->boundsBottom, height ) };
                if ( r.left < r.right && r.top < r.bottom )
                    rects.push_back( r );
            }
            // An entry whose frame is fixed by its owner (a walking hero) never changes with the
            // clock; whoever set it redraws it.
            if ( e.frame >= 0 || m.frameCount() <= 1 || m.frameAt( fromMs, e.phase ) == m.frameAt( toMs, e.phase ) )
                continue;
            const TerrainRaster::ClipRect r{ std::max( originX + m.boundsLeft, 0 ), std::max( originY + m.boundsTop, 0 ), std::min( originX + m.boundsRight, width ),
                                             std::min( originY + m.boundsBottom, height ) };
            if ( r.left < r.right && r.top < r.bottom )
                rects.push_back( r );
        }
    }

    Scene prepare( const H4Map::MapData & map, const int32_t level )
    {
        Scene scene;
        scene.mapSize = map.dimension;
        if ( level < 0 || level >= static_cast<int32_t>( map.levels.size() ) )
            return scene;
        const H4Map::VertexGrid * vertices = level < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( level )] : nullptr;

        // The wall of mountains around a map's rim stands on tiles that do NOT exist: HoMM4 places
        // it just outside the terrain (on "topedge_test" the 12 mountains are at row + col 35..37
        // while the terrain starts at 39). The elevation grid stores no vertex out there, so
        // VertexGrid::height() returns 0 - correct for giving an edge TILE a defined shape, but for
        // an object it drops it to sea level while the terrain beside it is raised 110..150 px, and
        // it sinks behind the map edge. That is the "mountains at the top don't render" report.
        // Such an anchor takes the height of the nearest stored vertex instead.
        const auto anchorHeight = [vertices]( const int32_t row, const int32_t col ) {
            if ( vertices == nullptr )
                return 0;
            if ( vertices->exists( row, col ) )
                return vertices->height( row, col );
            for ( int32_t ring = 1; ring <= 8; ++ring ) {
                int32_t sum = 0, found = 0;
                for ( int32_t dx = -ring; dx <= ring; ++dx ) {
                    for ( int32_t dy = -ring; dy <= ring; ++dy ) {
                        if ( std::max( std::abs( dx ), std::abs( dy ) ) != ring || !vertices->exists( row + dx, col + dy ) )
                            continue;
                        sum += vertices->height( row + dx, col + dy );
                        ++found;
                    }
                }
                if ( found > 0 )
                    return sum / found;
            }
            return 0;
        };

        for ( size_t index = 0; index < map.objects.size(); ++index ) {
            const H4Map::PlacedObject & object = map.objects[index];
            if ( object.level != level )
                continue;
            // Random placeholders are replaced by real objects when a game starts - which
            // H4Map::resolveRandomObjects() does for towns, rewriting them into a concrete castle,
            // and not yet for the rest (monsters, piles, artifacts, dwellings, shrines). Obelisk
            // markers only exist in the editor.
            if ( object.majorType.rfind( "random", 0 ) == 0 || object.majorType == "obelisk_marker" ) {
                ++scene.skipped;
                continue;
            }
            const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( object.name ) );
            if ( model == nullptr ) {
                ++scene.missingModels;
                continue;
            }
            const int32_t height = anchorHeight( object.row, object.col );
            Entry entry{ model, object.row, object.col, height, timeOffset( index, *model ) };
            // An owned object flies its owner's flag where its model has one (heroes4.exe
            // FUN_00411A40: none for colour 6, unowned).
            if ( model->hasFlag && object.owner < 6 ) {
                entry.flag = AdvActor::flagModel( object.owner );
                if ( entry.flag != nullptr )
                    entry.flagPhase = timeOffset( index * 7 + 3, *entry.flag );
            }
            scene.entries.push_back( entry );
        }

        // Painter's order of the object's ANCHOR cell, the same traversal the terrain uses
        // (diagonals x + y, then y - ADVENTURE_MAP.md 33d). The engine used to key on the
        // footprint's BOTTOM cell instead, which pushed every large object forward by its own
        // size: a 4x4 mountain sorted six diagonals later than the cell it stands on, so it was
        // drawn over the mines, huts and monoliths behind it (user's screenshot, 2026-09-20).
        // Anchoring the key is safe here because the game does not let two objects share a
        // footprint cell, so an object's own cells never need to sort against another's.
        std::stable_sort( scene.entries.begin(), scene.entries.end(), [&]( const Entry & a, const Entry & b ) {
            const int32_t da = a.x + a.y;
            const int32_t db = b.x + b.y;
            return da != db ? da < db : a.y < b.y;
        } );
        return scene;
    }

    // Painter's order of the object's ANCHOR cell (see prepare()).
    void sortEntries( std::vector<Entry> & entries )
    {
        std::stable_sort( entries.begin(), entries.end(), []( const Entry & a, const Entry & b ) {
            const int32_t da = a.x + a.y;
            const int32_t db = b.x + b.y;
            return da != db ? da < db : a.y < b.y;
        } );
    }

    std::vector<int32_t> placementFacings( const H4Map::MapData & map )
    {
        // heroes4.exe FUN_005243A0 (an army being placed on the map) steps the game's global LCG
        // (DAT_00AC16F8, state*0x343FD + 0x269EC3) once and faces the army SW (4) when bit 16 of
        // the new state is set, else SE (2). The global starts at 0 and is advanced by every
        // random draw in the session (menus, combat, AI...), so the original's exact values are
        // not reproducible - the engine runs the same step once per army in map order from the
        // game's seed, which gives the same kind of sequence, new for every game (SKILLS.md 6f).
        std::vector<int32_t> facings( map.armies.size(), AdvActor::SE );
        uint32_t state = map.gameSeed;
        for ( int32_t & facing : facings ) {
            state = state * 0x343FDu + 0x269EC3u;
            facing = ( ( state >> 16 ) & 1u ) != 0 ? AdvActor::SW : AdvActor::SE;
        }
        return facings;
    }

    std::map<uint32_t, int32_t> & armyFacings()
    {
        static std::map<uint32_t, int32_t> facings;
        return facings;
    }

    void addArmies( Scene & scene, const H4Map::MapData & map, const int32_t level, const int32_t skipRow, const int32_t skipCol, const ArmyFilter & shown )
    {
        if ( level < 0 || level >= static_cast<int32_t>( map.levels.size() ) )
            return;
        const H4Map::VertexGrid * vertices = level < static_cast<int32_t>( map.vertices.size() ) ? &map.vertices[static_cast<size_t>( level )] : nullptr;
        const std::vector<int32_t> facings = placementFacings( map );

        for ( size_t index = 0; index < map.armies.size(); ++index ) {
            const H4Map::ArmyStack & army = map.armies[index];
            if ( army.level != level )
                continue;
            // The army the player controls is drawn separately, at wherever the hero has walked to.
            if ( ( army.row == skipRow && army.col == skipCol ) || ( shown && !shown( army.row, army.col, army.player ) ) )
                continue;
            // An army on board a ship shows as the ship (drawn below), not as its hero or creatures.
            if ( std::any_of( map.ships.begin(), map.ships.end(),
                              [&army]( const H4Map::Ship & ship ) { return ship.level == army.level && ship.row == army.row && ship.col == army.col; } ) )
                continue;
            // A hero travelling with the army is what the tile shows, so it wins over the escort.
            // Its actor follows from the portrait's custom model (expansion heroes) or else the class
            // and gender, which most maps leave unset because the hero is rolled when the game
            // starts - those fall back to the escort's first creature (ADVENTURE_MAP.md 43s).
            std::string resource;
            if ( army.hasHero ) {
                for ( const H4Map::Hero & hero : map.heroes ) {
                    if ( hero.level == army.level && hero.row == army.row && hero.col == army.col ) {
                        resource = AdvActor::heroResource( hero.mainClass, hero.gender, hero.portrait );
                        break;
                    }
                }
            }
            if ( resource.empty() ) {
                if ( army.creatures.empty() ) {
                    ++scene.skipped;
                    continue;
                }
                // The army's leader (heroes4.exe FUN_0063FF00, SKILLS.md 6i), as when it is played.
                resource = AdvActor::creatureResource( AdvActor::leaderCreature( army.creatures, army.slots ) );
            }
            // Facing: SE or SW, rolled at placement (heroes4.exe FUN_005243A0, heroes included;
            // ADVENTURE_MAP.md 43q).
            const auto turned = armyFacings().find( static_cast<uint32_t>( index ) );
            const int32_t facing = turned != armyFacings().end() ? turned->second : facings[index];
            const AdvObject::Model * model = resource.empty() ? nullptr : AdvActor::objectModel( resource, {}, facing );
            if ( model == nullptr ) {
                ++scene.missingModels;
                continue;
            }
            // ArmyStack is in one-based TileGrid coordinates (h4c_map_data.cpp adds 1); entries, like
            // the placed objects above, are zero-based game coordinates (ADVENTURE_MAP.md 43j).
            const int32_t x = army.row - 1, y = army.col - 1;
            const int32_t height = vertices != nullptr ? vertices->height( x, y ) : 0;
            // The phase spreads the stacks' idle animations, as timeOffset does for objects.
            scene.entries.push_back( { model, x, y, height, timeOffset( map.objects.size() + index, *model ) } );
            scene.entries.back().seeThrough = true;
            // A player's army carries that player's flag (heroes4.exe FUN_00524610 -> FUN_00403FC0;
            // colour 6, neutral, gets none).
            if ( army.player < 6 ) {
                scene.entries.back().flag = AdvActor::flagModel( army.player );
                if ( scene.entries.back().flag != nullptr )
                    scene.entries.back().flagPhase = timeOffset( map.objects.size() + index * 7 + 5, *scene.entries.back().flag );
            }
            // A neutral stack stands in the white highlight ring (heroes4.exe gives one to every
            // army with no owning player - FUN_00524610 -> FUN_004034B0, ADVENTURE_MAP.md 43o).
            // That includes a neutral hero's army: the rule never looks at the hero, and the
            // original draws the ring under them (creature_test.h4c, 2026-09-24).
            // Phase 0: the game creates them all at map load, so they turn in step.
            if ( army.player == 6 ) {
                if ( const AdvObject::Model * ring = AdvActor::neutralRingModel() ) {
                    scene.entries.push_back( { ring, x, y, height, 0 } );
                    scene.entries.back().seeThrough = true; // the ring is part of the army picture (FUN_004033B0)
                }
            }
        }

        // The ships (ADVENTURE_MAP.md 58): placed like any army, so they turn to SE or SW by the
        // same roll (🟡 continued after the armies' rolls; the file interleaves them in the
        // original), and stand in their faction's art with the owner's flag.
        uint32_t state = map.gameSeed;
        for ( size_t i = 0; i < map.armies.size(); ++i )
            state = state * 0x343FDu + 0x269EC3u;
        for ( size_t index = 0; index < map.ships.size(); ++index ) {
            const H4Map::Ship & ship = map.ships[index];
            state = state * 0x343FDu + 0x269EC3u;
            if ( ship.level != level || ( ship.row == skipRow && ship.col == skipCol ) || ( shown && ship.heroOnBoard && !shown( ship.row, ship.col, ship.player ) ) )
                continue;
            const int32_t facing = ( ( state >> 16 ) & 1u ) != 0 ? AdvActor::SW : AdvActor::SE;
            const AdvObject::Model * model = AdvActor::objectModel( AdvActor::shipResource( ship.alignment ), {}, facing );
            if ( model == nullptr ) {
                ++scene.missingModels;
                continue;
            }
            const int32_t x = ship.row - 1, y = ship.col - 1;
            const int32_t height = vertices != nullptr ? vertices->height( x, y ) : 0;
            scene.entries.push_back( { model, x, y, height, timeOffset( map.objects.size() + map.armies.size() + index, *model ) } );
            scene.entries.back().seeThrough = true;
            if ( ship.player < 6 ) {
                scene.entries.back().flag = AdvActor::flagModel( ship.player );
                if ( scene.entries.back().flag != nullptr )
                    scene.entries.back().flagPhase = timeOffset( map.objects.size() + index * 7 + 5, *scene.entries.back().flag );
            }
        }
        sortEntries( scene.entries );
    }

    Stats render( TerrainRaster::Surface & surface, const Scene & scene, const TerrainRenderer::Camera & camera, const uint32_t timeMs )
    {
        return render( surface, scene, camera, timeMs, TerrainRaster::ClipRect{ 0, 0, surface.width, surface.height } );
    }

    Stats render( TerrainRaster::Surface & surface, const Scene & scene, const TerrainRenderer::Camera & camera, const uint32_t timeMs,
                  const TerrainRaster::ClipRect & requestedClip )
    {
        return render( surface, scene, camera, timeMs, requestedClip, {} );
    }

    Stats render( TerrainRaster::Surface & surface, const Scene & scene, const TerrainRenderer::Camera & camera, const uint32_t timeMs,
                  const TerrainRaster::ClipRect & requestedClip, const std::vector<Entry> & extra )
    {
        Stats stats;
        stats.missingModels = scene.missingModels;
        stats.skipped = scene.skipped;
        const TerrainRaster::ClipRect clip{ std::max( requestedClip.left, 0 ), std::max( requestedClip.top, 0 ), std::min( requestedClip.right, surface.width ),
                                            std::min( requestedClip.bottom, surface.height ) };
        if ( surface.pixels.empty() || clip.left >= clip.right || clip.top >= clip.bottom )
            return stats;

        struct Visible
        {
            const AdvObject::Model * model;
            int32_t originX; // surface position of the anchor's top vertex, raised by its height
            int32_t originY;
            int32_t frame;
            int32_t diagonal; // anchor x + y (+ the entry's depthBoost): the base of its sort keys
            bool seeThrough;
            const AdvObject::Model * flag;
            int32_t flagFrame;
            bool onDeck;
        };
        std::vector<Visible> visible;
        visible.reserve( 512 );
        const auto consider = [&]( const Entry & e ) {
            const int32_t originX = TerrainRenderer::tileTopX( camera, scene.mapSize, e.x, e.y ) - camera.viewLeft + e.pixelX;
            const int32_t originY = TerrainRenderer::tileTopY( camera, scene.mapSize, e.x, e.y ) - camera.viewTop - e.height + e.pixelY;
            const AdvObject::Model & m = *e.model;
            const auto outside = [&clip]( const int32_t left, const int32_t top, const int32_t right, const int32_t bottom ) {
                return right <= clip.left || left >= clip.right || bottom <= clip.top || top >= clip.bottom;
            };
            // A flag can stick out past its object's own art, so a repaint of just the flag's
            // rectangle (changedRects) must still find the object that carries it.
            const bool flagOutside = e.flag == nullptr
                                     || outside( originX + m.flagX + e.flag->boundsLeft, originY + m.flagY + e.flag->boundsTop, originX + m.flagX + e.flag->boundsRight,
                                                 originY + m.flagY + e.flag->boundsBottom );
            if ( outside( originX + m.boundsLeft, originY + m.boundsTop, originX + m.boundsRight, originY + m.boundsBottom ) && flagOutside )
                return;
            if ( m.frameCount() > 1 )
                ++stats.animated;
            visible.push_back( { e.model, originX, originY, e.frame >= 0 ? e.frame : m.frameAt( timeMs, e.phase ), e.x + e.y + e.depthBoost, e.seeThrough, e.flag,
                                 e.flag != nullptr ? e.flag->frameAt( timeMs, e.flagPhase ) : -1, e.onDeck } );
        };
        for ( const Entry & e : scene.entries )
            consider( e );
        for ( const Entry & e : extra )
            consider( e );

        const auto draw = [&surface]( const Visible & v, const int32_t imageIndex, const TerrainRaster::ClipRect & area, const int32_t opacity = 15 ) {
            const AdvObject::Image * image = v.model->image( imageIndex );
            if ( image == nullptr )
                return false;
            drawImage( surface, area, *image, v.originX + v.model->offsetX + image->left, v.originY + v.model->offsetY + image->top, opacity );
            return true;
        };
        // The static base image (if any) under the current animation frame's image, then the owner's
        // flag: heroes4.exe's FUN_0044B200 puts its frame at the object's anchor + (flagX, flagY) less
        // the flag's pin, which the flag model's images already hold. The point is NOT shifted by the
        // model's offsetX / offsetY (a sawmill's (-27, 0) lies on its roof; with the offset it fell
        // 103 px left of the building).
        const auto drawObject = [&]( const Visible & v, const TerrainRaster::ClipRect & area, const int32_t opacity = 15 ) {
            const bool base = draw( v, v.model->baseFrame, area, opacity );
            const bool drawn = draw( v, slot( v.model->frameImages, v.frame ), area, opacity ) || base;
            if ( v.flag != nullptr ) {
                if ( const AdvObject::Image * image = v.flag->image( slot( v.flag->frameImages, v.flagFrame ) ) )
                    drawImage( surface, area, *image, v.originX + v.model->flagX + image->left,
                               v.originY + v.model->flagY + image->top, opacity );
            }
            return drawn;
        };

        for ( const Visible & v : visible )
            if ( v.model->isBackground && drawObject( v, clip ) )
                ++stats.objectsDrawn;
        for ( const Visible & v : visible ) {
            if ( v.model->isBackground || v.onDeck )
                continue;
            draw( v, v.model->baseShadow, clip );
            draw( v, slot( v.model->shadowImages, v.frame ), clip );
        }

        // Standing objects are drawn in 32 px screen columns, each sorted on its own depth
        // (ADVENTURE_MAP.md 43m): column k of an object sorts at anchor diagonal +
        // columnDepth[k]. So a building covers a creature only in the columns where its front
        // really is further forward, instead of the whole object sorting on one cell - which
        // put creatures standing beside a building over it (user's windmill / alchemist's lab
        // screenshot). Columns sit on one global grid (every anchor's top vertex is a multiple of
        // 32 px from the next), so slices of different objects in one column line up exactly.
        struct Slice
        {
            int32_t key;
            uint32_t rank; // index into `visible`: the old anchor order breaks ties
            int32_t left;
            int32_t right;
        };
        std::vector<Slice> slices;
        slices.reserve( visible.size() * 4 );
        for ( size_t i = 0; i < visible.size(); ++i ) {
            const Visible & v = visible[i];
            if ( v.model->isBackground )
                continue;
            for ( size_t k = 0; k < v.model->columnDepth.size(); ++k ) {
                const int32_t left = std::max( clip.left, v.originX + 32 * ( v.model->columnFirst + static_cast<int32_t>( k ) ) );
                const int32_t right = std::min( clip.right, v.originX + 32 * ( v.model->columnFirst + static_cast<int32_t>( k ) + 1 ) );
                if ( left < right )
                    slices.push_back( { v.diagonal + v.model->columnDepth[k], static_cast<uint32_t>( i ), left, right } );
            }
        }
        // Something standing on a bridge's deck is on top of the bridge: each of its slices sorts no
        // earlier than any bridge slice it overlaps (same column, overlapping height), and after it
        // on a tie. The bridge's slices keep their own depths, so their front edge - several
        // diagonals forward - cut the tips off the path arrows on the deck.
        const auto isBridge = []( const AdvObject::Model & m ) {
            return m.majorType.size() == 6 && std::equal( m.majorType.begin(), m.majorType.end(), "bridge", []( const char a, const char b ) {
                       return std::tolower( static_cast<unsigned char>( a ) ) == b;
                   } );
        };
        for ( Slice & s : slices ) {
            const Visible & v = visible[s.rank];
            if ( !v.onDeck )
                continue;
            for ( const Slice & other : slices ) {
                const Visible & o = visible[other.rank];
                if ( !isBridge( *o.model ) || other.right <= s.left || other.left >= s.right )
                    continue;
                if ( o.originY + o.model->boundsBottom <= v.originY + v.model->boundsTop || o.originY + o.model->boundsTop >= v.originY + v.model->boundsBottom )
                    continue;
                s.key = std::max( s.key, other.key );
            }
        }
        std::sort( slices.begin(), slices.end(), [&visible]( const Slice & a, const Slice & b ) {
            if ( a.key != b.key )
                return a.key < b.key;
            const bool deckA = visible[a.rank].onDeck, deckB = visible[b.rank].onDeck;
            return deckA != deckB ? deckB : a.rank < b.rank;
        } );
        std::vector<uint8_t> counted( visible.size(), 0 );
        for ( const Slice & s : slices ) {
            const Visible & v = visible[s.rank];
            if ( v.onDeck ) {
                draw( v, v.model->baseShadow, { s.left, clip.top, s.right, clip.bottom } );
                draw( v, slot( v.model->shadowImages, v.frame ), { s.left, clip.top, s.right, clip.bottom } );
            }
            if ( drawObject( v, { s.left, clip.top, s.right, clip.bottom } ) && counted[s.rank] == 0 ) {
                counted[s.rank] = 1;
                ++stats.objectsDrawn;
            }
        }

        // Armies behind objects show through (heroes4.exe FUN_0077FD10, ADVENTURE_MAP.md 43u). The
        // game draws the map in 32x32 px blocks on the map's pixel grid; in each block it walks
        // the block's slices from the front back, and once it has passed a slice that is not an
        // army, it draws every army slice behind it again, over everything, at opacity 8 of 15.
        // An army's uncovered pixels blend with themselves, so only the covered parts change.
        // Here each army slice is cut into 32 px rows on the map grid, and a row is redrawn when a
        // non-army slice drawn after it (in front) overlaps it. Overlap, not the same column: a
        // walking hero slides off the 32 px grid, so its slices straddle the objects' columns.
        constexpr int32_t seeThroughOpacity = 8;
        const auto top = [&]( const Slice & s ) { return visible[s.rank].originY + visible[s.rank].model->boundsTop; };
        const auto bottom = [&]( const Slice & s ) { return visible[s.rank].originY + visible[s.rank].model->boundsBottom; };
        const int32_t blockOrigin = -( ( camera.viewTop % 32 ) + 32 ) % 32; // surface y of a 32 px map-grid line
        for ( size_t j = 0; j < slices.size(); ++j ) {
            const Slice & army = slices[j];
            if ( !visible[army.rank].seeThrough )
                continue;
            const int32_t from = std::max( clip.top, top( army ) ), to = std::min( clip.bottom, bottom( army ) );
            for ( int32_t blockTop = from - ( ( from - blockOrigin ) % 32 + 32 ) % 32; blockTop < to; blockTop += 32 ) {
                const int32_t blockBottom = blockTop + 32;
                bool covered = false;
                for ( size_t k = j + 1; k < slices.size() && !covered; ++k ) {
                    const Slice & s = slices[k];
                    covered = !visible[s.rank].seeThrough && s.left < army.right && army.left < s.right && top( s ) < blockBottom && blockTop < bottom( s );
                }
                if ( covered )
                    drawObject( visible[army.rank], { army.left, std::max( blockTop, clip.top ), army.right, std::min( blockBottom, clip.bottom ) }, seeThroughOpacity );
            }
        }
        return stats;
    }

    Stats render( TerrainRaster::Surface & surface, const H4Map::MapData & map, const int32_t level, const TerrainRenderer::Camera & camera, const uint32_t timeMs )
    {
        return render( surface, prepare( map, level ), camera, timeMs );
    }
}
