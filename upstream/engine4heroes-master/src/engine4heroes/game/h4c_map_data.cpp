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

#include "h4c_map_data.h"

#include "adv_actor_model.h"
#include "resource_id.h"
#include "serialize.h"
#include "terrain_raster.h"
#include "zzlib.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    // Byte layouts in this file are ported from the decompiled H4 Advanced Options
    // Map Editor library (see open-engine/local/h4-modding-reference/README.md),
    // not guessed - every field here was read directly from that reference's
    // source, then cross-checked against real .h4c files.

    // H4_PARSE_TRACE=1: log each map section's end and every placed object with the bytes left,
    // to find where a map whose layout is misread first goes wrong (it only fails at the end).
    bool parseTrace()
    {
        static const bool enabled = std::getenv( "H4_PARSE_TRACE" ) != nullptr;
        return enabled;
    }

    [[noreturn]] void unsupported( const std::string & what )
    {
        throw std::runtime_error( "Unsupported .h4c feature: " + what );
    }

    uint16_t readU16( ROStreamBuf & in )
    {
        return in.getLE16();
    }

    uint32_t readU32( ROStreamBuf & in )
    {
        return in.getLE32();
    }

    // Reads a 2-byte length prefix followed by that many raw bytes, returning them as a string.
    // NOTE: ROStreamBuf::getString(0) means "read all remaining data", not "read zero bytes", so
    // a length of exactly 0 (a legitimately empty string - very common for optional name/type
    // fields) must be special-cased here rather than passed straight through.
    std::string readString16( ROStreamBuf & in )
    {
        const uint16_t length = readU16( in );
        if ( length == 0 )
            return {};
        return in.getString( length );
    }

    // Same as readString16() but the bytes are discarded (the length still has to be consumed).
    void skipString16( ROStreamBuf & in )
    {
        const uint16_t length = readU16( in );
        in.skip( length );
    }

    std::string toLower( std::string value )
    {
        std::transform( value.begin(), value.end(), value.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return value;
    }

    void skipItemArtifact( ROStreamBuf & in );
    std::pair<uint16_t, uint16_t> readItemArtifact( ROStreamBuf & in );
    bool parseCombatSlots( ROStreamBuf & in, H4Map::Hero * outHero, std::vector<std::pair<uint16_t, uint16_t>> * outCreatures,
                           std::vector<uint8_t> * outSlots = nullptr, int8_t * outHeroSlot = nullptr );

    bool isBinaryOperator( const std::string & command )
    {
        static const std::vector<std::string> operators{ "+", "-", "*", "/", "%", "=", ">", ">=", "<", "<=", "==", "or", "and" };
        return std::find( operators.begin(), operators.end(), command ) != operators.end();
    }

    bool isUnaryOperator( const std::string & command )
    {
        return command == "not" || command == "neg";
    }

    // One logical (value / condition) script - H4ScriptUtil.parseLogicalScripts in the editor
    // reference, one branch per class, in its order. The command names compare exactly (the
    // reference lowercases only the owns_* / is_dead-style ones, which are lower case anyway).
    // Anything it does not list is a bare command with no fields: true, false, day, dow, week,
    // month, wom (day of week / week of month), ...
    // `out` (optional) receives it as a node (H4Map::ScriptNode): its name, target, numbers, texts,
    // artifacts and sub-expressions in file order.
    void parseLogicalScriptCommand( ROStreamBuf & in, H4Map::ScriptNode * out )
    {
        H4Map::ScriptNode node;
        node.name = readString16( in );
        const std::string & command = node.name;
        const auto child = [&in, &node]() {
            node.children.emplace_back();
            parseLogicalScriptCommand( in, &node.children.back() );
        };
        if ( isBinaryOperator( command ) ) {
            child();
            child();
        }
        else if ( isUnaryOperator( command ) )
            child();
        else if ( command == "var" || command == "is_dead" || command == "is_imprisoned" )
            node.texts.push_back( readString16( in ) ); // H4TextScript: variable / hero name
        else if ( command == "lit" )
            node.values.push_back( static_cast<int32_t>( readU32( in ) ) ); // H4Literal
        else if ( command == "rand" ) {
            node.values.push_back( static_cast<int32_t>( readU32( in ) ) ); // H4RandomScript: lower bound
            node.values.push_back( static_cast<int32_t>( readU32( in ) ) ); // upper bound
        }
        else if ( command == "creatures" ) {
            node.target = static_cast<uint8_t>( in.get() ); // H4NumberOfCreaturesScript: target, creature code
            node.values.push_back( readU16( in ) );
        }
        else if ( command == "mastery" || command == "has_alignment" || command == "materials" || command == "is_alignment" || command == "is_color" ) {
            node.target = static_cast<uint8_t>( in.get() ); // H4MasteryScript / H4CheckMaterials: target, skill / selection
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
        }
        else if ( command == "total_creatures" || command == "total_heroes" || command == "exp_level" || command == "player" || command == "is_computer"
                  || command == "is_human" || command == "is_eliminated" )
            node.target = static_cast<uint8_t>( in.get() ); // H4TargetScript: target
        else if ( command == "owns_town" || command == "owns_hero" || command == "has_hero" ) {
            node.target = static_cast<uint8_t>( in.get() ); // H4ConditionText: target, then a name
            node.texts.push_back( readString16( in ) );
        }
        else if ( command == "has_artifact" ) {
            node.target = static_cast<uint8_t>( in.get() ); // H4HasArtifact: target, target array (0 army / hero, 1 player)
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
            node.artifacts.push_back( readItemArtifact( in ) );
        }
        else if ( command == "give_skill?" ) {
            node.target = static_cast<uint8_t>( in.get() ); // H4CanGiveSkill: target, skill, mastery
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
        }
        if ( out != nullptr )
            *out = std::move( node );
    }

    void skipLogicalScriptCommand( ROStreamBuf & in )
    {
        parseLogicalScriptCommand( in, nullptr );
    }

    // One action script - H4ScriptUtil.parseScripts, one branch per class, in its order (which
    // matters: "give_artifact" is an artifact script before anything else can claim it). Every
    // class that extends H4TargetScript starts with a one-byte target. Anything not listed has no
    // fields (no_op, rem_this, rem_event, ...), which is the reference's own default case.
    // `out` (optional) receives it as a node, as parseLogicalScriptCommand's.
    void parseScriptCommand( ROStreamBuf & in, H4Map::ScriptNode * out )
    {
        H4Map::ScriptNode node;
        node.name = readString16( in );
        const std::string original = node.name;
        const std::string command = toLower( original );
        const auto action = [&in, &node]() {
            node.children.emplace_back();
            parseScriptCommand( in, &node.children.back() );
        };
        const auto expression = [&in, &node]() {
            node.children.emplace_back();
            parseLogicalScriptCommand( in, &node.children.back() );
        };
        const auto target = [&in, &node]() { node.target = static_cast<uint8_t>( in.get() ); };
        if ( command == "seq" ) {
            const uint16_t numCommands = readU16( in );
            for ( uint16_t i = 0; i < numCommands; ++i )
                action();
        }
        else if ( command == "if" ) {
            expression();
            action(); // then
            action(); // else
        }
        else if ( command == "ask" ) {
            node.texts.push_back( readString16( in ) ); // the question
            action(); // yes
            action(); // no
        }
        else if ( command == "gosub" || command == "detonate" )
            node.texts.push_back( readString16( in ) ); // H4TextList: the event / marker name
        else if ( command == "text" ) {
            node.texts.push_back( readString16( in ) );
            const uint16_t numSubActions = readU16( in );
            for ( uint16_t i = 0; i < numSubActions; ++i )
                action();
        }
        else if ( command == "set_bool" || command == "set_num" ) {
            node.texts.push_back( readString16( in ) ); // variable name
            expression();
        }
        else if ( command == "dec_damage" || command == "dec_max_hp" || command == "dec_speed" || command == "dec_max_mana" || command == "inc_damage"
                  || command == "inc_max_hp" || command == "inc_speed" || command == "inc_max_mana" ) {
            target(); // H4PermanentStat: target, amount (u16), permanent
            node.values.push_back( readU16( in ) );
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
        }
        else if ( command == "inc_exp" ) {
            target(); // H4IntStatScript: target, amount (u32)
            node.values.push_back( readU32( in ) );
        }
        else if ( command == "give_skill" ) {
            target(); // target, skill, mastery
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
        }
        else if ( command == "inc_skill" ) {
            target(); // M6: target, amount, skill (heroes4.exe's reader FUN_0082B230: three bytes, the skill below 36)
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
        }
        else if ( command == "give_spell" || command == "dec_mana" || command == "inc_mana" ) {
            target(); // target, spell / amount (u16)
            node.values.push_back( readU16( in ) );
        }
        else if ( command == "dec_luck" || command == "dec_morale" || command == "inc_luck" || command == "inc_morale" || command == "inc_move"
                  || command == "inc_level" ) {
            target(); // H4ByteStatScript: target, amount
            node.values.push_back( static_cast<uint8_t>( in.get() ) );
        }
        else if ( command.find( "artifact" ) != std::string::npos ) {
            target(); // H4ArtifactScript: target, then a list of artifacts
            const uint16_t numArtifacts = readU16( in );
            for ( uint16_t i = 0; i < numArtifacts; ++i )
                node.artifacts.push_back( readItemArtifact( in ) );
        }
        else if ( command.find( "creature" ) != std::string::npos ) {
            target(); // H4GiveCreatureScript: target, creature code, amount
            node.values.push_back( readU16( in ) );
            node.values.push_back( readU16( in ) );
        }
        else if ( command.find( "_material" ) != std::string::npos ) {
            target(); // H4MaterialsScript: player, then the seven materials (u32 each)
            for ( int i = 0; i < 7; ++i )
                node.values.push_back( static_cast<int32_t>( readU32( in ) ) );
        }
        else if ( command == "set_vc_text" || command == "set_lc_text" || command == "set_l_msg" || command == "set_v_msg" ) {
            target(); // H4ConditionText
            node.texts.push_back( readString16( in ) );
        }
        else if ( command.find( "clear_" ) != std::string::npos || command == "disable_vc" || command == "enable_vc" || command == "lose" || command == "win"
                  || command == "change_owner" || command == "build" )
            target(); // H4TargetPlayerScript / H4TargetColorScript / H4TargetBuildingScript
        // The reference compares these three without lowercasing.
        else if ( original == "combat" ) {
            target();
            std::vector<std::pair<uint16_t, uint16_t>> creatures;
            parseCombatSlots( in, nullptr, &creatures ); // the army fought
            for ( const auto & [creature, count] : creatures ) {
                node.values.push_back( creature );
                node.values.push_back( count );
            }
            action(); // victorious
            action(); // defeated
        }
        else if ( original == "inc_pop" || original == "dec_pop" ) {
            node.values.push_back( static_cast<uint8_t>( in.get() ) ); // H4DwellingScript: dwelling, amount (u16)
            node.values.push_back( readU16( in ) );
        }
        else if ( isBinaryOperator( original ) ) {
            expression();
            expression();
        }
        else if ( isUnaryOperator( original ) )
            expression();
        if ( out != nullptr )
            *out = std::move( node );
    }

    void skipScriptCommand( ROStreamBuf & in )
    {
        parseScriptCommand( in, nullptr );
    }

    void readMapEvent( ROStreamBuf & in, H4Map::MapEvent & event, const bool effects );
    void readEventAudience( ROStreamBuf & in, H4Map::MapEvent & event, const uint8_t mask = 0x3F );

    // H4StandardEvent: an H4EffectsEvent, then who it runs for (the mask's bit 6 is the neutral owner, FUN_007D2D70).
    void readStandardEvent( ROStreamBuf & in, H4Map::MapEvent & event )
    {
        readMapEvent( in, event, true );
        readEventAudience( in, event, 0x7F );
    }

    // H4ObjectTriggerableEvent: an H4EffectsEvent, its name, "run for owner", "human or AI".
    void readObjectTriggerableEvent( ROStreamBuf & in, H4Map::MapEvent & event )
    {
        readMapEvent( in, event, true );
        event.name = readString16( in );
        event.runForOwner = in.get();
        // M5c: the "run for owner" byte is the event's player mask (heroes4.exe's audience record {mask, humans, computers} at
        // +0x48, FUN_007D2D70; bit 6 the neutral owner) - MAP_SCRIPTING.md 7j.
        event.players = static_cast<uint8_t>( event.runForOwner & 0x7F );
        const uint8_t kinds = in.get();
        event.forHumans = ( kinds & 1 ) != 0;
        event.forComputers = ( kinds & 2 ) != 0;
    }

    // H4TownContinuousEvent: an H4Event, its name, "only run for owner", "run for owner", "human or AI".
    void readTownContinuousEvent( ROStreamBuf & in, H4Map::MapEvent & event )
    {
        readMapEvent( in, event, false );
        event.name = readString16( in );
        event.onlyForOwner = in.get();
        event.runForOwner = in.get();
        event.players = static_cast<uint8_t>( event.runForOwner & 0x7F ); // M5c: the mask, as a triggerable event's
        const uint8_t kinds = in.get();
        event.forHumans = ( kinds & 1 ) != 0;
        event.forComputers = ( kinds & 2 ) != 0;
    }

    // H4TimedEvent: an H4EffectsEvent, then its own name/day/interval/audience fields.
    void readObjectTimedEvent( ROStreamBuf & in, H4Map::MapEvent & event )
    {
        readMapEvent( in, event, true );
        event.name = readString16( in );
        event.firstDay = static_cast<int16_t>( readU16( in ) );
        event.interval = static_cast<int16_t>( readU16( in ) );
        readEventAudience( in, event, 0x7F );
    }

    // H4ObjectEventParser: a fixed number of mandatory standard events (3 for most objects -
    // Encountered/Defeated/Victorious; 4 for castles - Attacked/Captured/Victorious/Entered), then
    // the lists of timed / triggerable / continuous events; kept in `out` when given (M5).
    void skipObjectEvents( ROStreamBuf & in, const int numStandardEvents = 3, H4Map::ObjectEvents * out = nullptr )
    {
        H4Map::ObjectEvents events;
        events.standard.resize( static_cast<size_t>( numStandardEvents ) );
        for ( H4Map::MapEvent & event : events.standard )
            readStandardEvent( in, event );
        events.timed.resize( readU16( in ) );
        for ( H4Map::MapEvent & event : events.timed )
            readObjectTimedEvent( in, event );
        events.triggerable.resize( readU16( in ) );
        for ( H4Map::MapEvent & event : events.triggerable )
            readObjectTriggerableEvent( in, event );
        events.continuous.resize( readU16( in ) );
        for ( H4Map::MapEvent & event : events.continuous )
            readTownContinuousEvent( in, event );
        if ( out != nullptr )
            *out = std::move( events );
    }

    // H4ItemArtifact: a code, plus a second short only for scroll(166)/parchment(124) codes.
    void skipItemArtifact( ROStreamBuf & in )
    {
        readItemArtifact( in );
    }

    // H4ItemArtifact: the artifact code, and the spell of a parchment (124) or scroll (166); 0xFFFF without one.
    std::pair<uint16_t, uint16_t> readItemArtifact( ROStreamBuf & in )
    {
        const uint16_t code = readU16( in );
        const uint16_t spell = code == 166 || code == 124 ? readU16( in ) : uint16_t{ 0xFFFF };
        return { code, spell };
    }

    // H4ArtifactSet: 14 fixed equipment slots (each a presence flag + optional item), then a
    // length-prefixed backpack list. I1: kept for a hero (`outHero`), as (code, spell) pairs.
    void skipArtifactSet( ROStreamBuf & in, H4Map::Hero * outHero = nullptr )
    {
        for ( int slot = 0; slot < 14; ++slot ) {
            if ( in.get() == 1 ) {
                const std::pair<uint16_t, uint16_t> item = readItemArtifact( in );
                if ( outHero != nullptr )
                    outHero->equippedArtifacts[static_cast<size_t>( slot )] = item;
            }
        }
        const uint16_t numBackpack = readU16( in );
        for ( uint16_t i = 0; i < numBackpack; ++i ) {
            const std::pair<uint16_t, uint16_t> item = readItemArtifact( in );
            if ( outHero != nullptr )
                outHero->backpackArtifacts.push_back( item );
        }
    }

    // H4HeroParser: the actual hero stat block embedded in an army's combat slot.
    void skipHeroParser( ROStreamBuf & in, H4Map::Hero * outHero )
    {
        const size_t recordStart = in.tell();
        readU16( in ); // lead short
        const uint16_t portrait = readU16( in ); // hero portrait selection
        const uint8_t mainClass = in.get();
        const uint8_t gender = in.get();
        const uint8_t level = static_cast<uint8_t>( in.get() );
        const uint8_t attackBonus = in.get();
        const uint8_t defenseBonus = in.get();
        const uint8_t speedBonus = in.get();
        const uint8_t spellPointsBonus = in.get();
        skipString16( in ); // bio
        const std::string name = readString16( in );
        std::vector<uint8_t> customSkills;
        if ( in.get() == 1 ) { // has custom skills
            customSkills.resize( 36 );
            for ( uint8_t & mastery : customSkills )
                mastery = static_cast<uint8_t>( in.get() );
        }
        const uint8_t startSpellsFlag = static_cast<uint8_t>( in.get() ); // start spells
        std::array<uint8_t, 24> spellMask{};
        for ( uint8_t & byte : spellMask ) // spells bitmask, always present
            byte = static_cast<uint8_t>( in.get() );
        const size_t spellsEnd = in.tell();
        H4Map::Hero artifactsOf;
        skipArtifactSet( in, &artifactsOf );
        skipObjectEvents( in, 3, outHero != nullptr ? &outHero->events : nullptr );
        in.get(); // AI importance
        // Headless: H4_DUMP_HERO=1 prints the record's bytes up to its artifacts.
        if ( std::getenv( "H4_DUMP_HERO" ) != nullptr ) {
            const size_t end = in.tell();
            in.seek( recordStart );
            std::cout << "hero record:";
            for ( size_t i = recordStart; i < spellsEnd; ++i )
                std::cout << " " << static_cast<int>( static_cast<uint8_t>( in.get() ) );
            std::cout << std::endl;
            in.seek( end );
        }
        if ( outHero != nullptr ) {
            // Position and owner come from the enclosing H4ObjectProperties / H4ArmyObject.
            outHero->portrait = portrait;
            outHero->mainClass = mainClass;
            outHero->gender = gender;
            outHero->name = name;
            outHero->startLevel = level;
            outHero->attackBonus = attackBonus;
            outHero->defenseBonus = defenseBonus;
            outHero->speedBonus = speedBonus;
            outHero->spellPointsBonus = spellPointsBonus;
            outHero->customSkills = customSkills;
            outHero->startSpellsFlag = startSpellsFlag;
            outHero->spellMask = spellMask;
            outHero->equippedArtifacts = artifactsOf.equippedArtifacts;
            outHero->backpackArtifacts = artifactsOf.backpackArtifacts;
        }
    }

    // H4Creature: a stack occupying one combat slot.
    void skipCreature( ROStreamBuf & in, std::vector<std::pair<uint16_t, uint16_t>> * outCreatures )
    {
        readU16( in ); // unknown
        const uint16_t creatureId = readU16( in );
        const uint16_t amount = readU16( in );
        const uint16_t numArtifacts = readU16( in );
        for ( uint16_t i = 0; i < numArtifacts; ++i )
            skipItemArtifact( in );
        if ( outCreatures != nullptr )
            outCreatures->emplace_back( creatureId, amount );
    }

    // H4Util.H4CombatSlotParser: 7 slots, each empty(-1)/creature(0)/hero(1).
    // Returns true and fills outHero if a hero slot was found (an army object may have at most
    // one hero in practice, but the format allows several - only the first is captured).
    // `outSlots` receives each stack's slot (0-6), in the order of `outCreatures`, and `outHeroSlot`
    // the (first) hero's.
    bool parseCombatSlots( ROStreamBuf & in, H4Map::Hero * outHero, std::vector<std::pair<uint16_t, uint16_t>> * outCreatures = nullptr,
                           std::vector<uint8_t> * outSlots, int8_t * outHeroSlot )
    {
        readU16( in ); // lead short
        bool foundHero = false;
        for ( int slot = 0; slot < 7; ++slot ) {
            const int8_t slotType = static_cast<int8_t>( in.get() );
            if ( slotType == 0 ) {
                skipCreature( in, outCreatures );
                if ( outSlots != nullptr )
                    outSlots->push_back( static_cast<uint8_t>( slot ) );
            }
            else if ( slotType == 1 ) {
                skipHeroParser( in, outHero );
                if ( !foundHero && outHeroSlot != nullptr )
                    *outHeroSlot = static_cast<int8_t>( slot );
                foundHero = true;
            }
        }
        return foundHero;
    }

    // H4ObjectEventParser's "isGarrison" variant: continuous events are read BEFORE timed events,
    // and there is no trailing continuous list afterward (unlike the regular ordering above).
    void skipObjectEventsGarrison( ROStreamBuf & in, const int numStandardEvents, H4Map::ObjectEvents * out = nullptr )
    {
        H4Map::ObjectEvents events;
        events.standard.resize( static_cast<size_t>( numStandardEvents ) );
        for ( H4Map::MapEvent & event : events.standard )
            readStandardEvent( in, event );
        events.continuous.resize( readU16( in ) );
        for ( H4Map::MapEvent & event : events.continuous )
            readTownContinuousEvent( in, event );
        events.timed.resize( readU16( in ) );
        for ( H4Map::MapEvent & event : events.timed )
            readObjectTimedEvent( in, event );
        events.triggerable.resize( readU16( in ) );
        for ( H4Map::MapEvent & event : events.triggerable )
            readObjectTriggerableEvent( in, event );
        if ( out != nullptr )
            *out = std::move( events );
    }

    // H4GarrisonObject: a mine, garrison, or abandoned mine - its owner (not stored for an abandoned
    // mine, which starts unowned) and custom guards.
    void skipGarrisonObject( ROStreamBuf & in, const bool isAbandoned, uint8_t & owner, H4Map::PlacedObject * out )
    {
        if ( !isAbandoned ) {
            const uint8_t player = in.get();
            owner = player;
            if ( player != 6 ) // not NEUTRAL
                in.get(); // can-remove-creatures flag
        }
        skipObjectEventsGarrison( in, 4, out != nullptr ? &out->events : nullptr ); // Attacked, Captured, Victorious, Entered
        if ( in.get() == 1 ) // has custom garrison
            parseCombatSlots( in, nullptr, out != nullptr ? &out->guards : nullptr );
    }

    // H4Util.H4LinkageObject: how a castle/random-castle placeholder is linked to a starting
    // player or another named town (used by "random_town" and similar random-placement markers).
    void skipLinkageObject( ROStreamBuf & in, H4Map::PlacedObject * out = nullptr )
    {
        readU16( in ); // unknown
        const std::string linkType = readString16( in );
        uint8_t player = 6;
        std::string town;
        if ( linkType == "player" )
            player = in.get();
        else if ( linkType == "town" )
            town = readString16( in );
        if ( out != nullptr ) {
            out->linkType = linkType;
            out->linkPlayer = player;
            out->linkTown = town;
        }
    }

    // H4CreatureDwelling: a (possibly random-faction) creature dwelling.
    void skipCreatureDwelling( ROStreamBuf & in, const bool isRandom, uint8_t & owner, H4Map::PlacedObject * out = nullptr )
    {
        owner = in.get();
        std::vector<H4Map::MapEvent> triggerable( readU16( in ) );
        for ( H4Map::MapEvent & event : triggerable )
            readObjectTriggerableEvent( in, event );
        if ( out != nullptr )
            out->events.triggerable = std::move( triggerable );
        if ( isRandom )
            skipLinkageObject( in, out );
    }

    // H4WeeklyMineObject: windmill/lighthouse/shipyard/weekly-material dwelling.
    void skipWeeklyMineObject( ROStreamBuf & in, uint8_t & owner, H4Map::PlacedObject * out = nullptr )
    {
        owner = in.get();
        std::vector<H4Map::MapEvent> triggerable( readU16( in ) );
        for ( H4Map::MapEvent & event : triggerable )
            readObjectTriggerableEvent( in, event );
        if ( out != nullptr )
            out->events.triggerable = std::move( triggerable );
    }

    // H4MessageObject: pandoras_box/gateway/teleporter/sign/etc - just an optional custom text.
    void skipMessageObject( ROStreamBuf & in, H4Map::PlacedObject * out )
    {
        std::string message = readString16( in );
        if ( out != nullptr )
            out->message = std::move( message );
    }

    // H4RandomCreature: a "random_monster" placeholder.
    void skipRandomCreature( ROStreamBuf & in, H4Map::PlacedObject * out )
    {
        if ( in.get() == 1 ) { // has patrol settings
            const int32_t patrolType = in.get(); // patrol type
            const int32_t patrolRadius = in.get(); // patrol radius
            if ( out != nullptr ) {
                out->patrolType = static_cast<int16_t>( patrolType );
                out->patrolRadius = static_cast<uint8_t>( patrolRadius );
            }
            if ( std::getenv( "H4_DUMP_PATROL" ) != nullptr )
                std::cout << "patrol: random monster type " << patrolType << " radius " << patrolRadius << std::endl;
        }
        else if ( std::getenv( "H4_DUMP_PATROL" ) != nullptr )
            std::cout << "patrol: random monster none" << std::endl;
        skipObjectEvents( in, 3, out != nullptr ? &out->events : nullptr ); // Encountered, Defeated, Victorious
        skipLinkageObject( in, out );
        const uint32_t minStrength = readU32( in );
        const uint32_t maxStrength = readU32( in );
        if ( out != nullptr ) {
            out->minStrength = minStrength;
            out->maxStrength = maxStrength;
        }
    }

    // H4Quest: seers_hut/quest_gate/quest_guard - its texts and scripts (H4Map::Quest). The
    // requirement is a logical script (parseLogicalScriptCommand), the others action scripts.
    void skipQuestObject( ROStreamBuf & in, const std::string & majorType, H4Map::PlacedObject * out = nullptr )
    {
        H4Map::Quest quest;
        quest.siteName = readString16( in );
        quest.log = readString16( in );
        quest.proposal = readString16( in );
        quest.progress = readString16( in );
        readU16( in ); // triggered scripts lead short
        parseScriptCommand( in, &quest.triggered ); // triggered script (1 command)
        readU16( in ); // requirement lead short
        parseLogicalScriptCommand( in, &quest.requirement );
        if ( majorType == "quest_guard" || majorType == "seers_hut" ) {
            quest.completion = readString16( in );
            readU16( in ); // completion scripts lead short
            parseScriptCommand( in, &quest.reward ); // completion script (1 command)
            if ( majorType == "seers_hut" )
                quest.empty = readString16( in );
        }
        if ( out != nullptr )
            out->quest = std::move( quest );
    }

    // H4RandomAltar: a "random_teacher" placeholder (skill/spell-teaching structure).
    void skipRandomAltar( ROStreamBuf & in, H4Map::PlacedObject * out = nullptr )
    {
        const uint16_t allowable = readU16( in ); // bit i: primary skill tree i may be rolled
        if ( out != nullptr )
            out->skillMask = allowable;
        skipLinkageObject( in, out );
    }

    // H4RandomMoraleLuck: a "random_temple*" placeholder (morale/luck-boosting structure).
    void skipRandomMoraleLuck( ROStreamBuf & in )
    {
        skipLinkageObject( in );
    }

    // H4SkillEnhancer: a "school" (skill-teaching structure).
    void skipSkillEnhancer( ROStreamBuf & in, H4Map::PlacedObject * out = nullptr )
    {
        in.get(); // unknown
        const std::vector<uint8_t> mask = in.getRaw( 11 ); // skills mask: bit i = skill id i
        if ( out != nullptr )
            for ( size_t i = 0; i < mask.size() && i < 8; ++i )
                out->skillMask |= static_cast<uint64_t>( mask[i] ) << ( 8 * i );
    }

    // H4MagicShrine: a shrine that teaches a spell.
    void skipMagicShrine( ROStreamBuf & in, const bool isRandom, H4Map::PlacedObject * out = nullptr )
    {
        in.get(); // start spells (may-have) count
        const std::vector<uint8_t> mask = in.getRaw( 24 ); // which spells this shrine may teach
        if ( out != nullptr )
            out->spellMask = mask;
        if ( isRandom )
            skipLinkageObject( in, out );
    }

    // H4CastleInfo: the actual town garrison/building/owner data shared by H4Castle and H4RandomCastle.
    void skipCastleInfo( ROStreamBuf & in, uint8_t * owner = nullptr, H4Map::PlacedObject * out = nullptr )
    {
        readU16( in ); // unknown
        const uint8_t owningPlayer = in.get();
        if ( owner != nullptr )
            *owner = owningPlayer;
        std::string name = readString16( in ); // the town's own name (empty: the game picks one)
        if ( out != nullptr )
            out->townName = std::move( name );
        if ( in.get() == 1 ) { // has custom garrison: its creatures, and whether a hero is in it
            H4Map::Hero garrisonHero;
            const bool hasHero = parseCombatSlots( in, &garrisonHero, out != nullptr ? &out->guards : nullptr );
            if ( out != nullptr ) {
                out->garrisonHero = hasHero;
                out->garrisonHeroRandom = hasHero && AdvActor::portraitKeyword( garrisonHero.portrait ).empty();
            }
        }
        // The buildings (heroes4.exe FUN_00417C10, TOWN_SCREEN.md 4a): bit N of each 6-byte mask,
        // LSB first, is t_town_building N. The second mask is the allowed one (the community
        // reference calls it "banned", but the game stores it as what may be built).
        const auto mask48 = [&in]() {
            uint64_t mask = 0;
            for ( int32_t i = 0; i < 6; ++i )
                mask |= static_cast<uint64_t>( in.get() ) << ( 8 * i );
            return mask;
        };
        if ( in.get() == 1 ) { // has custom buildings
            const uint64_t built = mask48();
            const uint64_t allowed = mask48();
            if ( out != nullptr ) {
                out->townCustomBuildings = true;
                out->townBuilt = built;
                out->townAllowed = allowed;
            }
        }
        else if ( in.get() != 0 && out != nullptr ) // has fort
            out->townBuilt = uint64_t{ 1 } << 3;
        skipObjectEvents( in, 4, out != nullptr ? &out->events : nullptr ); // Attacked, Captured, Victorious, Entered
        if ( in.get() == 1 ) // has custom skills
            in.skip( 12 );
        in.get(); // AI importance
    }

    struct ObjectProperties
    {
        int32_t row{};
        int32_t col{};
        int32_t level{};
        uint8_t isArmy{};
    };

    ObjectProperties readObjectProperties( ROStreamBuf & in )
    {
        ObjectProperties props;
        props.row = static_cast<int32_t>( readU32( in ) );
        props.col = static_cast<int32_t>( readU32( in ) );
        props.level = static_cast<int32_t>( readU32( in ) );
        props.isArmy = in.get();
        return props;
    }

    // H4ArmyObject: a placed army (a wandering monster stack, garrison, or a hero).
    void parseArmyObject( ROStreamBuf & in, const ObjectProperties & props, std::vector<H4Map::Hero> & heroes, std::vector<H4Map::ArmyStack> & armies,
                          std::vector<H4Map::Ship> & ships )
    {
        readU16( in ); // lead short
        const uint8_t player = in.get();
        H4Map::Hero hero;
        H4Map::ArmyStack army;
        const bool hasHero = parseCombatSlots( in, &hero, &army.creatures, &army.slots, &army.heroSlot );
        if ( in.get() == 1 ) { // has patrol settings
            const int32_t patrolType = in.get(); // patrol type
            const int32_t patrolRadius = in.get(); // patrol radius
            army.patrolType = static_cast<int16_t>( patrolType );
            army.patrolRadius = static_cast<uint8_t>( patrolRadius );
            // G7 headless (docs/GUARD_PLAN.md): H4_DUMP_PATROL prints each army's patrol settings.
            if ( std::getenv( "H4_DUMP_PATROL" ) != nullptr )
                std::cout << "patrol: army of player " << static_cast<int32_t>( player ) << " type " << patrolType << " radius " << patrolRadius << std::endl;
        }
        else if ( std::getenv( "H4_DUMP_PATROL" ) != nullptr )
            std::cout << "patrol: army of player " << static_cast<int32_t>( player ) << " none" << std::endl;
        skipObjectEvents( in, 3, &army.events );
        const int8_t shipAlignment = static_cast<int8_t>( in.get() );
        in.get(); // AI importance
        army.giveStartingTroops = in.get() != 0;
        // File coordinates are zero-based game coordinates; TileGrid is one-based.
        if ( shipAlignment >= 0 )
            ships.push_back( { props.row + 1, props.col + 1, props.level, player, shipAlignment, hasHero || !army.creatures.empty() } ); // crewed by a hero or creatures
        if ( hasHero ) {
            hero.row = props.row + 1;
            hero.col = props.col + 1;
            hero.level = props.level;
            hero.player = player;
            hero.armyEvents = army.events; // M5
            heroes.push_back( hero );
        }
        if ( hasHero || !army.creatures.empty() ) {
            army.row = props.row + 1;
            army.col = props.col + 1;
            army.level = props.level;
            army.player = player;
            army.hasHero = hasHero;
            armies.push_back( std::move( army ) );
        }
    }

    struct NameProperties
    {
        std::string name; // e.g. "internal.Walls.cavern.07d" - the resource is "adv_object." + lower-cased name
        std::string majorType;
        std::string minorType;
        // Whether the object carries its own settings block. Every placed conservatory on a
        // Winds of War map has 1 and its spell masks follow; on a Gathering Storm map 0 and
        // nothing follows (all 110 in the bundled maps).
        uint16_t editablePropertiesType{};
    };

    NameProperties readNameProperties( ROStreamBuf & in )
    {
        NameProperties props;
        props.name = readString16( in ); // object name
        readU16( in ); // unknown
        readU16( in ); // major type value
        props.majorType = toLower( readString16( in ) );
        readU16( in ); // minor type value
        props.minorType = toLower( readString16( in ) );
        readU16( in ); // sub type value
        skipString16( in ); // sub type
        props.editablePropertiesType = readU16( in );
        return props;
    }

    bool contains( const std::string & value, const char * needle )
    {
        return value.find( needle ) != std::string::npos;
    }

    // H4Castle: a placed, already-typed town/outpost.
    void skipCastleObject( ROStreamBuf & in, uint8_t * owner, H4Map::PlacedObject * out )
    {
        in.get(); // start spells (must-have) count
        std::vector<uint8_t> must = in.getRaw( 24 );
        in.get(); // start spells (may-have) count
        std::vector<uint8_t> may = in.getRaw( 24 );
        if ( out != nullptr ) {
            out->townSpellsMust = std::move( must );
            out->townSpellsMay = std::move( may );
        }
        skipCastleInfo( in, owner, out );
    }

    // H4RandomCastle: a town whose faction is decided at game start, linked to a player or another town.
    void skipRandomCastleObject( ROStreamBuf & in, uint8_t * owner, H4Map::PlacedObject * out )
    {
        skipLinkageObject( in, out );
        skipCastleInfo( in, owner, out );
    }

    // Every named majorType below dispatches to a concrete class in the reference implementation.
    // Types we have ported (castles/towns) are fully parsed; everything else named here dispatches
    // to a class we have NOT ported yet, so it throws. Anything not named here - the overwhelming
    // majority of a real map's object count (terrain scenery, resources, plain pickable artifacts,
    // etc.) - is a "decoration" object with no extra fields, exactly like the reference
    // implementation's own fallback case.
    void parseNonArmyObject( ROStreamBuf & in, const NameProperties & props, uint8_t & owner, H4Map::PlacedObject * out )
    {
        const std::string & majorType = props.majorType;
        if ( majorType == "town" || majorType == "outpost" ) {
            skipCastleObject( in, &owner, out );
            return;
        }
        if ( majorType.rfind( "random_town", 0 ) == 0 ) {
            skipRandomCastleObject( in, &owner, out );
            return;
        }
        if ( majorType == "mine" || majorType == "garrison" ) {
            skipGarrisonObject( in, false, owner, out );
            return;
        }
        if ( majorType == "abandoned_mine" ) {
            skipGarrisonObject( in, true, owner, out );
            return;
        }
        if ( contains( majorType, "weekly_material" ) || majorType == "windmill" || majorType == "lighthouse" || majorType == "shipyard" ) {
            skipWeeklyMineObject( in, owner, out );
            return;
        }
        if ( majorType == "pandoras_box" || majorType == "gateway" || contains( majorType, "teleporter" ) || majorType == "deletion_marker"
             || majorType == "event_trigger" || majorType == "ocean_bottle" || majorType == "sign" ) {
            skipMessageObject( in, out );
            return;
        }
        if ( contains( majorType, "creature_dwelling" ) ) {
            skipCreatureDwelling( in, contains( majorType, "random" ), owner, out );
            return;
        }
        if ( majorType == "seers_hut" || majorType == "quest_gate" || majorType == "quest_guard" ) {
            skipQuestObject( in, majorType, out );
            return;
        }
        if ( majorType == "random_teacher" ) {
            skipRandomAltar( in, out );
            return;
        }
        if ( majorType.rfind( "random_temple", 0 ) == 0 ) {
            skipRandomMoraleLuck( in );
            return;
        }
        if ( majorType == "school" ) {
            skipSkillEnhancer( in, out );
            return;
        }
        if ( majorType == "shrine" || majorType == "random_shrine" ) {
            skipMagicShrine( in, majorType.rfind( "random", 0 ) == 0, out );
            return;
        }
        if ( majorType == "artifact" && ( props.minorType == "parchment" || props.minorType == "scroll" ) ) {
            readU32( in ); // H4MapArtifact: the spell it carries
            return;
        }
        if ( majorType == "prison" ) {
            H4Map::Hero prisoner;
            skipHeroParser( in, &prisoner ); // the imprisoned hero, freed by a visit (ADVENTURE_MAP.md 56)
            if ( out != nullptr )
                out->prisoner = prisoner;
            return;
        }
        if ( majorType == "carryover_hero" ) {
            // H4CarryoverHero: a hero brought over from the previous campaign scenario - who
            // receives it, which hero, patrol settings, the usual three object events.
            in.get(); // player
            skipString16( in ); // hero name
            if ( in.get() == 1 ) // has patrol settings
                in.skip( 2 ); // type, radius
            skipObjectEvents( in );
            return;
        }
        if ( majorType == "obelisk_marker" ) {
            readU16( in ); // marker radius
            return;
        }
        if ( majorType == "random_monster" || majorType == "random_random_monster" ) {
            skipRandomCreature( in, out );
            return;
        }
        if ( majorType == "conservatory" || majorType == "random_conservatory" ) {
            // H4MageGuild (The Gathering Storm's conservatory): the spells it may / must teach -
            // a start byte and a 24-byte spell mask each - and, for the random one, its linkage.
            // Only when the object says it has settings: the Gathering Storm editor wrote none
            // (editable properties type 0), and the reference, which always reads them, misreads
            // every Gathering Storm map with a conservatory. SKILLS.md / MAP_SCRIPTING.md.
            // Kept in townSpellsMay / townSpellsMust (none given: anything may, nothing must; the stock,
            // ADVENTURE_MAP.md 56e).
            if ( props.editablePropertiesType == 0 )
                return;
            in.get(); // start byte (2)
            std::vector<uint8_t> may = in.getRaw( 24 );
            in.get(); // start byte (2)
            std::vector<uint8_t> must = in.getRaw( 24 );
            if ( out != nullptr ) {
                out->townSpellsMay = std::move( may );
                out->townSpellsMust = std::move( must );
            }
            if ( majorType == "random_conservatory" )
                skipLinkageObject( in, out );
            return;
        }
        // Otherwise: a decoration object, which has no extra fields to consume.
    }

    void parsePlacedObjects( ROStreamBuf & in, std::vector<H4Map::Hero> & heroes, std::vector<H4Map::ArmyStack> & armies, std::vector<H4Map::Ship> & ships,
                             std::vector<H4Map::PlacedObject> & objects,
                             std::vector<std::tuple<int32_t, int32_t, int32_t>> & occupiedTiles )
    {
        const uint32_t numObjects = readU32( in );
        for ( uint32_t i = 0; i < numObjects; ++i ) {
            const ObjectProperties props = readObjectProperties( in );
            if ( parseTrace() )
                std::cerr << "object " << i << " at " << props.row << "," << props.col << " left " << in.size() << ( props.isArmy == 1 ? " army" : "" ) << std::endl;
            occupiedTiles.emplace_back( props.row + 1, props.col + 1, props.level ); // TileGrid convention, like Hero
            if ( props.isArmy == 1 ) {
                parseArmyObject( in, props, heroes, armies, ships );
            }
            else {
                const NameProperties nameProps = readNameProperties( in );
                if ( parseTrace() )
                    std::cerr << "  " << nameProps.majorType << " / " << nameProps.name << std::endl;
                uint8_t owner = 6;
                H4Map::PlacedObject object{};
                object.row = props.row;
                object.col = props.col;
                object.level = props.level;
                parseNonArmyObject( in, nameProps, owner, &object );
                object.name = nameProps.name;
                object.majorType = nameProps.majorType;
                object.minorType = nameProps.minorType;
                object.owner = owner;
                objects.push_back( std::move( object ) );
            }
        }
    }

    // The 12 fixed adventure-map Oracles. Skipped unless a map has customized one, since we
    // haven't ported the (rarely used) custom-reward sub-layout.
    void skipOracleInfo( ROStreamBuf & in )
    {
        for ( int i = 0; i < 12; ++i ) {
            readU16( in ); // lead short
            const uint8_t hasCustom = in.get();
            readU16( in ); // oracles needed
            if ( hasCustom == 1 ) {
                // H4OracleInfoParser.H4Oracle: a list of rewards, each an artifact (item + count)
                // or a material (type + amount).
                const uint16_t numRewards = readU16( in );
                for ( uint16_t reward = 0; reward < numRewards; ++reward ) {
                    readU16( in ); // lead short
                    if ( readString16( in ) == "artifact" ) {
                        skipItemArtifact( in );
                        readU32( in ); // count
                    }
                    else {
                        in.get(); // material type
                        readU32( in ); // amount
                    }
                }
            }
        }
    }

    void skipAdditionalPlayerInfo( ROStreamBuf & in, const uint8_t numPlayers )
    {
        for ( uint8_t i = 0; i < numPlayers; ++i ) {
            in.get(); // player color
            if ( in.get() == 1 ) // has max level
                readU16( in );
            in.get(); // AI importance
        }
    }

    void skipArtifactRestrictions( ROStreamBuf & in )
    {
        if ( in.get() != 1 )
            return;
        readU16( in ); // lead short
        const uint16_t numArtifacts = readU16( in );
        in.skip( ( numArtifacts + 7 ) / 8 );
    }

    void skipMapHeroBlob( ROStreamBuf & in )
    {
        if ( in.get() != 1 )
            return;
        const uint16_t length = readU16( in );
        in.skip( length );
    }

    // The scenario's skills (H4SkillsParser): with custom settings a lead byte and 5 bytes, a bit per skill id (set: the skill may be
    // learned); `allowed` stays empty without.
    void readSkillRestrictions( ROStreamBuf & in, std::vector<uint8_t> & allowed )
    {
        if ( in.get() != 1 )
            return;
        in.get(); // lead byte
        allowed = in.getRaw( 5 );
    }

    // The scenario's spells (H4SpellsParser): with custom settings a count and a bit per spell (set:
    // the spell may be used); `allowed` stays empty without.
    void readSpellRestrictions( ROStreamBuf & in, std::vector<uint8_t> & allowed )
    {
        if ( in.get() != 1 )
            return;
        const uint16_t numSpells = readU16( in );
        allowed = in.getRaw( ( numSpells + 7 ) / 8 );
    }

    void skipCarryover( ROStreamBuf & in )
    {
        readU16( in ); // lead short (carry-in)
        const uint16_t numCarryIn = readU16( in );
        in.skip( ( numCarryIn + 7 ) / 8 );
        readU16( in ); // lead short (carry-out)
        const uint16_t numCarryOut = readU16( in );
        in.skip( ( numCarryOut + 7 ) / 8 );
    }

    void skipAiProperties( ROStreamBuf & in )
    {
        for ( int section = 0; section < 3; ++section ) { // artifacts, parchments, scrolls
            readU16( in ); // lead short
            const uint16_t count = readU16( in );
            for ( uint16_t i = 0; i < count; ++i ) {
                readU16( in ); // code
                in.get(); // importance
            }
        }
    }

    // H4Event (heading, one command) and, for an H4EffectsEvent, its effects text and material deltas.
    void readMapEvent( ROStreamBuf & in, H4Map::MapEvent & event, const bool effects )
    {
        readU32( in ); // event heading
        parseScriptCommand( in, &event.script );
        if ( !effects )
            return;
        event.text = readString16( in );
        for ( int32_t & amount : event.materials )
            amount = static_cast<int32_t>( readU32( in ) ); // gold, wood, ore, crystal, sulfur, mercury, gems
    }

    // The "run for player" mask and "human or AI" bits (heroes4.exe FUN_00726AF0: map event +0x40, +0x44, +0x45).
    void readEventAudience( ROStreamBuf & in, H4Map::MapEvent & event, const uint8_t mask )
    {
        event.players = static_cast<uint8_t>( in.get() & mask );
        const uint8_t kinds = in.get();
        event.forHumans = ( kinds & 1 ) != 0;
        event.forComputers = ( kinds & 2 ) != 0;
    }

    // Map-wide scripted events: 4 lists (timed / triggerable / continuous / placed), kept in `out` (MAP_SCRIPTING.md 2 / 7d).
    void readMapEvents( ROStreamBuf & in, H4Map::MapData & out )
    {
        const uint16_t numTimed = readU16( in );
        for ( uint16_t i = 0; i < numTimed; ++i ) {
            H4Map::MapEvent & event = out.timedEvents.emplace_back();
            readMapEvent( in, event, true );
            event.name = readString16( in );
            event.firstDay = static_cast<int16_t>( readU16( in ) );
            event.interval = static_cast<int16_t>( readU16( in ) );
            readEventAudience( in, event );
        }
        const uint16_t numTriggerable = readU16( in );
        for ( uint16_t i = 0; i < numTriggerable; ++i ) {
            H4Map::MapEvent & event = out.triggerableEvents.emplace_back();
            readMapEvent( in, event, true );
            event.name = readString16( in );
        }
        const uint16_t numContinuous = readU16( in );
        for ( uint16_t i = 0; i < numContinuous; ++i ) {
            H4Map::MapEvent & event = out.continuousEvents.emplace_back();
            readMapEvent( in, event, false );
            event.name = readString16( in );
        }
        const uint16_t numPlaced = readU16( in );
        for ( uint16_t i = 0; i < numPlaced; ++i ) {
            H4Map::MapEvent & event = out.placedEvents.emplace_back();
            readMapEvent( in, event, true );
            readEventAudience( in, event );
            event.name = readString16( in );
        }
    }
}

