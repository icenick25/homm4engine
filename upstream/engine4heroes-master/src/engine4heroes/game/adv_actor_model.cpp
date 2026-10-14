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

#include "adv_actor_model.h"

#include <algorithm>
#include <cctype>
#include <array>
#include <map>
#include <limits>
#include <memory>

#include "game_assets.h"
#include "h4d_file.h"
#include "terrain_raster.h"
#include "serialize.h"

namespace
{
    std::string lowered( std::string text )
    {
        std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return text;
    }

    // The .h4c stores an army slot's creature as this id. Table from H4Constants.H4CreatureType in
    // the community editor's source (ADVENTURE_MAP.md 43a), whose keyword is also the adv_actor
    // resource name: id 0 "air elemental" -> "adv_actor.air elemental.h4d". Checked against the
    // archive: 74 of the 84 keywords resolve directly. The 10 that do not (ids 74-83) have no
    // adventure art in any archive, expansions included - they are not creatures of the shipped
    // game (ADVENTURE_MAP.md 43r).

    // H4Constants.H4CreatureType: each creature's level (tier) and experience value, from the
    // decompiled editor reference; ids 0-73 checked equal to the game's table.creatures.h4d. Ids
    // 74-83 carry -1 there - they are not creatures of the shipped game - and are stored as 0; the
    // random-monster picker only walks ids 0-73 anyway (SKILLS.md 6g).
    const std::map<int32_t, std::pair<int32_t, int32_t>> & creatureStats()
    {
        // id -> { level, experience value }
        static const std::map<int32_t, std::pair<int32_t, int32_t>> table = {
            { 0, { 3, 74 } }, // air elemental
            { 1, { 4, 620 } }, // archangel
            { 2, { 2, 44 } }, // ballista
            { 3, { 1, 6 } }, // bandit
            { 4, { 4, 630 } }, // behemoth
            { 5, { 2, 51 } }, // beholder
            { 6, { 4, 1233 } }, // Black Dragon
            { 7, { 4, 621 } }, // bone dragon
            { 8, { 1, 18 } }, // Centaur
            { 9, { 2, 44 } }, // cerberus
            { 10, { 4, 320 } }, // champion
            { 11, { 1, 9 } }, // crossbowman
            { 12, { 3, 124 } }, // crusader
            { 13, { 3, 203 } }, // cyclops
            { 14, { 3, 201 } }, // venom spawn
            { 15, { 4, 614 } }, // archdevil
            { 16, { 4, 630 } }, // dragon golem
            { 17, { 1, 8 } }, // dwarf
            { 18, { 3, 77 } }, // earth elemental
            { 19, { 3, 161 } }, // Efreet
            { 20, { 2, 43 } }, // elf
            { 21, { 4, 612 } }, // faerie dragon
            { 22, { 3, 75 } }, // fire elemental
            { 23, { 2, 38 } }, // gargoyle
            { 24, { 3, 105 } }, // genie
            { 25, { 2, 33 } }, // ghost
            { 26, { 1, 8 } }, // berserker
            { 27, { 2, 56 } }, // gold golem
            { 28, { 3, 154 } }, // griffin
            { 29, { 1, 7 } }, // halfling
            { 30, { 2, 39 } }, // harpy
            { 31, { 4, 617 } }, // hydra
            { 32, { 3, 157 } }, // ice demon
            { 33, { 1, 5 } }, // imp
            { 34, { 1, 7 } }, // leprechaun
            { 35, { 2, 38 } }, // mage
            { 36, { 4, 614 } }, // mantis
            { 37, { 2, 52 } }, // Medusa
            { 38, { 2, 39 } }, // mermaid
            { 39, { 2, 53 } }, // Minotaur
            { 40, { 3, 107 } }, // monk
            { 41, { 2, 39 } }, // mummy
            { 42, { 3, 157 } }, // naga
            { 43, { 3, 148 } }, // Nightmare
            { 44, { 2, 52 } }, // nomad
            { 45, { 3, 101 } }, // ogre mage
            { 46, { 1, 10 } }, // orc
            { 47, { 1, 4 } }, // peasant
            { 48, { 4, 609 } }, // phoenix
            { 49, { 2, 35 } }, // pikeman
            { 50, { 1, 7 } }, // Pirate
            { 51, { 2, 39 } }, // satyr
            { 52, { 4, 624 } }, // sea monster
            { 53, { 1, 6 } }, // skeleton
            { 54, { 1, 7 } }, // squire
            { 55, { 1, 7 } }, // sprite
            { 56, { 4, 406 } }, // thunderbird
            { 57, { 4, 616 } }, // titan
            { 58, { 1, 8 } }, // Troglodyte
            { 59, { 2, 54 } }, // Troll
            { 60, { 3, 120 } }, // unicorn
            { 61, { 3, 205 } }, // vampire
            { 62, { 3, 73 } }, // water elemental
            { 63, { 2, 53 } }, // white tiger
            { 64, { 1, 11 } }, // wolf
            { 65, { 1, 10 } }, // zombie
            { 66, { 3, 105 } }, // waspwort
            { 67, { 3, 157 } }, // goblin knight
            { 68, { 4, 750 } }, // evil sorceress
            { 69, { 4, 800 } }, // gargantuan
            { 70, { 4, 1000 } }, // dark champion
            { 71, { 4, 800 } }, // catapult
            { 72, { 4, 800 } }, // frenzied gnasher
            { 73, { 4, 1500 } }, // mega dragon
            { 74, { 2, 0 } }, // diamond golem
            { 75, { 2, 0 } }, // lich
            { 76, { 1, 0 } }, // magog
            { 77, { 2, 0 } }, // pit fiend
            { 78, { 3, 0 } }, // manticore
            { 79, { 4, 0 } }, // rust dragon
            { 80, { 2, 0 } }, // cleric
            { 81, { 4, 0 } }, // crystal dragon
            { 82, { 4, 0 } }, // azure dragon
            { 83, { 3, 0 } }, // Enchanter
        };
        return table;
    }

