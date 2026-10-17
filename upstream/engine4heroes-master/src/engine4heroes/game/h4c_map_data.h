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
#include <filesystem>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

// Parses the full body of a .h4c scenario file (terrain + placed objects/heroes),
// picking up conceptually where game_mainmenu.cpp's readScenarioInfo() leaves off
// (that function only reads the browser-list header). Sections of the format not
// needed for rendering terrain and moving a hero around (map-wide scripted events,
// oracles, artifact/skill/spell restrictions, AI hints) are only skip-parsed far
// enough to keep the read position correct, not interpreted.
//
// Throws std::runtime_error with a descriptive message if the file cannot be read,
// or if it uses a format feature this parser does not yet support (an unrecognized
// placed-object type, or a non-trivial map-wide/per-object script) - by design,
// rather than silently guessing and corrupting the rest of the parse.
namespace H4Map
{
    // One map script command or expression (MAP_SCRIPTING.md 3 / 4), as the map stores it: its name
    // ("seq", "give_artifact", "has_artifact", ">=", ...), the target byte of a target script (-1 for
    // none; H4TargetHero / Army / Player / Artifact in the editor reference), its numbers and texts in
    // file order, its artifacts (code, spell; 0xFFFF without one) and its sub-commands or
    // sub-expressions in file order (an "if"'s condition, then, else; a "combat"'s victorious, defeated).
    struct ScriptNode
    {
        std::string name;
        int32_t target{ -1 };
        std::vector<int64_t> values;
        std::vector<std::string> texts;
        std::vector<std::pair<uint16_t, uint16_t>> artifacts;
        std::vector<ScriptNode> children;
    };

    // A seer's hut, quest gate or quest guard's quest (H4Quest; heroes4.exe t_quest_site, ADVENTURE_MAP.md 56g):
    // its texts, the script run on every visit, the requirement tested against the visitor and, for the
    // hut and the guard, the completion text and reward script (and the hut's text once it is done).
    struct Quest
    {
        std::string siteName;
        std::string log;
        std::string proposal;
        std::string progress;
        std::string completion;
        std::string empty;
        ScriptNode triggered;
        ScriptNode requirement;
        ScriptNode reward;
        // In play: per player (bit), visited (+0x94) and completed (+0x80).
        uint8_t visited{ 0 };
        uint8_t completed{ 0 };
    };

    // One of the map's own events (MAP_SCRIPTING.md 2 / 7d; heroes4.exe t_global_timed / triggerable / continuous / placed
    // event): its name, script, effects text and material deltas (gold .. gems, signed; a continuous event has neither), the
    // first day and interval of a timed one, and who a timed or placed one runs for - a player mask (bit per colour, the file's
    // "run for player" byte) and whether humans / computers (the "human or AI" byte, bits 0 / 1). `removed` is set in play once
    // a script ran rem_event (the original swaps in a blank event): it never runs again.
    struct MapEvent
    {
        std::string name;
        ScriptNode script;
        std::string text;
        std::array<int32_t, 7> materials{};
        int32_t firstDay{ 1 };
        int32_t interval{ 0 };
        uint8_t players{ 0x3F };
        bool forHumans{ true };
        bool forComputers{ true };
        bool removed{ false };
        // An object's triggerable / continuous event: the file's "run for owner" byte (M5c: really its player mask, copied into
        // `players`) and (continuous) "only run for owner" - it runs only while its object's owner is the player in turn.
        uint8_t runForOwner{ 1 };
        uint8_t onlyForOwner{ 0 };
    };

    // The events an object carries (H4ObjectEventParser, MAP_SCRIPTING.md 2 / 7h): its standard events in file order - an army's
    // or hero's Encountered, Defeated, Victorious; a town's, garrison's or mine's Attacked, Captured, Victorious, Entered (their
    // `players` mask has 7 bits, bit 6 the neutral owner) - then its own timed, triggerable and continuous events.
    struct ObjectEvents
    {
        std::vector<MapEvent> standard;
        std::vector<MapEvent> timed;
        std::vector<MapEvent> triggerable;
        std::vector<MapEvent> continuous;
    };

    // A single terrain-blend record attached to a tile, as stored in the .h4c file. The exact
    // semantics of these fields (how they select one of a terrain resource's 100 frames) are
    // under active investigation - see open-engine/local/h4-modding-reference/README.md.
    struct Boundary
    {
        uint16_t code{};
        uint8_t direction{};
        uint8_t unk1{};
        uint8_t variation{};
    };

    // A road-blend record, stored after the terrain ones: `code` is the neighbouring road type
    // (0 = none, 1 = gravel "stone road", 2 = dirt, 3 = cobblestone), the other two fields as the
    // community editor names them. See ADVENTURE_MAP.md section 38 for their meaning.
    struct RoadBoundary
    {
        uint8_t code{};
        uint16_t unk1{};
        uint8_t unk2{};
    };

