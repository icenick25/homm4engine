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

#include "combat_armies.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <utility>

#include "adv_actor_model.h"
#include "adv_object_model.h"
#include "combat_effects.h"
#include "combat_melee.h"
#include "combat_siege.h"
#include "game_assets.h"
#include "h4d_file.h"
#include "image.h"
#include "ui_text.h"

namespace
{
    using Stack = Game::CombatArmy::Stack;
    using CombatArmies::Figure;
    using Slots = std::array<Stack, 7>;

    // FUN_006246F0, DAT_00AAE8B8: {row, col} of each army slot, per formation and side (COMBAT.md 10a).
    // 0 loose, 1 tight, 2 square; 3 and 4 the defender in a siege, 5 a bridge battle.
    using Place = std::pair<int32_t, int32_t>;
    constexpr std::array<std::array<std::array<Place, 7>, 2>, 6> formationSlots{ {
        { { { { { 76, 51 }, { 85, 55 }, { 76, 60 }, { 85, 64 }, { 76, 69 }, { 85, 73 }, { 76, 78 } } },
            { { { 33, 32 }, { 24, 37 }, { 33, 41 }, { 24, 46 }, { 33, 50 }, { 24, 55 }, { 33, 59 } } } } },
        { { { { { 77, 54 }, { 84, 57 }, { 77, 61 }, { 84, 64 }, { 77, 68 }, { 84, 71 }, { 77, 75 } } },
            { { { 32, 35 }, { 25, 39 }, { 32, 42 }, { 25, 46 }, { 32, 49 }, { 25, 53 }, { 32, 56 } } } } },
        { { { { { 77, 57 }, { 84, 57 }, { 77, 64 }, { 84, 64 }, { 77, 71 }, { 84, 71 }, { 91, 64 } } },
            { { { 32, 39 }, { 25, 39 }, { 32, 46 }, { 25, 46 }, { 32, 53 }, { 25, 53 }, { 18, 46 } } } } },
        { { { { { 76, 51 }, { 85, 55 }, { 76, 60 }, { 85, 64 }, { 76, 69 }, { 85, 73 }, { 76, 78 } } },
            { { { 43, 23 }, { 43, 31 }, { 43, 40 }, { 43, 49 }, { 43, 57 }, { 43, 67 }, { 43, 74 } } } } },
        { { { { { 76, 51 }, { 85, 55 }, { 76, 60 }, { 85, 64 }, { 76, 69 }, { 85, 73 }, { 76, 78 } } },
            { { { 43, 23 }, { 36, 38 }, { 43, 40 }, { 25, 50 }, { 43, 57 }, { 36, 61 }, { 43, 74 } } } } },
        { { { { { 71, 41 }, { 78, 48 }, { 71, 48 }, { 78, 55 }, { 71, 55 }, { 78, 62 }, { 71, 62 } } },
            { { { 31, 62 }, { 24, 55 }, { 31, 55 }, { 24, 48 }, { 31, 48 }, { 24, 41 }, { 31, 41 } } } } },
    } };

    // DAT_009842A8: the slots the computer fills first - kind 0 (melee) to the front, kind 1 (shooters and
    // heroes) behind.
    constexpr std::array<std::array<size_t, 7>, 2> arrangeOrder{ { { 2, 4, 0, 6, 3, 1, 5 }, { 3, 1, 5, 2, 4, 0, 6 } } };

    int32_t kindOf( const Stack & stack )
    {
        return stack.hero || stack.ranged ? 1 : 0;
    }

    int32_t countOf( const Stack & stack )
    {
        return stack.hero ? 1 : stack.count;
    }

    // vtable +0x2C: a slot takes a stack when it is empty or holds the same creature (they merge).
    bool accepts( const Stack & slot, const Stack & stack )
    {
        return slot.empty() || ( !slot.hero && !stack.hero && slot.creature == stack.creature );
    }

    // FUN_0063FAA0 with a slot given.
    void put( Slots & slots, const size_t at, const Stack & stack )
    {
        if ( slots[at].empty() )
            slots[at] = stack;
        else if ( accepts( slots[at], stack ) )
            slots[at].count += stack.count;
    }