    const std::map<int32_t, const char *> & creatureNames()
    {
        static const std::map<int32_t, const char *> table = {
        { 0, "air elemental" },
        { 1, "archangel" },
        { 2, "ballista" },
        { 3, "bandit" },
        { 4, "behemoth" },
        { 5, "beholder" },
        { 6, "black dragon" },
        { 7, "bone dragon" },
        { 8, "centaur" },
        { 9, "cerberus" },
        { 10, "champion" },
        { 11, "crossbowman" },
        { 12, "crusader" },
        { 13, "cyclops" },
        { 14, "venom spawn" },
        { 15, "archdevil" },
        { 16, "dragon golem" },
        { 17, "dwarf" },
        { 18, "earth elemental" },
        { 19, "efreet" },
        { 20, "elf" },
        { 21, "faerie dragon" },
        { 22, "fire elemental" },
        { 23, "gargoyle" },
        { 24, "genie" },
        { 25, "ghost" },
        { 26, "berserker" },
        { 27, "gold golem" },
        { 28, "griffin" },
        { 29, "halfling" },
        { 30, "harpy" },
        { 31, "hydra" },
        { 32, "ice demon" },
        { 33, "imp" },
        { 34, "leprechaun" },
        { 35, "mage" },
        { 36, "mantis" },
        { 37, "medusa" },
        { 38, "mermaid" },
        { 39, "minotaur" },
        { 40, "monk" },
        { 41, "mummy" },
        { 42, "naga" },
        { 43, "nightmare" },
        { 44, "nomad" },
        { 45, "ogre mage" },
        { 46, "orc" },
        { 47, "peasant" },
        { 48, "phoenix" },
        { 49, "pikeman" },
        { 50, "pirate" },
        { 51, "satyr" },
        { 52, "sea monster" },
        { 53, "skeleton" },
        { 54, "squire" },
        { 55, "sprite" },
        { 56, "thunderbird" },
        { 57, "titan" },
        { 58, "troglodyte" },
        { 59, "troll" },
        { 60, "unicorn" },
        { 61, "vampire" },
        { 62, "water elemental" },
        { 63, "white tiger" },
        { 64, "wolf" },
        { 65, "zombie" },
        { 66, "waspwort" },
        { 67, "goblin knight" },
        { 68, "evil sorceress" },
        { 69, "gargantuan" },
        { 70, "dark champion" },
        { 71, "catapult" },
        { 72, "frenzied gnasher" },
        { 73, "mega dragon" },
        { 74, "diamond golem" },
        { 75, "lich" },
        { 76, "magog" },
        { 77, "pit fiend" },
        { 78, "manticore" },
        { 79, "rust dragon" },
        { 80, "cleric" },
        { 81, "crystal dragon" },
        { 82, "azure dragon" },
        { 83, "enchanter" },
        };
        return table;
    }

    // heroes4.exe's hero portrait table (0x00989ADC: 312 entries of { keyword, int }), indexed by
    // the portrait number a map stores for a placed hero. The keyword is also the hero's row in
    // table.heroes.h4d. Checked on the bundled maps: every hero with a portrait set has the class
    // that row gives (ADVENTURE_MAP.md 43s). Spelling, including case, is the exe's.
    const std::vector<const char *> & portraitKeywords()
    {
        static const std::vector<const char *> table = {
             "aidan", "ajit", "ajwar", "althea", "andria", "atella", "calistar", "charzir", "dace", "darkstorm", "devin", "Flaren",
             "flaym", "Gretchin", "gruezak", "gundross", "hafir", "helice", "Hoogula", "iboz", "isa", "jael", "jeddite", "kardd",
             "kaspar", "kineta", "lorelei", "maddox", "madmarik", "mastero", "mayweda", "mered", "nazibar", "nefafareen", "norzok",
             "octavia", "pythia", "rana", "ritzil", "rufus", "sephinroth", "sizz", "tacitia", "ungoliant", "valynne", "xyron",
             "yorpix", "yoru", "aglion", "aislinn", "archilus", "arkenvoss", "ash", "ayden", "calh", "castrata", "charna",
             "damala", "docata", "draezerak", "endan", "felina", "fiona", "gargareen", "grok", "harkenraz", "hastner", "hexx",
             "hsine", "jarvis", "jessika", "kurtos", "lamentia", "luna", "malafar", "malustar", "masqua", "mezizto", "moander",
             "oddrema", "panur", "paskovich", "rab", "reeva", "sandro", "sark", "shriek", "straker", "tamika", "thessa",
             "vidomina", "vilexica", "winsela", "xerxon", "yxia", "zaajuu", "sleeping", "dead", "adelaide", "araja", "archimemnon",
             "bakrus", "bloomberg", "caitlin", "christian", "corita", "dallas", "dalt", "dorine", "frini", "gail", "ingham",
             "jerwall", "julia", "karth", "kathleen", "lemmar", "leslie", "marcius", "maureen", "michael", "mierna", "mirlanda",
             "nanette", "nevon", "olwa", "orlain", "orrin", "oyssin", "pirvian", "proetho", "rex mundi", "rion", "sanya", "sigrid",
             "sir mullich", "sorsha", "tamara", "thera", "tyris", "valli", "valoryn", "verdish", "virgil", "winifred", "zambu",
             "abegga", "bofmog", "bron", "colwa", "crag hack", "dogwoggle", "drenka", "hagnar", "jadne", "khorrun", "krellion",
             "lanya", "mick", "nef", "oroon", "ranella", "shiva", "tazar", "toadeater", "trome", "vix", "wegg", "yog", "yutena",
             "aeris", "aleta", "anium", "arebell", "avanine", "blackdog", "braebar", "brook", "callis", "coronius", "derden",
             "eleece", "Elleshar", "enathrae", "erensar", "farnivon", "fatrim", "gem", "gill", "gue", "gwedmyr", "ignatius",
             "ilia", "iscandel", "ivor", "jenova", "kaliki", "kamiana", "kyrre", "labetha", "lindette", "lowell", "melodia",
             "mephala", "merlith", "neska", "oris", "pyral", "regina", "ryland", "saleena", "sannah", "shyn", "theritos", "tonwen",
             "trinni", "vialle", "yesterfox", "abagael", "aenain", "aine", "alem", "astral", "aycora", "brendemar", "brissa",
             "calyphona", "cyra", "danika", "daremyth", "davius", "fafner", "fynelda", "grindan", "grum", "grunkie", "gurvilin",
             "hally", "hedegraus", "iona", "jubal", "malcom", "melody", "merrox", "minasli", "mudgeon", "neela", "nobblenot",
             "oaryn", "olivaster", "petula", "piquedram", "qubar", "raven", "redwar", "rissa", "segwen", "sharah", "solymr",
             "suzieque", "teddor", "theodorus", "tina", "ufretin", "urnaka", "verno", "tawni_balfour", "cyrca", "pete_girly",
             "elwin", "gramin", "lord_harke", "emilia_nighthaven", "gavin_magnus", "tharj", "genevieve", "pherlon",
             "lord_lysander", "desette", "kentaine", "worton", "waerjak", "suraze", "gauldoth", "kalibarr", "swift", "snowjay",
             "kel", "ferret", "mardigo", "nathaniel", "equila", "isabeau", "gathran", "sylas zanj", "paulus", "baenefa",
             "norticus", "varduum", "scorage", "erica fade", "shaera", "bohb", "agraynel", "kozuss", "alita eventide",
             "dogwoggle_campaign", "spazz_maticus", "baron_tarkin", "mongo", "erutan_revol", "mysterio_the_magnificent",
        };
        return table;
    }