    // One diamond-grid terrain cell. Elevation lives on the vertices, not here - see VertexGrid.
    struct Tile
    {
        int16_t terrainCode{};
        int16_t stoneCode{}; // 1 == "void" terrain (always impassable, no sprite)
        uint8_t roadCode{};
        uint16_t terrainVariation{};
        uint16_t terrainShape{};
        bool exists{}; // false for (row, col) pairs outside the diamond (never visited by
                       // diamondOrder() - the map's bounding coordinate space is a square, but
                       // only roughly half of it is real tiles, per the 45-degree-rotated layout)
        std::vector<Boundary> boundaries; // terrain-blend records, empty for most tiles
        std::vector<RoadBoundary> roadBoundaries; // road-blend records
    };

    // heroes4.exe keeps a tile's rock state in tile-word bits 8-9 (flavour: 1 = cave, 2 = stone -
    // "rock.cave.terrain" / "rock.Stone.terrain") and bit 10; the file's stoneCode supplies them as
    // (stoneCode & 3) and (stoneCode >> 8) & 1. A tile is solid rock - painted black, nothing else
    // drawn, impassable - when it has a flavour and bit 10 is clear (FUN_0078A0B0). Verified on all
    // 11,704 tiles of a live capture (ADVENTURE_MAP.md 38b). Bit-10 tiles (257/258)
    // are ordinary terrain.
    inline bool isStoneTile( const Tile & tile )
    {
        return ( tile.stoneCode & 3 ) != 0 && ( tile.stoneCode & 0x100 ) == 0;
    }

    // One entry of the header's player list (H4PlayerInfoParser): five bytes per player, of which
    // the alignment mask is what decides a random hero's class (SKILLS.md 6).
    struct PlayerInfo
    {
        uint8_t color{}; // H4Player colour id
        uint8_t canBeHuman{};
        uint8_t hasCustomAlignments{};
        uint8_t unknown{};
        // Bit per alignment the player may choose, 63 = all six, in heroes4.exe's own order:
        // 0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might - NOT the Alignment enum's order;
        // convert with alignmentOfMaskBit(). Confirmed: every fixed-alignment player of the bundled
        // maps owns that bit's town (UI.md 2a).
        uint8_t alignmentMask{ 63 };
    };

    // The six alignments, in this engine's own order (town names, hero classes, spell schools).
    // PlayerInfo::alignmentMask uses a different bit order - see alignmentOfMaskBit().
    enum Alignment : int32_t
    {
        ALIGNMENT_LIFE = 0,
        ALIGNMENT_ORDER,
        ALIGNMENT_MIGHT,
        ALIGNMENT_NATURE,
        ALIGNMENT_CHAOS,
        ALIGNMENT_DEATH,
        ALIGNMENT_COUNT
    };

    // An alignmentMask bit (life, order, death, chaos, nature, might) as an Alignment.
    inline Alignment alignmentOfMaskBit( const int32_t bit )
    {
        constexpr Alignment byBit[ALIGNMENT_COUNT]
            = { ALIGNMENT_LIFE, ALIGNMENT_ORDER, ALIGNMENT_DEATH, ALIGNMENT_CHAOS, ALIGNMENT_NATURE, ALIGNMENT_MIGHT };
        return bit >= 0 && bit < ALIGNMENT_COUNT ? byBit[bit] : ALIGNMENT_LIFE;
    }

    // heroes4.exe's seven materials, in its own order (the "gold".."gems" strings, the player's
    // material array at +0xC8, the starting-resource table): gold first.
    enum Material : int32_t
    {
        MATERIAL_GOLD = 0,
        MATERIAL_WOOD,
        MATERIAL_ORE,
        MATERIAL_CRYSTAL,
        MATERIAL_SULFUR,
        MATERIAL_MERCURY,
        MATERIAL_GEMS,
        MATERIAL_COUNT
    };