namespace H4Map
{
    std::vector<std::pair<int32_t, int32_t>> diamondOrder( const int32_t mapSize )
    {
        std::vector<std::pair<int32_t, int32_t>> order;
        const int32_t dataLen = ( mapSize + 2 ) * ( mapSize / 2 );
        order.reserve( static_cast<size_t>( dataLen ) );

        int32_t row = 1;
        int32_t col = mapSize / 2;
        int32_t rowLength = 2;
        int32_t colProcessed = 0;
        int32_t i = 1;
        for ( ; i < dataLen; ++i ) {
            order.emplace_back( row, col );
            ++col;
            if ( ++colProcessed != rowLength )
                continue;
            colProcessed = 0;
            ++row;
            rowLength += 2;
            col = mapSize / 2 - rowLength / 2 + 1;
            if ( rowLength <= mapSize )
                continue;
            rowLength = mapSize;
            ++col;
            break;
        }
        for ( ; i < dataLen; ++i ) {
            order.emplace_back( row, col );
            ++col;
            if ( ++colProcessed == rowLength ) {
                ++row;
                colProcessed = 0;
                rowLength -= 2;
                col = mapSize / 2 - rowLength / 2 + 1;
            }
        }
        return order;
    }

    std::vector<std::pair<int32_t, int32_t>> vertexRowSpans( const int32_t mapSize )
    {
        // Zero-based [begin, end) of every tile row, from the same order the file uses.
        std::vector<std::pair<int32_t, int32_t>> tileRows( static_cast<size_t>( std::max( mapSize, 0 ) ), { 0, 0 } );
        std::vector<bool> seen( tileRows.size(), false );
        for ( const auto & [row, col] : diamondOrder( mapSize ) ) {
            const int32_t x = row - 1;
            const int32_t y = col - 1;
            if ( x < 0 || x >= mapSize )
                continue;
            auto & span = tileRows[static_cast<size_t>( x )];
            if ( !seen[static_cast<size_t>( x )] ) {
                span = { y, y + 1 };
                seen[static_cast<size_t>( x )] = true;
            }
            else {
                span.first = std::min( span.first, y );
                span.second = std::max( span.second, y + 1 );
            }
        }

        std::vector<std::pair<int32_t, int32_t>> vertexRows;
        vertexRows.reserve( static_cast<size_t>( mapSize ) + 1 );
        for ( int32_t x = 0; x <= mapSize; ++x ) {
            int32_t begin = std::numeric_limits<int32_t>::max();
            int32_t end = std::numeric_limits<int32_t>::min();
            for ( const int32_t tileRow : { x - 1, x } ) {
                if ( tileRow < 0 || tileRow >= mapSize || !seen[static_cast<size_t>( tileRow )] )
                    continue;
                begin = std::min( begin, tileRows[static_cast<size_t>( tileRow )].first );
                end = std::max( end, tileRows[static_cast<size_t>( tileRow )].second + 1 );
            }
            vertexRows.emplace_back( begin <= end ? std::make_pair( begin, end ) : std::make_pair( 0, 0 ) );
        }
        return vertexRows;
    }