    // table.heroes.h4d (text.h4r): keyword -> "Custom Model Fighter", for the rows that have one.
    // Columns: Keyword, Name, Sex, Class, Biography, Allowed By Default, Custom Model Fighter,
    // Custom Model Archer. Layout: u32 rows, then per row u16 cells, each a u16-length string.
    // The fighter model is the adventure actor ("Bard" -> adv_actor.hero.bard); the archer model
    // only has combat art (dogwoggle_archer, spazz_maticus).
    // `column` 6 is the fighter model, 7 the archer one (heroes4.exe t_hero +0x5FC / +0x60C, FUN_0072DE50).
    const std::map<std::string, std::string> & heroCustomModels( const size_t column = 6 )
    {
        static std::map<size_t, std::map<std::string, std::string>> tables;
        if ( tables.count( column ) != 0 )
            return tables[column];
        std::map<std::string, std::string> & table = tables[column];
        table = [column]() {
            std::map<std::string, std::string> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.heroes.h4d" );
            if ( data.size() < 4 )
                return result;
            ROStreamBuf stream( data );
            const uint32_t rows = stream.getLE32();
            for ( uint32_t row = 0; row < rows && !stream.fail(); ++row ) {
                const uint16_t cellCount = stream.getLE16();
                std::vector<std::string> cells;
                for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                    const uint16_t length = stream.getLE16();
                    cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                }
                // Row 0 is the header; its model cell says "Custom Model Fighter", which is no model.
                if ( row > 0 && cells.size() > column && !cells[0].empty() && !cells[column].empty() )
                    result[lowered( cells[0] )] = lowered( cells[column] );
            }
            return result;
        }();
        return table;
    }

    // The loaded art, by resource / sequence / "resource|action|facing" key. File scope rather than
    // function statics so AdvActor::clearCache() can release them when a map is left.
    std::map<std::string, std::unique_ptr<AdvActor::Model>> modelCache;
    std::map<std::string, std::unique_ptr<AdvActor::Sequence>> sequenceCache;
    std::map<std::string, std::unique_ptr<AdvObject::Model>> objectModelCache;
    // The "animation.*" models (the neutral ring, the owner flags) by resource name; null once one
    // failed to load.
    std::map<std::string, std::unique_ptr<AdvObject::Model>> animationModels;

    // A few keywords are spelled differently in the archive than in the creature table.
    std::string actorNameFixup( const std::string & keyword )
    {
        static const std::map<std::string, std::string> alias = {
            { "cerberus", "cerebus" },
        };
        const auto found = alias.find( keyword );
        return found != alias.end() ? found->second : keyword;
    }
}

namespace AdvActor
{
    const ActionGroup * Model::group( const std::string & name ) const
    {
        const std::string wanted = lowered( name );
        for ( const ActionGroup & candidate : groups ) {
            if ( lowered( candidate.name ) == wanted )
                return &candidate;
        }
        return nullptr;
    }

    const ActionGroup * Model::idleGroup() const
    {
        if ( const ActionGroup * waiting = group( "wait" ); waiting != nullptr )
            return waiting;
        return groups.empty() ? nullptr : &groups.front();
    }