    // A placed hero's start state, as much as this slice needs of it.
    struct Hero
    {
        int32_t row{};
        int32_t col{};
        int32_t level{}; // 0 = surface, 1 = underground
        uint8_t player{}; // H4Player colour id: 0-based (0 red .. 5 teal), 6 = neutral
        // H4HeroClass: which adventure actor and portrait the hero uses. 255 in the file means the
        // map left it random and the game decides at start; parseFullMap resolves it, and
        // `randomClass` records that it did (SKILLS.md 6).
        uint8_t mainClass{};
        uint8_t gender{};
        bool randomClass{ false };
        bool randomGender{ false };
        uint16_t portrait{};
        std::string name;
        // M5: the hero record's own events (Encountered, Defeated, Victorious, ...), and those of the army object it was placed in
        // (H4ArmyObject's; the army it leads uses these - its ArmyStack copy is not run).
        ObjectEvents events;
        ObjectEvents armyEvents;
        // H4HeroParser's level and the editor's stat bonuses (bytes after the gender).
        uint8_t startLevel{ 0 };
        uint8_t attackBonus{ 0 };
        uint8_t defenseBonus{ 0 };
        uint8_t speedBonus{ 0 };
        uint8_t spellPointsBonus{ 0 };
        // The editor's custom skills (H4HeroParser "has custom skills" + 36 bytes, one per skill id),
        // empty when the map leaves the class's own.
        std::vector<uint8_t> customSkills;
        // H4HeroParser's "start spells" byte and the 24-byte spell mask after it (bit i = spell id i).
        uint8_t startSpellsFlag{ 0 };
        std::array<uint8_t, 24> spellMask{};
        // H1: the class it has at game start (0-47, t_hero +0x638): its base class, or the combined class its skills fit (settleHeroClassAndLevel);
        // -1 until then. `mainClass` stays the base class (the figure and the portrait).
        int32_t heroClass{ -1 };
        // K1: the level of its last level-up that offered the Combat skill (t_hero +0x69C, 0 at game start), carried into its HeroState.
        int32_t combatOfferLevel{ 0 };
        // I1: the editor's artifacts (H4ArtifactSet): the 14 worn slots in heroes4.exe's slot order and the backpack, as
        // (artifact code, spell; 0xFFFF without one) - (0xFFFF, 0xFFFF) for an empty slot. Given to the hero at game start.
        std::array<std::pair<uint16_t, uint16_t>, 14> equippedArtifacts{ []() {
            std::array<std::pair<uint16_t, uint16_t>, 14> none;
            none.fill( std::pair<uint16_t, uint16_t>{ uint16_t{ 0xFFFF }, uint16_t{ 0xFFFF } } );
            return none;
        }() };
        std::vector<std::pair<uint16_t, uint16_t>> backpackArtifacts;
        // Who the hero is): its table.heroes keyword, settled once at game start (the adventure
        // screen's resolveHeroKeywords) so a random hero stays the same hero wherever it goes.
        // Empty until then.
        std::string keyword;
    };

    // A placed army stack: a wandering monster group, or the escort of a hero. Slots keep the
    // order they have in the file; an empty slot is simply absent.
    struct ArmyStack
    {
        int32_t row{};
        int32_t col{};
        int32_t level{};
        uint8_t player{}; // 6 = neutral (wandering monsters)
        bool hasHero{ false }; // a hero travels with this army, so it draws as the hero
        std::vector<std::pair<uint16_t, uint16_t>> creatures; // (creature id, amount)
        // Each stack's combat slot (0-6), in the order of `creatures`, and the hero's (-1 without
        // one): H4CombatSlotParser's seven slots keep their places.
        std::vector<uint8_t> slots;
        int8_t heroSlot{ -1 };
        // H4ArmyObject's "give starting troops" byte: at game start the army gets a week's growth
        // of its player's two level-1 creatures (resolveRandomObjects, SKILLS.md 6h).
        bool giveStartingTroops{ false };
        // M5: the army object's own events (Encountered, Defeated, Victorious, ...).
        ObjectEvents events;
        // I10 (ARTIFACTS.md 8): the artifacts its stacks carry - what it took from a player it beat (FUN_007FB560 hands them to the first
        // stack with a backpack), the spoils of the one that beats it.
        std::vector<std::string> artifacts;
        // G7 (docs/GUARD_PLAN.md, ADVENTURE_MAP.md 64i): the map's patrol settings as the file has them - type (-1 none) and radius.
        int16_t patrolType{ -1 };
        uint8_t patrolRadius{ 0 };
    };

    // A placed ship: an H4ArmyObject whose "ship alignment" byte is not -1 (ADVENTURE_MAP.md 58).
    // The alignment picks the art, adv_actor.ships.<faction>. A ship holds no army of its own on
    // the map; a hero saved on it is in `heroes` as usual and `heroOnBoard` says so.
    struct Ship
    {
        int32_t row{};
        int32_t col{};
        int32_t level{};
        uint8_t player{}; // 6 = nobody's
        int8_t alignment{ -1 }; // 0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might, 6 generic (a bought ship, hero class unknown)
        bool heroOnBoard{ false }; // crewed: a hero or creatures on board (an army stands on its tile); false = empty, free to board
    };

    // A creature stack's luck or morale gained from a map object "until the next battle" (heroes4.exe
    // t_creature_stack +0x54: 20-byte records of kind, amount and the object's type key; ADVENTURE_MAP.md 52).
    struct StackBonus
    {
        int32_t kind{}; // 0 luck, 1 morale
        int32_t amount{};
        std::string source; // the object's type: "faerie_ring", "fountain.fountain_of_youth", "temple.life"
    };