    // FUN_0062DA90: the computer's arrangement of `slots` against an enemy of `enemy`.
    void arrange( Slots & slots, const Slots & enemy )
    {
        const Slots copy = slots;
        slots = {};
        std::array<int32_t, 2> perKind{};
        for ( const Stack & stack : copy ) {
            if ( stack.empty() )
                continue;
            const int32_t kind = kindOf( stack );
            ++perKind[static_cast<size_t>( kind )];
            const auto & order = arrangeOrder[static_cast<size_t>( kind )];
            size_t at = order.back();
            for ( const size_t candidate : order )
                if ( accepts( slots[candidate], stack ) ) {
                    at = candidate;
                    break;
                }
            put( slots, at, stack );
        }

        int32_t own = 0, alive = 0, theirs = 0;
        for ( const Stack & stack : slots )
            if ( !stack.empty() ) {
                ++own;
                alive += countOf( stack ) > 0 ? 1 : 0;
            }
        for ( const Stack & stack : enemy )
            theirs += !stack.empty() && countOf( stack ) > 0 ? 1 : 0;
        int32_t missing = theirs - own;
        if ( missing <= 0 || alive == 0 )
            return;
        // Big stacks split until the sides have as many stacks: a melee one into at most 4, a shooter
        // into at most 3, the parts as equal as the count allows (the slot keeps the remainder).
        std::array<bool, 7> done{};
        for ( size_t s = 0; s < slots.size(); ++s ) {
            if ( done[s] || slots[s].empty() )
                continue;
            const int32_t kind = kindOf( slots[s] );
            const auto & order = arrangeOrder[static_cast<size_t>( kind )];
            if ( countOf( slots[s] ) > 1 ) {
                const int32_t most = std::min( kind != 0 ? 3 : 4, missing + 1 );
                int32_t parts = 1;
                for ( int32_t j = 0; j < most; ++j )
                    if ( order[static_cast<size_t>( j )] != s && accepts( slots[order[static_cast<size_t>( j )]], slots[s] ) )
                        ++parts;
                parts = std::min( parts, countOf( slots[s] ) );
                parts = std::min( parts, most / std::max( perKind[static_cast<size_t>( kind )], 1 ) );
                if ( parts > 1 ) {
                    missing -= parts - 1;
                    size_t j = 0;
                    for ( int32_t divisor = parts; divisor > 1; --divisor ) {
                        size_t at = 7;
                        while ( j < order.size() ) {
                            const size_t candidate = order[j++];
                            if ( candidate != s && accepts( slots[candidate], slots[s] ) ) {
                                at = candidate;
                                break;
                            }
                        }
                        if ( at == 7 )
                            break;
                        Stack part = slots[s];
                        part.count = slots[s].count / divisor;
                        put( slots, at, part );
                        done[at] = true;
                        slots[s].count -= part.count;
                    }
                }
            }
            done[s] = true;
            --perKind[static_cast<size_t>( kind )];
        }
    }

    // The game's LCG for the figures' first frames (DAT_00AC16F8; seeded from the battle here).
    class Lcg
    {
    public:
        explicit Lcg( const uint32_t seed )
            : _state( seed )
        {}

        int32_t operator()()
        {
            _state = _state * 0x343FD + 0x269EC3;
            return static_cast<int32_t>( ( _state >> 16 ) & 0x7FFF );
        }

    private:
        uint32_t _state;
    };

    class Placer
    {
    public:
        explicit Placer( const std::vector<CombatObstacles::Obstacle> & obstacles )
        {
            // The cells blocked before anyone stands there: FUN_00562E90's and the blocking obstacles'.
            for ( const CombatObstacles::Obstacle & obstacle : obstacles ) {
                if ( !obstacle.blocking || obstacle.flat )
                    continue;
                for ( const auto & cell : CombatObstacles::cellsOf( obstacle ) )
                    _blocked.emplace( cell );
            }
        }

        // FUN_005653C0: the figure's disk at (row, col) on the grid, on no blocked cell and no other figure.
        bool fits( const std::vector<Figure> & figures, const size_t self, const int32_t row, const int32_t col ) const
        {
            const Figure & figure = figures[self];
            const std::vector<uint8_t> mask = CombatObstacles::footprint( figure.size );
            for ( int32_t i = 0; i < figure.size; ++i )
                for ( int32_t j = 0; j < figure.size; ++j ) {
                    if ( !mask[static_cast<size_t>( i * figure.size + j )] )
                        continue;
                    const int32_t r = row + i, c = col + j;
                    if ( !CombatObstacles::insideGrid( r, c ) || CombatObstacles::edgeCell( r, c ) || _blocked.count( { r, c } ) != 0 )
                        return false;
                    for ( size_t other = 0; other < figures.size(); ++other )
                        if ( other != self && covers( figures[other], r, c ) )
                            return false;
                }
            return true;
        }