    bool parse( const std::vector<uint8_t> & data, Model & out, std::string & error )
    {
        if ( data.size() < 11 ) {
            error = "too short";
            return false;
        }

        ROStreamBuf stream( data );
        Model model;
        model.fileType = static_cast<int16_t>( stream.getLE16() );
        model.fileFormat = stream.get();
        model.header1 = static_cast<int16_t>( stream.getLE16() );
        model.header2 = static_cast<int16_t>( stream.getLE16() );
        model.header3 = static_cast<int16_t>( stream.getLE16() );

        const auto readName = [&stream]() -> std::string {
            const uint16_t length = stream.getLE16();
            // ROStreamBuf::getString( 0 ) means "the rest of the stream", and an empty facing name
            // is normal here - it is how the file says "mirror another facing" - so a zero length
            // must never reach it. The catapult's "wait_and_base" group is the first to hit this.
            return length == 0 ? std::string() : stream.getString( length );
        };

        const int16_t numGroups = static_cast<int16_t>( stream.getLE16() );
        if ( numGroups < 0 || numGroups > 256 ) {
            error = "implausible action group count " + std::to_string( numGroups );
            return false;
        }
        model.groups.reserve( static_cast<size_t>( numGroups ) );
        for ( int16_t i = 0; i < numGroups; ++i ) {
            ActionGroup group;
            group.name = readName();
            // The frame rate widens with the file type, exactly as the actor parser does it.
            group.fps = model.fileType >= 5 ? static_cast<int32_t>( stream.getLE16() ) : static_cast<int32_t>( stream.get() );
            for ( int32_t facing = 0; facing < FacingCount; ++facing )
                group.facings[static_cast<size_t>( facing )] = readName();
            if ( stream.fail() ) {
                error = "ran out of data in action group " + std::to_string( i );
                return false;
            }
            model.groups.push_back( std::move( group ) );
        }

        // After the groups (heroes4.exe's reader FUN_0042CFC0, ADVENTURE_MAP.md 43p): version >= 1
        // stores the actor's draw offset - the actor blit FUN_00429100 adds it to the army's
        // position before drawing any frame - and version >= 3 a second point.
        if ( model.fileType >= 1 ) {
            model.drawOffsetX = static_cast<int32_t>( stream.getLE32() );
            model.drawOffsetY = static_cast<int32_t>( stream.getLE32() );
        }
        if ( model.fileType >= 3 ) {
            model.secondPointX = static_cast<int32_t>( stream.getLE32() );
            model.secondPointY = static_cast<int32_t>( stream.getLE32() );
        }
        if ( stream.fail() ) {
            error = "ran out of data in the trailer";
            return false;
        }
        model.trailingBytes = static_cast<int32_t>( stream.size() );

        out = std::move( model );
        return true;
    }

    const Model * model( const std::string & resourceName )
    {
        const auto found = modelCache.find( resourceName );
        if ( found != modelCache.end() )
            return found->second.get();

        std::unique_ptr<Model> parsed = std::make_unique<Model>();
        std::string error;
        if ( !parse( Assets::getRawResource( resourceName ), *parsed, error ) )
            parsed.reset();
        return ( modelCache[resourceName] = std::move( parsed ) ).get();
    }

    bool parseCombat( const std::vector<uint8_t> & data, Model & out, std::string & error )
    {
        constexpr size_t headerBytes = 10;
        if ( data.size() < headerBytes + 2 ) {
            error = "too short";
            return false;
        }
        ROStreamBuf stream( data );
        Model model;
        model.fileType = static_cast<int16_t>( stream.getLE16() );
        // FUN_005DEFD0: u8 size, u8 height (version 2 on), three u16 (version 3 on: 16, 64, 16 by default),
        // then eight 12-byte records (version 6 only - the missiles are version 5; their use is not traced).
        model.combatSize = model.fileType == 0 ? 0 : stream.get();
        model.combatHeight = stream.get();
        model.prewalkDistance = stream.getLE16();
        model.walkDistance = stream.getLE16();
        model.postwalkDistance = stream.getLE16();
        for ( size_t i = 0; model.fileType >= 6 && i < 8 * 12; ++i )
            stream.get();
        const auto readName = [&stream]() -> std::string {
            const uint16_t length = stream.getLE16();
            return length == 0 ? std::string() : stream.getString( length );
        };
        const int16_t numGroups = static_cast<int16_t>( stream.getLE16() );
        if ( numGroups < 0 || numGroups > 64 ) {
            error = "implausible action group count " + std::to_string( numGroups );
            return false;
        }
        for ( int16_t i = 0; i < numGroups; ++i ) {
            ActionGroup group;
            group.name = readName();
            group.fps = static_cast<int32_t>( stream.get() );
            // The key frame (definition +0x860, FUN_005D5620): where a melee or ranged strike lands (COMBAT.md 12f).
            group.keyFrame = model.fileType >= 5 ? static_cast<int32_t>( stream.get() ) : 0;
            for ( int32_t facing = 0; facing < FacingCount; ++facing )
                group.facings[static_cast<size_t>( facing )] = readName();
            if ( stream.fail() ) {
                error = "ran out of data in action group " + std::to_string( i );
                return false;
            }
            model.groups.push_back( std::move( group ) );
        }
        model.trailingBytes = static_cast<int32_t>( stream.size() );
        out = std::move( model );
        return true;
    }

    const Model * combatModel( const std::string & resourceName )
    {
        const std::string key = "combat|" + resourceName;
        const auto found = modelCache.find( key );
        if ( found != modelCache.end() )
            return found->second.get();
        std::unique_ptr<Model> parsed = std::make_unique<Model>();
        std::string error;
        if ( !parseCombat( Assets::getRawResource( resourceName ), *parsed, error ) )
            parsed.reset();
        return ( modelCache[key] = std::move( parsed ) ).get();
    }

    const Sequence * sequence( const std::string & name )
    {
        const auto found = sequenceCache.find( name );
        if ( found != sequenceCache.end() )
            return found->second.get();

        std::unique_ptr<Sequence> loaded = std::make_unique<Sequence>();
        // The archive spells every resource in lower case; the actor file does not (an actor may
        // ask for "Peasant.wait.s"), so the name has to be folded before the lookup.
        const std::string resource = "actor_sequence." + lowered( name ) + ".h4d";
        if ( !File::getActorSequence( resource, Assets::getRawResource( resource ), loaded->frames, loaded->offsetX, loaded->offsetY, &loaded->names )
             || loaded->frames.empty() )
            loaded.reset();
        return ( sequenceCache[name] = std::move( loaded ) ).get();
    }