    namespace
    {
        // Reads one level's elevation block (one height byte per vertex, row by row over
        // vertexRowSpans) and derives every vertex's light the way heroes4.exe does at load
        // (FUN_004CF1C0 -> FUN_00405BB0 -> FUN_00406890).
        VertexGrid parseElevationLevel( ROStreamBuf & in, const int32_t mapSize, size_t & bytesRead )
        {
            VertexGrid grid( mapSize + 2 );
            const auto spans = vertexRowSpans( mapSize );
            std::vector<int32_t> row;
            for ( int32_t x = 0; x < static_cast<int32_t>( spans.size() ); ++x ) {
                const auto [begin, end] = spans[static_cast<size_t>( x )];
                row.clear();
                for ( int32_t y = begin; y < end; ++y )
                    row.push_back( in.get() );
                bytesRead += row.size();
                // The light model only looks along the vertex row: first, last, or both slopes.
                for ( size_t i = 0; i < row.size(); ++i ) {
                    const int32_t previous = i > 0 ? row[i - 1] : -1;
                    const int32_t next = i + 1 < row.size() ? row[i + 1] : -1;
                    grid.set( x, begin + static_cast<int32_t>( i ), row[i], TerrainRaster::vertexLight( previous, row[i], next ) );
                }
            }
            return grid;
        }

        TileGrid parseTerrainLevel( ROStreamBuf & in, const int32_t mapSize )
        {
            const auto order = diamondOrder( mapSize );
            TileGrid grid( mapSize + 2 );
            for ( const auto & [row, col] : order ) {
                Tile tile;
                tile.exists = true;
                tile.terrainCode = static_cast<int16_t>( readU16( in ) );
                tile.roadCode = in.get();
                tile.stoneCode = static_cast<int16_t>( readU16( in ) );
                tile.terrainVariation = readU16( in );
                tile.terrainShape = readU16( in );
                const uint8_t numTerrainBoundaries = in.get();
                tile.boundaries.reserve( numTerrainBoundaries );
                for ( uint8_t i = 0; i < numTerrainBoundaries; ++i ) {
                    Boundary boundary;
                    boundary.code = readU16( in );
                    boundary.direction = in.get();
                    boundary.unk1 = in.get();
                    boundary.variation = in.get();
                    tile.boundaries.push_back( boundary );
                }
                const uint8_t numRoadBoundaries = in.get();
                tile.roadBoundaries.reserve( numRoadBoundaries );
                for ( uint8_t i = 0; i < numRoadBoundaries; ++i ) {
                    RoadBoundary road;
                    road.code = in.get();
                    road.unk1 = readU16( in );
                    road.unk2 = in.get();
                    tile.roadBoundaries.push_back( road );
                }
                grid.at( row, col ) = tile;
            }
            return grid;
        }

        // Fixed per-map-size elevation byte counts (NOT the diamondOrder() tile count - the
        // reference implementation uses its own separate constants here).
        size_t elevationByteCount( const uint16_t dimension )
        {
            switch ( dimension ) {
            case 76:
                return 3117;
            case 152:
                return 12009;
            case 228:
                return 26677;
            case 304:
                return 47121;
            default:
                unsupported( "an unrecognized map dimension" );
            }
        }

        // The might and the magic H4HeroClass of each alignment, in the order of
        // H4Map::Alignment (life, order, might, nature, chaos, death). Might has only the
        // Barbarian, so both of its entries are that one class (SKILLS.md 6).
        constexpr uint8_t alignmentClasses[H4Map::ALIGNMENT_COUNT][2] = {
            { 0, 1 }, // life: Knight, Priest
            { 2, 3 }, // order: Lord, Mage
            { 10, 10 }, // might: Barbarian
            { 8, 9 }, // nature: Archer, Druid
            { 6, 7 }, // chaos: Thief, Sorcerer
            { 4, 5 } // death: Death Knight, Necromancer
        };

        // The town name each alignment builds, in the order of H4Map::Alignment.
        constexpr const char * alignmentTowns[H4Map::ALIGNMENT_COUNT] = { "Haven", "Academy", "Stronghold", "Preserve", "Asylum", "Necropolis" };

        // Every artifact a map can place, with what heroes4.exe's random-artifact rolls decide on
        // (SKILLS.md 6g). The names are the decompiled editor reference's (H4Constants.H4Artifact),
        // in its id order - which is the game's artifact id - spelled so that
        // AdvObject::resourceName() finds the art: five of the 215 needed a fixup where the archive
        // spells the artifact differently from the reference ("neckless of charm", "journeymens
        // notebook", medal of honor filed under amulets, potion of resistance under
        // miscellaneous.potions, potion of mana with spaces). The rest comes from the game itself:
        //   level   - table.artifacts.h4d's Level column (the editor's class disagreed on six);
        //   potion  - its Slot is Potion: what a random potion rolls, whatever the level;
        //   allowed - its "Allowed By Default" column: the map's allowed-artifact set, which the
        //             rolls honour, starts from it. Off for the campaign pieces (Deadwood Staff, the
        //             Gryphonheart blades, Breeze the Falcon, ...) and the expansion relics;
        //   never   - on heroes4.exe's never-random list (0x0097C608, record +0x61): the Legion
        //             pieces, Boots of Levitation. Never rolled at all, even as a last resort.
        enum ArtifactLevel : int32_t
        {
            ITEM = 0,
            TREASURE,
            MINOR,
            MAJOR,
            RELIC
        };

        struct ArtifactInfo
        {
            const char * name;
            int32_t level;
            bool potion;
            bool allowed;
            bool never;
        };