        // FUN_0062E830: `mover` steps towards `target`'s centre while it fits, at most `steps` steps.
        bool closeIn( std::vector<Figure> & figures, const int32_t side, const size_t moverSlot, const size_t targetSlot, int32_t steps ) const
        {
            const auto find = [&]( const size_t slot ) -> int32_t {
                for ( size_t i = 0; i < figures.size(); ++i )
                    if ( figures[i].side == side && figures[i].slot == static_cast<int32_t>( slot ) )
                        return static_cast<int32_t>( i );
                return -1;
            };
            const int32_t a = find( moverSlot ), b = find( targetSlot );
            if ( a < 0 || b < 0 )
                return false;
            Figure & mover = figures[static_cast<size_t>( a )];
            const Figure & target = figures[static_cast<size_t>( b )];
            const auto sign = []( const int32_t v ) { return v < 0 ? -1 : v > 0 ? 1 : 0; };
            const int32_t dr = sign( ( target.row * 16 + target.size * 8 - mover.row * 16 - mover.size * 8 ) / 16 );
            const int32_t dc = sign( ( target.col * 16 + target.size * 8 - mover.col * 16 - mover.size * 8 ) / 16 );
            int32_t r = mover.row, c = mover.col;
            while ( true ) {
                r += dr;
                c += dc;
                if ( !fits( figures, static_cast<size_t>( a ), r, c ) )
                    break;
                if ( steps-- == 0 )
                    break;
            }
            r -= dr;
            c -= dc;
            if ( r == mover.row && c == mover.col )
                return false;
            mover.row = r;
            mover.col = c;
            return true;
        }

    private:
        static bool covers( const Figure & figure, const int32_t r, const int32_t c )
        {
            const int32_t i = r - figure.row, j = c - figure.col;
            if ( i < 0 || j < 0 || i >= figure.size || j >= figure.size )
                return false;
            return CombatObstacles::footprint( figure.size )[static_cast<size_t>( i * figure.size + j )] != 0;
        }

        std::set<std::pair<int32_t, int32_t>> _blocked;
    };

    const AdvObject::Model * waitModel( const std::string & figure, const int32_t facing )
    {
        // Action 14 (wait); the model starts on 13 (base_frame) when it has one, but placing sets wait.
        if ( const AdvObject::Model * model = AdvActor::combatObjectModel( figure, "wait", facing ) )
            return model;
        return AdvActor::combatObjectModel( figure, "base_frame", facing );
    }

    // The label art of a player colour: layers.icons.combat_labels.<colour>.
    struct LabelArt
    {
        engine4heroes::Sprite frame;
        std::vector<engine4heroes::Sprite> selected; // "selected_1".."selected_8": the acting stack's label
        engine4heroes::Rect text{ 0, 0, 0, 0 };
        engine4heroes::Rect bars{ 0, 0, 0, 0 };
        bool loaded{ false };
    };

    std::vector<std::pair<std::string, engine4heroes::Sprite>> namedLayers( const std::string & resource )
    {
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        if ( data.empty() )
            return {};
        std::vector<std::string> names;
        std::vector<engine4heroes::Sprite> images = File::getImages( resource, data, &names );
        std::vector<std::pair<std::string, engine4heroes::Sprite>> layers;
        for ( size_t i = 0; i < images.size(); ++i ) {
            std::string name = i < names.size() ? names[i] : std::string();
            std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
            layers.emplace_back( name, std::move( images[i] ) );
        }
        return layers;
    }