    // A placed non-army object (decoration, building, wall piece, ...), as saved in the map. Rock
    // walls are ordinary objects of this kind - "internal.Walls.cavern.NNx" / "...stone.NNx",
    // one per wall tile (ADVENTURE_MAP.md 39e). row/col use the same convention as
    // Hero (TileGrid indices).
    struct PlacedObject
    {
        std::string name;
        std::string majorType; // lower-cased
        std::string minorType; // lower-cased
        int32_t row{};
        int32_t col{};
        int32_t level{};
        // H4Player colour id for the object types that have one (towns, mines, garrisons, windmills
        // and the other weekly generators, lighthouses, shipyards, creature dwellings). The ids are
        // 0-based - 0 red, 1 blue, 2 green, 3 orange, 4 purple, 5 teal - and 6 is neutral/unowned,
        // which every other object keeps. Changes in play when an object is claimed.
        uint8_t owner{ 6 };
        // A sign's or ocean bottle's text (H4MessageObject), or another message object's custom text.
        std::string message;
        // A seer's hut's, quest gate's or quest guard's quest (empty for every other object).
        std::optional<Quest> quest;
        // M5: the object's events (a random monster's, town's, garrison's, mine's, dwelling's ...; empty for the others).
        ObjectEvents events;
        // A mine's, garrison's or abandoned mine's custom guards (H4GarrisonObject), as (creature id,
        // count). Empty when the map sets none.
        std::vector<std::pair<uint16_t, uint16_t>> guards;
        // A creature bank's guards (heroes4.exe t_creature_bank, table.creature_banks; ADVENTURE_MAP.md 62):
        // per table stack the creature id, its count and the growth carried in 256ths of a creature
        // (+0xA4 pairs). Set up once by Game::Town::initializeCreatureBanks.
        struct BankStack
        {
            int32_t creature{ -1 };
            int32_t count{ 0 };
            int32_t growth{ 0 };
        };
        std::vector<BankStack> bankStacks;
        bool bankReady{ false };
        // C17b (ADVENTURE_MAP.md 62a): the bank's guard value (+0xD0: the table's initial value, then 3 x the experience value of every creature grown
        // since - never lowered, not even by looting) and the days it waits after being looted (+0xCC); its treasure is `contents` /
        // `contentArtifacts` (+0xB0..+0xC8, +0x94).
        int32_t bankValue{ 0 };
        int32_t bankWait{ 0 };
        // A town's garrison has a hero in it (H4CastleInfo's custom garrison); its creatures are in
        // `guards`. Either one means taking the town is a fight (ADVENTURE_MAP.md 48).
        bool garrisonHero{ false };
        // That garrison hero is a random one (no roster portrait): heroes4.exe sets such a hero up in two phases, so an unowned
        // town's garrison is scaled by the difficulty twice (scaleNeutralStacks, AI.md 4a).
        bool garrisonHeroRandom{ false };
        // A windmill's or weekly generator's days until it restocks (their +0x6C,
        // ADVENTURE_MAP.md 44): 0 means the stock in material / materialAmount waits to be taken.
        int32_t stockDays{ 0 };
        // A tavern (t_adv_tavern, ADVENTURE_MAP.md 56c): a hero was hired here (+0x48), and its day
        // counter (+0x4C), which counts every day and restocks the tavern once it is past 6.
        bool tavernHired{ false };
        int32_t tavernDays{ 0 };
        // A Sanctuary or Sea Sanctuary (t_sanctuary / t_sea_sanctuary, ADVENTURE_MAP.md 56d): the army
        // sheltered inside - a hero (shelterHero, a MapData::heroes index) or an army without one
        // (shelterArmy, a MapData::armies index), -1 when empty; the army is off the map (level -1)
        // meanwhile. shelterRow/Col/Level: the tile it came from, where it comes out again. The
        // players who paid for today's stay (the bytes at +0x9C, one bit per player here).
        int32_t shelterHero{ -1 };
        int32_t shelterArmy{ -1 };
        int32_t shelterRow{ 0 };
        int32_t shelterCol{ 0 };
        int32_t shelterLevel{ 0 };
        uint8_t sanctuaryPaid{ 0 };
        bool sheltering() const
        {
            return shelterHero >= 0 || shelterArmy >= 0;
        }
        // A creature dwelling (heroes4.exe t_creature_dwelling): its creatures ready in 1/14ths of a
        // creature (+0xAC; -1 until set, Game::Town::initializeDwellings) - hired 14 a creature, grown by
        // the creature's weekly growth each day it is owned (FUN_0043CDB0).
        int32_t dwellingPopulation{ -1 };
        // A town's own name from the map (H4CastleInfo); empty when the map leaves it to the game.
        // Game::assignTownNames also names portals, portal exits and ferries here (their picker's names).
        std::string townName;
        // A town's buildings (H4CastleInfo, heroes4.exe FUN_00417C10; TOWN_SCREEN.md 4a): bit N is
        // t_town_building N. With custom buildings the map gives the built and the allowed mask;
        // without, only whether the fort stands (everything allowed). Game::Town::initializeTowns
        // adds the starting buildings once (townReady), and play changes them from there on.
        bool townCustomBuildings{ false };
        uint64_t townBuilt{ 0 };
        uint64_t townAllowed{ ~uint64_t{ 0 } };
        bool townReady{ false };
        // In play: a building was bought here today (one a day), and each dwelling's creatures
        // ready to recruit in 1/700ths of a creature (t_town +0x120 / +0x130, TOWN_SCREEN.md 4e).
        bool townBuiltToday{ false };
        // The days until its tavern sells another hero (t_town +0x18C): 7 after a hire, one less
        // each day (FUN_00899D50); a hero can be bought at 0.
        int32_t townTavernDays{ 0 };
        // The days until its Mana Vortex works again (t_town +0x12C, a byte): 7 after a hero used it
        // (FUN_0089E1A0), one less each day (FUN_00899D50).
        int32_t townVortexDays{ 0 };
        // The creature portal (t_town +0x150 / +0x154): its points - 350 when built, 100 more a day,
        // one creature costing its experience value - and the creature it summons (66 waspwort when
        // built; the player picks another in its dialog).
        int32_t townPortalPoints{ 0 };
        int32_t townPortalCreature{ 66 };
        // The treasury's last payout in 1/256ths of a gold (t_town +0x128): its click shows >> 8.
        int32_t townTreasuryPayout{ 0 };
        // The four courses of its Seminary / University (t_town +0x17C, FUN_0089B8F0), skill ids; empty
        // until rolled.
        std::vector<int32_t> townCourses;
        // The mage guild (H4Castle, TOWN_SCREEN.md 1): the spells it must offer and may offer, 24-byte masks
        // (bit i = spell id i). A random town has none: nothing must, anything may.
        std::vector<uint8_t> townSpellsMust;
        std::vector<uint8_t> townSpellsMay;
        // The guild's spells (t_town +0x170), spell ids in the order rolled at game start
        // (Game::Town::rollGuildSpells, FUN_0089B010) - every level, its own school and the neighbours a
        // library would add; which show depends on the guild and libraries built (Game::Town::guildSpells).
        std::vector<int32_t> townGuildSpells;
        bool townGuildRolled{ false };
        std::array<int32_t, 8> townPopulation{};
        // The town's garrison (t_town +0x54, TOWN_SCREEN.md 4h): seven (creature id, count) slots,
        // id -1 when empty. Filled from `guards` at set-up; recruits land here. A slot whose id is
        // TOWN_GARRISON_HERO holds a garrisoned hero, its count the hero's MapData::heroes index;
        // any number of heroes fit. A hero is off the map (level -1) while it is in there.
        std::array<std::pair<int32_t, int32_t>, 7> townGarrison{ { { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 } } };
        static constexpr int32_t TOWN_GARRISON_HERO = -2;
        // C17e (COMBAT.md 32): the heroes held in its prison (MapData::heroes indices) - beaten in battle by its owner (FUN_007FDE50 -> FUN_0089DEB0).
        std::vector<int32_t> townPrisoners;
        // Each garrison creature stack's pack: artifacts it bought in the town's equipment shop.
        std::array<std::vector<std::string>, 7> townGarrisonArtifacts{};
        // Each garrison creature stack's bonuses and spell effects until its next battle (TownArmySlot's).
        std::array<std::vector<StackBonus>, 7> townGarrisonBonuses{};
        std::array<std::vector<int32_t>, 7> townGarrisonSpellEffects{};

