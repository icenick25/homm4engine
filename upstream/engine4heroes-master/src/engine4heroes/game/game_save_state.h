/***************************************************************************
 *   homm4engine: a game's state written to and read from a save (docs/SAVE_PLAN.md S1)                  *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 ***************************************************************************/

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "h4c_map_data.h"

// One function per type, io( archive, value ), both writes and reads the value: the archive knows which it does. A struct's io lists
// its fields once, so a field is added in one place - and a field that play changes but no io lists is lost by a save.
namespace GameState
{
    class Archive
    {
    public:
        // Writing into `out`.
        explicit Archive( std::vector<uint8_t> & out )
            : _out( &out )
        {}
        // Reading `size` bytes from `data`.
        Archive( const uint8_t * data, const size_t size )
            : _in( data )
            , _size( size )
        {}

        bool reading() const
        {
            return _out == nullptr;
        }
        // A read ran past the end or met a value that cannot be (the save is damaged or of another build).
        bool failed() const
        {
            return _failed;
        }
        void fail()
        {
            _failed = true;
        }
        size_t position() const
        {
            return _out != nullptr ? _out->size() : _position;
        }

        void bytes( void * data, const size_t count )
        {
            if ( _out != nullptr ) {
                const uint8_t * from = static_cast<const uint8_t *>( data );
                _out->insert( _out->end(), from, from + count );
                return;
            }
            if ( _failed || _position + count > _size ) {
                _failed = true;
                std::memset( data, 0, count );
                return;
            }
            std::memcpy( data, _in + _position, count );
            _position += count;
        }

    private:
        std::vector<uint8_t> * _out{ nullptr };
        const uint8_t * _in{ nullptr };
        size_t _size{ 0 };
        size_t _position{ 0 };
        bool _failed{ false };
    };

    template <typename T, std::enable_if_t<std::is_arithmetic_v<T> || std::is_enum_v<T>, int> = 0>
    void io( Archive & archive, T & value )
    {
        archive.bytes( &value, sizeof( T ) );
    }

    // A count written before a container's elements; a read one past `limit` is taken for damage.
    inline uint32_t ioCount( Archive & archive, const size_t size, const uint32_t limit = 1u << 26 )
    {
        uint32_t count = static_cast<uint32_t>( size );
        io( archive, count );
        if ( archive.reading() && count > limit ) {
            archive.fail();
            return 0;
        }
        return count;
    }

    inline void io( Archive & archive, std::string & text )
    {
        const uint32_t length = ioCount( archive, text.size() );
        if ( archive.reading() )
            text.assign( length, '\0' );
        if ( length > 0 )
            archive.bytes( text.data(), length );
    }

    template <typename A, typename B>
    void io( Archive & archive, std::pair<A, B> & value );
    template <typename T>
    void io( Archive & archive, std::vector<T> & values );
    template <typename T, size_t N>
    void io( Archive & archive, std::array<T, N> & values );
    template <typename T>
    void io( Archive & archive, std::optional<T> & value );
    template <typename K, typename V>
    void io( Archive & archive, std::map<K, V> & values );
    template <typename T>
    void io( Archive & archive, std::set<T> & values );
    template <typename... T>
    void io( Archive & archive, std::tuple<T...> & value );

    template <typename A, typename B>
    void io( Archive & archive, std::pair<A, B> & value )
    {
        io( archive, value.first );
        io( archive, value.second );
    }

    template <typename T>
    void io( Archive & archive, std::vector<T> & values )
    {
        const uint32_t count = ioCount( archive, values.size() );
        if ( archive.reading() ) {
            values.clear();
            values.resize( count );
        }
        for ( T & value : values ) {
            io( archive, value );
            if ( archive.failed() )
                return;
        }
    }

    template <typename T, size_t N>
    void io( Archive & archive, std::array<T, N> & values )
    {
        for ( T & value : values )
            io( archive, value );
    }

    template <typename T>
    void io( Archive & archive, std::optional<T> & value )
    {
        bool present = value.has_value();
        io( archive, present );
        if ( archive.reading() ) {
            if ( present )
                value.emplace();
            else
                value.reset();
        }
        if ( present )
            io( archive, *value );
    }