    const AdvObject::Model * objectModel( const std::string & actorResource, const std::string & action, const int32_t facing )
    {
        const std::string key = actorResource + "|" + action + "|" + std::to_string( facing );
        const auto found = objectModelCache.find( key );
        if ( found != objectModelCache.end() )
            return found->second.get();

        std::unique_ptr<AdvObject::Model> built;
        const Model * actor = model( actorResource );
        const ActionGroup * group = actor != nullptr ? ( action.empty() ? actor->idleGroup() : actor->group( action ) ) : nullptr;
        const Sequence * seq = group != nullptr && facing >= 0 && facing < FacingCount ? sequence( group->facings[static_cast<size_t>( facing )] ) : nullptr;
        if ( seq != nullptr && !seq->frames.empty() ) {
            built = std::make_unique<AdvObject::Model>();
            built->animationSpeed = static_cast<uint8_t>( std::clamp( group->fps, 1, 255 ) );
            built->footprintHeight = 1;
            built->footprintWidth = 1;
            built->majorType = "actor";
            built->boundsLeft = std::numeric_limits<int32_t>::max();
            built->boundsTop = std::numeric_limits<int32_t>::max();
            built->boundsRight = std::numeric_limits<int32_t>::min();
            built->boundsBottom = std::numeric_limits<int32_t>::min();
            for ( size_t index = 0; index < seq->frames.size(); ++index ) {
                const engine4heroes::Sprite & frame = seq->frames[index];
                AdvObject::Image image;
                image.name = index < seq->names.size() ? seq->names[index] : std::string( "frame" );
                // The trailer's origin is where the actor stands, so folding it into the image
                // offsets puts the model's own origin on the actor's feet. The actor file's own
                // draw offset comes on top: heroes4.exe's blit (FUN_00429100) adds it to the army's
                // position before drawing any frame. It is what makes every creature stand the same
                // way relative to the ring - gargoyle +10, nightmare +9, mage -12 (ADVENTURE_MAP.md 43p).
                // Plus 16 down: the actor stands on the tile centre, like the ring (its draw adds a
                // fixed (0, 16) to the same point P) and the selected-army disc. Measured against the
                // original on creature_test.h4c: without it every creature stood 16 px too high,
                // hooves above the ring instead of in it (ADVENTURE_MAP.md 43p).
                image.left = frame.x() + seq->offsetX + actor->drawOffsetX;
                image.top = frame.y() + seq->offsetY + actor->drawOffsetY + 16;
                image.width = frame.width();
                image.height = frame.height();
                const size_t count = static_cast<size_t>( image.width ) * static_cast<size_t>( image.height );
                image.color.resize( count );
                image.alpha.resize( count );
                const uint32_t * pixels = frame.image();
                for ( size_t i = 0; i < count; ++i ) {
                    const uint32_t pixel = pixels[i];
                    image.color[i] = TerrainRaster::toRgb565( static_cast<uint8_t>( pixel & 0xFF ), static_cast<uint8_t>( ( pixel >> 8 ) & 0xFF ),
                                                              static_cast<uint8_t>( ( pixel >> 16 ) & 0xFF ) );
                    // AdvObject alpha is 4 bits, 15 being opaque.
                    image.alpha[i] = static_cast<uint8_t>( ( pixel >> 28 ) & 0xF );
                    if ( image.alpha[i] == 0 && ( pixel >> 24 ) != 0 )
                        image.alpha[i] = 1;
                }
                built->images.push_back( std::move( image ) );
            }
            // An actor names its images exactly as an adv_object does, and the names carry the
            // animation: "frame 001 007" means that image is frames 1 AND 7, which is how a
            // sequence ping-pongs (the mega dragon's four images cover seven frames). Building the
            // tables from the names rather than from file order is what makes them animate right.
            try {
                AdvObject::buildFrameTable( *built );
            }
            catch ( const std::exception & ) {
                built.reset();
            }
            if ( built != nullptr ) {
                for ( size_t i = 0; i < built->images.size(); ++i ) {
                    // Bounds cover every image, shadows included, as an adv_object's do. They are
                    // what culling, the animation dirty rectangles and the hero's repaint test use;
                    // leaving the long actor shadows out (as this once did, to keep the box small)
                    // let a neighbour's repaint erase a shadow without redrawing it, and dropped a
                    // shadow whose actor stood just off screen (ADVENTURE_MAP.md 43l).
                    const AdvObject::Image & image = built->images[i];
                    built->boundsLeft = std::min( built->boundsLeft, image.left );
                    built->boundsTop = std::min( built->boundsTop, image.top );
                    built->boundsRight = std::max( built->boundsRight, image.left + image.width );
                    built->boundsBottom = std::max( built->boundsBottom, image.top + image.height );
                }
                // An owned army flies its player's flag at the actor file's second point (+0x4C0 /
                // +0x4C4): heroes4.exe FUN_00403FC0 builds the flag (FUN_0044B030) at that point, and
                // the army's draw (FUN_004033B0) puts it at the army's point P + that point - the
                // flag's pin, the same for every facing (ADVENTURE_MAP.md 47). The bounds take the
                // flag in, so culling and the hero's repaint cover it.
                built->hasFlag = true;
                built->flagX = actor->secondPointX;
                built->flagY = actor->secondPointY;
                if ( const AdvObject::Model * flag = flagModel( 0 ) ) {
                    built->boundsLeft = std::min( built->boundsLeft, built->flagX + flag->boundsLeft );
                    built->boundsTop = std::min( built->boundsTop, built->flagY + flag->boundsTop );
                    built->boundsRight = std::max( built->boundsRight, built->flagX + flag->boundsRight );
                    built->boundsBottom = std::max( built->boundsBottom, built->flagY + flag->boundsBottom );
                }
                // Actors carry no per-column depths: each column sorts as a 1x1 object does.
                AdvObject::buildColumns( *built );
            }
        }
        return ( objectModelCache[key] = std::move( built ) ).get();
    }

