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

#include "game_spells.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <map>

#include "game_assets.h"
#include "serialize.h"

namespace
{
    constexpr std::array<const char *, 218> spellNames{ "Acid", "Aging", "Animate Dead", "Anti-Magic", "Armageddon", "Banish", "Berserk", "Bind Flyer", "Bind Wound", "Bind", "Bless", "Blind", "Bloodfrenzy", "Bloodlust", "Sparks", "Cancellation", "Heavenly Shield", "Chain Lightning", "Phantom Image", "Cloud of Confusion", "Cold Resistance", "Confusion", "Cowardice", "Curse", "Death Call", "Despair", "Disintegrate", "Dispel", "Displacement", "Celestial Armor", "Divine Intervention", "Defender", "Holy Shout", "Dragon Strength", "Unholy Song", "Exorcism", "Aura of Fear", "Fear Effect", "Fire Aura Effect", "Fire Bolt", "Fire Resistance", "Fire Ring", "Fire Shield", "Fireball", "Fire Aura", "First Strike", "Flight", "Forgetfulness", "Fortune", "Freezing Attack", "Choking Gas", "Giant Strength", "Mass Forgetfulness", "Guardian Angel", "Hand of Death", "Haste", "Heal", "Hydra Health", "Spiritual Armor", "Retribution", "Holy Water", "Holy Word", "Hypnotize", "Ice Bolt", "Create Illusion", "Implosion", "Inferno", "Demon Fire", "Life Drain", "Lightning", "Luck", "Magic Arrow", "Magic Fist", "Magic Leech", "Magic Mirror", "Magic Resistance", "Mana", "Mana Flare", "Mana Leech", "Martyr", "Mass Bless", "Mass Cancellation", "Mass Curse", "Mass Dispel", "Mass Exorcism", "Mass First Strike", "Mass Fortune", "Mass Speed", "Mass Healing", "Mass Misfortune", "Mass precision", "Mass Chaos Ward", "Mass Death Ward", "Mass Nature Ward", "Mass Order Ward", "Mass Slayer", "Mass Slow", "Mass Snake Strike", "Mass Sorrow", "Mass Fervor", "Mass Weakness", "Mire", "Misfortune", "Morale", "Speed", "Slow", "Pain Mirror", "Panic", "Pathfinding", "Blur", "Plague", "Poison", "Poison Attack", "Power Drain", "Prayer", "Precision", "Immortality", "Chaos Ward", "Death Ward", "Life Ward", "Nature Ward", "Order Ward", "Quickness", "Quicksand", "Raise Ghost", "Raise Skeletons", "Raise Vampires", "Mass Blur", "Disrupting Ray", "Rebirth", "Cat Reflexes", "Regeneration", "Endurance", "Resurrection", "Rock Growth", "Necromancy Ward", "Sacrifice", "Sanctuary", "Charm", "Simple Healing", "Slayer", "Fatigue", "Smoke", "Snake Strike", "Song of Peace", "Sorrow", "Speed Potion Effect", "Spell Shackle", "Mirth", "Steal All Enchantments", "Steal Enchantment", "Stone Skin", "Stone Gaze", "Strength", "Stun", "Summon Elf", "Summon White Tiger", "Summon Air Elemental", "Summon Ship", "Summon Cerberus", "Summon Ice Demon Devil", "Summon Venom Spawn", "Summon Devil", "Summon Earth Elemental", "Summon Faerie Dragon", "Summon Fire Elemental", "Summon Griffin", "Summon Ice Demon", "Summon Imp", "Summon Leprechaun", "Summon Mantis", "Summon Phoenix", "Summon Satyr", "Summon Sprite", "Wasp Swarm", "Summon Unicorn", "Summon Water Elemental", "Summon Wolf", "Teleport", "Terrain Walk", "Terror", "Town Gate", "Vampiric Touch", "Visions", "Water Walk", "Weakness", "Frozen", "Summon Waspwort", "Berserk Effect", "Block", "Devour", "Robe of the Guardian", "Hypnotize Effect", "Martyr Client", "Sacrifice Client", "Vampirism", "Acid Potion", "Binding Potion", "Cold Potion", "Despair Potion", "Endurance Potion", "Fire Potion", "Fire Resistance Potion", "Choking Gas Potion", "Healing Potion", "Health Potion", "Holy Water Potion", "Luck Potion", "Mana Potion", "Mirth Potion", "Poison Potion", "Precognition Potion", "Quickness Potion", "Resistance Potion", "Restoration Potion", "Smoke Potion", "Speed Potion", "Strength Potion" };

    std::string lowered( std::string text )
    {
        std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return text;
    }

    // table.spells.h4d's rows by their lower-cased Name (cell 1): the whole row, keyword first.
    const std::map<std::string, std::vector<std::string>> & rowsByName()
    {
        static const std::map<std::string, std::vector<std::string>> rows = []() {
            std::map<std::string, std::vector<std::string>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.spells.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t count = stream.getLE32();
            for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                if ( cells.size() >= 2 && !cells[0].empty() && !cells[1].empty() )
                    result.emplace( lowered( cells[1] ), std::move( cells ) );
            }
            return result;
        }();
        return rows;
    }

    int32_t schoolOf( const std::string & name )
    {
        static constexpr std::array<const char *, 5> schools{ "life", "order", "death", "chaos", "nature" };
        const std::string key = lowered( name );
        for ( size_t i = 0; i < schools.size(); ++i )
            if ( key == schools[i] )
                return static_cast<int32_t>( i );
        return -1;
    }
}

