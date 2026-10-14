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

#include "adv_object_model.h"
#include "image.h"

// The adventure map's creatures, heroes and ships: "adv_actor.<name>.h4d" (ADVENTURE_MAP.md 43).
// An adv_actor holds no pixels at all - it is an INDEX of action groups ("wait", "walk", ...),
// each with its own frame rate and, per group, the eight facings' "actor_sequence.*" resource
// names. Those sequence files hold the frames.
namespace AdvActor
{
    // The eight facings, in the order the file stores them.
    enum Facing : int32_t
    {
        NE = 0,
        E,
        SE,
        S,
        SW,
        W,
        NW,
        N,
        FacingCount
    };

    struct ActionGroup
    {
        std::string name; // "wait", "walk", "attack", ...
        int32_t fps{ 0 }; // frames per second for this action
        // A combat action's key frame (COMBAT.md 12f): the strike lands when the animation reaches it.
        int32_t keyFrame{ 0 };
        // The "actor_sequence." resource of each facing, without the prefix and extension.
        // An empty name means the game mirrors another facing rather than storing its own art.
        std::array<std::string, FacingCount> facings;
    };

    struct Model
    {
        int16_t fileType{ 0 };
        uint8_t fileFormat{ 0 };
        int16_t header1{ 0 };
        int16_t header2{ 0 };
        int16_t header3{ 0 };
        std::vector<ActionGroup> groups;
        // The trailer after the groups (FUN_0042CFC0, ADVENTURE_MAP.md 43p). drawOffset is added to
        // the army's position before any frame is drawn (FUN_00429100 +0x04/+0x08); the second
        // point (+0x4C0/+0x4C4, version 3) is read but its use is not traced.
        int32_t drawOffsetX{ 0 };
        int32_t drawOffsetY{ 0 };
        int32_t secondPointX{ 0 };
        int32_t secondPointY{ 0 };
        int32_t trailingBytes{ 0 }; // left unread after the trailer (0 when the layout is right)
        // A combat_actor's header (heroes4.exe FUN_005DEFD0, COMBAT.md 10b): its size on the combat grid (the
        // footprint disk, in 32x16 cells) and its height in pixels (definition +0x85C, where the stack's label
        // floats). Version 0 has no size.
        int32_t combatSize{ 0 };
        int32_t combatHeight{ 0 };
        // The distances (1/16 cell) the prewalk, one walk cycle and the postwalk cover (FUN_005D55D0 / E0 / F0,
        // COMBAT.md 11e).
        int32_t prewalkDistance{ 16 };
        int32_t walkDistance{ 64 };
        int32_t postwalkDistance{ 16 };

        // The group of that name, or nullptr. Names are compared case-insensitively.
        const ActionGroup * group( const std::string & name ) const;

        // The group the adventure map shows a standing actor with: "wait" if it exists, else the
        // first group in the file.
        const ActionGroup * idleGroup() const;
    };

    // One facing's frames, from an "actor_sequence.*.h4d" resource.
    struct Sequence
    {
        std::vector<engine4heroes::Sprite> frames;
        // Each image's own name: "frame 001", "shadow 001", ... An actor_sequence interleaves the
        // actor's frames with its shadows, exactly as an adv_object does.
        std::vector<std::string> names;
        // The actor's own origin inside the sequence canvas, from the file's trailer: the point
        // that sits on the tile the actor stands on.
        int32_t offsetX{ 0 };
        int32_t offsetY{ 0 };
    };

    // Parses the raw bytes of an "adv_actor.*.h4d". Returns false and fills `error` on a malformed
    // file; a file it cannot make sense of is never half-applied to `out`.
    bool parse( const std::vector<uint8_t> & data, Model & out, std::string & error );

    // Cached by resource name ("adv_actor.bandit.h4d"). nullptr when missing or malformed.
    const Model * model( const std::string & resourceName );

    // A creature's combat figure, "combat_actor.<name>.h4d" (COMBAT.md 3): an index of action
    // groups like an adv_actor, in its own layout - a u16 file type and 8 more header bytes, eight
    // 12-byte records (not traced), a u16 group count, then per group a u16-counted name, a u8
    // frame rate, a flag byte and the eight facings' u16-counted actor_sequence names (empty:
    // none). Only `groups` (and fileType) are filled. Group names follow heroes4.exe's combat
    // action table at 0x00A5E990 (0 block, 1 cast_spell, 2 die, 3 fidget, 4 flinch, 5 melee,
    // 6 melee_down, 7 melee_up, 8 postwalk, 9 prewalk, 10 walk, 11 full_walk, 12 ranged,
    // 13 base_frame, 14 wait, 15 wait_and_base); the file itself names its groups
    // ("base_frame" holds the "stand" sequences).
    bool parseCombat( const std::vector<uint8_t> & data, Model & out, std::string & error );
    const Model * combatModel( const std::string & resourceName );

    // Cached by sequence name as the actor file spells it ("bandit.wait.ne"); the resource read is
    // "actor_sequence.<name>.h4d". nullptr when missing or empty.
    const Sequence * sequence( const std::string & name );

    // The adv_actor resource a creature id stands for, or "" when that creature has no art in the
    // archive (ids 74-83, which no archive has art for). The id is the one the .h4c stores in an army slot.
    std::string creatureResource( int32_t creatureId );

    // Its combat_actor resource, or "" when the archive has none.
    std::string creatureCombatResource( int32_t creatureId );