        // H4LinkageObject, carried by the random placeholders: what the roll is tied to. Either
        // "player" with `linkPlayer` set, "town" with `linkTown` naming another town, or empty.
        std::string linkType;
        uint8_t linkPlayer{ 6 };
        std::string linkTown;

        // H4RandomCreature's two limits: the stack the roll produces must be worth between these,
        // in the game's own "strength" units (SKILLS.md 6c). Both 0 means "no limit given".
        uint32_t minStrength{ 0 };
        uint32_t maxStrength{ 0 };
        // G7: H4RandomCreature's patrol settings (type -1 none, radius), handed to the army it becomes.
        int16_t patrolType{ -1 };
        uint8_t patrolRadius{ 0 };

        // H4MagicShrine's allowed-spell mask: bit i (LSB first) is spell id i. All 0xFF - the
        // editor's default - means any spell (SKILLS.md 6e). Empty unless the object is a shrine.
        std::vector<uint8_t> spellMask;

        // A school's skills mask (H4SkillEnhancer: 11 bytes, bit i = skill id i; ADVENTURE_MAP.md 54) or a
        // random altar's allowable trees (H4RandomAltar, 2 bytes, bit i = primary skill i). 0: none read.
        uint64_t skillMask{ 0 };
        // The skills a school offers, rolled on its first visit (heroes4.exe rolls them at game start,
        // vtable +0x70); empty until then.
        std::vector<int32_t> offeredSkills;
        // K3b (ADVENTURE_MAP.md 63): the players who know what this object holds (a bit per player) - set by a visit, or by a right-click
        // when a hero of the player with Basic Scouting can see it (heroes4.exe keeps a byte per player in each such object).
        uint8_t knownBy{ 0 };
        // The spell a shrine teaches (a spell id), rolled on its first visit; -1 until then.
        int32_t taughtSpell{ -1 };
        // A prison's hero (H4Prison: an H4HeroParser record); freed by the first visit.
        std::optional<Hero> prisoner;