namespace Game::Spells
{
    const Info & info( const int32_t spell )
    {
        static const std::vector<Info> all = []() {
            std::vector<Info> result( spellNames.size() );
            // The table's columns (row 1 of the file): 0 Keyword, 1 Name, 2 Short Name, 3 Level, 4 Cost,
            // 5 Alignment, ..., 32 Teachable, 33 Help Text, 34 Flavor Text, 35 Mage Guild Hero Text,
            // 36 Spell Book Hero Text, 37 High Priority. The editor's own levels are not used: several are
            // off (Acid 0, the table's 1).
            const auto cell = []( const std::vector<std::string> & cells, const size_t column ) { return column < cells.size() ? cells[column] : std::string(); };
            for ( size_t id = 0; id < spellNames.size(); ++id ) {
                Info & entry = result[id];
                entry.name = spellNames[id];
                const auto row = rowsByName().find( lowered( entry.name ) );
                if ( row == rowsByName().end() )
                    continue;
                const std::vector<std::string> & cells = row->second;
                entry.keyword = cell( cells, 0 );
                entry.name = cell( cells, 1 );
                entry.shortName = cell( cells, 2 ).empty() ? entry.name : cell( cells, 2 );
                entry.level = std::atoi( cell( cells, 3 ).c_str() );
                entry.cost = std::atoi( cell( cells, 4 ).c_str() );
                entry.school = schoolOf( cell( cells, 5 ) );
                entry.powerBase = std::atoi( cell( cells, 6 ).c_str() );
                entry.powerIncrease = std::atoi( cell( cells, 7 ).c_str() );
                entry.powerPerLevel = std::atoi( cell( cells, 8 ).c_str() );
                entry.summonedCreature = cell( cells, 9 );
                entry.adventure = !cell( cells, 10 ).empty();
                entry.blessing = !cell( cells, 11 ).empty();
                entry.combat = !cell( cells, 12 ).empty();
                entry.curse = !cell( cells, 13 ).empty();
                entry.damage = !cell( cells, 14 ).empty();
                entry.summoning = !cell( cells, 15 ).empty();
                entry.affectsElementals = !cell( cells, 17 ).empty();
                entry.enemies = !cell( cells, 18 ).empty();
                entry.friends = !cell( cells, 19 ).empty();
                entry.affectsMechanical = !cell( cells, 20 ).empty();
                entry.affectsUndead = !cell( cells, 21 ).empty();
                entry.cannotBeDispelled = !cell( cells, 23 ).empty();
                entry.cold = !cell( cells, 24 ).empty();
                entry.fear = !cell( cells, 25 ).empty();
                entry.fire = !cell( cells, 26 ).empty();
                entry.mind = !cell( cells, 29 ).empty();
                entry.resisted = !cell( cells, 30 ).empty();
                entry.resistedIfEnemy = !cell( cells, 31 ).empty();
                entry.teachable = !cell( cells, 32 ).empty();
                entry.helpText = cell( cells, 33 );
                entry.flavorText = cell( cells, 34 );
                entry.guildHeroText = cell( cells, 35 );
                entry.spellBookText = cell( cells, 36 );
                entry.highPriority = !cell( cells, 37 ).empty();
            }
            return result;
        }();
        static const Info none;
        return spell >= 0 && static_cast<size_t>( spell ) < all.size() ? all[static_cast<size_t>( spell )] : none;
    }

    int32_t power( const int32_t spell, const int32_t level, const int32_t percent )
    {
        const Info & spellInfo = info( spell );
        if ( spellInfo.powerIncrease == 0 || spellInfo.powerPerLevel == 0 )
            return spellInfo.powerBase * percent / 100;
        return ( spellInfo.powerBase * spellInfo.powerPerLevel + spellInfo.powerIncrease * level ) * percent / ( spellInfo.powerPerLevel * 100 );
    }

    int32_t powerSkill( const int32_t school )
    {
        return school >= 0 && school < 5 ? 22 + school * 3 : -1;
    }

    int32_t powerPercent( const int32_t spell, const int32_t schoolPowerMastery, const int32_t sorceryMastery, const int32_t ownerBonus )
    {
        int32_t percent = 100 + ( std::clamp( schoolPowerMastery, -1, 4 ) + 1 ) * 20 + ownerBonus;
        if ( info( spell ).damage )
            percent += ( std::clamp( sorceryMastery, -1, 4 ) + 1 ) * 20; // 0x00989110: 0, 20 .. 100
        return percent;
    }

    int32_t grailBonus( const int32_t school )
    {
        static constexpr std::array<int32_t, 5> bonus{ 50, 50, 50, 50, 25 }; // 0x009708EC
        return school >= 0 && school < 5 ? bonus[static_cast<size_t>( school )] : 0;
    }

    bool masteryAllows( const int32_t spell, const int32_t schoolMagicMastery )
    {
        const int32_t level = info( spell ).level;
        return level > 0 && level <= schoolMagicMastery + 1;
    }

    std::string iconResource( const int32_t school, const int32_t size )
    {
        static constexpr std::array<const char *, 5> schools{ "life", "order", "death", "chaos", "nature" };
        if ( school < 0 || school >= static_cast<int32_t>( schools.size() ) )
            return {};
        return std::string( "layers.icons.spells." ) + schools[static_cast<size_t>( school )] + "." + std::to_string( size ) + ".h4d";
    }

    bool inMask( const std::vector<uint8_t> & mask, const int32_t spell, const bool whenMissing )
    {
        if ( spell < 0 )
            return false;
        const size_t byte = static_cast<size_t>( spell ) / 8u;
        if ( byte >= mask.size() )
            return whenMissing;
        return ( mask[byte] & ( 1u << ( spell % 8 ) ) ) != 0;
    }
}