    // Frees every loaded actor, sequence and built model, the ring included. Every pointer these
    // functions returned dangles afterwards: call it only when nothing holds one - when the
    // adventure map is left (Game::showAdventureMap). Anything asked for later is loaded again.
    void clearCache();

    // The white ring the adventure map draws under every NEUTRAL army stack (heroes4.exe
    // FUN_00524610 -> FUN_004034B0, ADVENTURE_MAP.md 43o), as a background decal model whose
    // origin is the actor tile's top vertex. nullptr if the resource is missing.
    const AdvObject::Model * neutralRingModel();

    // The owner's flag of player colour 0-5, or 6 for the gray one (animation.flags.<colour>),
    // pinned at its trailer origin: drawn at a flagged object's (flagX, flagY). Null if missing.
    const AdvObject::Model * flagModel( uint8_t colour );

    // An "animation.*" resource (layer images, then the frame-time / frame-order / pin trailer) as
    // a model whose images are placed relative to the pin, moved down by pinOffsetY.
    const AdvObject::Model * animationModel( const std::string & resource, const char * majorType, int32_t pinOffsetY, bool background );

    // The creature's own keyword for that id ("air elemental"), or "" if the id is unknown.
    std::string creatureKeyword( int32_t creatureId );

    // H4CreatureType's level (tier) 1-4 for that id, or 0 when the id is unknown. Every creature
    // belongs to exactly one of the four levels, which is what a "RandomLvN" map placeholder asks
    // for (SKILLS.md 6c).
    int32_t creatureLevel( int32_t creatureId );

    // H4CreatureType's experience value: what one of that creature is worth, the unit a random
    // monster's strength is measured in. 0 when unknown - true of ids 74-83,
    // which are not creatures of the shipped game.
    int32_t creatureStrength( int32_t creatureId );

    // The creature that leads an army without a hero, as heroes4.exe's FUN_0063FF00 picks it
    // (SKILLS.md 6i): its map actor, ring portrait and alignment. The stack whose creature is
    // worth the most experience apiece - the count does not matter - and of equal ones the
    // earliest slot. `slots` (each stack's slot, in the order of `creatures`) gives that order
    // when it is there. -1 for no stack.
    int32_t leaderCreature( const std::vector<std::pair<uint16_t, uint16_t>> & creatures, const std::vector<uint8_t> & slots = {} );

    // What heroes4.exe's random-monster picker (FUN_007F3380, SKILLS.md 6g) needs besides the level
    // and value: the ids it walks (0 .. creatureIdCount - 1: the 74 creatures of the shipped game),
    // each creature's alignment from table.creatures.h4d (0 life, 1 order, 2 might, 3 nature,
    // 4 chaos, 5 death - H4Map's order), the expansion that introduced it (0 base, 1 The Gathering
    // Storm: ids 67-70, 2 Winds of War: ids 71-73 - heroes4.exe 0x00985550 / 0x00985560, record
    // +0xDC) and whether it lives in water (mermaid 38, pirate 50, sea monster 52: the picker only
    // offers these on water and everything else only on land).
    constexpr int32_t creatureIdCount = 74;
    int32_t creatureAlignment( int32_t creatureId );
    int32_t creatureExpansion( int32_t creatureId );
    bool isWaterCreature( int32_t creatureId );

    // The adv_actor a hero uses, or "" when there is none to draw. A hero whose portrait has a
    // custom model in table.heroes.h4d (the expansion heroes: Mongo, Archmage Bohb, ...) uses that;
    // everyone else the actor of their class and gender, "" when the class is unset (the map left
    // the hero random, which is the usual case). ADVENTURE_MAP.md 43s.
    std::string heroResource( int32_t mainClass, int32_t gender, int32_t portrait );

    // The hero's combat figure, "combat_actor.hero.*" (COMBAT.md 10d): a custom model from table.heroes,
    // else by alignment, sex and fighter / archer (with Archery) / mage (a magic class); "" if missing.
    std::string heroCombatResource( int32_t mainClass, int32_t gender, int32_t portrait, bool archer );

    // The adv_actor of a ship (ADVENTURE_MAP.md 58): "adv_actor.ships.<faction>.h4d" for the map's
    // ship alignment byte (0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might); any other value
    // gets the archive's "generic" ship.
    std::string shipResource( int32_t alignment );

    // The portrait keyword for a map hero's portrait index ("mongo"), or "" when out of range.
    std::string portraitKeyword( int32_t portrait );

    // The actor's one action group and facing, packaged as an ordinary adventure-object model so
    // the object renderer can draw and animate it exactly like everything else on the map: frames
    // converted to RGB565 with 4-bit alpha, the trailer origin folded into the image offsets, and
    // the group's own frame rate as the animation speed. Cached; nullptr if anything is missing.
    const AdvObject::Model * objectModel( const std::string & actorResource, const std::string & action, int32_t facing );

    // The same for a combat figure (a "combat_actor.*" resource): the model's origin is the top corner
    // of the figure's anchor cell on the combat grid - heroes4.exe loads every combat sequence
    // shifted down by size x 8 (FUN_005D7870), onto the footprint's centre (COMBAT.md 10c). The
    // footprint fields hold the size. Cached; nullptr if anything is missing.
    const AdvObject::Model * combatObjectModel( const std::string & combatResource, const std::string & action, int32_t facing );
}