    const LabelArt & labelArt( const uint8_t colour )
    {
        static std::map<uint8_t, LabelArt> cache;
        LabelArt & art = cache[colour];
        if ( art.loaded )
            return art;
        art.loaded = true;
        static constexpr std::array<const char *, 7> names{ "red", "blue", "green", "orange", "purple", "teal", "gray" };
        for ( auto & [name, sprite] : namedLayers( std::string( "layers.icons.combat_labels." ) + names[std::min<size_t>( colour, 6 )] + ".h4d" ) ) {
            if ( name == "frame_1" )
                art.frame = sprite;
            else if ( name.rfind( "selected_", 0 ) == 0 )
                art.selected.push_back( sprite );
            else if ( name == "text" )
                art.text = { sprite.x(), sprite.y(), sprite.width(), sprite.height() };
            else if ( name == "health_bar" )
                art.bars = { sprite.x(), sprite.y(), sprite.width(), sprite.height() };
        }
        return art;
    }

    // layers.icons.combat_labels.health: a hero's bars.
    const std::vector<std::pair<std::string, engine4heroes::Sprite>> & healthArt()
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> art = namedLayers( "layers.icons.combat_labels.health.h4d" );
        return art;
    }
}

namespace CombatArmies
{
    const AdvObject::Model * poseModel( const Figure & figure )
    {
        if ( figure.stack.figure.empty() )
            return nullptr;
        if ( figure.action == "wait" )
            return figure.model != nullptr && figure.facing == ( figure.side == 0 ? AdvActor::NE : AdvActor::SW ) ? figure.model
                                                                                                               : waitModel( figure.stack.figure, figure.facing );
        // An action without art in this facing: the nearest facing that has it (some actions have only the four
        // diagonals), else the wait.
        for ( const int32_t turn : { 0, 1, -1, 2, -2, 3, -3, 4 } ) {
            const int32_t facing = ( figure.facing + turn + AdvActor::FacingCount ) % AdvActor::FacingCount;
            if ( const AdvObject::Model * model = AdvActor::combatObjectModel( figure.stack.figure, figure.action, facing ) )
                return model;
        }
        return waitModel( figure.stack.figure, figure.facing );
    }

    Armies place( const Game::CombatSetup & setup, const std::vector<CombatObstacles::Obstacle> & obstacles, const uint32_t seed )
    {
        Armies result;
        result.sides = { setup.attacker, setup.defender };
        Placer placer( obstacles );
        Lcg random( seed ^ 0x2545F491u );
        for ( int32_t side = 0; side < 2; ++side ) {
            Game::CombatArmy & army = result.sides[static_cast<size_t>( side )];
            if ( army.computer )
                arrange( army.slots, result.sides[static_cast<size_t>( 1 - side )].slots );
            // FUN_0062D930: formation 5 is the bridge battle's (the site on a bridge deck, battle +0x20), not a ship battle's (K9). C16a: the
            // defender of a town with walls stands in formation 3 (fort, citadel) or 4 (castle) - the castle level is its army's (vtable +0x14).
            const int32_t own = std::clamp( army.formation, 0, 2 );
            // C16f: a bridge battle (battle kind 0 with the site on a deck) puts both sides in formation 5.
            const int32_t formation = setup.bridge && !setup.atSea ? 5 : side == 1 ? CombatSiege::defenderFormation( setup.castleLevel, own ) : own;
            const auto & places = formationSlots[static_cast<size_t>( formation )][static_cast<size_t>( side )];
            for ( size_t slot = 0; slot < army.slots.size(); ++slot ) {
                const Stack & stack = army.slots[slot];
                if ( stack.empty() || countOf( stack ) <= 0 )
                    continue;
                Figure figure;
                figure.side = side;
                figure.slot = static_cast<int32_t>( slot );
                figure.stack = stack;
                figure.startCount = stack.count; // C10f: the stack's own count at the start (+0xA4), for resurrection
                figure.wounds = std::max( 0, stack.wounds );
                // A2: the boosts cast on the map last the whole battle (turns -1: never counted down).
                // COMBAT.md 17a: each with the member's power for it (FUN_0040CCD0) - what Guardian Angel can bring back.
                for ( const int32_t effect : stack.effects )
                    figure.effects.push_back( { effect, -1, effect == CombatEffects::GUARDIAN_ANGEL ? CombatEffects::guardianAngelPower( figure ) : 0 } );
                if ( const AdvActor::Model * actor = stack.figure.empty() ? nullptr : AdvActor::combatModel( stack.figure ) ) {
                    figure.size = std::max( actor->combatSize, 1 );
                    figure.height = actor->combatHeight;
                }
                figure.row = places[slot].first - ( figure.size - 1 ) / 2;
                figure.col = places[slot].second - ( figure.size - 1 ) / 2;
                // FUN_005D57C0: the attacker faces NE, the defender SW.
                figure.facing = side == 0 ? AdvActor::NE : AdvActor::SW;
                figure.model = stack.figure.empty() ? nullptr : waitModel( stack.figure, figure.facing );
                // FUN_00564500: a random first frame when the wait has more than one.
                if ( figure.model != nullptr && figure.model->frameCount() > 1 ) {
                    const int32_t frame = random() % figure.model->frameCount();
                    figure.phase = static_cast<uint32_t>( frame * 1000 / std::max<int32_t>( figure.model->animationSpeed, 1 ) + 1 );
                }
                figure.colour = army.player < 6 ? army.player : 6;
                result.figures.push_back( std::move( figure ) );
            }
            // Tight and square formations close ranks (FUN_0062DF10's tail; army slots).
            if ( formation == 1 ) {
                bool moved = placer.closeIn( result.figures, side, 2, 4, 1 );
                while ( moved ) {
                    if ( !placer.closeIn( result.figures, side, 4, 2, 1 ) )
                        break;
                    moved = placer.closeIn( result.figures, side, 2, 4, 1 );
                }
                for ( const auto & [mover, target] : { std::pair<size_t, size_t>{ 0, 2 }, { 6, 4 }, { 1, 3 }, { 5, 3 } } )
                    placer.closeIn( result.figures, side, mover, target, 100 );
            }
            else if ( formation == 2 ) {
                for ( const auto & [mover, target] : { std::pair<size_t, size_t>{ 2, 3 }, { 0, 2 }, { 4, 2 }, { 1, 3 }, { 5, 3 }, { 6, 3 }, { 0, 1 }, { 4, 5 } } )
                    placer.closeIn( result.figures, side, mover, target, 100 );
            }
        }
        // C16d, FUN_0062DF10's castle check (FUN_00577960 -> FUN_005F6C00): a stack placed on an archer tower stands on it, raised.
        for ( Figure & figure : result.figures )
            CombatSiege::settle( figure );
        return result;
    }