        // A material pile's material (MATERIAL_GOLD..MATERIAL_GEMS) and the amount it gives, rolled
        // at game start as heroes4.exe's t_material_pile does (SKILLS.md 6d); -1 / 0 otherwise.
        int8_t material{ -1 };
        int32_t materialAmount{ 0 };
        // What a campfire holds (gold and one other material, FUN_005AEB50) or a treasure chest (gold,
        // FUN_00475740), rolled at game start; all 0 for anything else.
        std::array<int32_t, MATERIAL_COUNT> contents{};
        // The artifacts a treasure object holds, as "artifacts.<kind>.<Name>" names, rolled at game start
        // (SKILLS.md 6d): a treasure or sea chest's instead of gold, a backpack's, a skeleton's or a
        // mage's chest's one artifact, a medicine wagon's 2-3 potions. Empty otherwise.
        std::vector<std::string> contentArtifacts;

        // Set by resolveRandomObjects() on a random placeholder it has turned into a real object:
        // `name`/`majorType`/`minorType` then describe the rolled object, not the placeholder.
        bool resolvedFromRandom{ false };
    };

    // A dense [row][col] grid, one per map level, sized (dimension+2) on a side so every
    // diamondOrder() (row, col) pair (which runs 1..dimension, roughly) can be indexed directly
    // with no offset math at each call site. Cells outside the diamond have Tile::exists == false.
    class TileGrid
    {
    public:
        explicit TileGrid( const int32_t size = 0 ) : _size( size ), _tiles( static_cast<size_t>( size ) * size ) {}

        const Tile & at( const int32_t row, const int32_t col ) const
        {
            static const Tile empty{};
            if ( row < 0 || row >= _size || col < 0 || col >= _size )
                return empty;
            return _tiles[static_cast<size_t>( row ) * _size + col];
        }

        Tile & at( const int32_t row, const int32_t col )
        {
            return _tiles[static_cast<size_t>( row ) * _size + col];
        }

        int32_t size() const
        {
            return _size;
        }

    private:
        int32_t _size{};
        std::vector<Tile> _tiles;
    };

    // One map level's terrain vertices, in the game's own zero-based coordinates: vertex (x, y) is
    // the TOP corner of zero-based tile (x, y), which is TileGrid's (row, col) minus one. Tile
    // (x, y) therefore has corners v0 = (x+1, y) left, v1 = (x, y) top, v2 = (x, y+1) right and
    // v3 = (x+1, y+1) bottom - the order heroes4.exe's rasteriser takes them in.
    //
    // Heights come straight from the file (one byte per vertex, used as a pixel offset with no
    // scaling); lights are derived from them at load exactly as the game does (FUN_00405BB0 /
    // FUN_00406890), 0x8000 meaning unchanged brightness. Both were validated against a read-only
    // capture of a running heroes4.exe - see ADVENTURE_MAP.md sections 32-33.
    class VertexGrid
    {
    public:
        explicit VertexGrid( const int32_t size = 0 )
            : _size( size )
            , _height( static_cast<size_t>( size ) * size, -1 )
            , _light( static_cast<size_t>( size ) * size, 0x8000 )
        {}

        bool exists( const int32_t x, const int32_t y ) const
        {
            return inside( x, y ) && _height[index( x, y )] >= 0;
        }

        // 0 for vertices outside the lattice, so a tile on the map edge still gets a defined shape.
        int32_t height( const int32_t x, const int32_t y ) const
        {
            return exists( x, y ) ? _height[index( x, y )] : 0;
        }

        int32_t light( const int32_t x, const int32_t y ) const
        {
            return exists( x, y ) ? _light[index( x, y )] : 0x8000;
        }

        void set( const int32_t x, const int32_t y, const int32_t height, const int32_t light )
        {
            if ( !inside( x, y ) )
                return;
            _height[index( x, y )] = height;
            _light[index( x, y )] = light;
        }

        int32_t size() const
        {
            return _size;
        }

    private:
        bool inside( const int32_t x, const int32_t y ) const
        {
            return x >= 0 && x < _size && y >= 0 && y < _size;
        }

        size_t index( const int32_t x, const int32_t y ) const
        {
            return static_cast<size_t>( x ) * _size + y;
        }

        int32_t _size{};
        std::vector<int32_t> _height;
        std::vector<int32_t> _light;
    };