        const std::vector<ArtifactInfo> & artifactTable()
        {
            static const std::vector<ArtifactInfo> table = {
            { "artifacts.armor.Adamantine Armor", RELIC, false, true, false },
            { "artifacts.shields.Adamantine shield", RELIC, false, true, false },
            { "artifacts.amulets.Amulet of Fear", MINOR, false, true, false },
            { "artifacts.amulets.Amulet of the Undertaker", MINOR, false, true, false },
            { "artifacts.amulets.Anhk of Life", MINOR, false, true, false },
            { "artifacts.tomes-books-manuals.Apprentices Handbook", TREASURE, false, true, false },
            { "artifacts.tomes-books-manuals.Archmages Codex", RELIC, false, true, false },
            { "artifacts.armor.Armor of Chaos", MAJOR, false, true, false },
            { "artifacts.armor.Armor of Death", MAJOR, false, true, false },
            { "artifacts.armor.Armor of Life", MAJOR, false, true, false },
            { "artifacts.armor.Armor of Order", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Arms of Legion", MINOR, false, true, true },
            { "artifacts.miscellaneous.Arrow of Slaying", MINOR, false, true, false },
            { "artifacts.miscellaneous.Arrow of Stunning", TREASURE, false, true, false },
            { "artifacts.weapons.Axe", ITEM, false, true, false },
            { "artifacts.weapons.Axe of Legends", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Badge of Courage", TREASURE, false, true, false },
            { "artifacts.miscellaneous.Bag of Gold", TREASURE, false, true, false },
            { "artifacts.potions.Vial of Binding Liquid", ITEM, true, true, false },
            { "artifacts.weapons.Barbarian Throwing Club", MINOR, false, true, false },
            { "artifacts.boots.Boots of Levitation", MAJOR, false, true, true },
            { "artifacts.boots.Boots of Travel", MAJOR, false, true, false },
            { "artifacts.bows.bow_of_the_white_stag", RELIC, false, false, false },
            { "artifacts.miscellaneous.Brazier of Sulfur", MINOR, false, true, false },
            { "artifacts.armor.BreastPlate of Regeneration", MAJOR, false, true, false },
            { "artifacts.armor.Brimstone Breastplate", MAJOR, false, true, false },
            { "artifacts.staves.Caduceus", MAJOR, false, true, false },
            { "artifacts.helms.Cap of Knowledge", TREASURE, false, true, false },
            { "artifacts.cloaks.Cape of protection", MINOR, false, true, false },
            { "artifacts.miscellaneous.Cart of Lumber", TREASURE, false, true, false },
            { "artifacts.miscellaneous.Cart of Ore", TREASURE, false, true, false },
            { "artifacts.weapons.Centaur's Spear", MAJOR, false, true, false },
            { "artifacts.armor.Chain Mail", ITEM, false, true, false },
            { "artifacts.helms.Circlet of Wisdom", MINOR, false, true, false },
            { "artifacts.cloaks.Cloak of Distraction", MINOR, false, true, false },
            { "artifacts.potions.Vial of Cloud of Despair", ITEM, true, true, false },
            { "artifacts.miscellaneous.Compass", TREASURE, false, true, false },
            { "artifacts.cloaks.Cowl of Resistance", MINOR, false, true, false },
            { "artifacts.miscellaneous.Crest of Valor", TREASURE, false, true, false },
            { "artifacts.bows.Crossbow", ITEM, false, true, false },
            { "artifacts.helms.Crown of the Mind", MINOR, false, true, false },
            { "artifacts.miscellaneous.Viewing Crystal", TREASURE, false, true, false },
            { "artifacts.miscellaneous.Crystal of Memory", TREASURE, false, true, false },
            { "artifacts.miscellaneous.Crystal_Figurine", MINOR, false, true, false },
            { "artifacts.bows.Davids Sling", TREASURE, false, true, false },
            { "artifacts.weapons.Demon_Slayer", MINOR, false, true, false },
            { "artifacts.tomes-books-manuals.Demonary", MINOR, false, true, false },
            { "artifacts.armor.DragonScale Armor", MAJOR, false, true, false },
            { "artifacts.shields.DragonScale Shield", MINOR, false, true, false },
            { "artifacts.amulets.Druids Chain", MINOR, false, true, false },
            { "artifacts.weapons.Dwarven Hammer", TREASURE, false, true, false },
            { "artifacts.shields.Dwarven Shield", TREASURE, false, true, false },
            { "artifacts.armor.Elven Chainmail", TREASURE, false, true, false },
            { "artifacts.bows.emerald_longbow", MAJOR, false, false, false },
            { "artifacts.item.Equestrian Gloves", MINOR, false, true, false },
            { "artifacts.boots.FireProofBoots", MINOR, false, true, false },
            { "artifacts.amulets.Collar of Misfortune", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Flaming Arrow", RELIC, false, true, false },
            { "artifacts.weapons.Flaming Sword", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Flask of Mercury", MINOR, false, true, false },
            { "artifacts.miscellaneous.Four Leaf Clover", TREASURE, false, true, false },
            { "artifacts.miscellaneous.Gamblers Deck", TREASURE, false, true, false },
            { "artifacts.weapons.Giant_Slayer", MINOR, false, true, false },
            { "artifacts.miscellaneous.Gem Casket", MINOR, false, true, false },
            { "artifacts.armor.Golden Platemail", MINOR, false, true, false },
            { "artifacts.rings.Greater Ring of Vulnerability", RELIC, false, true, false },
            { "artifacts.weapons.GreatSword", ITEM, false, true, false },
            { "artifacts.armor.Gryphonhearts Platemail", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Guildmasters Compendium", MAJOR, false, true, false },
            { "artifacts.weapons.Halberd Swiftwatch", MINOR, false, true, false },
            { "artifacts.bows.Bow of the Elf King", RELIC, false, true, false },
            { "artifacts.miscellaneous.Head of Legion", MAJOR, false, true, true },
            { "artifacts.helms.Helm of Command", MAJOR, false, true, false },
            { "artifacts.helms.Helm of Power", MAJOR, false, true, false },
            { "artifacts.helms.Helm of vision", TREASURE, false, true, false },
            { "artifacts.helms.Hideous mask", MINOR, false, true, false },
            { "artifacts.potions.Holy Water", ITEM, true, true, false },
            { "artifacts.miscellaneous.Horseshoe", TREASURE, false, true, false },
            { "artifacts.tomes-books-manuals.Journeymens Notebook", MINOR, false, true, false },
            { "artifacts.potions.Vial of Kreegan Fire", ITEM, true, true, false },
            { "artifacts.armor.Leather", ITEM, false, true, false },
            { "artifacts.miscellaneous.Legs of Legion", TREASURE, false, true, true },
            { "artifacts.rings.Leprechauns Ring", MINOR, false, true, false },
            { "artifacts.rings.Lesser Ring of Vulnerability", MINOR, false, true, false },
            { "artifacts.shields.Lions Shield of Courage", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Logbook of the Master Sailor", MINOR, false, true, false },
            { "artifacts.bows.Longbow", ITEM, false, true, false },
            { "artifacts.weapons.LongSword", ITEM, false, true, false },
            { "artifacts.cloaks.Mages Robes", MINOR, false, true, false },
            { "artifacts.staves.Mage Staff", ITEM, false, true, false },
            { "artifacts.helms.Magic Amplifier", MINOR, false, true, false },
            { "artifacts.cloaks.Mantle of Spell Turning", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Marantheas Mug of Mirth", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Master's Spellbook", MAJOR, false, true, false },
            { "artifacts.amulets.Medal of Honor", MINOR, false, true, false },
            { "artifacts.helms.Mind Shield", MINOR, false, true, false },
            { "artifacts.weapons.MinotaursBattleAxe", RELIC, false, true, false },
            { "artifacts.amulets.Mirror of Spell Turning", MAJOR, false, true, false },
            { "artifacts.weapons.Crusaders Mace", MINOR, false, true, false },
            { "artifacts.helms.Leadership", MINOR, false, true, false },
            { "artifacts.amulets.Neckless of Charm", MINOR, false, true, false },
            { "artifacts.cloaks.Neeners", RELIC, false, true, false },
            { "artifacts.boots.Surefooted_Boots", MINOR, false, true, false },
            { "artifacts.miscellaneous.Breeze_Falcon", MINOR, false, false, false },
            { "artifacts.tomes-books-manuals.Parchment", TREASURE, false, true, false },
            { "artifacts.bows.nomad_blackbow", MINOR, false, false, false },
            { "artifacts.armor.Plate Mail", ITEM, false, true, false },
            { "artifacts.miscellaneous.Poison Arrow", MINOR, false, true, false },
            { "artifacts.rings.Poison Ring", MINOR, false, true, false },
            { "artifacts.potions.Potion of Cold", ITEM, true, true, false },
            { "artifacts.potions.Potion of Endurance", ITEM, true, true, false },
            { "artifacts.potions.Potion of Fire Resistance", ITEM, true, true, false },
            { "artifacts.potions.Potion of Healing", ITEM, true, true, false },
            { "artifacts.potions.Potion of Health", ITEM, true, true, false },
            { "artifacts.potions.Potion of Luck", ITEM, true, true, false },
            { "artifacts.potions.Potion of Mana", ITEM, true, true, false },
            { "artifacts.potions.Potion of Mirth", ITEM, true, true, false },
            { "artifacts.potions.Potion of Precognition", ITEM, true, true, false },
            { "artifacts.potions.Potion of Quickness", ITEM, true, true, false },
            { "artifacts.miscellaneous.potions.Potion of Resistance", ITEM, true, true, false },
            { "artifacts.potions.Potion of Restoration", ITEM, true, true, false },
            { "artifacts.potions.Potion of Speed", ITEM, true, true, false },
            { "artifacts.potions.Potion of Strength", ITEM, true, true, false },
            { "artifacts.miscellaneous.Purse of Gold", TREASURE, false, true, false },
            { "artifacts.miscellaneous.Purse of Pennypinching", MINOR, false, true, false },
            { "artifacts.staves.Deadwood_Staff", MAJOR, false, false, false },
            { "artifacts.rings.Ring of the Elements", MINOR, false, true, false },
            { "artifacts.rings.Ring of Health", TREASURE, false, true, false },
            { "artifacts.rings.Ring of Permanency", MINOR, false, true, false },
            { "artifacts.rings.Ring of Protection", TREASURE, false, true, false },
            { "artifacts.rings.Ring of Regeneration", MAJOR, false, true, false },
            { "artifacts.rings.Ring of Speed", MINOR, false, true, false },
            { "artifacts.rings.Ring of Strength", TREASURE, false, true, false },
            { "artifacts.cloaks.Robe of the guardian", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Sack of Gold", MINOR, false, true, false },
            { "artifacts.boots.Sandwalker Sandals", MINOR, false, true, false },
            { "artifacts.armor.Scalemail of strength", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Scroll", TREASURE, false, true, false },
            { "artifacts.helms.Helm_Seamans Hat", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Shackles of War", MAJOR, false, true, false },
            { "artifacts.shields.Shield", ITEM, false, true, false },
            { "artifacts.shields.Shield of Chaos", MAJOR, false, true, false },
            { "artifacts.shields.Death Shield", MAJOR, false, true, false },
            { "artifacts.shields.Life Shield", MAJOR, false, true, false },
            { "artifacts.shields.Shield of Order", MAJOR, false, true, false },
            { "artifacts.bows.Sniper's Crossbow", MINOR, false, true, false },
            { "artifacts.boots.Snow Shoes", MINOR, false, true, false },
            { "artifacts.weapons.Soul Stealer", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Spiders Silk", TREASURE, false, true, false },
            { "artifacts.amulets.Scarab Summoning", RELIC, false, true, false },
            { "artifacts.staves.Staff of Death", MAJOR, false, true, false },
            { "artifacts.staves.Staff of Enchantment", MAJOR, false, true, false },
            { "artifacts.staves.Staff of Power", MAJOR, false, true, false },
            { "artifacts.staves.Staff of Summoning", MAJOR, false, true, false },
            { "artifacts.staves.Staff of the Witchking", MAJOR, false, true, false },
            { "artifacts.amulets.Statesmans Medal", MINOR, false, true, false },
            { "artifacts.miscellaneous.Statue of Legion", RELIC, false, true, true },
            { "artifacts.shields.Steadfast Shield", MINOR, false, true, false },
            { "artifacts.helms.Helm_Supreme Crown of the Magi", RELIC, false, true, false },
            { "artifacts.boots.Boots of the Explorer", MAJOR, false, true, false },
            { "artifacts.boots.Crocodile", MINOR, false, true, false },
            { "artifacts.weapons.Sword of Swiftness", MAJOR, false, true, false },
            { "artifacts.weapons.Sword of the Gods", RELIC, false, true, false },
            { "artifacts.bows.War Sling", TREASURE, false, true, false },
            { "artifacts.item.Telescope", ITEM, false, true, false },
            { "artifacts.weapons.Throwing Spear", MINOR, false, true, false },
            { "artifacts.weapons.Thunder_Hammer", RELIC, false, true, false },
            { "artifacts.tomes-books-manuals.Tome of Chaos", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Tome of Death", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Tome of Life", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Tome of Nature", MAJOR, false, true, false },
            { "artifacts.tomes-books-manuals.Tome of Order", MAJOR, false, true, false },
            { "artifacts.miscellaneous.Torso of Legion", MINOR, false, true, true },
            { "artifacts.weapons.Tynans_Dagger", MAJOR, false, true, false },
            { "artifacts.armor.Unnatural Armor", MAJOR, false, true, false },
            { "artifacts.shields.Unnatural Shield", MAJOR, false, true, false },
            { "artifacts.bows.Valders bow of sloth", MINOR, false, true, false },
            { "artifacts.potions.Vial of Acid", ITEM, true, true, false },
            { "artifacts.potions.Vial of Blinding Smoke", ITEM, true, true, false },
            { "artifacts.potions.Vial of Choking Gas", ITEM, true, true, false },
            { "artifacts.potions.Vial of Poison", ITEM, true, true, false },
            { "artifacts.miscellaneous.Victory Banner", TREASURE, false, false, true },
            { "artifacts.wands.Wand of Animatedead", MINOR, false, true, false },
            { "artifacts.wands.Wand of Bless", MINOR, false, true, false },
            { "artifacts.wands.Wand of Curse", MINOR, false, true, false },
            { "artifacts.wands.Wand of Fire", MINOR, false, true, false },
            { "artifacts.wands.Wand of Fireball", MINOR, false, true, false },
            { "artifacts.wands.Wand of Haste", MINOR, false, true, false },
            { "artifacts.wands.Wand of Healing", MINOR, false, true, false },
            { "artifacts.wands.Wand of Ice", MINOR, false, true, false },
            { "artifacts.wands.Wand of Illusion", MINOR, false, true, false },
            { "artifacts.wands.Wand of Weakness", MINOR, false, true, false },
            { "artifacts.cloaks.Warding Robe", TREASURE, false, true, false },
            { "artifacts.rings.Warlords Ring", TREASURE, false, true, false },
            { "artifacts.boots.Winged Sandals", MAJOR, false, true, false },
            { "artifacts.rings.Wizards Ring", TREASURE, false, true, false },
            { "artifacts.weapons.Gryphonhearts_True_Blade", RELIC, false, false, false },
            { "artifacts.weapons.Gryphonhearts_False_Blade", RELIC, false, false, false },
            { "artifacts.miscellaneous.Grail", RELIC, false, true, false },
            { "artifacts.cloaks.Darkness", RELIC, false, false, false },
            { "artifacts.rings.Light", RELIC, false, false, false },
            { "artifacts.armor.Tiger_Breastplate", RELIC, false, false, false },
            { "artifacts.helms.Tiger", RELIC, false, false, false },
            { "artifacts.weapons.Frost_Hammer", RELIC, false, false, false },
            { "artifacts.armor.Harmonic_Chainmail", RELIC, false, false, false },
            { "artifacts.amulets.Necklace_of_Muses", RELIC, false, false, false },
            { "artifacts.miscellaneous.Aiffe's_Mandolin", RELIC, false, false, false },
            { "artifacts.amulets.Necklace_of_Balance", RELIC, false, false, false },
            { "artifacts.miscellaneous.Flame_of_Chaos", RELIC, false, false, false },
            { "artifacts.miscellaneous.Ice_Scales", RELIC, false, false, false },
            { "artifacts.miscellaneous.Archmage's_Hat", RELIC, false, false, false },
            { "artifacts.staves.Disruption", RELIC, false, false, false },
            { "artifacts.boots.Wayfaring", RELIC, false, false, false },
            { "artifacts.rings.Flares", RELIC, false, false, false },
            { "artifacts.cloaks.Angel_Feather", RELIC, false, false, false },
            };
            return table;
        }

        // What a random staff and a random tome roll: exactly these five each, not every staff or
        // book (heroes4.exe 0x0097274C / 0x00972738, t_random_staff / t_random_tome via
        // FUN_004D9950). The other "staves" are campaign or relic pieces a staff never rolls.
        const std::vector<const char *> & randomStaffs()
        {
            static const std::vector<const char *> names = { "artifacts.staves.Caduceus", "artifacts.staves.Staff of Enchantment", "artifacts.staves.Staff of Death",
                                                             "artifacts.staves.Staff of the Witchking", "artifacts.staves.Staff of Summoning" };
            return names;
        }

        const std::vector<const char *> & randomTomes()
        {
            static const std::vector<const char *> names
                = { "artifacts.tomes-books-manuals.Tome of Life", "artifacts.tomes-books-manuals.Tome of Order", "artifacts.tomes-books-manuals.Tome of Death",
                    "artifacts.tomes-books-manuals.Tome of Chaos", "artifacts.tomes-books-manuals.Tome of Nature" };
            return names;
        }

        // H4Constants.H4Spell: every spell's school (in the alignment bit order) and level, which
        // is what a random shrine's level and its allowed-spell mask are matched against
        // (SKILLS.md 6e). Level 0 spells are the creature abilities, not shrine spells.
        const std::map<int32_t, std::pair<int32_t, int32_t>> & spellTable()
        {
            // spell id -> { alignment, level }
            static const std::map<int32_t, std::pair<int32_t, int32_t>> table = {
            { 0, { 4, 0 } }, // Acid (CHAOS)
            { 1, { 5, 0 } }, // Aging (DEATH)
            { 2, { 5, 2 } }, // Animate Dead (DEATH)
            { 3, { 3, 3 } }, // Anti-Magic (NATURE)
            { 4, { 4, 5 } }, // Armageddon (CHAOS)
            { 5, { 1, 3 } }, // Banish (ORDER)
            { 6, { 1, 4 } }, // Berserk (ORDER)
            { 7, { 1, 0 } }, // Bind Flyer (ORDER)
            { 8, { 0, 1 } }, // Bind Wound (LIFE)
            { 9, { 3, 0 } }, // Bind (NATURE)
            { 10, { 0, 1 } }, // Bless (LIFE)
            { 11, { 1, 4 } }, // Blind (ORDER)
            { 12, { 4, 3 } }, // Bloodfrenzy (CHAOS)
            { 13, { 4, 1 } }, // Bloodlust (CHAOS)
            { 14, { 4, 1 } }, // Sparks (CHAOS)
            { 15, { 5, 1 } }, // Cancellation (DEATH)
            { 16, { 0, 2 } }, // Heavenly Shield (LIFE)
            { 17, { 4, 5 } }, // Chain Lightning (CHAOS)
            { 18, { 1, 4 } }, // Phantom Image (ORDER)
            { 19, { 4, 4 } }, // Cloud of Confusion (CHAOS)
            { 20, { 0, 0 } }, // Cold Resistance (LIFE)
            { 21, { 4, 2 } }, // Confusion (CHAOS)
            { 22, { 1, 2 } }, // Cowardice (ORDER)
            { 23, { 5, 1 } }, // Curse (DEATH)
            { 24, { 5, 4 } }, // Death Call (DEATH)
            { 25, { 5, 0 } }, // Despair (DEATH)
            { 26, { 4, 5 } }, // Disintegrate (CHAOS)
            { 27, { 1, 1 } }, // Dispel (ORDER)
            { 28, { 1, 1 } }, // Displacement (ORDER)
            { 29, { 0, 3 } }, // Celestial Armor (LIFE)
            { 30, { 0, 5 } }, // Divine Intervention (LIFE)
            { 31, { 0, 2 } }, // Defender (LIFE)
            { 32, { 0, 3 } }, // Holy Shout (LIFE)
            { 33, { 3, 5 } }, // Dragon Strength (NATURE)
            { 34, { 5, 2 } }, // Unholy Song (DEATH)
            { 35, { 0, 1 } }, // Exorcism (LIFE)
            { 36, { 5, 3 } }, // Aura of Fear (DEATH)
            { 37, { 5, 0 } }, // Fear Effect (DEATH)
            { 38, { 4, 0 } }, // Fire Aura Effect (CHAOS)
            { 39, { 4, 2 } }, // Fire Bolt (CHAOS)
            { 40, { 0, 0 } }, // Fire Resistance (LIFE)
            { 41, { 4, 3 } }, // Fire Ring (CHAOS)
            { 42, { 4, 0 } }, // Fire Shield (CHAOS)
            { 43, { 4, 3 } }, // Fireball (CHAOS)
            { 44, { 4, 1 } }, // Fire Aura (CHAOS)
            { 45, { 4, 2 } }, // First Strike (CHAOS)
            { 46, { 1, 2 } }, // Flight (ORDER)
            { 47, { 1, 3 } }, // Forgetfulness (ORDER)
            { 48, { 3, 2 } }, // Fortune (NATURE)
            { 49, { 1, 0 } }, // Freezing Attack (ORDER)
            { 50, { 5, 0 } }, // Choking Gas (DEATH)
            { 51, { 3, 2 } }, // Giant Strength (NATURE)
            { 52, { 1, 0 } }, // Mass Forgetfulness (ORDER)
            { 53, { 0, 5 } }, // Guardian Angel (LIFE)
            { 54, { 5, 5 } }, // Hand of Death (DEATH)
            { 55, { 4, 1 } }, // Haste (CHAOS)
            { 56, { 0, 2 } }, // Heal (LIFE)
            { 57, { 4, 0 } }, // Hydra Health (CHAOS)
            { 58, { 0, 1 } }, // Spiritual Armor (LIFE)
            { 59, { 0, 2 } }, // Retribution (LIFE)
            { 60, { 0, 0 } }, // Holy Water (LIFE)
            { 61, { 0, 1 } }, // Holy Word (LIFE)
            { 62, { 1, 5 } }, // Hypnotize (ORDER)
            { 63, { 1, 2 } }, // Ice Bolt (ORDER)
            { 64, { 1, 2 } }, // Create Illusion (ORDER)
            { 65, { 4, 4 } }, // Implosion (CHAOS)
            { 66, { 4, 4 } }, // Inferno (CHAOS)
            { 67, { 4, 0 } }, // Demon Fire (CHAOS)
            { 68, { 5, 2 } }, // Life Drain (DEATH)
            { 69, { 4, 3 } }, // Lightning (CHAOS)
            { 70, { 3, 0 } }, // Luck (NATURE)
            { 71, { 4, 1 } }, // Magic Arrow (CHAOS)
            { 72, { 1, 1 } }, // Magic Fist (ORDER)
            { 73, { 5, 3 } }, // Magic Leech (DEATH)
            { 74, { 4, 3 } }, // Magic Mirror (CHAOS)
            { 75, { 3, 0 } }, // Magic Resistance (NATURE)
            { 76, { 4, 0 } }, // Mana (CHAOS)
            { 77, { 4, 2 } }, // Mana Flare (CHAOS)
            { 78, { 5, 0 } }, // Mana Leech (DEATH)
            { 79, { 0, 2 } }, // Martyr (LIFE)
            { 80, { 0, 3 } }, // Mass Bless (LIFE)
            { 81, { 5, 3 } }, // Mass Cancellation (DEATH)
            { 82, { 5, 3 } }, // Mass Curse (DEATH)
            { 83, { 1, 3 } }, // Mass Dispel (ORDER)
            { 84, { 0, 4 } }, // Mass Exorcism (LIFE)
            { 85, { 4, 4 } }, // Mass First Strike (CHAOS)
            { 86, { 3, 4 } }, // Mass Fortune (NATURE)
            { 87, { 3, 3 } }, // Mass Speed (NATURE)
            { 88, { 0, 3 } }, // Mass Healing (LIFE)
            { 89, { 4, 4 } }, // Mass Misfortune (CHAOS)
            { 90, { 1, 3 } }, // Mass precision (ORDER)
            { 91, { 0, 4 } }, // Mass Chaos Ward (LIFE)
            { 92, { 0, 4 } }, // Mass Death Ward (LIFE)
            { 93, { 0, 4 } }, // Mass Nature Ward (LIFE)
            { 94, { 0, 4 } }, // Mass Order Ward (LIFE)
            { 95, { 4, 3 } }, // Mass Slayer (CHAOS)
            { 96, { 1, 4 } }, // Mass Slow (ORDER)
            { 97, { 3, 4 } }, // Mass Snake Strike (NATURE)
            { 98, { 5, 4 } }, // Mass Sorrow (DEATH)
            { 99, { 0, 4 } }, // Mass Fervor (LIFE)
            { 100, { 5, 4 } }, // Mass Weakness (DEATH)
            { 101, { 5, 2 } }, // Mire (DEATH)
            { 102, { 4, 2 } }, // Misfortune (CHAOS)
            { 103, { 0, 0 } }, // Morale (LIFE)
            { 104, { 3, 1 } }, // Speed (NATURE)
            { 105, { 1, 2 } }, // Slow (ORDER)
            { 106, { 1, 5 } }, // Pain Mirror (ORDER)
            { 107, { 5, 0 } }, // Panic (DEATH)
            { 108, { 3, 1 } }, // Pathfinding (NATURE)
            { 109, { 1, 1 } }, // Blur (ORDER)
            { 110, { 5, 3 } }, // Plague (DEATH)
            { 111, { 5, 1 } }, // Poison (DEATH)
            { 112, { 5, 0 } }, // Poison Attack (DEATH)
            { 113, { 1, 2 } }, // Power Drain (ORDER)
            { 114, { 0, 4 } }, // Prayer (LIFE)
            { 115, { 1, 1 } }, // Precision (ORDER)
            { 116, { 0, 0 } }, // Immortality (LIFE)
            { 117, { 0, 2 } }, // Chaos Ward (LIFE)
            { 118, { 0, 2 } }, // Death Ward (LIFE)
            { 119, { 0, 0 } }, // Life Ward (LIFE)
            { 120, { 0, 2 } }, // Nature Ward (LIFE)
            { 121, { 0, 2 } }, // Order Ward (LIFE)
            { 122, { 4, 0 } }, // Quickness (CHAOS)
            { 123, { 3, 2 } }, // Quicksand (NATURE)
            { 124, { 5, 3 } }, // Raise Ghost (DEATH)
            { 125, { 5, 1 } }, // Raise Skeletons (DEATH)
            { 126, { 5, 5 } }, // Raise Vampires (DEATH)
            { 127, { 1, 3 } }, // Mass Blur (ORDER)
            { 128, { 5, 1 } }, // Disrupting Ray (DEATH)
            { 129, { 0, 0 } }, // Rebirth (LIFE)
            { 130, { 4, 4 } }, // Cat Reflexes (CHAOS)
            { 131, { 0, 3 } }, // Regeneration (LIFE)
            { 132, { 1, 0 } }, // Endurance (ORDER)
            { 133, { 0, 0 } }, // Resurrection (LIFE)
            { 134, { 3, 0 } }, // Rock Growth (NATURE)
            { 135, { 3, 3 } }, // Necromancy Ward (NATURE)
            { 136, { 5, 5 } }, // Sacrifice (DEATH)
            { 137, { 0, 5 } }, // Sanctuary (LIFE)
            { 138, { 1, 0 } }, // Charm (ORDER)
            { 139, { 0, 0 } }, // Simple Healing (LIFE)
            { 140, { 4, 1 } }, // Slayer (CHAOS)
            { 141, { 5, 2 } }, // Fatigue (DEATH)
            { 142, { 5, 0 } }, // Smoke (DEATH)
            { 143, { 3, 2 } }, // Snake Strike (NATURE)
            { 144, { 0, 2 } }, // Song of Peace (LIFE)
            { 145, { 5, 2 } }, // Sorrow (DEATH)
            { 146, { 4, 0 } }, // Speed Potion Effect (CHAOS)
            { 147, { 4, 2 } }, // Spell Shackle (CHAOS)
            { 148, { 0, 2 } }, // Mirth (LIFE)
            { 149, { 1, 5 } }, // Steal All Enchantments (ORDER)
            { 150, { 1, 2 } }, // Steal Enchantment (ORDER)
            { 151, { 3, 1 } }, // Stone Skin (NATURE)
            { 152, { 5, 0 } }, // Stone Gaze (DEATH)
            { 153, { 3, 0 } }, // Strength (NATURE)
            { 154, { 1, 0 } }, // Stun (ORDER)
            { 155, { 3, 2 } }, // Summon Elf (NATURE)
            { 156, { 3, 2 } }, // Summon White Tiger (NATURE)
            { 157, { 3, 3 } }, // Summon Air Elemental (NATURE)
            { 158, { 0, 1 } }, // Summon Ship (LIFE)
            { 159, { 3, 0 } }, // Summon Cerberus (NATURE)
            { 160, { 5, 0 } }, // Summon Ice Demon Devil (DEATH)
            { 161, { 3, 0 } }, // Summon Venom Spawn (NATURE)
            { 162, { 3, 0 } }, // Summon Devil (NATURE)
            { 163, { 3, 3 } }, // Summon Earth Elemental (NATURE)
            { 164, { 3, 5 } }, // Summon Faerie Dragon (NATURE)
            { 165, { 3, 3 } }, // Summon Fire Elemental (NATURE)
            { 166, { 3, 4 } }, // Summon Griffin (NATURE)
            { 167, { 3, 0 } }, // Summon Ice Demon (NATURE)
            { 168, { 3, 0 } }, // Summon Imp (NATURE)
            { 169, { 3, 1 } }, // Summon Leprechaun (NATURE)
            { 170, { 3, 5 } }, // Summon Mantis (NATURE)
            { 171, { 3, 5 } }, // Summon Phoenix (NATURE)
            { 172, { 3, 2 } }, // Summon Satyr (NATURE)
            { 173, { 3, 1 } }, // Summon Sprite (NATURE)
            { 174, { 3, 2 } }, // Wasp Swarm (NATURE)
            { 175, { 3, 4 } }, // Summon Unicorn (NATURE)
            { 176, { 3, 3 } }, // Summon Water Elemental (NATURE)
            { 177, { 3, 1 } }, // Summon Wolf (NATURE)
            { 178, { 1, 3 } }, // Teleport (ORDER)
            { 179, { 3, 1 } }, // Terrain Walk (NATURE)
            { 180, { 5, 0 } }, // Terror (DEATH)
            { 181, { 1, 3 } }, // Town Gate (ORDER)
            { 182, { 5, 4 } }, // Vampiric Touch (DEATH)
            { 183, { 1, 1 } }, // Visions (ORDER)
            { 184, { 3, 0 } }, // Water Walk (NATURE)
            { 185, { 5, 2 } }, // Weakness (DEATH)
            { 186, { 1, 0 } }, // Frozen (ORDER)
            { 187, { 3, 4 } }, // Summon Waspwort (NATURE)
            { 188, { 1, 0 } }, // Berserk Effect (ORDER)
            { 189, { 1, 0 } }, // Block (ORDER)
            { 190, { 2, 0 } }, // Devour (MIGHT)
            { 191, { 0, 0 } }, // Robe of the Guardian (LIFE)
            { 192, { 1, 0 } }, // Hypnotize Effect (ORDER)
            { 193, { 0, 0 } }, // Martyr Client (LIFE)
            { 194, { 5, 0 } }, // Sacrifice Client (DEATH)
            { 195, { 5, 0 } }, // Vampirism (DEATH)
            { 196, { 5, 0 } }, // Acid Potion (DEATH)
            { 197, { 3, 0 } }, // Binding Potion (NATURE)
            { 198, { 1, 0 } }, // Cold Potion (ORDER)
            { 199, { 5, 0 } }, // Despair Potion (DEATH)
            { 200, { 3, 0 } }, // Endurance Potion (NATURE)
            { 201, { 4, 0 } }, // Fire Potion (CHAOS)
            { 202, { 4, 0 } }, // Fire Resistance Potion (CHAOS)
            { 203, { 5, 0 } }, // Choking Gas Potion (DEATH)
            { 204, { 0, 0 } }, // Healing Potion (LIFE)
            { 205, { 3, 0 } }, // Health Potion (NATURE)
            { 206, { 0, 0 } }, // Holy Water Potion (LIFE)
            { 207, { 3, 0 } }, // Luck Potion (NATURE)
            { 208, { 1, 0 } }, // Mana Potion (ORDER)
            { 209, { 0, 0 } }, // Mirth Potion (LIFE)
            { 210, { 5, 0 } }, // Poison Potion (DEATH)
            { 211, { 1, 0 } }, // Precognition Potion (ORDER)
            { 212, { 3, 0 } }, // Quickness Potion (NATURE)
            { 213, { 2, 0 } }, // Resistance Potion (MIGHT)
            { 214, { 0, 0 } }, // Restoration Potion (LIFE)
            { 215, { 5, 0 } }, // Smoke Potion (DEATH)
            { 216, { 3, 0 } }, // Speed Potion (NATURE)
            { 217, { 0, 0 } }, // Strength Potion (LIFE)
            };
            return table;
        }

        // The dwellings a random creature dwelling can become, with the tier of their creature:
        // heroes4.exe's own list (0x009740D0), one dwelling per creature (FUN_0043BF70: "creature
        // generators." + the name). FUN_0043C080 rolls a creature of the tier among those that have
        // a dwelling - creature 50 (pirates) excluded - and the dwelling is that creature's. The
        // archive has more dwelling models (the placeholder "gnoll hut", magic rainbow, wine keg,
        // embalmers lab, ...) which the original never rolls. SKILLS.md 6e.
        struct DwellingKind
        {
            const char * name;
            int32_t tier;
            int32_t creature; // the creature id it generates
        };
        const std::vector<DwellingKind> & dwellingTable()
        {
            static const std::vector<DwellingKind> table = {
            { "creature generators.altar of air", 3, 0 }, // air elemental
            { "creature generators.altar of light", 4, 1 }, // archangel
            { "creature generators.ballista works", 2, 2 }, // ballista
            { "creature generators.den of thieves", 1, 3 }, // bandit
            { "creature generators.behemoth crag", 4, 4 }, // behemoth
            { "creature generators.pillarofeyes", 2, 5 }, // beholder
            { "creature generators.dragon cave", 4, 6 }, // black dragon
            { "creature generators.dragon graveyard", 4, 7 }, // bone dragon
            { "creature generators.centaur stables", 1, 8 }, // centaur
            { "creature generators.kennels", 2, 9 }, // cerberus
            { "creature generators.knight's chapter", 4, 10 }, // champion
            { "creature generators.archery range", 1, 11 }, // crossbowman
            { "creature generators.barracks", 3, 12 }, // crusader
            { "creature generators.cyclops cave", 3, 13 }, // cyclops
            { "creature generators.spawning pit", 3, 14 }, // venom spawn
            { "creature generators.temple of the damned", 4, 15 }, // archdevil
            { "creature generators.dragon factory", 4, 16 }, // dragon golem
            { "creature generators.dwarven mines", 1, 17 }, // dwarf
            { "creature generators.altar of earth", 3, 18 }, // earth elemental
            { "creature generators.lava tube", 3, 19 }, // efreet
            { "creature generators.homestead", 2, 20 }, // elf
            { "creature generators.magic forest", 4, 21 }, // faerie dragon
            { "creature generators.altar of fire", 3, 22 }, // fire elemental
            { "creature generators.parapet", 2, 23 }, // gargoyle
            { "creature generators.altar of wishes", 3, 24 }, // genie
            { "creature generators.barrow mound", 2, 25 }, // ghost
            { "creature generators.berserker dwelling", 1, 26 }, // berserker
            { "creature generators.golem factory", 2, 27 }, // gold golem
            { "creature generators.griffin cliffs", 3, 28 }, // griffin
            { "creature generators.halfling burrow", 1, 29 }, // halfling
            { "creature generators.harpy nest", 2, 30 }, // harpy
            { "creature generators.hydra pond", 4, 31 }, // hydra
            { "creature generators.ice cave", 3, 32 }, // ice demon
            { "creature generators.torture chamber", 1, 33 }, // imp
            { "creature generators.faerie mound", 1, 34 }, // leprechaun
            { "creature generators.mage tower", 2, 35 }, // mage
            { "creature generators.mantis nest", 4, 36 }, // mantis
            { "creature generators.statuary garden", 2, 37 }, // medusa
            { "creature generators.minotaur's maze", 2, 39 }, // minotaur
            { "creature generators.monestary", 3, 40 }, // monk
            { "creature generators.cursed pyramid", 2, 41 }, // mummy
            { "creature generators.golden pavilion", 3, 42 }, // naga
            { "creature generators.black wood", 3, 43 }, // nightmare
            { "creature generators.nomad tents", 2, 44 }, // nomad
            { "creature generators.ogre fort", 3, 45 }, // ogre mage
            { "creature generators.orc camp", 1, 46 }, // orc
            { "creature generators.hovel", 1, 47 }, // peasant
            { "creature generators.funeral pyre", 4, 48 }, // phoenix
            { "creature generators.guardhouse", 2, 49 }, // pikeman
            { "creature generators.enchanted grove", 2, 51 }, // satyr
            { "creature generators.cemetery", 1, 53 }, // skeleton
            { "creature generators.squire's guild", 1, 54 }, // squire
            { "creature generators.fae trees", 1, 55 }, // sprite
            { "creature generators.cliff nest", 4, 56 }, // thunderbird
            { "creature generators.cloud castle", 4, 57 }, // titan
            { "creature generators.troglodyte warren", 1, 58 }, // troglodyte
            { "creature generators.troll cave", 2, 59 }, // troll
            { "creature generators.unicorn glade", 3, 60 }, // unicorn
            { "creature generators.mansion", 3, 61 }, // vampire
            { "creature generators.altar of water", 3, 62 }, // water elemental
            { "creature generators.tiger den", 2, 63 }, // white tiger
            { "creature generators.wolf den", 1, 64 }, // wolf
            { "creature generators.crypt", 1, 65 }, // zombie
            { "creature generators.hot_house", 3, 66 }, // waspwort
            { "creature generators.goblin_armory", 3, 67 }, // goblin knight
            { "creature generators.ward_sorcery", 4, 68 }, // evil sorceress
            { "creature generators.gargantuan_dell", 4, 69 }, // gargantuan
            { "creature generators.dark_knights_sanctum", 4, 70 }, // dark champion
            { "creature generators.siege_workshop", 4, 71 }, // catapult
            { "creature generators.beast_pen", 4, 72 }, // frenzied gnasher
            };
            return table;
        }

        // ⚠️ Objects whose art in this archive is the developers' magenta "DELETE ME NOW!!!"
        // placeholder (613x513) rather than a real picture - cut content that still has a table
        // entry. A roll must never land on one: the map would show a five-tile magenta box.
        // 63 resources carry that art; these are the ones a roll could otherwise produce
        // (ADVENTURE_MAP.md 39i). "--check-random-tables" re-checks this list against the archive.
        bool hasPlaceholderArt( const std::string & name )
        {
            static const std::vector<std::string> names = { "artifacts.boots.Boots of Levitation", "artifacts.miscellaneous.Arms of Legion",
                                                            "artifacts.miscellaneous.Head of Legion", "artifacts.miscellaneous.Legs of Legion",
                                                            "artifacts.miscellaneous.Statue of Legion", "artifacts.miscellaneous.Torso of Legion",
                                                            "artifacts.miscellaneous.Victory Banner" };
            return std::find( names.begin(), names.end(), name ) != names.end();
        }

        // The seven materials a random pile can turn out to be, spelled as a placed pile's name.
        constexpr const char * materialPiles[7] = { "Gold", "Wood", "Ore", "Crystal", "Sulfur", "Mercury", "Gem" };

        // The alignment's own name, as an object's minor type spells it.
        const char * alignmentName( const int32_t alignment )
        {
            constexpr const char * names[H4Map::ALIGNMENT_COUNT] = { "life", "order", "might", "nature", "chaos", "death" };
            return names[alignment < 0 || alignment >= H4Map::ALIGNMENT_COUNT ? 0 : alignment];
        }

        // The alignment a town object stands for, from its minor type ("castle.Asylum.Fort" is
        // minor type "chaos"), or -1 if the name is not one of the six.
        int32_t alignmentOfName( const std::string & minorType )
        {
            static const std::map<std::string, int32_t> names = { { "life", H4Map::ALIGNMENT_LIFE },     { "order", H4Map::ALIGNMENT_ORDER },
                                                                  { "might", H4Map::ALIGNMENT_MIGHT },   { "nature", H4Map::ALIGNMENT_NATURE },
                                                                  { "chaos", H4Map::ALIGNMENT_CHAOS },   { "death", H4Map::ALIGNMENT_DEATH } };
            const auto found = names.find( minorType );
            return found == names.end() ? -1 : found->second;
        }

        // A small deterministic hash, so a map always resolves its random heroes the same way
        // instead of drawing different ones on every load.
        uint32_t mixSeed( uint32_t value )
        {
            value ^= value >> 16;
            value *= 0x7FEB352Du;
            value ^= value >> 15;
            value *= 0x846CA68Bu;
            value ^= value >> 16;
            return value;
        }

        // heroes4.exe's global generator (DAT_00AC16F8): state = state * 0x343FD + 0x269EC3, and a
        // draw is bits 16-30 of the new state. The game-start rolls step it; here each placeholder
        // starts it from its own hash of the game seed, so one roll never shifts another's.
        struct GameRandom
        {
            uint32_t state{};

            int32_t next()
            {
                state = state * 0x343FDu + 0x269EC3u;
                return static_cast<int32_t>( ( state >> 16 ) & 0x7FFFu );
            }

            // next() % count, as the game uses it; 0 for an empty range.
            int32_t below( const int32_t count )
            {
                const int32_t draw = next();
                return count > 0 ? draw % count : 0;
            }
        };

        // heroes4.exe FUN_007F3380: one creature for a random monster, or -1. It walks the 74 creature
        // ids and keeps each that qualifies with probability 1/(number seen so far) - a uniform pick.
        // A creature qualifies when its expansion is available, one of it is worth no more than
        // `limit`, its level is in [minLevel, maxLevel], it lives in water exactly when the tile is
        // water, and (for the second stack) it has `alignment` and is not worth exactly `limit`
        // unless it is `exact`. SKILLS.md 6g.
        int32_t pickRandomCreature( GameRandom & random, const int32_t alignment, const bool water, const int32_t limit, const int32_t exact,
                                    const int32_t minLevel, const int32_t maxLevel, const int32_t expansion )
        {
            int32_t seen = 0;
            int32_t picked = -1;
            for ( int32_t id = 0; id < AdvActor::creatureIdCount; ++id ) {
                const int32_t value = AdvActor::creatureStrength( id );
                const int32_t level = AdvActor::creatureLevel( id );
                if ( AdvActor::creatureExpansion( id ) > expansion || value > limit || ( exact != -1 && id != exact && value == limit ) )
                    continue;
                if ( AdvActor::isWaterCreature( id ) != water || level < minLevel || level > maxLevel )
                    continue;
                if ( alignment != -1 && AdvActor::creatureAlignment( id ) != alignment )
                    continue;
                ++seen;
                if ( random.below( seen ) == 0 )
                    picked = id;
            }
            return picked;
        }
    }

    std::vector<std::string> randomRollNames()
    {
        std::vector<std::string> names;
        for ( const ArtifactInfo & artifact : artifactTable() ) {
            // Only the names a roll can actually produce: the never-random ones and the ones
            // excluded for carrying placeholder art are not checked.
            if ( !artifact.never && !hasPlaceholderArt( artifact.name ) )
                names.emplace_back( artifact.name );
        }
        for ( const char * material : materialPiles )
            names.emplace_back( std::string( "Resources." ) + material );
        for ( const char * town : alignmentTowns ) {
            names.emplace_back( std::string( "castle." ) + town + ".Fort" );
            names.emplace_back( std::string( "castle." ) + town + ".Fort R" );
        }
        for ( const auto & [name, tier, creature] : dwellingTable() ) {
            (void)tier;
            (void)creature;
            names.emplace_back( name );
        }
        for ( int32_t school = 0; school < ALIGNMENT_COUNT; ++school ) {
            if ( school == ALIGNMENT_MIGHT )
                continue; // might has no shrine art: its only spells are the level-0 abilities
            for ( int32_t level = 1; level <= 5; ++level )
                names.emplace_back( std::string( "shrines." ) + alignmentName( school ) + " " + std::to_string( level ) );
        }
        // What a random weekly generator becomes, and the mine every vein turns into.
        for ( const char * generator : { "woodcutters_cottage", "Miner's Guilds", "Crystal Pool", "Imp Pit", "Apprentice's Lab", "Leprechaun" } )
            names.emplace_back( std::string( "mine.Weekly." ) + generator );
        for ( const char * vein : { "Gold", "Wood Pile", "Ore", "Crystal", "Sulfur", "Cinnabar", "Gem" } ) {
            names.emplace_back( mineOfVein( std::string( "mine.Vein." ) + vein ) );
            names.emplace_back( mineOfVein( std::string( "mine.Vein." ) + vein + " R" ) );
        }
        return names;
    }

    int32_t dwellingCreature( const PlacedObject & object )
    {
        const std::string name = toLower( object.name );
        for ( const auto & [model, tier, creature] : dwellingTable() ) {
            (void)tier;
            if ( toLower( model ) == name )
                return creature;
        }
        // "black_dragon_dwelling" -> "black dragon" (the creature table's keywords use spaces).
        std::string keyword = toLower( object.minorType );
        const size_t suffix = keyword.rfind( "_dwelling" );
        if ( suffix == std::string::npos )
            return -1;
        keyword.resize( suffix );
        std::replace( keyword.begin(), keyword.end(), '_', ' ' );
        for ( int32_t id = 0; id <= 83; ++id )
            if ( toLower( AdvActor::creatureKeyword( id ) ) == keyword )
                return id;
        return -1;
    }

    MaterialSite mineSite( const std::string & objectName )
    {
        const std::string name = toLower( objectName );
        if ( name.rfind( "mine.", 0 ) != 0 || name.find( "vein" ) != std::string::npos || name.find( "weekly" ) != std::string::npos )
            return {};
        static const std::array<std::pair<const char *, MaterialSite>, 7> sites{ { { "gold", { MATERIAL_GOLD, "gold_mine" } },
                                                                                  { "sawmill", { MATERIAL_WOOD, "sawmill" } },
                                                                                  { "ore pit", { MATERIAL_ORE, "ore_pit" } },
                                                                                  { "crystal", { MATERIAL_CRYSTAL, "crystal_mine" } },
                                                                                  { "sulfur", { MATERIAL_SULFUR, "sulfur_mine" } },
                                                                                  { "alchemist", { MATERIAL_MERCURY, "alchemists_lab" } },
                                                                                  { "gem", { MATERIAL_GEMS, "gem_mine" } } } };
        for ( const auto & [key, site] : sites )
            if ( name.find( key ) != std::string::npos )
                return site;
        return {};
    }

    MaterialSite abandonedMineSite( const std::string & minorType, const std::string & objectName )
    {
        // table.adventure object's abandoned_mine minor types (each with its "Name" row).
        static const std::array<std::pair<const char *, MaterialSite>, 7> sites{ { { "abandoned_gold_mine", { MATERIAL_GOLD, "abandoned_gold_mine" } },
                                                                                  { "abandoned_sawmill", { MATERIAL_WOOD, "abandoned_sawmill" } },
                                                                                  { "abandoned_ore_pit", { MATERIAL_ORE, "abandoned_ore_pit" } },
                                                                                  { "abandoned_crystal_mine", { MATERIAL_CRYSTAL, "abandoned_crystal_mine" } },
                                                                                  { "abandoned_sulfur_mine", { MATERIAL_SULFUR, "abandoned_sulfur_mine" } },
                                                                                  { "abandoned_alchemists_lab", { MATERIAL_MERCURY, "abandoned_alchemists_lab" } },
                                                                                  { "abandoned_gem_mine", { MATERIAL_GEMS, "abandoned_gem_mine" } } } };
        const std::string minor = toLower( minorType );
        for ( const auto & [key, site] : sites )
            if ( minor == key )
                return site;
        const std::string name = toLower( objectName );
        static const std::array<std::pair<const char *, size_t>, 6> byName{
            { { "sawmill", 1 }, { "ore", 2 }, { "crystal", 3 }, { "sulfur", 4 }, { "alchemist", 5 }, { "gem", 6 } } };
        for ( const auto & [key, index] : byName )
            if ( name.find( key ) != std::string::npos )
                return sites[index].second;
        return sites[0].second;
    }

    MaterialSite veinSite( const std::string & objectName )
    {
        const std::string name = toLower( objectName );
        static const std::array<std::pair<const char *, MaterialSite>, 7> sites{ { { "gold", { MATERIAL_GOLD, "gold_vein" } },
                                                                                  { "wood pile", { MATERIAL_WOOD, "logging_camp" } },
                                                                                  { "ore", { MATERIAL_ORE, "ore_deposit" } },
                                                                                  { "crystal", { MATERIAL_CRYSTAL, "crystal_vein" } },
                                                                                  { "sulfur", { MATERIAL_SULFUR, "sulfur_vein" } },
                                                                                  { "cinnabar", { MATERIAL_MERCURY, "cinnabar_deposit" } },
                                                                                  { "gem", { MATERIAL_GEMS, "gem_vein" } } } };
        const size_t at = name.find( "vein." );
        if ( at == std::string::npos )
            return {};
        const std::string kind = name.substr( at + 5 );
        for ( const auto & [key, site] : sites )
            if ( kind.rfind( key, 0 ) == 0 )
                return site;
        return {};
    }

    MaterialSite weeklyGeneratorSite( const std::string & objectName )
    {
        const std::string name = toLower( objectName );
        static const std::array<std::pair<const char *, MaterialSite>, 7> sites{ { { "water wheel", { MATERIAL_GOLD, "water_wheel" } },
                                                                                  { "woodcutter", { MATERIAL_WOOD, "woodcutters_cottage" } },
                                                                                  { "miner", { MATERIAL_ORE, "miners_guild" } },
                                                                                  { "crystal pool", { MATERIAL_CRYSTAL, "crystal_garden" } },
                                                                                  { "imp pit", { MATERIAL_SULFUR, "imp_pit" } },
                                                                                  { "apprentice", { MATERIAL_MERCURY, "apprentices_lab" } },
                                                                                  { "leprechaun", { MATERIAL_GEMS, "leprechaun" } } } };
        if ( name.find( "weekly" ) == std::string::npos )
            return {};
        for ( const auto & [key, site] : sites )
            if ( name.find( key ) != std::string::npos )
                return site;
        return {};
    }

    std::string mineOfVein( const std::string & veinName )
    {
        // The vein's own name after "Vein.", mapped to the mine models' names; the R (mirrored)
        // variant stays.
        const std::string lower = toLower( veinName );
        const bool mirrored = lower.size() > 2 && lower.compare( lower.size() - 2, 2, " r" ) == 0;
        static const std::array<std::pair<const char *, const char *>, 7> mines{ { { "gold", "Gold" },
                                                                                  { "wood pile", "Sawmill" },
                                                                                  { "ore", "Ore Pit" },
                                                                                  { "crystal", "Crystal" },
                                                                                  { "sulfur", "Sulfur" },
                                                                                  { "cinnabar", "Alchemists Lab" },
                                                                                  { "gem", "Gem" } } };
        const size_t at = lower.find( "vein." );
        if ( at == std::string::npos )
            return {};
        const std::string kind = lower.substr( at + 5 );
        for ( const auto & [key, mine] : mines )
            if ( kind.rfind( key, 0 ) == 0 )
                return std::string( "mine." ) + mine + ( mirrored ? " R" : "" );
        return {};
    }

    void rollWeeklyStock( PlacedObject & object, const uint32_t seed )
    {
        const uint32_t first = ( seed >> 16 ) & 0x7FFFu;
        const uint32_t second = ( mixSeed( seed ) >> 16 ) & 0x7FFFu;
        if ( object.majorType == "windmill" ) {
            // FUN_00477CD0 / FUN_004787F0: r & 3 -> crystal, sulfur, mercury, gems; then r % 3 + 4.
            object.material = static_cast<int8_t>( MATERIAL_CRYSTAL + static_cast<int32_t>( first & 3u ) );
            object.materialAmount = static_cast<int32_t>( second % 3u + 4u );
            return;
        }
        // FUN_008CBD10 / FUN_008CCBE0: the type's material in the table at 0x00997FF0; a non-gold one
        // becomes 500 gold when r & 1 == 0.
        static constexpr std::array<int32_t, MATERIAL_COUNT> weeklyAmount{ 1000, 10, 10, 5, 5, 5, 5 };
        const MaterialSite site = weeklyGeneratorSite( object.name );
        if ( site.material < 0 )
            return;
        object.material = site.material;
        object.materialAmount = weeklyAmount[static_cast<size_t>( site.material )];
        if ( site.material != MATERIAL_GOLD && ( first & 1u ) == 0 ) {
            object.material = MATERIAL_GOLD;
            object.materialAmount = 500;
        }
    }

    double difficultyFactor( const int32_t difficulty )
    {
        static constexpr std::array<double, 5> factors{ 0.6667, 1.0, 1.5, 2.0, 3.0 }; // 0x00990028
        return factors[static_cast<size_t>( std::clamp( difficulty, 0, 4 ) )];
    }

    uint16_t scaledStackCount( const uint16_t count, const int32_t difficulty )
    {
        // FUN_0063E240: FIMUL of (count << 8 | 256ths) by the factor, __ftol (towards zero), at least 0x100.
        const int64_t scaled = std::max<int64_t>( 256, static_cast<int64_t>( static_cast<double>( count ) * 256.0 * difficultyFactor( difficulty ) ) );
        return static_cast<uint16_t>( std::min<int64_t>( scaled >> 8, 0xFFFF ) );
    }

    namespace
    {
        // The game start's setup pass (FUN_004D12D0 calls every object's vtable +0x74 with phase 0, then again with phase 1, 2, ...
        // for the objects that asked for another phase) reaches FUN_00641A60, which calls vtable +0xC8 of the 7 members of the
        // object's army: t_army (FUN_005242B0), t_abstract_town's garrison (FUN_00417BA0), t_adv_dwelling's guards
        // (FUN_0043ECD0), t_adv_garrison / t_mine / t_ownable_garrisonable_adv_object (FUN_007D51D0) and t_adv_abandoned_mine
        // (FUN_00426C70, always as unowned). A creature's +0xC8 (FUN_0063E240) multiplies its stack by the difficulty factor
        // when the object has no owner. A hero's (FUN_00730F00) asks for phase 1 when its identity is random (+0x6D4 < 0), so
        // the army is set up twice and its creatures scaled twice. This runs before the random monsters are rolled (their
        // +0x70, FUN_007F3910, comes after the pass and scales the strength instead), so they are not scaled here.
        // The dwellings' guards are made by Game::Town::initializeDwellings, which scales them itself. AI.md 4a.
        void scaleNeutralStacks( MapData & map )
        {
            const int32_t difficulty = map.start.difficulty;
            if ( difficultyFactor( difficulty ) == 1.0 )
                return;
            const auto scale = [difficulty]( std::vector<std::pair<uint16_t, uint16_t>> & stacks, const int32_t times ) {
                // 🟡 A count of 0 is left alone (the armies' are rolled just before this; the original's +0xC8 would make one creature).
                for ( auto & stack : stacks )
                    for ( int32_t i = 0; i < times && stack.second > 0; ++i )
                        stack.second = scaledStackCount( stack.second, difficulty );
            };
            for ( ArmyStack & army : map.armies ) {
                if ( army.player < 6 )
                    continue;
                bool randomHero = false;
                if ( army.hasHero )
                    for ( const Hero & hero : map.heroes )
                        if ( hero.row == army.row && hero.col == army.col && hero.level == army.level )
                            randomHero = AdvActor::portraitKeyword( hero.portrait ).empty();
                scale( army.creatures, randomHero ? 2 : 1 );
            }
            for ( PlacedObject & object : map.objects )
                if ( object.owner >= 6 && !object.guards.empty() && object.majorType != "creature_dwelling" )
                    scale( object.guards, object.garrisonHeroRandom ? 2 : 1 );
        }
    }

    void resolveRandomObjects( MapData & map )
    {
        // The game-start step the original runs and this engine has been missing: the map's random
        // placeholders become real objects. Done here for towns and heroes, in that order, because
        // a random hero's class follows its player's alignment and a player's alignment is best
        // read off the town they start in. See SKILLS.md 6/6a.
        //
        // A player's alignment is a setup choice the map does not store - it only says which
        // alignments a player MAY take (PlayerInfo::alignmentMask). The setup screen's choice
        // (StartOptions::alignment, UI.md 2a) wins; a player left on "Random Alignment" gets one
        // inferred, in this order:
        //   1. the faction of a concrete town the player already owns,
        //   2. failing that, the only alignment their mask allows,
        //   3. failing that, one of the allowed ones picked from the map seed - so the six players
        //      of a free-for-all map do not all turn out to be Knights.
        // Every roll is a hash of gameSeed: the same seed resolves the same world, and a new game
        // draws a new seed, so each game gets different random objects (SKILLS.md 6f).
        std::map<uint8_t, int32_t> playerAlignment;
        for ( uint8_t player = 0; player < map.start.alignment.size(); ++player ) {
            if ( map.start.alignment[player] >= 0 && map.start.alignment[player] < ALIGNMENT_COUNT )
                playerAlignment.emplace( player, map.start.alignment[player] );
        }
        for ( const PlacedObject & object : map.objects ) {
            // H4Player ids are 0-based (0 red ... 5 teal) and 6 is neutral, so an unowned town is
            // owner 6, not 0.
            if ( object.owner >= 6 || object.majorType != "town" )
                continue;
            const int32_t alignment = alignmentOfName( object.minorType );
            if ( alignment >= 0 )
                playerAlignment.emplace( object.owner, alignment );
        }

        const auto alignmentOfPlayer = [&map, &playerAlignment]( const uint8_t player ) {
            const auto known = playerAlignment.find( player );
            if ( known != playerAlignment.end() )
                return known->second;

            uint8_t mask = 63;
            for ( const PlayerInfo & info : map.players ) {
                if ( info.color == player ) {
                    mask = info.alignmentMask;
                    break;
                }
            }
            if ( mask == 0 )
                mask = 63;
            std::vector<int32_t> allowed;
            for ( int32_t bit = 0; bit < ALIGNMENT_COUNT; ++bit ) {
                if ( ( mask & ( 1u << bit ) ) != 0 )
                    allowed.push_back( alignmentOfMaskBit( bit ) );
            }
            if ( allowed.empty() )
                allowed.push_back( ALIGNMENT_LIFE );
            const uint32_t roll = mixSeed( map.gameSeed + 0x9E3779B9u * ( static_cast<uint32_t>( player ) + 1u ) );
            const int32_t chosen = allowed[roll % allowed.size()];
            playerAlignment[player] = chosen;
            return chosen;
        };
        // M7: kept for the scripts' is_alignment (heroes4.exe t_player +0x64); the roll depends on the seed and the player only.
        for ( const PlayerInfo & info : map.players )
            if ( info.color < map.playerAlignment.size() )
                map.playerAlignment[info.color] = static_cast<int8_t>( alignmentOfPlayer( info.color ) );

        // Random towns. Their faction comes from the player they belong to - by ownership, or by
        // the placeholder's own H4LinkageObject ("player" links it to a starting player, "town"
        // chains it to another town's roll) - and from the seed when nothing ties them to anyone,
        // which is how a neutral random town is decided.
        std::map<std::string, int32_t> townAlignmentByName; // for the "town" links
        std::vector<PlacedObject *> randomTowns;
        for ( PlacedObject & object : map.objects ) {
            if ( object.majorType == "town" ) {
                const int32_t alignment = alignmentOfName( object.minorType );
                if ( alignment >= 0 )
                    townAlignmentByName.emplace( toLower( object.name ), alignment );
            }
            else if ( object.majorType.rfind( "random_town", 0 ) == 0 ) {
                randomTowns.push_back( &object );
            }
        }

        // Several passes, so a town linked to another town settles once that one has: each pass
        // resolves what it can, and the last falls back to the seed for anything still waiting (a
        // link to a town that does not exist, or a cycle).
        for ( int32_t pass = 0; pass < 3 && !randomTowns.empty(); ++pass ) {
            const bool lastPass = pass == 2;
            std::vector<PlacedObject *> pending;
            for ( PlacedObject * town : randomTowns ) {
                int32_t alignment = -1;
                if ( town->owner < 6 )
                    alignment = alignmentOfPlayer( town->owner );
                else if ( town->linkType == "player" && town->linkPlayer < 6 )
                    alignment = alignmentOfPlayer( town->linkPlayer );
                else if ( town->linkType == "town" ) {
                    const auto linked = townAlignmentByName.find( toLower( town->linkTown ) );
                    if ( linked != townAlignmentByName.end() )
                        alignment = linked->second;
                }
                if ( alignment < 0 ) {
                    if ( !lastPass ) {
                        pending.push_back( town );
                        continue;
                    }
                    const uint32_t roll = mixSeed( map.gameSeed + static_cast<uint32_t>( town->row ) * 1000u + static_cast<uint32_t>( town->col ) );
                    alignment = static_cast<int32_t>( roll % ALIGNMENT_COUNT );
                }

                // "castle.Random Town" / "castle.Random Town R" become that faction's fort, keeping
                // the R (mirrored) variant the placeholder asked for. 🟡 Fort is the level every
                // placed town in the bundled maps is built at; which level the original gives a
                // random town is not confirmed.
                const bool mirrored = !town->name.empty() && ( town->name.back() == 'R' || town->name.back() == 'r' );
                town->name = std::string( "castle." ) + alignmentTowns[alignment] + ".Fort" + ( mirrored ? " R" : "" );
                town->majorType = "town";
                town->minorType = alignmentName( alignment );
                town->resolvedFromRandom = true;
                townAlignmentByName.emplace( toLower( town->name ), alignment );
            }
            randomTowns.swap( pending );
        }

        // Hand-placed stacks with amount 0 (SKILLS.md 6: most bundled maps store 0, very likely "roll
        // the size at game start"): each such stack gets a count the way a random monster does -
        // the creature's tier's default strength band, x0.8..x1.2 of the tier base, then ceil(2 x
        // strength / (3 x value)). 🟡 The original's rule for them is not traced; this matches the
        // random monsters' sizes. Hero escorts store real numbers and are left alone.
        {
            static constexpr int32_t defaultBand[4][2] = { { 248, 372 }, { 620, 930 }, { 1488, 2232 }, { 3968, 5952 } };
            for ( ArmyStack & stack : map.armies ) {
                for ( auto & [creature, count] : stack.creatures ) {
                    if ( count != 0 )
                        continue;
                    GameRandom random{ mixSeed( map.gameSeed + static_cast<uint32_t>( stack.row ) * 7919u + static_cast<uint32_t>( stack.col ) * 31u + creature ) };
                    const int32_t tier = std::clamp( AdvActor::creatureLevel( creature ), 1, 4 );
                    const int32_t low = defaultBand[tier - 1][0], high = defaultBand[tier - 1][1];
                    const int32_t strength = low + random.below( std::max( 1, high - low + 1 ) );
                    const int32_t value = std::max( 1, AdvActor::creatureStrength( creature ) );
                    count = static_cast<uint16_t>( std::max( 1, ( value * 3 - 1 + strength * 2 ) / ( value * 3 ) ) );
                }
            }
        }

        // The unowned stacks x the difficulty, as the game start's setup pass does - before the random monsters below.
        scaleNeutralStacks( map );

        // Random monsters - heroes4.exe t_random_monster / t_random_random_monster, placed by
        // FUN_007F3910 (SKILLS.md 6g). The placeholder's name carries the tier ("Random
        // creatures.RandomLv1".."RandomLv4"); "random_random_monster" is any level. The roll
        // becomes an ordinary neutral army stack on the placeholder's own tile:
        //   1. Strength. The map's band (H4RandomCreature min/max) counts in PEASANTS: both ends are
        //      multiplied by a peasant's value (4). A band of 0..0 means the tier's default,
        //      tier-base x 0.8 .. x 1.2 (FUN_007F4530): 248-372, 620-930, 1488-2232, 3968-5952,
        //      and tier 3's for a fully random monster. The roll is uniform in the band, then
        //      scaled by the difficulty (x0.667 / 1 / 1.5 / 2 / 3, 0x00990028) - the setup
        //      screen's choice (StartOptions::difficulty), normal when a map is opened directly.
        //   2. The creature: pickRandomCreature() - water creatures (mermaid, pirate, sea monster)
        //      only on water, everything else only on land, nothing from a newer expansion than
        //      the map's, and nothing worth more than the whole strength.
        //   3. Count = ceil(2 x strength / (3 x value)), at least 1 (strength / value for a mermaid
        //      or sea monster).
        //   4. What that leaves over, if anything, buys a second stack (FUN_007F32B0): a creature of
        //      the first one's alignment, its level or one below, worth at most min(leftover,
        //      first creature's value), leftover / its value of them.
        for ( PlacedObject & object : map.objects ) {
            const bool anyLevel = object.majorType == "random_random_monster";
            if ( object.majorType.rfind( "random_monster", 0 ) != 0 && !anyLevel )
                continue;
            object.resolvedFromRandom = true;

            GameRandom random{ mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 7919u + static_cast<uint32_t>( object.col ) ) };

            int32_t tier = 0;
            const size_t marker = toLower( object.name ).rfind( "randomlv" );
            if ( !anyLevel && marker != std::string::npos && marker + 8 < object.name.size() )
                tier = object.name[marker + 8] - '0';
            const bool tiered = tier >= 1 && tier <= 4;
            const int32_t minLevel = tiered ? tier : 0;
            const int32_t maxLevel = tiered ? tier : 5;

            static constexpr int32_t defaultBand[4][2] = { { 248, 372 }, { 620, 930 }, { 1488, 2232 }, { 3968, 5952 } };
            const int32_t peasant = AdvActor::creatureStrength( 47 );
            int32_t low = defaultBand[( tiered ? tier : 3 ) - 1][0];
            int32_t high = defaultBand[( tiered ? tier : 3 ) - 1][1];
            if ( object.maxStrength >= 1 ) {
                low = static_cast<int32_t>( object.minStrength ) * peasant;
                high = static_cast<int32_t>( object.maxStrength ) * peasant;
            }
            const double difficulty = difficultyFactor( map.start.difficulty );
            const int32_t strength = static_cast<int32_t>( ( low + random.below( std::max( 1, high - low + 1 ) ) ) * difficulty );

            // The placeholder's tile. ArmyStack, like TileGrid, is one-based; PlacedObject is not.
            const int32_t row = object.row + 1, col = object.col + 1;
            // 🟡 "Water" is terrain family 0; FUN_00405350 also treats type 9 that way and looks at
            // what lies on a water tile, neither of which this engine models yet.
            bool onWater = false;
            if ( object.level >= 0 && object.level < static_cast<int32_t>( map.levels.size() ) ) {
                const TileGrid & grid = map.levels[static_cast<size_t>( object.level )];
                const Tile & tile = grid.at( row, col );
                onWater = tile.exists && ( tile.terrainCode & 0xFF ) == 0;
            }

            const int32_t expansion = map.expansion;
            const int32_t creature = pickRandomCreature( random, -1, onWater, strength, -1, minLevel, maxLevel, expansion );
            if ( creature < 0 )
                continue; // the game places nothing either
            const int32_t value = std::max( 1, AdvActor::creatureStrength( creature ) );
            const bool wholeStacks = creature == 38 || creature == 52; // mermaid, sea monster
            const int32_t count = std::max( 1, wholeStacks ? strength / value : ( value * 3 - 1 + strength * 2 ) / ( value * 3 ) );

            ArmyStack stack;
            stack.row = row;
            stack.col = col;
            stack.level = object.level;
            stack.player = 6; // neutral: a wandering monster
            stack.creatures.emplace_back( static_cast<uint16_t>( creature ), static_cast<uint16_t>( count ) );
            stack.events = object.events; // M5: the placeholder's Encountered / Defeated / Victorious
            stack.patrolType = object.patrolType; // G7
            stack.patrolRadius = object.patrolRadius;

            const int32_t leftover = strength - count * value;
            if ( leftover > 0 && !wholeStacks ) {
                const int32_t level = AdvActor::creatureLevel( creature );
                const int32_t second = pickRandomCreature( random, AdvActor::creatureAlignment( creature ), onWater, std::min( value, leftover ), creature,
                                                           level - 1, level, expansion );
                const int32_t secondCount = second < 0 ? 0 : leftover / std::max( 1, AdvActor::creatureStrength( second ) );
                if ( secondCount > 0 ) {
                    if ( second == creature )
                        stack.creatures.front().second = static_cast<uint16_t>( stack.creatures.front().second + secondCount );
                    else
                        stack.creatures.emplace_back( static_cast<uint16_t>( second ), static_cast<uint16_t>( secondCount ) );
                }
            }
            map.armies.push_back( std::move( stack ) );
        }

        // Random artifacts and random material piles. Neither placeholder carries any settings of
        // its own (both are plain decoration objects in the file): an artifact's *name* says which
        // class it rolls within - "artifacts.random artifact.Treasure|Minor|Major|Item", with the
        // separate `random_potion` and `random_staff` types for those two - and a material pile
        // says nothing at all, so both the material and the amount are decided at game start.
        // See SKILLS.md 6d.
        // The artifacts already on the map: the game avoids rolling one twice (its placed-artifact
        // set, game +0xA20) until every candidate of that kind has been used.
        std::set<std::string> placedArtifacts;
        for ( const PlacedObject & object : map.objects )
            if ( object.majorType == "artifact" )
                placedArtifacts.insert( object.name );
        for ( PlacedObject & object : map.objects ) {
            const bool isArtifact = object.majorType == "random_artifact" || object.majorType == "random_potion" || object.majorType == "random_staff"
                                    || object.majorType == "random_tome";
            const bool isPile = object.majorType == "random_material_pile";
            if ( !isArtifact && !isPile )
                continue;

            const uint32_t roll = mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 104729u + static_cast<uint32_t>( object.col ) * 31u );

            if ( isPile ) {
                // Its amount is rolled below, with every other pile's.
                object.name = std::string( "Resources." ) + materialPiles[roll % 7u];
                object.majorType = "material_pile";
                object.minorType = toLower( materialPiles[roll % 7u] ) + "_pile";
                object.resolvedFromRandom = true;
                continue;
            }

            // Which artifacts this placeholder may roll (SKILLS.md 6g): a staff or tome placeholder one
            // of its five, a potion placeholder any potion, and a random artifact any artifact of the
            // level its name gives ("artifacts.random artifact.Treasure|Minor|Major|Item").
            const std::string lowerName = toLower( object.name );
            const bool staves = object.majorType == "random_staff" || lowerName.find( ".staff" ) != std::string::npos;
            const bool tomes = object.majorType == "random_tome" || lowerName.find( ".tome" ) != std::string::npos;
            const bool potions = object.majorType == "random_potion" || lowerName.find( ".potion" ) != std::string::npos;
            int32_t wanted = -1;
            if ( lowerName.find( ".treasure" ) != std::string::npos )
                wanted = TREASURE;
            else if ( lowerName.find( ".minor" ) != std::string::npos )
                wanted = MINOR;
            else if ( lowerName.find( ".major" ) != std::string::npos )
                wanted = MAJOR;
            else if ( lowerName.find( ".relic" ) != std::string::npos )
                wanted = RELIC;
            else if ( lowerName.find( ".item" ) != std::string::npos )
                wanted = ITEM;

            // heroes4.exe FUN_004D9630 / FUN_004D9950 / FUN_004D9C30, in three passes: an artifact
            // that is allowed and not yet placed on this map; failing that, any allowed one (a
            // repeat); failing that, any at all of that kind - but never a never-random one, a
            // Parchment or a Scroll (ids 124 / 166, which also carry a spell this engine cannot
            // choose yet) or, here, one whose art is the placeholder.
            const auto eligible = [&]( const ArtifactInfo & artifact ) {
                if ( artifact.never || hasPlaceholderArt( artifact.name ) )
                    return false;
                const std::string lower = toLower( artifact.name );
                if ( lower.find( "parchment" ) != std::string::npos || lower.find( "scroll" ) != std::string::npos )
                    return false;
                if ( staves || tomes ) {
                    for ( const char * name : staves ? randomStaffs() : randomTomes() )
                        if ( lower == toLower( name ) )
                            return true;
                    return false;
                }
                if ( potions )
                    return artifact.potion;
                return wanted < 0 || artifact.level == wanted;
            };
            std::vector<const char *> candidates;
            for ( int32_t pass = 0; pass < 3 && candidates.empty(); ++pass ) {
                for ( const ArtifactInfo & artifact : artifactTable() ) {
                    if ( !eligible( artifact ) || ( pass < 2 && !artifact.allowed ) || ( pass == 0 && placedArtifacts.count( artifact.name ) != 0 ) )
                        continue;
                    candidates.push_back( artifact.name );
                }
            }
            if ( candidates.empty() )
                continue;

            GameRandom random{ roll };
            object.name = candidates[static_cast<size_t>( random.below( static_cast<int32_t>( candidates.size() ) ) )];
            placedArtifacts.insert( object.name );
            object.majorType = "artifact";
            // The slot the name files it under ("artifacts.armor.Axe" -> "armor"), which is what a
            // placed artifact's minor type holds. Never "parchment" or "scroll": those carry an
            // extra field this parser does not read, and no rolled artifact is one.
            const size_t first = object.name.find( '.' );
            const size_t second = object.name.find( '.', first + 1 );
            object.minorType = second == std::string::npos ? std::string() : toLower( object.name.substr( first + 1, second - first - 1 ) );
            object.resolvedFromRandom = true;
        }

        // Random creature dwellings and random shrines. Both name what they may roll within:
        //   - a dwelling's own minor type is "level_N_dwelling", so it rolls a dwelling of tier N
        //     (the "2x1".."3x3" in its name is only the size of the placeholder's art),
        //   - a shrine's name is "shrines.Random N", N being the spell level, and the object
        //     carries a 24-byte mask of the spells it may teach - so the school is rolled among
        //     those that still have an allowed spell of that level.
        // See SKILLS.md 6e.
        for ( PlacedObject & object : map.objects ) {
            const bool isDwelling = object.majorType == "random_creature_dwelling";
            const bool isShrine = object.majorType == "random_shrine";
            if ( !isDwelling && !isShrine )
                continue;

            const uint32_t roll = mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 65537u + static_cast<uint32_t>( object.col ) * 13u );

            if ( isDwelling ) {
                // "level_3_dwelling" -> 3.
                int32_t tier = 0;
                const size_t marker = object.minorType.find( "level_" );
                if ( marker != std::string::npos && marker + 6 < object.minorType.size() )
                    tier = object.minorType[marker + 6] - '0';
                if ( tier < 1 || tier > 4 )
                    tier = static_cast<int32_t>( ( roll >> 5 ) % 4u ) + 1;

                std::vector<const char *> candidates;
                for ( const auto & [name, dwellingTier, dwellingCreature] : dwellingTable() ) {
                    (void)dwellingCreature;
                    if ( dwellingTier == tier )
                        candidates.push_back( name );
                }
                if ( candidates.empty() )
                    continue;
                object.name = candidates[( roll >> 13 ) % candidates.size()];
                object.majorType = "creature_dwelling";
                object.minorType.clear(); // the model carries the real one ("centaur_dwelling")
                object.resolvedFromRandom = true;
                continue;
            }

            // "shrines.Random 2" -> level 2.
            int32_t spellLevel = 0;
            for ( char c : object.name ) {
                if ( c >= '1' && c <= '5' )
                    spellLevel = c - '0';
            }
            if ( spellLevel < 1 || spellLevel > 5 )
                spellLevel = static_cast<int32_t>( ( roll >> 5 ) % 5u ) + 1;

            // Which schools still have a spell of that level the shrine is allowed to teach. A
            // spell id past the mask's 192 bits cannot be forbidden by it, so it counts as allowed.
            const auto allowed = [&object]( const int32_t spellId ) {
                const size_t byteIndex = static_cast<size_t>( spellId ) / 8u;
                if ( object.spellMask.size() <= byteIndex )
                    return true;
                return ( object.spellMask[byteIndex] & ( 1u << ( spellId % 8 ) ) ) != 0;
            };
            std::vector<int32_t> schools;
            for ( const auto & [spellId, spell] : spellTable() ) {
                const auto & [school, level] = spell;
                if ( level != spellLevel || school == ALIGNMENT_MIGHT || !allowed( spellId ) )
                    continue;
                if ( std::find( schools.begin(), schools.end(), school ) == schools.end() )
                    schools.push_back( school );
            }
            if ( schools.empty() ) {
                // The mask forbids every spell of this level: fall back to any school rather than
                // leave the placeholder undrawn. ❓ What the original does here is not known.
                for ( int32_t school = 0; school < ALIGNMENT_COUNT; ++school ) {
                    if ( school != ALIGNMENT_MIGHT )
                        schools.push_back( school );
                }
            }
            std::sort( schools.begin(), schools.end() );

            const int32_t school = schools[( roll >> 17 ) % schools.size()];
            object.name = std::string( "shrines." ) + alignmentName( school ) + " " + std::to_string( spellLevel );
            object.majorType = "shrine";
            object.minorType = alignmentName( school );
            object.resolvedFromRandom = true;
        }

        // Random altars (t_random_altar, vtable +0x70 FUN_0042E800 builds t_adv_altar from its tree at
        // +0x68) and random temples (t_random_temple, FUN_00473C00 builds t_adv_temple from its
        // alignment at +0x48), ADVENTURE_MAP.md 54. 🟡 Where the original rolls those two values
        // (its constructors only set the defaults: every tree allowed, 0x1FF) is not traced: a tree
        // among the allowed ones, and an alignment of the five temples, are rolled here from the game
        // seed and the tile.
        for ( PlacedObject & object : map.objects ) {
            const bool altar = object.majorType == "random_teacher";
            const bool temple = object.majorType.rfind( "random_temple", 0 ) == 0;
            if ( !altar && !temple )
                continue;
            const uint32_t roll = mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 40503u + static_cast<uint32_t>( object.col ) * 29u );
            if ( altar ) {
                static constexpr std::array<std::pair<const char *, const char *>, 9> altars{ { { "Tactician", "tactician" },
                                                                                              { "Combat", "trainer" },
                                                                                              { "Scout", "scout" },
                                                                                              { "Noble", "noble" },
                                                                                              { "Priest", "priest" },
                                                                                              { "Scholar", "scholar" },
                                                                                              { "Lich", "lich" },
                                                                                              { "Sorcerer", "sorcerer" },
                                                                                              { "Druid", "druid" } } };
                std::vector<size_t> trees;
                for ( size_t tree = 0; tree < altars.size(); ++tree )
                    if ( object.skillMask == 0 || ( object.skillMask >> tree & 1u ) != 0 )
                        trees.push_back( tree );
                if ( trees.empty() )
                    for ( size_t tree = 0; tree < altars.size(); ++tree )
                        trees.push_back( tree );
                const size_t tree = trees[( roll >> 9 ) % trees.size()];
                object.name = std::string( "Scholars." ) + altars[tree].first;
                object.majorType = "teacher";
                object.minorType = altars[tree].second;
            }
            else {
                static constexpr std::array<std::pair<const char *, const char *>, 5> temples{
                    { { "Light", "life" }, { "Order", "order" }, { "Darkness", "death" }, { "Chaos", "chaos" }, { "Nature", "nature" } } };
                const auto & picked = temples[( roll >> 11 ) % temples.size()];
                object.name = std::string( "moral-luck boosters.Temple of " ) + picked.first;
                object.majorType = "temple";
                object.minorType = picked.second;
            }
            object.resolvedFromRandom = true;
        }

        // Every material pile - placed or rolled above - gets its amount at game start: the map file
        // stores none. heroes4.exe's t_material_pile constructor (FUN_00790FC0 / FUN_007912B0) draws
        // it from the global LCG: gold (r % 5 + 4) * 100, wood and ore r % 5 + 4, the four rare
        // materials r % 3 + 2 (r = bits 16-30 of the next state). Here r comes from the game seed and
        // the pile's tile, like the other start-of-game rolls (SKILLS.md 6d, 6f).
        for ( PlacedObject & object : map.objects ) {
            if ( object.majorType != "material_pile" )
                continue;
            const std::string lowerName = toLower( object.name );
            for ( int32_t material = 0; material < MATERIAL_COUNT; ++material ) {
                if ( lowerName == "resources." + toLower( materialPiles[material] ) )
                    object.material = static_cast<int8_t>( material );
            }
            if ( object.material < 0 )
                continue;
            const uint32_t r = ( mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 92821u + static_cast<uint32_t>( object.col ) * 7u ) >> 16 ) & 0x7FFFu;
            object.materialAmount = object.material == MATERIAL_GOLD ? static_cast<int32_t>( r % 5 + 4 ) * 100
                                    : object.material <= MATERIAL_ORE ? static_cast<int32_t>( r % 5 + 4 )
                                                                      : static_cast<int32_t>( r % 3 + 2 );
        }

        // Campfires (t_campfire, constructor FUN_005AEB50, SKILLS.md 6d): two draws of the LCG - gold
        // (r % 3 + 3) * 100, then one of wood..gems (r % 6 + 1), gold / 100 of it, twice that of wood
        // or ore. Here from the game seed and the tile.
        for ( PlacedObject & object : map.objects ) {
            if ( object.majorType != "campfire" )
                continue;
            const uint32_t seed = mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 48271u + static_cast<uint32_t>( object.col ) * 11u );
            const uint32_t first = ( seed >> 16 ) & 0x7FFFu;
            const uint32_t second = ( mixSeed( seed ) >> 16 ) & 0x7FFFu;
            const int32_t gold = static_cast<int32_t>( first % 3 + 3 ) * 100;
            const int32_t material = static_cast<int32_t>( second % 6 + 1 );
            object.contents = {};
            object.contents[MATERIAL_GOLD] = gold;
            object.contents[static_cast<size_t>( material )] = gold / 100 * ( material < MATERIAL_CRYSTAL ? 2 : 1 );
        }

        // One artifact for a treasure object's contents, as FUN_004D9630(level) / FUN_004D9C30 (a
        // potion) pick it: allowed, never on the never-random list, not a Parchment or Scroll, not
        // placeholder art. Empty if nothing qualifies.
        // ❓ Not yet: the original also skips artifacts already placed on the map (its "used" set),
        // falling back to repeats - these rolls allow repeats from the start.
        const auto rollArtifact = []( const uint32_t seed, const int32_t level, const bool potion ) -> std::string {
            std::vector<const char *> candidates;
            for ( const ArtifactInfo & artifact : artifactTable() ) {
                const std::string lower = toLower( artifact.name );
                if ( ( potion ? artifact.potion : artifact.level == level ) && artifact.allowed && !artifact.never && !hasPlaceholderArt( artifact.name )
                     && lower.find( "parchment" ) == std::string::npos && lower.find( "scroll" ) == std::string::npos )
                    candidates.push_back( artifact.name );
            }
            if ( candidates.empty() )
                return {};
            GameRandom random{ seed };
            return candidates[static_cast<size_t>( random.below( static_cast<int32_t>( candidates.size() ) ) )];
        };

        // Treasure chests (t_adv_treasure_chest, FUN_00475740) and sea chests (t_adv_sea_chest,
        // FUN_004697B0 - the same roll), SKILLS.md 6d: one draw, r % 10 - 0-2 1000 gold, 3-5 1500,
        // 6-8 2000, 9 no gold but a random Treasure-level artifact (FUN_004D9630(1)).
        // Backpacks (t_adv_travelers_backpack, FUN_004447B0), skeletons (t_adv_skeleton, FUN_004447F0)
        // and mage's chests (t_adv_mages_chest, FUN_004444B0): one artifact, FUN_004D9630 of level
        // 0 (Item), 1 (Treasure) and 2 (Minor).
        // Medicine wagons (t_adv_medicine_wagon, FUN_004474E0): r & 1 + 2 potions (FUN_004D9C30).
        for ( PlacedObject & object : map.objects ) {
            const std::string lowerName = toLower( object.name );
            const bool treasureChest = object.majorType == "treasure" && lowerName == "resources.treasure chest";
            const bool seaChest = object.majorType == "treasure" && lowerName == "water objects.sea chest";
            int32_t artifactLevel = -1;
            if ( object.majorType == "treasure" && lowerName == "resources.traveler's backpack" )
                artifactLevel = ITEM;
            else if ( object.majorType == "corpse" )
                artifactLevel = TREASURE;
            else if ( object.majorType == "shipwreck_survivor" )
                artifactLevel = TREASURE; // 🟡 its roll is not found (t_adv_shipwreck_survivor shares the visit FUN_00443E20)
            else if ( object.majorType == "treasure" && lowerName == "resources.mage's chest" )
                artifactLevel = MINOR;
            const bool wagon = object.majorType == "medicine_wagon";
            if ( !treasureChest && !seaChest && artifactLevel < 0 && !wagon )
                continue;

            const uint32_t seed = mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 69621u + static_cast<uint32_t>( object.col ) * 17u );
            const uint32_t r = ( seed >> 16 ) & 0x7FFFu;
            object.contents = {};
            object.contentArtifacts.clear();
            if ( artifactLevel >= 0 ) {
                std::string artifact = rollArtifact( mixSeed( seed ), artifactLevel, false );
                if ( !artifact.empty() )
                    object.contentArtifacts.push_back( std::move( artifact ) );
                continue;
            }
            if ( wagon ) {
                uint32_t draw = seed;
                for ( uint32_t potion = 0; potion < ( r & 1u ) + 2; ++potion ) {
                    draw = mixSeed( draw );
                    std::string artifact = rollArtifact( draw, 0, true );
                    if ( !artifact.empty() )
                        object.contentArtifacts.push_back( std::move( artifact ) );
                }
                continue;
            }
            switch ( r % 10 ) {
            case 3:
            case 4:
            case 5:
                object.contents[MATERIAL_GOLD] = 1500;
                break;
            case 6:
            case 7:
            case 8:
                object.contents[MATERIAL_GOLD] = 2000;
                break;
            case 9: {
                std::string artifact = rollArtifact( mixSeed( seed ), TREASURE, false );
                if ( !artifact.empty() ) {
                    object.contentArtifacts.push_back( std::move( artifact ) );
                    break;
                }
                object.contents[MATERIAL_GOLD] = 1000;
                break;
            }
            default:
                object.contents[MATERIAL_GOLD] = 1000;
                break;
            }
        }

        // Blacksmiths (t_adv_blacksmith, stock rolled by FUN_00436940 when placed; ADVENTURE_MAP.md 56a):
        // five potions (every Potion-slot artifact not on the never-random list), three of the plain
        // weapons and armour at 0x00A4C7CC and one of the better weapons at 0x00A4C7E8, each draw
        // (the global LCG, % the list's size) redrawn while it repeats a pick or - as long as the
        // allowed ones left to count down last - is not allowed on the map. The last pick tests list
        // B's entry at the drawn index but takes list C's (the original's quirk, kept). Stored as
        // contentArtifacts: the potions, then B, then C. Here from the game seed and the tile.
        for ( PlacedObject & object : map.objects ) {
            if ( object.majorType != "blacksmith" )
                continue;
            static const std::vector<const char *> plainGear{ "artifacts.weapons.Axe",    "artifacts.armor.Chain Mail", "artifacts.bows.Crossbow",
                                                              "artifacts.armor.Leather",  "artifacts.armor.Plate Mail", "artifacts.shields.Shield",
                                                              "artifacts.item.Telescope" };
            static const std::vector<const char *> betterGear{ "artifacts.weapons.GreatSword", "artifacts.bows.Longbow", "artifacts.weapons.LongSword",
                                                               "artifacts.staves.Mage Staff" };
            const auto allowed = []( const char * name ) {
                for ( const ArtifactInfo & artifact : artifactTable() )
                    if ( name == std::string( artifact.name ) )
                        return artifact.allowed;
                return false;
            };
            std::vector<const char *> potions;
            for ( const ArtifactInfo & artifact : artifactTable() )
                if ( artifact.potion && !artifact.never )
                    potions.push_back( artifact.name );
            GameRandom random{ mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 40503u + static_cast<uint32_t>( object.col ) * 29u ) };
            object.contentArtifacts.clear();
            const auto pickDistinct = [&]( const std::vector<const char *> & list, const int32_t count ) {
                if ( list.size() < static_cast<size_t>( count ) )
                    return;
                std::vector<bool> taken( list.size(), false );
                int32_t allowedLeft = static_cast<int32_t>( std::count_if( list.begin(), list.end(), allowed ) );
                for ( int32_t pick = 0; pick < count; ++pick ) {
                    size_t index = 0;
                    do
                        index = static_cast<size_t>( random.below( static_cast<int32_t>( list.size() ) ) );
                    while ( taken[index] || ( !allowed( list[index] ) && allowedLeft > 0 ) );
                    taken[index] = true;
                    --allowedLeft;
                    object.contentArtifacts.emplace_back( list[index] );
                }
            };
            pickDistinct( potions, 5 );
            pickDistinct( plainGear, 3 );
            const int32_t betterAllowed = static_cast<int32_t>( std::count_if( betterGear.begin(), betterGear.end(), allowed ) );
            size_t index = 0;
            do
                index = static_cast<size_t>( random.below( static_cast<int32_t>( betterGear.size() ) ) );
            while ( !allowed( plainGear[index] ) && betterAllowed > 0 );
            object.contentArtifacts.emplace_back( betterGear[index] );
        }

        // Random weekly generators (t_random_weekly_generator, FUN_008CD090): one draw, r % 6 + 1 -
        // wood..gems, never the water wheel's gold - picks the generator from the names at
        // 0x00A874FC. Then every windmill and weekly generator gets its first stock, taken by the
        // first visitor, and flotsam its contents (FUN_0071AFE0: wood r % 6 + 5, gold
        // (10 - wood) x 100). ADVENTURE_MAP.md 44.
        static constexpr std::array<std::pair<const char *, const char *>, 6> randomGenerators{ { { "mine.Weekly.woodcutters_cottage", "woodcutters_cottage" },
                                                                                               { "mine.Weekly.Miner's Guilds", "miners_guild" },
                                                                                               { "mine.Weekly.Crystal Pool", "crystal_garden" },
                                                                                               { "mine.Weekly.Imp Pit", "imp_pit" },
                                                                                               { "mine.Weekly.Apprentice's Lab", "apprentices_lab" },
                                                                                               { "mine.Weekly.Leprechaun", "leprechaun" } } };
        for ( PlacedObject & object : map.objects ) {
            const uint32_t seed = mixSeed( map.gameSeed + static_cast<uint32_t>( object.row ) * 7919u + static_cast<uint32_t>( object.col ) * 23u );
            if ( object.majorType == "random_weekly_material_generator" ) {
                const auto & [name, minor] = randomGenerators[( ( seed >> 16 ) & 0x7FFFu ) % randomGenerators.size()];
                object.name = name;
                object.majorType = "weekly_material_generator";
                object.minorType = minor;
                object.resolvedFromRandom = true;
            }
            if ( object.majorType == "windmill" || object.majorType == "weekly_material_generator" ) {
                rollWeeklyStock( object, mixSeed( seed ) );
                object.stockDays = 0;
            }
            else if ( object.majorType == "tree_of_knowledge" ) {
                // FUN_00476DF0: one draw, r & 1 - 0 asks 2500 gold, 1 asks 5 gems (ADVENTURE_MAP.md 45).
                const bool gems = ( ( seed >> 16 ) & 1u ) != 0;
                object.material = static_cast<int8_t>( gems ? MATERIAL_GEMS : MATERIAL_GOLD );
                object.materialAmount = gems ? 5 : 2500;
            }
            else if ( object.majorType == "flotsam" ) {
                const int32_t wood = static_cast<int32_t>( ( ( seed >> 16 ) & 0x7FFFu ) % 6u + 5u );
                object.contents = {};
                object.contents[MATERIAL_WOOD] = wood;
                object.contents[MATERIAL_GOLD] = ( 10 - wood ) * 100;
            }
        }

        for ( Hero & hero : map.heroes ) {
            hero.randomClass = hero.mainClass == 255;
            hero.randomGender = hero.gender == 255;
            if ( !hero.randomClass && !hero.randomGender )
                continue;

            const uint32_t roll = mixSeed( map.gameSeed + static_cast<uint32_t>( hero.row ) * 1000u + static_cast<uint32_t>( hero.col ) );
            if ( hero.randomClass )
                hero.mainClass = alignmentClasses[alignmentOfPlayer( hero.player )][( roll >> 8 ) & 1u];
            if ( hero.randomGender )
                hero.gender = static_cast<uint8_t>( roll & 1u ); // 0 female, 1 male
        }

        // Starting troops (heroes4.exe t_army vtable +0x74, FUN_005242B0; SKILLS.md 6h). An army
        // with the flag gets, for its player's alignment, the creature of the town's building 12
        // and then of building 13 - the two level-1 dwellings - each as many as that creature's
        // Weekly Growth (creature record +0x70). FUN_00642A60 places each: a ranged creature
        // (ability 0x33) tries slots 3, 1, 5 and then 2, 4, 0, 6; any other the reverse. A slot
        // takes it when empty or holding the same creature. Order: Dwarven Mines' 18 dwarves in
        // slot 2 and Halfling Burrow's 23 halflings in slot 3, as heroes4.exe gives Eckens on
        // Bandits of the Rifen Maze.
        struct StartingTroop
        {
            uint16_t creature;
            uint16_t count;
            bool ranged;
        };
        // In H4Map::Alignment order; creature ids as AdvActor::creatureKeyword, the growth as
        // table.creatures.h4d's Weekly Growth (hard-coded: the map parser never opens the archive).
        static constexpr std::array<std::array<StartingTroop, 2>, ALIGNMENT_COUNT> startingTroops{ {
            { { { 54, 21, false }, { 11, 16, true } } }, // life: squire, crossbowman
            { { { 17, 18, false }, { 29, 23, true } } }, // order: dwarf, halfling
            { { { 26, 19, false }, { 8, 9, true } } }, // might: berserker, centaur
            { { { 64, 15, false }, { 55, 23, false } } }, // nature: wolf, sprite
            { { { 3, 26, false }, { 46, 16, true } } }, // chaos: bandit, orc
            { { { 53, 25, false }, { 33, 28, false } } }, // death: skeleton, imp
        } };
        for ( ArmyStack & army : map.armies ) {
            // ❓ An army with no player takes the alignment of its leader in the original; the
            // bundled maps never set the flag on one.
            if ( !army.giveStartingTroops || army.player >= 6 )
                continue;
            const int32_t alignment = alignmentOfPlayer( army.player );
            if ( alignment < 0 || alignment >= ALIGNMENT_COUNT )
                continue;
            for ( const StartingTroop & troop : startingTroops[static_cast<size_t>( alignment )] ) {
                static constexpr std::array<uint8_t, 7> rangedOrder{ 3, 1, 5, 2, 4, 0, 6 };
                static constexpr std::array<uint8_t, 7> meleeOrder{ 2, 4, 0, 6, 3, 1, 5 };
                for ( const uint8_t slot : troop.ranged ? rangedOrder : meleeOrder ) {
                    if ( army.heroSlot == static_cast<int8_t>( slot ) )
                        continue;
                    size_t stack = army.creatures.size();
                    for ( size_t i = 0; i < army.creatures.size() && i < army.slots.size(); ++i )
                        if ( army.slots[i] == slot )
                            stack = i;
                    if ( stack == army.creatures.size() ) {
                        army.creatures.emplace_back( troop.creature, troop.count );
                        army.slots.resize( army.creatures.size() - 1, 7 );
                        army.slots.push_back( slot );
                        break;
                    }
                    if ( army.creatures[stack].first == troop.creature ) {
                        army.creatures[stack].second = static_cast<uint16_t>( army.creatures[stack].second + troop.count );
                        break;
                    }
                }
            }
        }
    }

    static MapData parseMap( const std::filesystem::path & h4cPath, std::optional<uint32_t> gameSeed, const StartOptions & options = {} );

    MapData parseFullMap( const std::filesystem::path & h4cPath )
    {
        return parseMap( h4cPath, std::nullopt );
    }

    MapData parseFullMap( const std::filesystem::path & h4cPath, const uint32_t gameSeed )
    {
        return parseMap( h4cPath, gameSeed );
    }

    MapData parseFullMap( const std::filesystem::path & h4cPath, const uint32_t gameSeed, const StartOptions & options )
    {
        return parseMap( h4cPath, gameSeed, options );
    }

    // Both parseFullMap()s: the seed of the game-start rolls, or the map's own when there is none.
    static MapData parseMap( const std::filesystem::path & h4cPath, const std::optional<uint32_t> gameSeed, const StartOptions & options )
    {
        std::ifstream input( h4cPath, std::ios::binary );
        if ( !input )
            throw std::runtime_error( "Unable to open " + h4cPath.string() );

        const std::vector<uint8_t> data( std::istreambuf_iterator<char>( input ), {} );
        if ( data.size() < 18 || std::string( data.begin(), data.begin() + 10 ) != "H4CAMPAIGN" || data[14] != 0 || data[15] != 0x1f
             || data[16] != 0x8b )
            throw std::runtime_error( h4cPath.string() + " is not a valid single-scenario .h4c file" );

        const std::vector<uint8_t> plain = Compression::unzipGzip( std::vector<uint8_t>( data.begin() + 15, data.end() ) );
        ROStreamBuf in( plain );

        const uint16_t format = readU16( in );
        if ( format < 27 || format > 29 )
            unsupported( "scenario format version " + std::to_string( format ) );
        const uint16_t expansion = format >= 28 ? readU16( in ) : 0;

        MapData result;
        result.expansion = expansion;
        result.dimension = readU16( in );
        result.numLevels = in.get();
        result.mapSeed = readU32( in );

        const uint8_t numPlayers = in.get();
        for ( uint8_t player = 0; player < numPlayers; ++player ) {
            H4Map::PlayerInfo info;
            info.color = in.get();
            info.canBeHuman = in.get();
            info.hasCustomAlignments = in.get();
            info.unknown = in.get();
            info.alignmentMask = in.get();
            result.players.push_back( info );
        }

        skipString16( in ); // title
        in.get(); // difficulty
        skipString16( in ); // description
        readU16( in ); // "space" field

        const uint8_t numTeams = in.get();
        in.skip( numTeams ); // one bitmask byte per team

        if ( in.get() == 1 ) // has loss condition description
            skipString16( in );
        if ( in.get() == 1 ) // has victory condition description
            skipString16( in );
        in.get(); // standard victory enabled
        if ( in.get() == 1 ) { // has prologue
            readU16( in ); // prologue space
            skipString16( in ); // text
            skipString16( in ); // picture name
            skipString16( in ); // audio name
        }
        if ( in.get() == 1 ) { // has epilogue
            readU16( in ); // epilogue space
            skipString16( in ); // text
            skipString16( in ); // picture name
            skipString16( in ); // audio name
        }
        skipString16( in ); // carryover description
        if ( format == 29 )
            in.get(); // intended for multiplayer

        readMapEvents( in, result );
        if ( parseTrace() )
            std::cerr << "map events (" << result.timedEvents.size() << " timed, " << result.triggerableEvents.size() << " triggerable, " << result.continuousEvents.size() << " continuous, " << result.placedEvents.size() << " placed) done, left " << in.size() << std::endl;
        skipOracleInfo( in );
        if ( parseTrace() )
            std::cerr << "skipOracleInfo done, left " << in.size() << std::endl;
        skipAdditionalPlayerInfo( in, numPlayers );
        if ( parseTrace() )
            std::cerr << "skipAdditionalPlayerInfo done, left " << in.size() << std::endl;
        skipArtifactRestrictions( in );
        if ( parseTrace() )
            std::cerr << "skipArtifactRestrictions done, left " << in.size() << std::endl;
        skipMapHeroBlob( in );
        if ( parseTrace() )
            std::cerr << "skipMapHeroBlob done, left " << in.size() << std::endl;
        readSkillRestrictions( in, result.allowedSkills );
        if ( parseTrace() )
            std::cerr << "readSkillRestrictions done, left " << in.size() << std::endl;
        readSpellRestrictions( in, result.allowedSpells );
        if ( parseTrace() )
            std::cerr << "readSpellRestrictions done, left " << in.size() << std::endl;
        skipCarryover( in );
        if ( parseTrace() )
            std::cerr << "skipCarryover done, left " << in.size() << std::endl;
        skipAiProperties( in );
        if ( parseTrace() )
            std::cerr << "skipAiProperties done, left " << in.size() << std::endl;

        parsePlacedObjects( in, result.heroes, result.armies, result.ships, result.objects, result.occupiedTiles );

        result.levels.resize( result.numLevels );
        for ( auto & level : result.levels )
            level = parseTerrainLevel( in, result.dimension );

        // The derived vertex spans must consume exactly the known per-size elevation block; a
        // mismatch would mean the lattice is wrong, so fail loudly rather than misread heights.
        const size_t elevationBytes = elevationByteCount( result.dimension );
        result.vertices.reserve( result.numLevels );
        for ( uint8_t level = 0; level < result.numLevels; ++level ) {
            size_t bytesRead = 0;
            result.vertices.push_back( parseElevationLevel( in, result.dimension, bytesRead ) );
            if ( bytesRead != elevationBytes )
                throw std::runtime_error( h4cPath.string() + ": elevation lattice read " + std::to_string( bytesRead ) + " bytes, expected "
                                          + std::to_string( elevationBytes ) );
        }

        if ( in.fail() )
            throw std::runtime_error( h4cPath.string() + " ended unexpectedly while parsing" );
        if ( parseTrace() )
            std::cerr << "map end, trailing bytes " << in.size() << std::endl;

        result.gameSeed = gameSeed.value_or( result.mapSeed );
        result.start = options;
        resolveRandomObjects( result );

        return result;
    }

    int32_t terrainImageId( const int16_t terrainCode, const bool alternateArt )
    {
        const int32_t family = terrainCode & 0xFF;
        const bool secondVariant = ( terrainCode & 0x100 ) != 0;
        struct TerrainResourceSet
        {
            int32_t variant1;
            int32_t variant1Alt;
            int32_t variant2;
            int32_t variant2Alt;
        };
        static constexpr TerrainResourceSet terrainResources[] = {
            { ImageId::TERRAIN_WATER_1, ImageId::TERRAIN_WATER_1_ALT, ImageId::TERRAIN_WATER_2, ImageId::TERRAIN_WATER_2_ALT },
            { ImageId::TERRAIN_GRASS_1, ImageId::TERRAIN_GRASS_1_ALT, ImageId::TERRAIN_GRASS_2, ImageId::TERRAIN_GRASS_2_ALT },
            { ImageId::TERRAIN_ROUGH_1, ImageId::TERRAIN_ROUGH_1_ALT, ImageId::TERRAIN_ROUGH_2, ImageId::TERRAIN_ROUGH_2_ALT },
            { ImageId::TERRAIN_SWAMP_1, ImageId::TERRAIN_SWAMP_1_ALT, ImageId::TERRAIN_SWAMP_2, ImageId::TERRAIN_SWAMP_2_ALT },
            { ImageId::TERRAIN_LAVA_1, ImageId::TERRAIN_LAVA_1_ALT, ImageId::TERRAIN_LAVA_2, ImageId::TERRAIN_LAVA_2_ALT },
            { ImageId::TERRAIN_SNOW_1, ImageId::TERRAIN_SNOW_1_ALT, ImageId::TERRAIN_SNOW_2, ImageId::TERRAIN_SNOW_2_ALT },
            { ImageId::TERRAIN_SAND_1, ImageId::TERRAIN_SAND_1_ALT, ImageId::TERRAIN_SAND_2, ImageId::TERRAIN_SAND_2_ALT },
            { ImageId::TERRAIN_DIRT_1, ImageId::TERRAIN_DIRT_1_ALT, ImageId::TERRAIN_DIRT_2, ImageId::TERRAIN_DIRT_2_ALT },
            { ImageId::TERRAIN_SUBTERRANEAN_1, ImageId::TERRAIN_SUBTERRANEAN_1_ALT, ImageId::TERRAIN_SUBTERRANEAN_2, ImageId::TERRAIN_SUBTERRANEAN_2_ALT },
        };

        if ( family >= 0 && family < static_cast<int32_t>( sizeof( terrainResources ) / sizeof( terrainResources[0] ) ) ) {
            const TerrainResourceSet & resources = terrainResources[family];
            if ( secondVariant )
                return alternateArt ? resources.variant2Alt : resources.variant2;
            return alternateArt ? resources.variant1Alt : resources.variant1;
        }
        switch ( terrainCode ) {
        case 9:
            return ImageId::TERRAIN_RIVER_WATER;
        case 10:
            return ImageId::TERRAIN_RIVER_LAVA;
        case 11:
            return ImageId::TERRAIN_RIVER_ICE;
        case 12:
            return ImageId::TERRAIN_MAGIC_ALL; // Magic Plains
        case 13:
            return ImageId::TERRAIN_MAGIC_LIFE; // Field of Life
        case 14:
            return ImageId::TERRAIN_MAGIC_ORDER; // Enchanted Stone
        case 15:
            return ImageId::TERRAIN_MAGIC_DEATH_1; // Cursed Ground
        case 16:
            return ImageId::TERRAIN_MAGIC_CHAOS_1; // Scorched Earth
        case 17:
            return ImageId::TERRAIN_MAGIC_NATURE_1; // Magic Garden
        case 18:
            return ImageId::TERRAIN_FIELD_OF_GLORY_1; // Field of Glory ("special.personal_combat")
        default:
            return ImageId::NONE;
        }
    }

    std::vector<std::string> artifactNames()
    {
        std::vector<std::string> names;
        for ( const ArtifactInfo & artifact : artifactTable() )
            names.emplace_back( artifact.name );
        return names;
    }

    const char * artifactKeywordForCode( const int32_t code )
    {
        // heroes4.exe's artifact numbers (t_artifact_type; the editor reference's H4Artifact, whose keywords are
        // table.artifacts' Keyword column): all 248, 0-247.
        static const std::map<int32_t, const char *> keywords{

            { 0, "adamantine_armor" }, { 1, "adamantine_shield" }, { 2, "amulet_of_fear" }, { 3, "amulet_of_the_undertaker" },
            { 4, "ankh_of_life" }, { 5, "apprentices_handbook" }, { 6, "archmages_spellbook" }, { 7, "armor_of_chaos" },
            { 8, "armor_of_darkness" }, { 9, "armor_of_light" }, { 10, "armor_of_order" }, { 11, "arms_of_legion" },
            { 12, "arrow_of_slaying" }, { 13, "arrow_of_stunning" }, { 14, "axe" }, { 15, "axe_of_legends" },
            { 16, "badge_of_courage" }, { 17, "bag_of_gold" }, { 19, "binding_liquid" }, { 21, "barbarian_throwing_club" },
            { 23, "boots_of_levitation" }, { 24, "boots_of_speed" }, { 25, "bow_of_the_white_stag" }, { 26, "brazier_of_sulfur" },
            { 27, "breastplate_of_regeneration" }, { 28, "brimstone_breastplate" }, { 29, "caduceus" }, { 30, "cap_of_knowledge" },
            { 31, "cape_of_protection" }, { 32, "cart_of_lumber" }, { 33, "cart_of_ore" }, { 34, "centaurs_spear" },
            { 36, "chainmail" }, { 41, "circlet_of_wisdom" }, { 42, "cloak_of_confusion" }, { 43, "cloud_of_despair" },
            { 44, "compass" }, { 45, "cowl_of_resistance" }, { 46, "crest_of_valor" }, { 47, "crossbow" },
            { 50, "crown_of_the_mind" }, { 51, "crystal_of_light" }, { 52, "crystal_of_memory" }, { 53, "cube_of_crystals" },
            { 55, "davids_sling" }, { 56, "demon_slayer" }, { 57, "demonary" }, { 58, "dragon_scale_armor" },
            { 59, "dragon_scale_shield" }, { 60, "druids_chain" }, { 61, "dwarven_hammer" }, { 62, "dwarven_shield" },
            { 64, "elven_chainmail" }, { 65, "emerald_longbow" }, { 66, "equestrians_gloves" }, { 68, "fireproof_boots" },
            { 69, "fizbin_of_misfortune" }, { 70, "flaming_arrow" }, { 71, "flaming_sword" }, { 72, "flask_of_mercury" },
            { 73, "four_leaf_clover" }, { 74, "gamblers_deck" }, { 75, "giant_slayer" }, { 76, "gias_gems" },
            { 77, "golden_plate_mail" }, { 78, "greater_ring_of_vulnerability" }, { 79, "greatsword" }, { 80, "gryphonhearts_plate_mail" },
            { 81, "guildmasters_compendium" }, { 82, "halberd_of_speed" }, { 83, "hawkins_bow_of_speed" }, { 84, "head_of_legion" },
            { 85, "helm_of_command" }, { 86, "helm_of_power" }, { 87, "helm_of_vision" }, { 88, "hideous_mask" },
            { 90, "holy_water" }, { 91, "horseshoe" }, { 94, "journeymans_notebook" }, { 95, "kreegan_fire" },
            { 96, "leather_armor" }, { 99, "legs_of_legion" }, { 100, "leprechauns_ring" }, { 101, "lesser_ring_of_vulnerability" },
            { 102, "lions_shield_of_courage" }, { 103, "logbook_of_the_master_sailor" }, { 104, "longbow" }, { 105, "longsword" },
            { 106, "mages_robe" }, { 107, "mages_staff" }, { 108, "magic_amplifier" }, { 110, "mantle_of_spell_turning" },
            { 111, "marantheas_mug" }, { 112, "masters_journal" }, { 113, "medal_of_honor" }, { 114, "mind_shield" },
            { 115, "minotaurs_battleax" }, { 116, "mirror_of_spell_turning" }, { 117, "monks_mace" }, { 118, "mullichs_helm_of_leadership" },
            { 119, "necklace_of_charm" }, { 120, "neeners_invulnerable_cloak" }, { 121, "ogs_sandals" }, { 123, "breeze_the_falcon" },
            { 124, "parchment" }, { 125, "nomad_blackbow" }, { 126, "plate_mail" }, { 127, "poison_arrow" },
            { 128, "poison_ring" }, { 129, "potion_of_cold" }, { 130, "potion_of_endurance" }, { 131, "potion_of_fire_resistance" },
            { 132, "potion_of_healing" }, { 133, "potion_of_health" }, { 134, "potion_of_luck" }, { 135, "potion_of_mana" },
            { 136, "potion_of_mirth" }, { 137, "potion_of_precognition" }, { 138, "potion_of_quickness" }, { 139, "potion_of_resistance" },
            { 140, "potion_of_restoration" }, { 141, "potion_of_speed" }, { 142, "potion_of_strength" }, { 143, "purse_of_gold" },
            { 144, "purse_of_pennypinching" }, { 146, "deadwood_staff" }, { 150, "ring_of_elementals" }, { 151, "ring_of_health" },
            { 152, "ring_of_permanency" }, { 153, "ring_of_protection" }, { 154, "ring_of_regeneration" }, { 155, "ring_of_speed" },
            { 156, "ring_of_strength" }, { 158, "robe_of_the_guardian" }, { 161, "sack_of_gold" }, { 163, "sandwalker_sandals" },
            { 165, "scale_mail_of_strength" }, { 166, "scroll" }, { 167, "seamans_hat" }, { 169, "shackles_of_war" },
            { 170, "shield" }, { 171, "shield_of_chaos" }, { 172, "shield_of_darkness" }, { 173, "shield_of_light" },
            { 174, "shield_of_order" }, { 176, "snipers_crossbow" }, { 177, "snowshoes" }, { 178, "soul_stealer" },
            { 179, "spiders_silk_arrow" }, { 180, "staads_scarab_of_summoning" }, { 181, "staff_of_death" }, { 182, "staff_of_enchantment" },
            { 183, "staff_of_power" }, { 184, "staff_of_summoning" }, { 185, "staff_of_the_witch_king" }, { 186, "statesmans_medal" },
            { 187, "statue_of_legion" }, { 188, "steadfast_shield" }, { 189, "supreme_crown_of_the_magi" }, { 190, "surefooted_boots" },
            { 191, "swamp_boots" }, { 192, "sword_of_swiftness" }, { 193, "sword_of_the_gods" }, { 194, "tavins_sling" },
            { 195, "telescope" }, { 196, "throwing_spear" }, { 197, "thunder_hammer" }, { 198, "tome_of_chaos" },
            { 199, "tome_of_death" }, { 200, "tome_of_life" }, { 201, "tome_of_nature" }, { 202, "tome_of_order" },
            { 203, "torso_of_legion" }, { 204, "tynans_dagger_of_despair" }, { 205, "unnatural_armor" }, { 206, "unnatural_shield" },
            { 207, "valders_bow_of_sloth" }, { 209, "vial_of_acid" }, { 210, "vial_of_blinding_smoke" }, { 211, "vial_of_choking_gas" },
            { 212, "vial_of_poison" }, { 214, "victory_banner" }, { 215, "wand_of_animate_dead" }, { 216, "wand_of_bless" },
            { 217, "wand_of_curse" }, { 218, "wand_of_fire" }, { 219, "wand_of_fireball" }, { 220, "wand_of_haste" },
            { 221, "wand_of_healing" }, { 222, "wand_of_ice" }, { 223, "wand_of_illusion" }, { 224, "wand_of_weakness" },
            { 225, "warding_robe" }, { 226, "warlords_ring" }, { 227, "winged_sandals" }, { 228, "wizards_ring" },
            { 229, "true_gryphonheart_blade" }, { 230, "false_gryphonheart_blade" }, { 231, "grail" }, { 232, "cloak_of_darkness" },
            { 233, "ring_of_light" }, { 234, "tiger_armor" }, { 235, "tiger_helm" }, { 236, "frost_hammer" },
            { 237, "harmonic_chainmail" }, { 238, "necklace_of_muses" }, { 239, "aiffes_mandolin" }, { 240, "necklace_of_balance" },
            { 241, "flame_of_chaos" }, { 242, "ice_scales" }, { 243, "archmages_hat" }, { 244, "staff_of_disruption" },
            { 245, "wayfaring_boots" }, { 246, "ring_of_flares" },
            // The rest of heroes4.exe's table (0x0097BD30, id + keyword pairs; added 2026-10-17): the Gathering Storm parts and a few
            // artifacts the list above had missed.
            { 18, "binding" }, { 20, "blank_shield" }, { 22, "book_of_enchantment" }, { 35, "chain" },
            { 37, "chapter_four" }, { 38, "chapter_one" }, { 39, "chapter_three" }, { 40, "chapter_two" },
            { 48, "crown" }, { 49, "crown_of_dragon_teeth" }, { 54, "dark_ruby" }, { 63, "ebony_key" },
            { 67, "fire_snake" }, { 89, "holy_crown" }, { 92, "infant_dragon_wings" }, { 93, "ivory_key" },
            { 97, "left_elephant_tusk" }, { 98, "left_onyx" }, { 109, "mahogany_key" }, { 122, "orb_of_summoning" },
            { 145, "rams_horn" }, { 147, "rhino_horn" }, { 148, "right_elephant_tusk" }, { 149, "right_onyx" },
            { 157, "rising_sun" }, { 159, "rod_of_chaos" }, { 160, "ruby" }, { 162, "sandalwood_key" },
            { 164, "sapphire" }, { 168, "setting" }, { 175, "shield_of_resistance" }, { 208, "vampiric_amulet" },
            { 213, "vial_of_sulfur" }, { 247, "angelfeather_cloak" },
        };
        const auto found = keywords.find( code );
        return found == keywords.end() ? nullptr : found->second;
    }
    std::string randomArtifact( const uint32_t seed, const int32_t level, const bool potion )
    {
        // As the treasure objects' roll (FUN_004D9630(level) / FUN_004D9C30): allowed, not never-random, not a Parchment or Scroll, with art.
        std::vector<const char *> candidates;
        for ( const ArtifactInfo & artifact : artifactTable() ) {
            const std::string lower = toLower( artifact.name );
            if ( ( potion ? artifact.potion : artifact.level == level ) && artifact.allowed && !artifact.never && !hasPlaceholderArt( artifact.name )
                 && lower.find( "parchment" ) == std::string::npos && lower.find( "scroll" ) == std::string::npos )
                candidates.push_back( artifact.name );
        }
        if ( candidates.empty() )
            return {};
        GameRandom random{ seed };
        return candidates[static_cast<size_t>( random.below( static_cast<int32_t>( candidates.size() ) ) )];
    }
    int32_t artifactLevel( const std::string & artifact )
    {
        const std::string base = artifact.substr( 0, artifact.find( '|' ) );
        for ( const ArtifactInfo & info : artifactTable() )
            if ( base == info.name )
                return info.level;
        return -1;
    }
}