    const AdvObject::Model * combatObjectModel( const std::string & combatResource, const std::string & action, const int32_t facing )
    {
        const std::string key = "combat|" + combatResource + "|" + action + "|" + std::to_string( facing );
        const auto found = objectModelCache.find( key );
        if ( found != objectModelCache.end() )
            return found->second.get();

        std::unique_ptr<AdvObject::Model> built;
        const Model * actor = combatModel( combatResource );
        const ActionGroup * group = actor != nullptr ? actor->group( action ) : nullptr;
        const Sequence * seq = group != nullptr && facing >= 0 && facing < FacingCount ? sequence( group->facings[static_cast<size_t>( facing )] ) : nullptr;
        if ( seq != nullptr && !seq->frames.empty() ) {
            built = std::make_unique<AdvObject::Model>();
            built->animationSpeed = static_cast<uint8_t>( std::clamp( group->fps, 1, 255 ) );
            built->footprintHeight = static_cast<int16_t>( std::max( actor->combatSize, 1 ) );
            built->footprintWidth = built->footprintHeight;
            built->majorType = "combat_actor";
            for ( size_t index = 0; index < seq->frames.size(); ++index ) {
                const engine4heroes::Sprite & frame = seq->frames[index];
                AdvObject::Image image;
                image.name = index < seq->names.size() ? seq->names[index] : std::string( "frame" );
                image.left = frame.x() + seq->offsetX;
                image.top = frame.y() + seq->offsetY + actor->combatSize * 8;
                image.width = frame.width();
                image.height = frame.height();
                const size_t count = static_cast<size_t>( image.width ) * static_cast<size_t>( image.height );
                image.color.resize( count );
                image.alpha.resize( count );
                const uint32_t * pixels = frame.image();
                for ( size_t i = 0; i < count; ++i ) {
                    const uint32_t pixel = pixels[i];
                    image.color[i] = TerrainRaster::toRgb565( static_cast<uint8_t>( pixel & 0xFF ), static_cast<uint8_t>( ( pixel >> 8 ) & 0xFF ),
                                                              static_cast<uint8_t>( ( pixel >> 16 ) & 0xFF ) );
                    image.alpha[i] = static_cast<uint8_t>( ( pixel >> 28 ) & 0xF );
                    if ( image.alpha[i] == 0 && ( pixel >> 24 ) != 0 )
                        image.alpha[i] = 1;
                }
                built->images.push_back( std::move( image ) );
            }
            try {
                AdvObject::buildFrameTable( *built );
            }
            catch ( const std::exception & ) {
                built.reset();
            }
            if ( built != nullptr ) {
                built->boundsLeft = built->boundsTop = std::numeric_limits<int32_t>::max();
                built->boundsRight = built->boundsBottom = std::numeric_limits<int32_t>::min();
                for ( const AdvObject::Image & image : built->images ) {
                    built->boundsLeft = std::min( built->boundsLeft, image.left );
                    built->boundsTop = std::min( built->boundsTop, image.top );
                    built->boundsRight = std::max( built->boundsRight, image.left + image.width );
                    built->boundsBottom = std::max( built->boundsBottom, image.top + image.height );
                }
            }
        }
        return ( objectModelCache[key] = std::move( built ) ).get();
    }

    void clearCache()
    {
        objectModelCache.clear();
        sequenceCache.clear();
        modelCache.clear();
        animationModels.clear();
    }

    const AdvObject::Model * neutralRingModel()
    {
        // "animation.highlight_ring.h4d" (ADVENTURE_MAP.md 43o): 12 layer images, then a trailer
        //   s16 2, s16 frameMs (166), i32 count, count x i32 frame -> image, u8 hasOriginX,
        //   u8 hasOriginY, i32 originX (27), i32 originY (15).
        // heroes4.exe: the ring (t_highlight_subimage) is drawn by t_abstract_adv_actor's draw
        // (FUN_004033B0) at the actor's point - the same point the creature art is drawn from
        // (FUN_0041B6F0 / FUN_0041AFD0) - and its own draw (FUN_00402940) adds a fixed (0, 16)
        // and subtracts the pin (originX, originY), or the image centre where a flag is clear.
        // So the pin sits 16 px below the actor origin (the tile's top vertex here): the tile
        // centre. Creatures reach it through their files' draw offsets (adv_actor trailer,
        // ADVENTURE_MAP.md 43p), not through the ring.
        return animationModel( "animation.highlight_ring.h4d", "neutral_ring", 16, true );
    }

    const AdvObject::Model * flagModel( const uint8_t colour )
    {
        // animation.flags.<colour> (ADVENTURE_MAP.md 44): the owner's banner, 32x14, the same format
        // as the ring. heroes4.exe's t_adv_object_flag (FUN_0044B030 / FUN_0044B200) pins it by
        // the same trailer origin, with no extra offset.
        static constexpr std::array<const char *, 7> colours{ "red", "blue", "green", "orange", "purple", "teal", "gray" };
        if ( colour >= colours.size() )
            return nullptr;
        return animationModel( std::string( "animation.flags." ) + colours[colour] + ".h4d", "flag", 0, false );
    }

