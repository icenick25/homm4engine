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
#include <iostream>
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

    // heroes4.exe's keyword of each spell id (the id / keyword table at 0x00994AC4, 218 entries; LUCK_MORALE_PLAN L3, COMBAT.md 17a): the
    // exe finds a spell's table.spells row by its Keyword (cell 0, FUN_00864110 -> FUN_00865610), not by its Name - several rows share a Name
    // ("simple healing" and "heal" are both "Heal") or have another one ("health boost" is "Health", "speed" is "Speed Potion").
    constexpr std::array<const char *, 218> spellKeywords{ "acid", "aging", "animate dead", "anti magic", "armageddon", "banish", "berserk", "bind flyer", "bind wound", "binding", "bless", "blind", "bloodfrenzy", "bloodlust", "burning hands", "cancellation", "celestial armor", "chain lightning", "clone", "cloud of confusion", "cold resistance", "confusion", "cowardice", "curse", "death call", "despair", "disintegrate", "dispel", "displacement", "divine aura", "divine intervention", "divine protection", "divine retribution", "dragon strength", "evil hour", "exorcism", "fear", "fear_effect", "fire_aura_effect", "fire bolt", "fire resistance", "fire ring", "fire shield", "fireball", "firebreathing", "first strike", "flight", "forgetfulness", "fortune", "freeze", "choking gas", "giant strength", "greater forgetfulness", "guardian angel", "hand of death", "haste", "heal", "health boost", "holy armor", "holy retribution", "holy water", "holy word", "hypnotize", "ice bolt", "illusionary ally", "implosion", "inferno", "kreegan fire", "life drain", "lightning", "luck", "magic arrow", "magic fist", "magic leech", "magic mirror", "magic resistance", "mana", "mana flare", "mana_leech", "martyr", "mass bless", "mass cancellation", "mass curse", "mass dispel", "mass exorcism", "mass first strike", "mass fortune", "mass haste", "mass healing", "mass misfortune", "mass precision", "mass protection from chaos", "mass protection from death", "mass protection from nature", "mass protection from order", "mass slayer", "mass slow", "mass snake strike", "mass sorrow", "mass spiritual fervor", "mass weakness", "mire", "misfortune", "morale", "nature haste", "order slow", "pain mirror", "panic", "pathfinding", "blur", "plague", "poison", "poison attack", "power drain", "prayer", "precision", "immortality", "protection from chaos", "protection from death", "protection from life", "protection from nature", "protection from order", "quickness", "quicksand", "raise ghost", "raise skeletons", "raise vampires", "mass_blur", "ray of suffering", "rebirth", "reflexes", "regeneration", "endurance", "resurrection", "rock growth", "sacred ground", "sacrifice", "sanctuary", "short hypnotism", "simple healing", "slayer", "slow", "smoke", "snake strike", "song of peace", "sorrow", "speed", "spell shackle", "spiritual fervor", "steal all enchantments", "steal enchantment", "stoneskin", "stone_gaze", "strength", "stun", "summon elf", "summon tiger", "summon air elemental", "summon boat", "summon cerberus", "summon demon", "summon venom spawn", "summon devils", "summon earth elemental", "summon faerie dragon", "summon fire elemental", "summon griffin", "summon ice demon", "summon imps", "summon leprechaun", "summon mantis", "summon phoenix", "summon satyr", "summon sprite", "summon stinkbug", "summon unicorn", "summon water elemental", "summon wolf", "teleport", "terrain walk", "terror", "town gate", "vampiric touch", "visions", "water walk", "weakness", "frozen", "summon_waspwort", "berserk_effect", "block", "devour", "robe_of_the_guardian", "hypnotize_effect", "martyr_client", "sacrifice_client", "vampirism", "acid_potion", "binding_potion", "cold_potion", "despair_potion", "endurance_potion", "fire_potion", "fire_resistance_potion", "gas_potion", "healing_potion", "health_potion", "holy_water_potion", "luck_potion", "mana_potion", "mirth_potion", "poison_potion", "precognition_potion", "quickness_potion", "resistance_potion", "restoration_potion", "smoke_potion", "speed_potion", "strength_potion" };

    // table.spells.h4d's rows by their lower-cased Keyword (cell 0): the whole row, keyword first.
    const std::map<std::string, std::vector<std::string>> & rowsByKeyword();

    // table.spells.h4d's rows by their lower-cased Name (cell 1): the whole row, keyword first.
    const std::map<std::string, std::vector<std::string>> & rowsByName()
    {
        static const std::map<std::string, std::vector<std::string>> rows = []() {
            std::map<std::string, std::vector<std::string>> result;
            for ( const auto & [keyword, cells] : rowsByKeyword() )
                result.emplace( lowered( cells[1] ), cells );
            return result;
        }();
        return rows;
    }

    const std::map<std::string, std::vector<std::string>> & rowsByKeyword()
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
                // Headless: H4_SPELL_ROWS=2 prints every row whole, its cells numbered.
                if ( const char * mode = std::getenv( "H4_SPELL_ROWS" ); mode != nullptr && std::string( mode ) == "2" ) {
                    std::cout << "  spell table row " << row << ":";
                    for ( size_t i = 0; i < cells.size(); ++i )
                        std::cout << " [" << i << "]" << cells[i];
                    std::cout << std::endl;
                }
                // Headless: H4_SPELL_ROWS=1 prints every row: keyword, name, level, the Adventure (10) and Combat (12) columns.
                else if ( std::getenv( "H4_SPELL_ROWS" ) != nullptr && cells.size() > 12 )
                    std::cout << "  spell row \"" << cells[0] << "\" \"" << cells[1] << "\" L" << cells[3] << ( cells[10].empty() ? "" : " ADV" ) << ( cells[12].empty() ? "" : " CMB" ) << std::endl;
                if ( cells.size() >= 2 && !cells[0].empty() && !cells[1].empty() )
                    result.emplace( lowered( cells[0] ), std::move( cells ) );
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
                // The row of the spell's keyword, as heroes4.exe finds it; else (a keyword the table lacks) the one of its name.
                auto row = rowsByKeyword().find( spellKeywords[id] );
                if ( row == rowsByKeyword().end() ) {
                    row = rowsByName().find( lowered( entry.name ) );
                    if ( row == rowsByName().end() )
                        continue;
                }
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
                entry.lineOfSight = !cell( cells, 28 ).empty();
                entry.mind = !cell( cells, 29 ).empty();
                entry.resisted = !cell( cells, 30 ).empty();
                entry.resistedIfEnemy = !cell( cells, 31 ).empty();
                entry.teachable = !cell( cells, 32 ).empty();
                entry.helpText = cell( cells, 33 );
                entry.flavorText = cell( cells, 34 );
                entry.guildHeroText = cell( cells, 35 );
                entry.spellBookText = cell( cells, 36 );
                entry.highPriority = !cell( cells, 37 ).empty();
                static constexpr std::array<const char *, 8> aiTypes{ "blessing", "curse", "damage", "hand_of_death", "healing", "resurrection", "sacrifice", "summoning" };
                const std::string type = lowered( cell( cells, 38 ) );
                for ( size_t t = 0; t < aiTypes.size(); ++t )
                    if ( type == aiTypes[t] )
                        entry.aiType = static_cast<int32_t>( t );
                entry.aiDefense = !cell( cells, 39 ).empty();
                entry.aiMagic = !cell( cells, 40 ).empty();
                entry.aiMass = !cell( cells, 41 ).empty();
                entry.aiOffense = !cell( cells, 42 ).empty();
                entry.aiValue = std::atoi( cell( cells, 43 ).c_str() );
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