    // What the new-game setup screen decides that changes how a map starts (UI.md 2a).
    struct StartOptions
    {
        // The Alignment each H4Player colour picked (this enum's order, not the mask's);
        // -1 is the setup screen's "Random Alignment", which leaves the choice to the map.
        std::array<int8_t, 6> alignment{ -1, -1, -1, -1, -1, -1 };
        // 0 easy (Novice) .. 4 impossible (Champion); 1 is normal.
        int32_t difficulty{ 1 };
    };

    struct MapData
    {
        StartOptions start; // set before the random placeholders are resolved
        uint16_t dimension{}; // 76/152/228/304 = Small/Medium/Large/XL, tiles per side
        uint8_t numLevels{}; // 1 = surface only, 2 = surface + underground
        uint32_t mapSeed{}; // stored right after numLevels in the header - drives the game's own
                            // deterministic-per-map terrain-patch generation (which 6x6 atlas
                            // patch uses a terrain's base vs "_ALT" resource, etc.) - previously
                            // read and discarded as "unknown bytes" by every known parser,
                            // including this one and the community map editor - see project
                            // history for how this was identified.
        // The seed of this GAME's start-of-game rolls (random towns, heroes, monsters, artifacts,
        // resources, dwellings, shrines, army facings) - resolveRandomObjects() and the army
        // facings use it, never mapSeed, because mapSeed also fixes the terrain art and must not
        // change. A new game draws a fresh one (Game::newGameSeed), so every game rolls a different
        // world, as the original does; parseFullMap( path ) sets it to mapSeed so the diagnostics
        // stay reproducible. A save must store it to bring the same world back. SKILLS.md 6f.
        uint32_t gameSeed{};
        // The expansion the scenario was made for: the u16 after the format version (formats 28+;
        // 0 before). 0 = base game, 1 = The Gathering Storm, 2 = Winds of War - the bundled maps
        // hold exactly 0, 1 and 2. 🟡 Taken to be what heroes4.exe's random rolls compare a
        // creature's / artifact's expansion against (game +0x20C, SKILLS.md 6g): a GS map rolls no
        // Winds of War creature.
        uint16_t expansion{};
        std::vector<PlayerInfo> players; // the header's player list, in file order
        // M7: each playing colour's alignment as resolveRandomObjects settles it (the Alignment enum's order), -1 not playing.
        std::array<int8_t, 6> playerAlignment{ -1, -1, -1, -1, -1, -1 };
        std::vector<TileGrid> levels; // one grid per level, indexed [row][col]
        std::vector<VertexGrid> vertices; // one per level, zero-based game coordinates (see VertexGrid)
        std::vector<Hero> heroes;
        // The scenario's spells (the map's spell restrictions, game +0x4C): bit i = spell id i may be
        // used. Empty when the map sets none - every spell.
        std::vector<uint8_t> allowedSpells;
        // K1: the scenario's skills (H4SkillsParser: 5 bytes, bit i = skill id i may be learned; game +0x44, the bitset FUN_0072AA10 checks).
        // Empty when the map sets none - every skill.
        std::vector<uint8_t> allowedSkills;
        // The map's events, in file order (heroes4.exe map +0x9DC timed, +0xA04 triggerable, +0xA14 continuous, +0x630 placed).
        std::vector<MapEvent> timedEvents;
        std::vector<MapEvent> triggerableEvents;
        std::vector<MapEvent> continuousEvents;
        std::vector<MapEvent> placedEvents;
        std::vector<PlacedObject> objects;
        std::vector<Ship> ships;
        std::vector<ArmyStack> armies; // every placed army stack (wandering monsters and hero escorts)
        // Every placed object's (row, col, level), including heroes and decorations - used for the
        // simplified "anything placed here blocks movement" passability rule. Not used for
        // rendering (objects aren't drawn in this slice, only terrain and the hero).
        std::vector<std::tuple<int32_t, int32_t, int32_t>> occupiedTiles;
    };

    // Gives every hero the map left random (H4HeroClass / gender 255) a concrete class and gender,
    // the way the game decides them when a scenario starts. Called by parseFullMap; exposed so the
    // choice can be re-made once the setup screen lets a player pick their alignment. See
    // SKILLS.md 6 for what the original bases it on and what is still missing.
    void resolveRandomObjects( MapData & map );

    // The difficulty factor, heroes4.exe FUN_007F4520 = double[0x00990028 + 8 * difficulty]: 0.6667 / 1 / 1.5 / 2 / 3 for
    // 0 easy .. 4 impossible (AI.md 4a). Random monsters' strength, the unowned stacks at game start, the creature banks' growth.
    double difficultyFactor( int32_t difficulty );

    // A creature count at game start x the difficulty factor (t_creature vtable +0xC8, FUN_0063E240): (count x 256) x factor,
    // cut to a whole number of 256ths, at least one creature, then back to creatures (the 256ths left over are dropped here).
    uint16_t scaledStackCount( uint16_t count, int32_t difficulty );