    const AdvObject::Model * animationModel( const std::string & resource, const char * majorType, const int32_t pinOffsetY, const bool background )
    {
        const auto cached = animationModels.find( resource );
        if ( cached != animationModels.end() )
            return cached->second.get();
        std::unique_ptr<AdvObject::Model> & built = animationModels[resource];

        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        const std::vector<engine4heroes::Sprite> frames = File::getImages( resource, data );
        if ( frames.empty() || data.size() < 18 )
            return nullptr;
        const auto s32At = [&data]( const size_t at ) {
            return static_cast<int32_t>( static_cast<uint32_t>( data[at] ) | ( static_cast<uint32_t>( data[at + 1] ) << 8 )
                                         | ( static_cast<uint32_t>( data[at + 2] ) << 16 ) | ( static_cast<uint32_t>( data[at + 3] ) << 24 ) );
        };
        // Read the trailer from the end: the images before it have no stored length.
        const size_t end = data.size();
        const bool hasOriginX = data[end - 10] != 0, hasOriginY = data[end - 9] != 0;
        const int32_t originX = s32At( end - 8 ), originY = s32At( end - 4 );
        std::vector<int32_t> order;
        int32_t frameMs = 166;
        for ( int32_t count = 1; count <= 256 && static_cast<size_t>( 4 * count + 8 ) <= end - 10; ++count ) {
            const size_t countAt = end - 10 - 4 * static_cast<size_t>( count ) - 4;
            if ( s32At( countAt ) != count )
                continue;
            for ( int32_t i = 0; i < count; ++i )
                order.push_back( s32At( countAt + 4 + 4 * static_cast<size_t>( i ) ) );
            frameMs = static_cast<int16_t>( data[countAt - 2] | ( data[countAt - 1] << 8 ) );
            break;
        }
        if ( order.empty() )
            for ( int32_t i = 0; i < static_cast<int32_t>( frames.size() ); ++i )
                order.push_back( i );

        built = std::make_unique<AdvObject::Model>();
        built->majorType = majorType;
        built->isBackground = background; // the ring lies flat on the ground, under every standing object
        built->animationSpeed = static_cast<uint8_t>( std::clamp( ( 1000 + frameMs / 2 ) / std::max( 1, frameMs ), 1, 255 ) );
        built->boundsLeft = built->boundsTop = std::numeric_limits<int32_t>::max();
        built->boundsRight = built->boundsBottom = std::numeric_limits<int32_t>::min();
        for ( const engine4heroes::Sprite & frame : frames ) {
            AdvObject::Image image;
            image.name = "frame";
            const int32_t pinX = hasOriginX ? originX : frame.width() / 2;
            const int32_t pinY = hasOriginY ? originY : frame.height() / 2;
            image.left = frame.x() - pinX;
            image.top = frame.y() - pinY + pinOffsetY; // the ring's FUN_00402940 adds a fixed (0, 16)
            image.width = frame.width();
            image.height = frame.height();
            const size_t count = static_cast<size_t>( image.width ) * static_cast<size_t>( image.height );
            image.color.resize( count );
            image.alpha.resize( count );
            const uint32_t * pixels = frame.image();
            for ( size_t i = 0; i < count; ++i ) {
                const uint32_t pixel = pixels[i];
                image.color[i] = TerrainRaster::toRgb565( static_cast<uint8_t>( pixel & 0xFF ), static_cast<uint8_t>( ( pixel >> 8 ) & 0xFF ),
                                                          static_cast<uint8_t>( ( pixel >> 16 ) & 0xFF ) );
                image.alpha[i] = static_cast<uint8_t>( ( pixel >> 28 ) & 0xF );
                if ( image.alpha[i] == 0 && ( pixel >> 24 ) != 0 )
                    image.alpha[i] = 1;
            }
            built->boundsLeft = std::min( built->boundsLeft, image.left );
            built->boundsTop = std::min( built->boundsTop, image.top );
            built->boundsRight = std::max( built->boundsRight, image.left + image.width );
            built->boundsBottom = std::max( built->boundsBottom, image.top + image.height );
            built->images.push_back( std::move( image ) );
        }
        for ( const int32_t index : order ) {
            built->frameImages.push_back( index >= 0 && index < static_cast<int32_t>( built->images.size() ) ? index : -1 );
            built->shadowImages.push_back( -1 );
        }
        return built.get();
    }

    std::string creatureKeyword( const int32_t creatureId )
    {
        const auto found = creatureNames().find( creatureId );
        return found != creatureNames().end() ? found->second : std::string();
    }


    std::string shipResource( const int32_t alignment )
    {
        static constexpr std::array<const char *, 6> factions{ "life", "order", "death", "chaos", "nature", "might" };
        return std::string( "adv_actor.ships." ) + ( alignment >= 0 && alignment < 6 ? factions[static_cast<size_t>( alignment )] : "generic" ) + ".h4d";
    }

    std::string portraitKeyword( const int32_t portrait )
    {
        const std::vector<const char *> & table = portraitKeywords();
        return portrait >= 0 && static_cast<size_t>( portrait ) < table.size() ? table[static_cast<size_t>( portrait )] : std::string();
    }

    std::string heroResource( const int32_t mainClass, const int32_t gender, const int32_t portrait )
    {
        // heroes4.exe reads the custom model while loading table.heroes.h4d (FUN_006675E0) and it
        // replaces the class art for that hero - the expansion archives ship an adv_actor for
        // exactly the ten models the table names, and no other code builds these names.
        const std::string keyword = lowered( portraitKeyword( portrait ) );
        if ( !keyword.empty() ) {
            const auto custom = heroCustomModels().find( keyword );
            if ( custom != heroCustomModels().end() ) {
                const std::string resource = "adv_actor.hero." + custom->second + ".h4d";
                if ( !Assets::getRawResource( resource ).empty() )
                    return resource;
            }
        }

        // H4Constants.H4HeroClass: each class carries an alignment and whether it is the might or
        // the magic class of that alignment, and the art is named after exactly those three
        // things. All 22 combinations exist in the archive (there is no might_magic - Barbarian is
        // the only MIGHT-alignment class and it is the might one).
        static const std::map<int32_t, std::pair<const char *, const char *>> classes = {
            { 0, { "life", "might" } }, // Knight
            { 1, { "life", "magic" } }, // Priest
            { 2, { "order", "might" } }, // Lord
            { 3, { "order", "magic" } }, // Mage
            { 4, { "death", "might" } }, // Death Knight
            { 5, { "death", "magic" } }, // Necromancer
            { 6, { "chaos", "might" } }, // Thief
            { 7, { "chaos", "magic" } }, // Sorcerer
            { 8, { "nature", "might" } }, // Archer
            { 9, { "nature", "magic" } }, // Druid
            { 10, { "might", "might" } }, // Barbarian
        };
        const auto found = classes.find( mainClass );
        if ( found == classes.end() )
            return {};
        // H4HeroGender: 0 female, 1 male.
        const char * genderName = gender == 1 ? "male" : "female";
        const std::string resource
            = std::string( "adv_actor.hero." ) + found->second.first + "_" + found->second.second + "_" + genderName + ".h4d";
        return Assets::getRawResource( resource ).empty() ? std::string() : resource;
    }