    std::vector<CombatObstacles::Sprite> sprites( const Battlefield::Field & field, const Armies & armies )
    {
        std::vector<CombatObstacles::Sprite> result;
        for ( size_t index = 0; index < armies.figures.size(); ++index ) {
            const Figure & figure = armies.figures[index];
            // FUN_005F4480 / FUN_005F4200 (FUN_005F4220): combat_object.active_shadow.<size> under the acting stack,
            // combat_object.target_shadow.<size> under a stack the mouse's action would hit - flat.
            for ( const auto & [shown, name] : { std::pair<bool, const char *>{ figure.active, "active_shadow" }, { figure.targeted, "target_shadow" } } ) {
                if ( !shown )
                    continue;
                const AdvObject::Model * marker
                    = CombatObstacles::objectModel( std::string( "combat_object." ) + name + "." + std::to_string( std::clamp( figure.size, 2, 7 ) ) + ".h4d" );
                if ( marker != nullptr ) {
                    CombatObstacles::Sprite sprite = CombatObstacles::standingAt( field, marker, figure.positionX(), figure.positionY(), figure.size );
                    sprite.flat = true;
                    sprite.y -= figure.raise; // C16d: on its tower
                    result.push_back( sprite );
                }
            }
            const AdvObject::Model * model = poseModel( figure );
            if ( model == nullptr )
                continue;
            CombatObstacles::Sprite sprite = CombatObstacles::standingAt( field, model, figure.positionX(), figure.positionY(), figure.size );
            sprite.phase = figure.phase;
            // C16d: a stack on a tower stands its height up, drawn after it by its centre (settle puts it a step in front of the tower's).
            if ( figure.raised ) {
                sprite.y -= figure.raise;
            }
            sprite.frame = figure.frame;
            sprite.owner = static_cast<int32_t>( index );
            result.push_back( sprite );
        }
        return result;
    }