    // What a mine, vein or weekly generator works with (ADVENTURE_MAP.md 44), from its object name:
    // its material (MATERIAL_GOLD..MATERIAL_GEMS, -1 when the name is not one of them) and the minor
    // type its texts are filed under in table.adventure object ("gold_mine", "logging_camp",
    // "imp_pit", ...).
    struct MaterialSite
    {
        int8_t material{ -1 };
        const char * textKey{ "" };
    };
    MaterialSite mineSite( const std::string & objectName );
    MaterialSite veinSite( const std::string & objectName );
    MaterialSite weeklyGeneratorSite( const std::string & objectName );
    // An abandoned mine's material by its minor type ("abandoned_sawmill" -> wood, ...; textKey the minor
    // type, whose "Name" row names it); else by the model name ("mine.Abandoned.Gold R"), else gold.
    MaterialSite abandonedMineSite( const std::string & minorType, const std::string & objectName );
    // The mine a vein becomes once paid for ("mine.Vein.Wood Pile R" -> "mine.Sawmill R").
    std::string mineOfVein( const std::string & veinName );

    // The creature (id) a creature dwelling generates: its model in heroes4.exe's dwelling list
    // (0x009740D0, "creature generators.<name>"), else its minor type ("halfling_dwelling" ->
    // halfling); -1 when neither names a creature.
    int32_t dwellingCreature( const PlacedObject & object );
    // A windmill's or weekly generator's next stock, as its daily tick re-rolls it (FUN_004787F0 /
    // FUN_008CCBE0): a windmill 4-6 crystal, sulfur, mercury or gems; a generator its material's
    // amount from 0x00997FF0, or half the time 500 gold instead of a non-gold material.
    void rollWeeklyStock( PlacedObject & object, uint32_t seed );

    // Every object name resolveRandomObjects() can produce: each artifact, each material pile and
    // each faction's town. The "--check-random-tables" diagnostic loads all of them, so a roll can
    // never land on a name the archive has no art for.
    std::vector<std::string> randomRollNames();

    // The (row, col) sequence that terrain/elevation records are stored in - a
    // staggered diamond/rhombus, not row-major order. Shared by parsing and by
    // anything that needs to map a tile index back to a map coordinate.
    std::vector<std::pair<int32_t, int32_t>> diamondOrder( int32_t mapSize );

    // For each zero-based vertex row x = 0..mapSize, the [begin, end) range of vertex columns that
    // exist, in the order the file stores elevation bytes. Vertex row x holds the bottom corners of
    // tile row x-1 and the top corners of tile row x, so its span is the union of those two tile
    // spans widened by one. Matches the file's byte counts for all four map sizes and the row
    // structure of a live heroes4.exe capture exactly (section 33).
    std::vector<std::pair<int32_t, int32_t>> vertexRowSpans( int32_t mapSize );

    // Parses the given .h4c file's full body (beyond the browser-list header) and resolves its
    // random placeholders with `gameSeed`. Without one, the map's own seed is used, so the same map
    // always resolves the same way (what the diagnostics want); a new game passes a fresh seed.
    MapData parseFullMap( const std::filesystem::path & h4cPath );
    MapData parseFullMap( const std::filesystem::path & h4cPath, uint32_t gameSeed );
    // As above, for a game started from the setup screen with that screen's choices.
    MapData parseFullMap( const std::filesystem::path & h4cPath, uint32_t gameSeed, const StartOptions & options );

    // Every artifact the maps can hold, as "artifacts.<kind>.<Name>" names.
    std::vector<std::string> artifactNames();
    // The table.artifacts keyword of heroes4.exe's artifact number `code` (as map scripts give it); nullptr
    // for a number no artifact has.
    const char * artifactKeywordForCode( int32_t code );

    // Maps a tile's terrainCode to the ImageId that renders it (see
    // open-engine/local/h4-modding-reference/all-terrain-assets/README.md for the code -> family
    // mapping this implements). Returns ImageId::NONE for an unrecognized/unsupported code (the 6
    // "magic" special terrains beyond MAGIC_PLAINS, or a genuinely invalid code).
    // For the nine base terrain families, alternateArt selects the paired trailing-.2 H4D
    // resource (the extracted *_alt folder). It has no effect for rivers and magic terrains.
    int32_t terrainImageId( int16_t terrainCode, bool alternateArt = false );

    // A random artifact of `level` (0 Item, 1 Treasure, 2 Minor, 3 Major, 4 Relic) or a potion, drawn from `seed` as the treasure
    // objects' contents are (FUN_004D9630 / FUN_004D9C30; never a Parchment or Scroll); empty when none qualifies.
    std::string randomArtifact( uint32_t seed, int32_t level, bool potion );
    // An artifact's level (as randomArtifact takes it), -1 when the table does not know it.
    int32_t artifactLevel( const std::string & artifact );
}