    template <typename K, typename V>
    void io( Archive & archive, std::map<K, V> & values )
    {
        const uint32_t count = ioCount( archive, values.size() );
        if ( !archive.reading() ) {
            for ( auto & [key, value] : values ) {
                K copy = key;
                io( archive, copy );
                io( archive, value );
            }
            return;
        }
        values.clear();
        for ( uint32_t i = 0; i < count && !archive.failed(); ++i ) {
            K key{};
            V value{};
            io( archive, key );
            io( archive, value );
            values.emplace( std::move( key ), std::move( value ) );
        }
    }

    template <typename T>
    void io( Archive & archive, std::set<T> & values )
    {
        const uint32_t count = ioCount( archive, values.size() );
        if ( !archive.reading() ) {
            for ( const T & value : values ) {
                T copy = value;
                io( archive, copy );
            }
            return;
        }
        values.clear();
        for ( uint32_t i = 0; i < count && !archive.failed(); ++i ) {
            T value{};
            io( archive, value );
            values.insert( std::move( value ) );
        }
    }

    template <typename... T>
    void io( Archive & archive, std::tuple<T...> & value )
    {
        std::apply( [&archive]( auto &... element ) { ( io( archive, element ), ... ); }, value );
    }

    // The map's types that play changes (h4c_map_data.h). The terrain, vertices and header are not here: a load parses the map again.
    inline void io( Archive & archive, H4Map::ScriptNode & node )
    {
        io( archive, node.name );
        io( archive, node.target );
        io( archive, node.values );
        io( archive, node.texts );
        io( archive, node.artifacts );
        io( archive, node.children );
    }

    inline void io( Archive & archive, H4Map::Quest & quest )
    {
        io( archive, quest.siteName );
        io( archive, quest.log );
        io( archive, quest.proposal );
        io( archive, quest.progress );
        io( archive, quest.completion );
        io( archive, quest.empty );
        io( archive, quest.triggered );
        io( archive, quest.requirement );
        io( archive, quest.reward );
        io( archive, quest.visited );
        io( archive, quest.completed );
    }

    inline void io( Archive & archive, H4Map::MapEvent & event )
    {
        io( archive, event.name );
        io( archive, event.script );
        io( archive, event.text );
        io( archive, event.materials );
        io( archive, event.firstDay );
        io( archive, event.interval );
        io( archive, event.players );
        io( archive, event.forHumans );
        io( archive, event.forComputers );
        io( archive, event.removed );
        io( archive, event.runForOwner );
        io( archive, event.onlyForOwner );
    }

    inline void io( Archive & archive, H4Map::ObjectEvents & events )
    {
        io( archive, events.standard );
        io( archive, events.timed );
        io( archive, events.triggerable );
        io( archive, events.continuous );
    }

    inline void io( Archive & archive, H4Map::StackBonus & bonus )
    {
        io( archive, bonus.kind );
        io( archive, bonus.amount );
        io( archive, bonus.source );
    }

    inline void io( Archive & archive, H4Map::Hero & hero )
    {
        io( archive, hero.row );
        io( archive, hero.col );
        io( archive, hero.level );
        io( archive, hero.player );
        io( archive, hero.mainClass );
        io( archive, hero.gender );
        io( archive, hero.randomClass );
        io( archive, hero.randomGender );
        io( archive, hero.portrait );
        io( archive, hero.name );
        io( archive, hero.events );
        io( archive, hero.armyEvents );
        io( archive, hero.startLevel );
        io( archive, hero.attackBonus );
        io( archive, hero.defenseBonus );
        io( archive, hero.speedBonus );
        io( archive, hero.spellPointsBonus );
        io( archive, hero.customSkills );
        io( archive, hero.startSpellsFlag );
        io( archive, hero.spellMask );
        io( archive, hero.heroClass );
        io( archive, hero.combatOfferLevel );
        io( archive, hero.equippedArtifacts );
        io( archive, hero.backpackArtifacts );
        io( archive, hero.keyword );
    }