    std::string heroCombatResource( const int32_t mainClass, const int32_t gender, const int32_t portrait, const bool archer )
    {
        // FUN_0072DE50: the hero's custom model (archer or fighter column) when it has one.
        const std::string keyword = lowered( portraitKeyword( portrait ) );
        if ( !keyword.empty() ) {
            const auto & customs = heroCustomModels( archer ? 7 : 6 );
            const auto custom = customs.find( keyword );
            if ( custom != customs.end() ) {
                const std::string resource = "combat_actor.hero." + custom->second + ".h4d";
                if ( !Assets::getRawResource( resource ).empty() )
                    return resource;
            }
        }
        // FUN_005D8AF0 / FUN_007381A0: "hero." + alignment + "_" + fighter / archer / mage + "_" + sex - a
        // magic class (not of might) is a mage, else an archer with Archery, else a fighter.
        static constexpr std::array<const char *, 6> alignments{ "life", "order", "death", "chaos", "nature", "might" };
        if ( mainClass < 0 || mainClass > 10 )
            return {};
        const int32_t alignment = mainClass / 2;
        const bool magic = mainClass % 2 == 1 && alignment != 5;
        const std::string resource = std::string( "combat_actor.hero." ) + alignments[static_cast<size_t>( alignment )] + "_"
                                     + ( magic ? "mage" : archer ? "archer" : "fighter" ) + "_" + ( gender == 1 ? "male" : "female" ) + ".h4d";
        return Assets::getRawResource( resource ).empty() ? std::string() : resource;
    }

    int32_t creatureLevel( const int32_t creatureId )
    {
        const auto found = creatureStats().find( creatureId );
        return found == creatureStats().end() ? 0 : found->second.first;
    }

    int32_t creatureStrength( const int32_t creatureId )
    {
        const auto found = creatureStats().find( creatureId );
        return found == creatureStats().end() ? 0 : found->second.second;
    }

    int32_t leaderCreature( const std::vector<std::pair<uint16_t, uint16_t>> & creatures, const std::vector<uint8_t> & slots )
    {
        std::vector<size_t> order( creatures.size() );
        for ( size_t i = 0; i < order.size(); ++i )
            order[i] = i;
        if ( slots.size() == creatures.size() )
            std::stable_sort( order.begin(), order.end(), [&slots]( const size_t a, const size_t b ) { return slots[a] < slots[b]; } );
        int32_t leader = -1;
        int32_t best = -1;
        for ( const size_t i : order ) {
            if ( creatures[i].second == 0 )
                continue;
            const int32_t value = creatureStrength( creatures[i].first );
            if ( value > best ) {
                best = value;
                leader = creatures[i].first;
            }
        }
        return leader;
    }

    int32_t creatureAlignment( const int32_t creatureId )
    {
        // table.creatures.h4d's Alignment column, in id order (0 life, 1 order, 2 might, 3 nature,
        // 4 chaos, 5 death).
        static constexpr std::array<int8_t, creatureIdCount> alignments = {
            3, 0, 0, 4, 2, 4, 4, 5, 2, 5, 0, 0, 0, 2, 5, 5, 1, 1, 3, 4, 3, 3, 3, 5, 1, 5, 2, 1, 3, 1, 2, 4, 5, 5, 3, 1, 3,
            4, 2, 4, 0, 5, 1, 4, 2, 2, 4, 0, 3, 0, 4, 3, 2, 5, 0, 3, 2, 1, 4, 4, 3, 5, 3, 3, 3, 5, 3, 4, 1, 3, 5, 0, 2, 4,
        };
        return creatureId >= 0 && creatureId < creatureIdCount ? alignments[static_cast<size_t>( creatureId )] : -1;
    }

    int32_t creatureExpansion( const int32_t creatureId )
    {
        if ( creatureId >= 67 && creatureId <= 70 )
            return 1; // goblin knight, evil sorceress, gargantuan, dark champion
        if ( creatureId >= 71 && creatureId <= 73 )
            return 2; // catapult, frenzied gnasher, mega dragon
        return 0;
    }

    bool isWaterCreature( const int32_t creatureId )
    {
        return creatureId == 38 || creatureId == 50 || creatureId == 52;
    }

    std::string creatureResource( const int32_t creatureId )
    {
        const std::string keyword = creatureKeyword( creatureId );
        if ( keyword.empty() )
            return {};
        const std::string resource = "adv_actor." + actorNameFixup( keyword ) + ".h4d";
        return Assets::getRawResource( resource ).empty() ? std::string() : resource;
    }

    std::string creatureCombatResource( const int32_t creatureId )
    {
        const std::string keyword = creatureKeyword( creatureId );
        if ( keyword.empty() )
            return {};
        // The archive's own spelling first: the cerberus's combat figure is "combat_actor.cerberus"
        // (only its adventure figure is "adv_actor.cerebus"), so the alias is only a fallback.
        for ( const std::string & name : { keyword, actorNameFixup( keyword ) } ) {
            const std::string resource = "combat_actor." + name + ".h4d";
            if ( !Assets::getRawResource( resource ).empty() )
                return resource;
        }
        return {};
    }
}