    void drawLabels( engine4heroes::Image & output, const Battlefield::Field & field, const Armies & armies, const int32_t left, const int32_t top,
                     const double scaleX, const double scaleY, const uint32_t timeMs )
    {
        // FUN_00601840: over the footprint's centre, 52 px plus the creature's height above the ground;
        // FUN_005673C0 moves a label that would overlap one placed before it down below that one.
        std::vector<engine4heroes::Rect> placed;
        for ( const Figure & figure : armies.figures ) {
            if ( figure.stack.count <= 0 )
                continue; // a dead stack (C6) has no label
            const LabelArt & art = labelArt( figure.colour );
            if ( art.frame.width() <= 0 )
                continue;
            const int32_t centreX = figure.positionX() + figure.size * 8, centreY = figure.positionY() + figure.size * 8;
            const int32_t z = CombatObstacles::heightAt( field, centreX, centreY ) + 52 + figure.height + figure.raise;
            const int32_t fieldX = centreY - centreX + Battlefield::fieldWidth / 2;
            const int32_t fieldY = ( centreX + centreY ) / 2 - ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - z + field.viewRaise;
            engine4heroes::Rect box{ left + static_cast<int32_t>( std::lround( fieldX * scaleX ) ) - art.frame.width() / 2,
                                     top + static_cast<int32_t>( std::lround( fieldY * scaleY ) ) - art.frame.height() / 2, art.frame.width(), art.frame.height() };
            box.y = std::max( box.y, top );
            for ( bool moved = true; moved; ) {
                moved = false;
                for ( const engine4heroes::Rect & other : placed )
                    if ( box.x < other.x + other.width && other.x < box.x + box.width && box.y < other.y + other.height && other.y < box.y + box.height ) {
                        box.y = other.y + other.height + 1;
                        moved = true;
                    }
            }
            placed.push_back( box );
            // The frame's offsets inside the label file place the text box and the hero's bars.
            int32_t originX = box.x - art.frame.x(), originY = box.y - art.frame.y();
            if ( figure.active && !art.selected.empty() ) {
                // The acting stack's label: the "selected" frames (label +0xE4 = 1), their union centred on the point
                // like the plain frames' (FUN_006016D0); 🟡 at 10 frames a second.
                int32_t unionTop = art.selected.front().y(), unionBottom = unionTop;
                for ( const engine4heroes::Sprite & sprite : art.selected ) {
                    unionTop = std::min( unionTop, sprite.y() );
                    unionBottom = std::max( unionBottom, sprite.y() + sprite.height() );
                }
                originY += ( art.frame.y() + art.frame.height() / 2 ) - ( unionTop + unionBottom ) / 2;
                const engine4heroes::Sprite & shown = art.selected[( timeMs / 100 ) % art.selected.size()];
                engine4heroes::Blit( shown, output, originX + shown.x(), originY + shown.y() );
            }
            else {
                engine4heroes::Blit( art.frame, output, box.x, box.y );
            }
            if ( figure.stack.hero ) {
                // FUN_00601260: the bars are the art cut at current / most - hit points left (hit points - wounds) over a creature's hit
                // points, spell points over the most - from the left (FUN_006010F0, truncated). 🟡 The artifacts' terms (C11b).
                CombatMelee::Numbers numbers;
                const bool known = CombatMelee::numbers( figure, numbers );
                for ( const auto & [name, sprite] : healthArt() ) {
                    int32_t shown = sprite.width();
                    if ( name == "health_bar" && known )
                        shown = sprite.width() * std::clamp( numbers.hitPoints - figure.wounds, 0, numbers.hitPoints ) / std::max( numbers.hitPoints, 1 );
                    else if ( name == "mana_bar" )
                        shown = sprite.width() * std::clamp( figure.stack.spellPoints, 0, std::max( figure.stack.maxSpellPoints, 1 ) ) / std::max( figure.stack.maxSpellPoints, 1 );
                    if ( shown > 0 )
                        engine4heroes::Blit( sprite, 0, 0, output, originX + art.bars.x + sprite.x(), originY + art.bars.y + sprite.y(), shown, sprite.height() );
                }
            }
            else {
                const engine4heroes::Text text( std::to_string( figure.stack.count ),
                                                { engine4heroes::fontForBoxHeight( art.text.height ), engine4heroes::FontColor::WHITE } );
                text.draw( originX + art.text.x + ( art.text.width - text.width() ) / 2, originY + art.text.y + ( art.text.height - text.height() ) / 2, output );
            }
        }
    }
}