    inline void io( Archive & archive, H4Map::ArmyStack & stack )
    {
        io( archive, stack.row );
        io( archive, stack.col );
        io( archive, stack.level );
        io( archive, stack.player );
        io( archive, stack.hasHero );
        io( archive, stack.creatures );
        io( archive, stack.slots );
        io( archive, stack.heroSlot );
        io( archive, stack.giveStartingTroops );
        io( archive, stack.events );
        io( archive, stack.patrolType ); // G7
        io( archive, stack.patrolRadius );
        io( archive, stack.artifacts );
    }

    inline void io( Archive & archive, H4Map::Ship & ship )
    {
        io( archive, ship.row );
        io( archive, ship.col );
        io( archive, ship.level );
        io( archive, ship.player );
        io( archive, ship.alignment );
        io( archive, ship.heroOnBoard );
    }

    inline void io( Archive & archive, H4Map::PlacedObject::BankStack & stack )
    {
        io( archive, stack.creature );
        io( archive, stack.count );
        io( archive, stack.growth );
    }

    inline void io( Archive & archive, H4Map::PlacedObject & object )
    {
        io( archive, object.name );
        io( archive, object.majorType );
        io( archive, object.minorType );
        io( archive, object.row );
        io( archive, object.col );
        io( archive, object.level );
        io( archive, object.owner );
        io( archive, object.message );
        io( archive, object.quest );
        io( archive, object.events );
        io( archive, object.guards );
        io( archive, object.bankStacks );
        io( archive, object.bankReady );
        io( archive, object.garrisonHero );
        io( archive, object.stockDays );
        io( archive, object.tavernHired );
        io( archive, object.tavernDays );
        io( archive, object.shelterHero );
        io( archive, object.shelterArmy );
        io( archive, object.shelterRow );
        io( archive, object.shelterCol );
        io( archive, object.shelterLevel );
        io( archive, object.sanctuaryPaid );
        io( archive, object.dwellingPopulation );
        io( archive, object.townName );
        io( archive, object.townCustomBuildings );
        io( archive, object.townBuilt );
        io( archive, object.townAllowed );
        io( archive, object.townReady );
        io( archive, object.townBuiltToday );
        io( archive, object.townTavernDays );
        io( archive, object.townVortexDays );
        io( archive, object.townPortalPoints );
        io( archive, object.townPortalCreature );
        io( archive, object.townTreasuryPayout );
        io( archive, object.townCourses );
        io( archive, object.townSpellsMust );
        io( archive, object.townSpellsMay );
        io( archive, object.townGuildSpells );
        io( archive, object.townGuildRolled );
        io( archive, object.townPopulation );
        io( archive, object.townGarrison );
        io( archive, object.townGarrisonArtifacts );
        io( archive, object.townGarrisonBonuses );
        io( archive, object.townGarrisonSpellEffects );
        io( archive, object.linkType );
        io( archive, object.linkPlayer );
        io( archive, object.linkTown );
        io( archive, object.minStrength );
        io( archive, object.maxStrength );
        io( archive, object.patrolType ); // G7
        io( archive, object.patrolRadius );
        io( archive, object.spellMask );
        io( archive, object.skillMask );
        io( archive, object.offeredSkills );
        io( archive, object.knownBy );
        io( archive, object.taughtSpell );
        io( archive, object.prisoner );
        io( archive, object.material );
        io( archive, object.materialAmount );
        io( archive, object.contents );
        io( archive, object.contentArtifacts );
        io( archive, object.resolvedFromRandom );
    }

    // What a load puts over a map parsed again from its file and seed: everything play changes.
    inline void ioPlayedMap( Archive & archive, H4Map::MapData & map )
    {
        io( archive, map.playerAlignment );
        io( archive, map.heroes );
        io( archive, map.timedEvents );
        io( archive, map.triggerableEvents );
        io( archive, map.continuousEvents );
        io( archive, map.placedEvents );
        io( archive, map.objects );
        io( archive, map.ships );
        io( archive, map.armies );
        io( archive, map.occupiedTiles );
    }
}
