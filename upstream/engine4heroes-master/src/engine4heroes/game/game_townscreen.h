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

#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "game_highscores.h"
#include "game_mainmenu.h"
#include "h4c_map_data.h"
#include "image.h"
#include "math_base.h"

// The town screen (TOWN_SCREEN.md). Stage 2 (2026-09-24, user request): the panel's named pieces
// with working button states, the town's name, and every menu the original has - the town menu
// scroll, hot keys, and each building dialog as a shell (its art, buttons that react, closing).
// Stage 3 (2026-09-26): the town's buildings are drawn and clickable, and Purchase Building works
// (Game::Town has the rules). The other dialogs are still shells.
namespace Game
{
    // The six factions, spelled the way every "layers.town.*" resource spells them.
    inline constexpr std::array<const char *, 6> townFactions{ "life", "order", "might", "nature", "chaos", "death" };

    // Every terrain a town backdrop exists for ("layers.town.<faction>.<terrain>.h4d"): the eight
    // heroes4.exe loads for each faction (FUN_008AB0D0, TOWN_SCREEN.md 5b). The archive also holds a
    // chaos "volcano" backdrop, which the game never loads, so it is left out.
    inline constexpr std::array<const char *, 8> allTownTerrains{ "grass", "dirt", "rough", "sand", "snow", "subterranean", "swamp", "volcanic" };

    // The backdrop a town standing on that adventure-map terrain type (0..18, ADVENTURE_MAP.md 43w)
    // shows, as FUN_008AB0D0 fills its table: the eight land terrains their own; water and the water
    // river sand, the lava river volcanic, the ice river snow, the magic terrains grass - except
    // cursed ground and scorched earth, which show volcanic (a deliberate improvement on the
    // original, which gives them grass; see the .cpp).
    const char * townBackdropTerrain( int32_t terrainType );

    // The terrains that faction actually has a backdrop for, in the order above.
    std::vector<std::string> townTerrains( const std::string & faction );

    // The name to show for a faction: the town's own name in the game.
    const char * townName( const std::string & faction );

    // The faction ("life", "order", ...) of a town object, from its resource name
    // ("castle.haven.fort" -> "life"); empty for outposts and unresolved random towns.
    std::string townFaction( const std::string & objectName );

    // Gives every town the map leaves unnamed a name from the game's list for its faction
    // ("table.random_names.h4d", 23 per faction), as heroes4.exe FUN_004D9EF0 does: a name is not
    // handed out twice until the faction's list is used up. Towns with a name of their own keep it.
    // The draws come from the game's LCG started from the map's game seed, so a game keeps its
    // names every time the map is opened (TOWN_SCREEN.md 1a).
    void assignTownNames( H4Map::MapData & map );

    // The town being looked at in play: its map object (buildings, creatures), the looking player's
    // materials (paid from when building) and that player's colour (0..5). Without a town the
    // screen shows a sandbox town with its starting buildings and plenty of materials (the main
    // menu's test buttons).
    // One slot of the army visiting the town (the hero standing at its gate): the hero itself, or a
    // creature stack (creature id as AdvActor::creatureKeyword) - empty when neither.
    struct TownArmySlot
    {
        bool hero{ false };
        int32_t creature{ -1 };
        int32_t count{ 0 };
        int32_t heroIndex{ -1 }; // the hero's MapData::heroes index
        std::vector<std::string> artifacts; // a creature stack's pack (bought in a town's shop)
        int32_t wounds{ 0 }; // A1: the top creature's wounds (a hero's own), carried through the army screen
        std::vector<int32_t> spellEffects; // A2: the boosts it carries until its next battle
        float landShare{ 1.0f }; // K3d: its share of the day's land movement left, kept through the town screen
        std::vector<H4Map::StackBonus> bonuses; // its luck / morale until the next battle (the hero's army slot's)
        bool empty() const
        {
            return !hero && ( creature < 0 || count <= 0 );
        }
    };
    using TownArmy = std::array<TownArmySlot, 7>;

    // A creature stack of the same kind joins `into` (heroes4.exe FUN_0063D300, ARTIFACTS.md 4g): the lower land share, the
    // counts add, its pack goes after `into`'s, and only what both stacks have stays - the bonus records `other` has identically
    // and the spell effects (a bitset at +0x84, ANDed) both carry. For the adventure army's slots and the town screen's.
    template <typename Slot>
    void mergeCreatureStack( Slot & into, const Slot & other )
    {
        into.count += other.count;
        into.landShare = std::min( into.landShare, other.landShare );
        into.artifacts.insert( into.artifacts.end(), other.artifacts.begin(), other.artifacts.end() );
        into.bonuses.erase( std::remove_if( into.bonuses.begin(), into.bonuses.end(),
                                            [&other]( const H4Map::StackBonus & bonus ) {
                                                return std::none_of( other.bonuses.begin(), other.bonuses.end(), [&bonus]( const H4Map::StackBonus & shared ) {
                                                    return shared.kind == bonus.kind && shared.amount == bonus.amount && shared.source == bonus.source;
                                                } );
                                            } ),
                            into.bonuses.end() );
        into.spellEffects.erase( std::remove_if( into.spellEffects.begin(), into.spellEffects.end(),
                                                 [&other]( const int32_t effect ) {
                                                     return std::find( other.spellEffects.begin(), other.spellEffects.end(), effect ) == other.spellEffects.end();
                                                 } ),
                                 into.spellEffects.end() );
    }

    // The split dialog's answer: `target` (empty or the same creature) is to hold `dest` of the two stacks' creatures
    // (heroes4.exe FUN_006467F0). Those that change sides become a new stack of the giving one - FUN_0063D200 (no pack, no
    // spell effects, no wounds), its land share and, by FUN_00652660, its bonuses - which FUN_0063FAA0 puts in the empty slot
    // or merges into the taking stack (mergeCreatureStack); the giver keeps the rest, emptied at none (FUN_0063FC00).
    template <typename Slot>
    void splitCreatureStack( Slot & source, Slot & target, const int32_t dest )
    {
        Slot & giver = target.empty() || dest > target.count ? source : target;
        Slot & taker = &giver == &source ? target : source;
        const int32_t moved = target.empty() ? dest : std::abs( dest - target.count );
        if ( moved <= 0 )
            return;
        Slot part{};
        part.creature = source.creature;
        part.count = moved;
        part.bonuses = giver.bonuses;
        part.landShare = giver.landShare;
        if ( taker.empty() )
            taker = part;
        else
            mergeCreatureStack( taker, part );
        giver.count -= moved;
        if ( giver.count <= 0 )
            giver = {};
    }

    // What the creature info window shows for one stack (heroes4.exe FUN_0064CC00; the adventure panel's
    // army info and the 1280 town panel's right-hand scroll): the name, a hero's class line, the four
    // statistics' texts, the morale and luck icons, and per skill holder the images drawn into it (a
    // skill and its mastery mark, or a creature ability), each at its own offset in the holder.
    struct ArmyInfoView
    {
        std::string name;
        std::string classLine;
        std::string health;
        std::string damage;
        std::string move;
        std::string mana;
        const engine4heroes::Sprite * morale{ nullptr };
        const engine4heroes::Sprite * luck{ nullptr };
        std::vector<std::vector<const engine4heroes::Sprite *>> holders;
    };

    // One row of the town screen's town list (the player's towns, as the adventure screen's list
    // shows them): the town's map object, its faction and backdrop terrain, and where it lies on
    // TownContext::townListMap (pixels of that picture; x < 0 when not known).
    struct TownListEntry
    {
        const H4Map::PlacedObject * town{ nullptr };
        std::string faction;
        std::string terrain;
        engine4heroes::Point mapMarker{ -1, -1 };
    };

    // The town music and the map's music replace each other with this crossfade, through the faded
    // stream the terrain music plays on (a plain switch would take the music off it, and the next
    // terrain change would then start with nothing to fade from).
    constexpr int townMusicCrossfadeMs = 3000;

    // A place in Create Caravan's list (TOWN_UI_PLAN.md B11a): one of the player's towns with a caravan
    // (`town`, its map object `place` - its garrison is the caravan's troops when it is the origin), or
    // one of their adventure-map dwellings (its creature (id) and how many are ready); the days a caravan
    // takes between it and the town, and its place on the town list's small map (x < 0: not on it).
    struct CaravanSource
    {
        std::string name;
        int32_t creature{ -1 };
        int32_t ready{ 0 };
        int32_t days{ 1 };
        engine4heroes::Point mapMarker{ -1, -1 };
        bool town{ false };
        H4Map::PlacedObject * place{ nullptr };
        // The route (FUN_0068DEE0 / FUN_0068E0D0, TOWN_UI_PLAN.md B11b): 0 open (`days`), 1 blocked by hostile
        // armies, 2 no known route. Only an open route sends a caravan.
        int32_t route{ 0 };
        // The place as the original's location frame shows it: the object on its ground (FUN_0044C460)
        // and the mini-map around it with its spot marked (FUN_0044BC40). Empty: not drawn.
        engine4heroes::Sprite picture;
        engine4heroes::Sprite map;
    };

    // A caravan as View Caravans lists it (TOWN_UI_PLAN.md B10d): where it comes from and goes, what it
    // carries (up to seven (creature id, count) stacks, id -1 empty), the days left (0 and not camped:
    // arrives today), whether it waits camped outside, its owner's colour (0 red .. 5 teal) and whether
    // it is the viewer's (its origin is shown only then).
    struct CaravanEntry
    {
        std::string origin;
        std::string destination;
        std::array<std::pair<int32_t, int32_t>, 7> troops{ { { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 }, { -1, 0 } } };
        int32_t daysLeft{ 0 };
        bool camped{ false };
        int32_t player{ 0 };
        bool own{ true };
    };

    // A row of the choose_lord dialog (K5, FUN_0069E290): the hero (MapData::heroes index), its name, its Nobility as the
    // mastery's skill name ("Advanced Nobility") and the town it belongs to (empty: none).
    struct GovernorCandidate
    {
        int32_t hero{ -1 };
        std::string name;
        std::string skill;
        std::string town;
    };

    struct TownContext
    {
        H4Map::PlacedObject * town{ nullptr };
        std::array<int32_t, H4Map::MATERIAL_COUNT> * materials{ nullptr };
        int32_t viewer{ -1 };
        // The army at the gate, edited in place by moving stacks between it and the garrison (heroes
        // included); null when there is no room for one. Empty when nobody stands there: what is
        // moved into it forms a new army at the gate. `visitorsOwned`: it belongs to the looking
        // player (heroes4.exe lets only the owner's heroes change rows). `visitorsMustRemain`: it is
        // the player's last army on the map, so it keeps at least one stack.
        TownArmy * visitors{ nullptr };
        bool visitorsOwned{ true };
        bool visitorsMustRemain{ false };
        // The 52 px portrait of a hero (by MapData::heroes index).
        std::function<const engine4heroes::Sprite *( int32_t heroIndex )> heroPortrait;
        // The mage guild's hero list for a spell (FUN_00764270): the heroes of the garrison, then of the
        // army at the gate, who know it - each its MapData::heroes index and its line (the spell's Mage
        // Guild Hero Text filled in). The heroes in the town learn the guild's spells first, as
        // heroes4.exe's FUN_008961A0 keeps them taught. Unset: nobody is listed.
        std::function<std::vector<std::pair<int32_t, std::string>>( int32_t spell )> spellKnowers;
        // The town list at the panel's bottom left (heroes4.exe's t_town_list with "town.list"
        // art): the player's towns, `townListCurrent` the one shown (highlighted), and the whole
        // map fitted into the list's 48x48 map window. Empty: the list shows empty frames.
        std::vector<TownListEntry> townList;
        int32_t townListCurrent{ -1 };
        engine4heroes::Sprite townListMap;
        // The second click on a selected stack opens the army screen on the town's two rows (heroes4.exe
        // FUN_008B0E90 -> FUN_00538B70): the garrison above, the army at the gate below (null: none),
        // the stack at `row` (0 garrison, 1 visitors) and `slot` selected; both rows are edited in place.
        // Empty: the click does nothing (the main menu's sandbox town).
        std::function<void( TownArmy & garrison, TownArmy * visitors, int32_t row, int32_t slot )> openArmyScreen;
        // The town list's scroll position, kept by the caller while the player goes from town to town
        // through the list (null or -1: scroll so the shown town is in view). A click on a town keeps
        // the list where it is; the screen writes the position back when it opens another town.
        int32_t * townListOffset{ nullptr };
        // Build Ship (FUN_008B8F10): whether the shipyard has free water to launch a ship on
        // (FUN_0089D790), and launching one of the town's faction there (FUN_0089DD60). Empty: no water
        // to be had (the sandbox town).
        std::function<bool()> shipSpotFree;
        std::function<void()> launchShip;
        // A hero's mastery of a skill (by MapData::heroes index and skill id; -1: does not have it).
        // Choose Governor looks for Nobility with it. Empty: no hero has any skill.
        std::function<int32_t( int32_t heroIndex, int32_t skill )> heroSkillMastery;
        // I4 (ARTIFACTS.md 6): a hero's recruiting discount, percent off the gold (FUN_007266D0: its worn artifacts' best, the Purse
        // of Pennypinching 10). A dwelling's price takes the best of the garrison's and the gate's heroes (FUN_008B50D0 asks
        // FUN_00641CC0 for both). Empty: none.
        std::function<int32_t( int32_t heroIndex )> heroRecruitDiscount;
        // K5 (SKILLS.md 12): governors. `attachGovernors` lets the heroes of the town's rows join the town by themselves
        // (FUN_006420B0 -> FUN_00732D70; the screen calls it as the rows change). `governorCandidates`: Choose Governor's list
        // (FUN_008BBC60 / FUN_0069EC20) - the rows' heroes with Nobility, best first. `appointGovernor` (FUN_0069DEE0): the
        // chosen hero joins the town, and the message that follows. `governorRingHelp`: the lord ring's help text. Empty: no
        // governors (the sandbox town).
        std::function<void( const TownArmy & garrison, const TownArmy * visitors )> attachGovernors;
        std::function<std::vector<GovernorCandidate>( const TownArmy & garrison, const TownArmy * visitors )> governorCandidates;
        std::function<std::string( int32_t heroIndex )> appointGovernor;
        std::function<std::string( int32_t heroIndex )> governorRingHelp;
        // A hero ring's right-click help (FUN_0072B5D0): its class description with its name and
        // pronouns filled in. Empty: heroes have none.
        std::function<std::string( int32_t heroIndex )> heroHelp;
        // Hire Heroes in the town's tavern (FUN_008B57A0): the hire-hero dialog with the town's
        // alignment's prices (FUN_007373E0) and the owner's gold - none when `room` is false, so
        // nothing can be bought - and, for a hero bought, the hero made and paid for. Returns its
        // MapData::heroes index (the screen puts it in the garrison), or -1. Empty: no tavern.
        std::function<int32_t( bool room )> hireHero;
        // A hero's 82 px portrait (the shops' large portrait), and handing a hero artifacts it bought
        // (by MapData::heroes index). Empty: the town's equipment shop sells nothing.
        std::function<const engine4heroes::Sprite *( int32_t heroIndex )> heroPortraitLarge;
        std::function<void( int32_t heroIndex, const std::vector<std::string> & artifacts )> giveArtifacts;
        // heroes4.exe's FUN_008961A0 after a change in the town (a building bought, a hero hired): the
        // town's visit buildings work on the heroes and armies in it (Battle Academy, Arena of Honor...;
        // TOWN_SCREEN.md "Visit buildings"). Empty: nothing.
        std::function<void()> townVisit;
        // The Seminary / University (FUN_008B87A0 / FUN_008B88B0 -> FUN_0083D7F0): the course dialog over
        // the garrison and the army at the gate (null: none), titled `title`. Empty: none.
        std::function<void( const std::string & title, bool seminary, TownArmy & garrison, TownArmy * visitors )> learnSkills;
        // The Mana Vortex once the town screen has checked the recharge, the owner and that there are
        // stacks (FUN_008B9F40): the heroes' checks, the choice dialog and the doubling. True when a
        // hero was charged (the vortex then waits 7 days).
        std::function<bool( const std::string & title, const TownArmy & garrison, const TownArmy * visitors )> manaVortex;
        // The right-hand creature panel's contents for a stack (FUN_0064CC00, bound by FUN_008B0210 to the
        // garrison and visitor rows). Empty: the panel stays blank.
        std::function<ArmyInfoView( const TownArmySlot & slot )> armyInfo;
        // Create Caravan (TOWN_UI_PLAN.md B11a; heroes4.exe FUN_00688220): the places a caravan can come from
        // to this town - the player's other towns with a caravan, then their map dwellings - with the days
        // from each; and - once `count` creatures of dwelling `index` are paid for - the caravan sent (taken
        // from the dwelling). Empty: none.
        std::function<std::vector<CaravanSource>()> caravanSources;
        // The places a caravan from this town can go to: the player's other towns with a caravan, with the
        // days to each. Empty: none.
        std::function<std::vector<CaravanSource>()> caravanDestinations;
        // Sends `troops` by caravan (FUN_0068E5B0): `toHere` from origin `index` (a town of caravanSources)
        // to this town, else from this town to destination `index`. The troops are already taken from the
        // origin's rows.
        std::function<void( bool toHere, size_t index, const TownArmy & troops )> sendTroops;
        // This town as the target frame shows it (its name, picture and map; the rest unused).
        std::function<CaravanSource()> caravanTarget;
        // View Caravans in the town: the caravans heading for it (the viewer's and others'). Empty: none.
        std::function<std::vector<CaravanEntry>()> caravansToTown;
        // Manage Arrivals (TOWN_UI_PLAN.md B11c): the viewer's caravans camped outside this town (no room when they
        // arrived), and - once caravan `index` of that list has joined the garrison or the gate army - it is gone.
        std::function<std::vector<CaravanEntry>()> campedCaravans;
        std::function<void( size_t index )> clearCampedCaravan;
        std::function<void( size_t index, int32_t count )> sendCaravan;
    };

    // Opens the town screen for that faction and returns when the player leaves it (the panel's
    // OK button or Escape): -1, or the context's townList index of another town clicked in the
    // town list, which the caller opens next. `terrain` picks the backdrop ("grass", "dirt",
    // "snow", ... - see townBackdropTerrain; an unknown name falls back to grass) and `name` is the
    // town's own name from the map, shown on the title scroll (the faction's town name when empty).
    int32_t showTownScreen( const std::string & faction, const std::string & terrain = "grass", const std::string & name = {}, const TownContext & context = {} );

    // The recruit dialog for creatures outside a town - an adventure-map dwelling (heroes4.exe
    // FUN_0043DEE0 -> FUN_007F5B00): `available` of creature `creatureId` ready, paid from `owned` with
    // the gold `discount` % off. Pays for what the player buys and returns how many (0: none); the
    // caller puts them in the army and takes them from the dwelling.
    int32_t showRecruitDialog( int32_t creatureId, int32_t available, std::array<int32_t, H4Map::MATERIAL_COUNT> & owned, int32_t discount = 0 );

    // One place a portal can take the army to: its name and where it lies on `smallMap` (x < 0: not
    // on it, another level).
    struct TeleportDestination
    {
        std::string name;
        engine4heroes::Point marker{ -1, -1 };
    };
    // The destination picker of a one-way portal entrance or a two-way portal (heroes4.exe
    // FUN_006F8690 / FUN_006F89E0, layers.dialog.teleporter): the object's name and text, three
    // destinations at a time - each the map with its place marked and its name - a slide bar
    // past three, OK and Cancel. Returns the chosen index, or -1 for Cancel; with one destination it
    // returns it without a window. `smallMap` is stretched over each map window.
    int32_t showTeleporterDialog( const std::string & title, const std::string & text, const std::vector<TeleportDestination> & destinations,
                                  const engine4heroes::Sprite & smallMap );

    // One thing a skill teacher offers: its icon and the name under it.
    struct TeacherOffer
    {
        engine4heroes::Sprite icon;
        std::string caption;
    };
    // The skill teachers' dialogs (layers.dialog.<dialog>: magic_university - four offers, a
    // Purchase button and Close; school_of_magic - two; war_institute - the fee and Learn;
    // beastmaster - one skill and Learn; altars - one skill, OK and Cancel). Clicking an offer
    // selects it and shows `statusOf(index)` in the text box; the buy/learn/OK button returns the
    // selected offer's index (the only one when there is one), Close/Cancel/Escape -1.
    // `gold`: the fee shown by the gold icon (empty: none).
    // `heroes` (the town's Seminary / University, FUN_0083E9F0): the rows of heroes under the offers -
    // the garrison's (`upper`) and the gate army's (`lower`, null: one row) - where a click on a hero
    // makes it the student (`row`, `slot`, kept up to date for `statusOf`). As heroes4.exe's
    // FUN_0083FA40, the first offer is chosen from the start, the text is always `statusOf` (also with
    // no student), and the gold shows `feeOf(offer)`: the fee when it can be learned, else 0, which
    // also disables Learn.
    struct TeacherHeroes
    {
        const TownArmy * upper{ nullptr };
        const TownArmy * lower{ nullptr };
        std::function<const engine4heroes::Sprite *( int32_t heroIndex )> portrait;
        int32_t row{ -1 };
        int32_t slot{ -1 };
        std::function<int32_t( int32_t offer )> feeOf;
    };
    int32_t showTeacherDialog( const std::string & dialog, const std::string & title, const std::string & text, const std::vector<TeacherOffer> & offers,
                               const std::string & gold, const std::function<std::string( int32_t )> & statusOf = {},
                               TeacherHeroes * heroes = nullptr );

    // K1: the level-up dialog (heroes4.exe t_skill_choice_dialog, FUN_0084E780; layers.dialog.choose_skill; SKILLS.md 8b). The hero's 82 px
    // portrait and name, "Level Up", the skills offered (`offered`: skill, mastery) as skill-frame buttons in frame_<i>_of_<n> with their
    // names on a scroll plate under each - one of them always chosen, the first from the start (FUN_00850F50) - and what the chosen one
    // makes of the hero (`previewOf(index)`, -1 for none): the "will become a level N <class>" line, damage and hit points, and the
    // skills grid (current_skills_frame: a row per tree, its skills in id order, at most five rows of four) with the chosen skill at its
    // new mastery under the highlight. OK or Enter closes it; there is no way out without a skill. A held right click on a skill shows
    // its help text. Returns the chosen index (-1 when nothing is offered).
    struct LevelUpPreview
    {
        std::string levelText;
        std::string damage;
        std::string hitPoints;
        std::vector<std::pair<int32_t, int32_t>> skills;
        int32_t chosenSkill{ -1 };
    };
    struct LevelUpDialog
    {
        std::string heroName;
        engine4heroes::Sprite portrait;
        std::vector<std::pair<int32_t, int32_t>> offered;
        std::function<LevelUpPreview( int32_t index )> previewOf;
        // A skill's icon at a mastery and size (layers.icons.skills.<tree>.<size>), its name and its help text (table.skills).
        std::function<engine4heroes::Sprite( int32_t skill, int32_t mastery, int32_t size )> skillIcon;
        std::function<std::pair<std::string, std::string>( int32_t skill, int32_t mastery )> skillTexts;
    };
    int32_t showLevelUpDialog( const LevelUpDialog & dialog );

    // K6: Charm and Diplomacy's offer (heroes4.exe FUN_00699960; SKILLS.md 16). layers.dialog.charm_or_diplomacy when only one skill
    // offers creatures - its title "Charm" or "Diplomacy", its skill's 82 px picture, its creatures in the army-ring widget
    // (layers.control.creature_select) - and layers.dialog.charm_and_diplomacy when both do, Diplomacy's half on the left. Diplomacy's
    // half shows the fee by the gold icon and a Buy button, greyed while the player's gold is short; Charm's an OK button. The text is
    // charm.charmdialog, diplomacy.charmdialog (%material the fee) or charm_and_diplomacy.charmdialog. Returns 0 when refused (the close
    // button, Escape), 1 when the charmed creatures are taken, 2 when the fee is paid for the bribed ones.
    struct CharmDialog
    {
        std::vector<std::pair<int32_t, int32_t>> bribed; // (creature id, count)
        std::vector<std::pair<int32_t, int32_t>> charmed;
        int32_t fee{ 0 };
        int32_t gold{ 0 };
        int32_t diplomacyMastery{ -1 };
        int32_t charmMastery{ -1 };
        std::string feeText; // "500 gold", for %material
        std::function<engine4heroes::Sprite( int32_t skill, int32_t mastery, int32_t size )> skillIcon;
        std::function<const engine4heroes::Sprite *( int32_t creature )> creaturePicture; // 52 px
    };
    int32_t showCharmDialog( const CharmDialog & dialog );

    // The Mana Vortex's choice (heroes4.exe t_dialog_mana_vortex, FUN_006C1BA0 / FUN_006C1D90;
    // layers.dialog.mana_vortex): `title`, `text`, the heroes who can take the charge in the garrison
    // (`upper`) and, with an army at the gate, its row (`lower`; null: one row), the spell points icon
    // and " +%gain spell points" for the hero picked (`gainOf`), Cancel and OK. True on OK with a
    // hero picked (`row` 0 upper / 1 lower, `slot`).
    bool showManaVortexDialog( const std::string & title, const std::string & text, const TownArmy & upper, const TownArmy * lower,
                               const std::function<const engine4heroes::Sprite *( int32_t heroIndex )> & portrait,
                               const std::function<int32_t( const TownArmySlot & )> & gainOf, int32_t & row, int32_t & slot );

    // The Sanctuary's and Sea Sanctuary's dialog (heroes4.exe FUN_0080C0D0, layers.dialog.sanctuary;
    // ADVENTURE_MAP.md 56d): the object's name and text, the Enter button with "Enter Sanctuary"
    // under it (strings.text sanctuary_entry.misc) - drawn disabled when `canEnter` is false - and
    // Close. True for Enter.
    bool showSanctuaryDialog( const std::string & title, const std::string & text, bool canEnter );

    // C17: "The enemy turns to flee at your approach." (heroes4.exe FUN_006AE440, layers.dialog.enemy_runs; COMBAT.md 29c): the
    // question and three buttons. Returns 0 Fight, 1 Let Them Run, 2 Use Quick Combat (Game::EnemyRuns::Answer).
    int32_t showEnemyRunsDialog();

    // Diagnostic: the next teleporter or teacher dialog saves the screen to `path` once drawn and
    // returns -1 at once (--preview-object-dialogs).
    void setObjectDialogPreview( const std::string & path );

    // A material amount for a small tag: whole below a million ("15,000"), then "1.23M" / "12.3M" / "123M" (rounded down; a
    // deliberate difference, heroes4.exe writes the whole number).
    std::string shortMaterialAmount( int32_t amount );

    // The marketplace (heroes4.exe FUN_006C3940 / FUN_006C3B40, layers.dialog.marketplace): sell one
    // material for another at worth[sold] / (worth[bought] x factor) - gold 1, wood and ore 125, the
    // rest 250 (0x0098C3A0) - in whole units; factor 2 at a Trading Post, 3 in a town or from the
    // adventure screen. Trades straight out of `owned`.
    void showMarketplaceDialog( const std::string & title, const std::string & text, std::array<int32_t, H4Map::MATERIAL_COUNT> & owned, int32_t factor );

    // One town of the Kingdom Overview's town list (heroes4.exe FUN_00758DB0): the list entry its
    // picture is drawn from, the garrison's seven slots, the day's gold (FUN_0089A2B0) and, per dwelling
    // built (0x0C..0x13 in order), its creature (id) and how many are ready.
    struct KingdomOverviewTown
    {
        TownListEntry entry;
        TownArmy garrison{};
        int32_t gold{ 0 };
        std::vector<std::pair<int32_t, int32_t>> forHire;
    };

    // One army of the Army List (heroes4.exe FUN_00753DB0), in the adventure panel's order: its leader -
    // a hero (MapData::heroes index) or, without one, its leading creature (id) - its seven slots, the
    // movement it has left today and its strength (FUN_006411D0) for the two bars, and where it is on
    // KingdomOverview::armyMap (x < 0: not on it).
    struct KingdomOverviewArmy
    {
        int32_t hero{ -1 };
        int32_t leaderCreature{ -1 };
        TownArmy slots{};
        int32_t movement{ 0 };
        int32_t strength{ 0 };
        engine4heroes::Point mapMarker{ -1, -1 };
    };

    // One hero of the Hero List (heroes4.exe FUN_00756EC0 / FUN_00758310): its MapData::heroes index and
    // name, its skills (skill id, mastery 0..4) in id order, the panel's texts as the army screen works
    // them out, its morale and luck, and its biography (table.heroes).
    struct KingdomOverviewHero
    {
        int32_t hero{ -1 };
        std::string name;
        std::vector<std::pair<int32_t, int32_t>> skills;
        std::string damage;
        std::string health;
        std::string spellPoints;
        std::string experience;
        std::string speed;
        std::string movement; // empty for a hero off the map (a garrison's)
        int32_t morale{ 0 };
        int32_t luck{ 0 };
        std::string biography;
    };

    struct KingdomOverview
    {
        std::vector<KingdomOverviewTown> towns;
        engine4heroes::Sprite townListMap; // the whole map, fitted into the town picture's map window
        std::vector<KingdomOverviewArmy> armies;
        engine4heroes::Sprite armyMap; // the whole map, fitted into an army row's map window
        std::vector<KingdomOverviewHero> heroes;
        // A skill's 52 px icon with its mastery mark, and the morale / luck icon for a value.
        std::function<const engine4heroes::Sprite *( int32_t skill, int32_t mastery )> skillIcon;
        std::function<const engine4heroes::Sprite *( bool morale, int32_t value )> moraleIcon;
        std::array<int32_t, H4Map::MATERIAL_COUNT> earned{}; // a day's income per material (FUN_007E10F0)
        std::array<int32_t, H4Map::MATERIAL_COUNT> owned{};
        std::function<const engine4heroes::Sprite *( int32_t heroIndex )> heroPortrait;
        // U4: the hero view's SpellBook button opens that hero's book to look at (heroes4.exe 0x0075A6C5: mode 0, nothing cast).
        std::function<void( int32_t heroIndex )> spellBook;
    };

    // What was clicked in the Kingdom Overview: a town's picture or an army's leader (their indices in
    // the overview's lists), else both -1 (closed).
    struct KingdomOverviewChoice
    {
        int32_t town{ -1 };
        int32_t army{ -1 };
    };

    // The Kingdom Overview (heroes4.exe t_kingdom_overview_window, ctor FUN_00752180, the adventure
    // map's overview button; layers.dialog.kingdom_overview.layout): the materials earned a day and
    // owned, the Town List view (three towns at a time, where it opens), the Army List view (five
    // armies at a time) and the Hero List view (five heroes, the selected one's statistics and skills).
    KingdomOverviewChoice showKingdomOverview( const KingdomOverview & overview );

    // The View World legend's twenty kinds, in heroes4.exe's order (the names at 0x00987B68, each
    // "<name>_text" in the layout and "<name>.view_world" in strings.text).
    enum class ViewWorldIcon : int32_t
    {
        ALCHEMISTS_LAB,
        ARMY,
        ARTIFACT,
        DWELLING,
        CRYSTAL,
        CRYSTAL_MINE,
        GEM_MINE,
        GEMS,
        GOLD,
        GOLD_MINE,
        MERCURY,
        ORE,
        ORE_MINE,
        SAWMILL,
        GATE,
        SULFUR,
        SULFUR_MINE,
        TELEPORTER,
        TOWN,
        WOOD,
        COUNT
    };

    // One icon on the View World map: its kind, its owner (0..5, 6 nobody's; only the flagged kinds
    // show it) and the map pixel (full scale) its bottom centre stands on.
    struct ViewWorldMarker
    {
        ViewWorldIcon icon{ ViewWorldIcon::ARMY };
        uint8_t owner{ 6 };
        engine4heroes::Point at;
    };

    struct ViewWorldLevel
    {
        // The whole level drawn at half scale (zoom "4x"); its pixel (0,0) is map pixel `origin`.
        // Called once, the first time the level is shown.
        std::function<engine4heroes::Image()> render;
        std::vector<ViewWorldMarker> markers;
        engine4heroes::Image miniMap; // the panel's mini-map of the level
    };

    struct ViewWorld
    {
        std::vector<ViewWorldLevel> levels;
        engine4heroes::Point origin; // map pixel of every level image's (0,0)
        engine4heroes::Rect miniMapExtent; // the map pixels a mini-map covers
        int32_t level{ 0 }; // the level shown first
        engine4heroes::Point center; // the map pixel the view opens centred on
    };

    // View World (heroes4.exe t_view_world_dialog, FUN_00700300; layers.dialog.view_world): the level
    // shrunk to 1/2, 1/4 or 1/8 (the "4x", "2x", "1x" buttons) with an icon on every town, army,
    // dwelling, mine, pile, artifact, teleporter and tunnel, the mini-map, the legend, and the
    // underground / surface button.
    void showViewWorld( ViewWorld & world );

    // One spell in the spell book: its id, its cost for the hero (FUN_0073ADF0), the line under its name
    // (the table's Spell Book Hero Text filled in) and whether it can be cast now.
    struct SpellBookSpell
    {
        int32_t spell{ -1 };
        int32_t cost{ 0 };
        std::string line;
        bool castable{ false };
        // An item's spell (FUN_0086A3B0 -> FUN_0086D9F0, after the known spells): the artifact it comes from - drawn in place of
        // the spell's icon, listed under the Items bookmark - and for potions their count (the line "1 potion" / "<n> potions").
        std::string artifact;
        int32_t potions{ 0 };
    };

    // The hero's spell book (heroes4.exe t_spellbook_window, ctor FUN_00868980; layers.dialog.spell_book):
    // its known spells, its spell points (current / maximum), and the titles of the categories (table.interface
    // "spellbook" rows; empty: the window's own names).
    struct SpellBookView
    {
        std::vector<SpellBookSpell> spells;
        int32_t spellPoints{ 0 };
        int32_t maxSpellPoints{ 0 };
        int32_t startFilter{ 5 }; // the bookmark it opens on: 5 the Adventure Spells, 6 the Combat Spells
        std::function<std::string( const std::string & item )> title;
        mutable int32_t picked{ -1 }; // set by showSpellBook: the index in `spells` of the entry picked, -1 none
    };

    // Opens the spell book on the adventure map (mode 2: it opens on the Adventure Spells): twelve spells a
    // spread, filtered by the category and school bookmarks, each spell's Information page, Done. Returns the
    // spell picked to cast (a castable spell's icon, or Cast on its page), or -1.
    int32_t showSpellBook( const SpellBookView & book );

    // What the Scenario Information window shows (heroes4.exe t_scenario_info_window, ctor FUN_00817A20;
    // layers.dialog.scenario_information): the map's name, description and win / loss texts, its
    // difficulty and the player's (0 easy .. 4 impossible), and each player in the game as (colour 0-5,
    // 0-based team).
    struct ScenarioInformation
    {
        std::string name;
        std::string description;
        std::string victory;
        std::string loss;
        int32_t mapDifficulty{ 1 };
        int32_t playerDifficulty{ 1 };
        std::vector<std::pair<int32_t, int32_t>> players;
    };

    // The Game Menu's Scenario Information window; Okay, Escape or Enter close it.
    void showScenarioInformation( const ScenarioInformation & info );

    // DIFFICULTY_PLAN D8 (UI.md "The score and the high scores"): heroes4.exe's score of a won game (FUN_0081AD30) - each part's
    // count and points as t_score_dialog shows them (layers.dialog.win).
    struct ScoreInfo
    {
        int32_t playerDifficulty{ 1 };
        int32_t mapDifficulty{ 1 };
        int32_t difficultyPoints{ 0 }; // out +0x44: the base by map size and player difficulty
        int32_t mapPercent{ 100 }; // out +0x3C
        int32_t day{ 0 }; // out +0x18 (game +0xEC)
        int32_t timePoints{ 0 }; // out +0x68: the base for the weeks taken, x the map percent
        int32_t battlesWon{ 0 }; // out +0x10
        int32_t battlePoints{ 0 }; // out +0x0C
        int32_t armyValue{ 0 }; // out +0x6C: the creatures' gold cost
        int32_t armyPoints{ 0 }; // out +0x00
        int32_t wealth{ 0 }; // out +0x60
        int32_t wealthPoints{ 0 }; // out +0x78
        int32_t quests{ 0 }; // out +0x4C
        int32_t questPoints{ 0 }; // out +0x48
        int32_t artifacts{ 0 }; // out +0x08
        int32_t artifactPoints{ 0 }; // out +0x04
        double explored{ 0 }; // out +0x40: the share of tiles explored
        int32_t explorationPoints{ 0 }; // out +0x1C
        std::string heroName; // the best hero (out +0x64)
        std::shared_ptr<const engine4heroes::Sprite> heroPortrait; // its 52 px portrait
        int32_t heroPoints{ 0 }; // out +0x38
        int32_t towns{ 0 }; // out +0x70
        int32_t townPoints{ 0 }; // out +0x74
        int32_t alignment{ 0 }; // the player's (0 life .. 5 might): the town picture
        int32_t total{ 0 }; // out +0x20
        int32_t rank{ -1 }; // out +0x14: a creature id
        std::string playerName;
    };

    // t_score_dialog (FUN_006F7BC0): the parts, the total and the rank, a box for the player's name; Close (or Enter / Escape) returns
    // the name as typed.
    std::string showScoreDialog( const ScoreInfo & score );

    // D8d (UI.md "The high scores"): t_high_score_dialog (FUN_006B9B00, layers.dialog.high_score) - five of the ten entries at a time
    // (the scroll bar, the wheel), Standard / Campaign switch the table, Reset (confirm_reset.high_score) brings back the defaults,
    // OK closes. The entry just put in ("fresh") has its player name typed in place. The tables are saved when they changed.
    void showHighScoreDialog( HighScores::Tables & tables, bool campaign );

    // I10 (ARTIFACTS.md 8): the spoils of a won battle for a human winner (heroes4.exe FUN_00674E90, layers.dialog.booty): the beaten
    // side's artifacts five at a time (the arrows scroll with more), the winning army's rings below. A spoil clicked is lifted onto the
    // pointer and dropped on a ring: `give(slot, artifact)` hands it over (false: refused, it goes back). OK leaves the rest in `booty`
    // (the caller gives them as FUN_007FB560 does). Right click: a spoil's help. `title` / `body`: an artifact pile's (FUN_00432660)
    // instead of post_combat_booty's.
    void showBootyDialog( std::vector<std::string> & booty, const TownArmy & army, const std::function<const engine4heroes::Sprite *( int32_t )> & portrait52,
                          const std::function<bool( int32_t slot, const std::string & artifact )> & give, const std::string & title = {},
                          const std::string & body = {} );

    // The adventure map's Blacksmith (heroes4.exe FUN_00435A50 -> FUN_00670D90; ADVENTURE_MAP.md 56a):
    // layers.dialog.blacksmith.layout around the blacksmith.generic shelves, `gear` on the top row
    // (4) and `potions` on the bottom (5), each with a price and a count set by clicking it or its
    // arrows. Purchase takes the total out of `gold` and calls `buy(row, slot, artifacts)` for the army
    // member picked in the ring rows below; the dialog stays open until Close / Escape. `army`: the
    // visiting army (row 0), `portrait52` / `portrait82` a hero's portraits by MapData::heroes index.
    // The town's shop (heroes4.exe t_blacksmith_window, FUN_0059ACC0; TOWN_SCREEN.md): `shelves` the
    // faction's set (layers.dialog.blacksmith.<faction>, its pieces named after the wares' keywords
    // instead of item_N / potion_N), `army` the garrison and `visitors` the army at the gate (row 1;
    // null: none, the garrison alone in one row).
    void showBlacksmithDialog( const std::string & title, const std::vector<std::string> & gear, const std::vector<std::string> & potions, int32_t & gold,
                               const TownArmy & army, const std::function<const engine4heroes::Sprite *( int32_t )> & portrait52,
                               const std::function<const engine4heroes::Sprite *( int32_t )> & portrait82,
                               const std::function<void( int32_t row, int32_t slot, const std::vector<std::string> & artifacts )> & buy,
                               const TownArmy * visitors = nullptr, const std::string & shelves = "generic" );

    // The town's Undead Transformer over the garrison (and the army at the gate, null: none), edited in
    // place (heroes4.exe FUN_0084BAB0; TOWN_SCREEN.md). The `*Owned` flags: whose stacks may change.
    void showUndeadTransformer( TownArmy & garrison, bool garrisonOwned, TownArmy * visitors, bool visitorsOwned,
                                const std::function<const engine4heroes::Sprite *( int32_t )> & portrait52 );

    // M8: heroes4.exe's full-army window (FUN_006B5DC0 -> the garrison window FUN_006B4C30, layers.dialog.garrison): creatures that
    // found no room in `army` wait in `extra`; the player moves stacks between the rows (the army keeps at least one stack; heroes
    // stay in it unless `newArmyAllowed`) and OK keeps the army - what is left in `extra` is lost (its packs go to the army) or, when
    // `newArmyAllowed`, forms a new army next to it (the caller's job).
    void showFullArmyDialog( TownArmy & army, TownArmy & extra, bool newArmyAllowed, const std::function<const engine4heroes::Sprite *( int32_t )> & heroPortrait );
    // M8: (creature, count) as an adventure message shows them (FUN_0055D220 -> FUN_0055CB80): the ring picture over the count.
    std::vector<MessagePicture> creatureMessagePictures( const std::vector<std::pair<int32_t, int32_t>> & creatures );

    // The creature portal's recruit dialog for a town the viewer owns (FUN_008B13B0): returns how many
    // were hired into its garrison, paid from `owned`.
    int32_t recruitFromCreaturePortal( H4Map::PlacedObject & town, std::array<int32_t, H4Map::MATERIAL_COUNT> & owned );

    // The caravan hub (t_dialog_caravan_initial): 1 Create, 2 View, 3 Manage Arrivals, 0 closed.
    int32_t showCaravanHub( const std::string & faction );
    // Create Caravan for the town `townName` (TOWN_UI_PLAN.md B11a): the context's caravanSources /
    // caravanDestinations, troops from the town's garrison (context.town) and the army at its gate
    // (context.visitors) or from an origin town's garrison, sendTroops; and a dwelling's creatures bought
    // with sendCaravan, paid from its materials.
    void showCaravanCreate( const std::string & faction, const std::string & townName, const TownContext & context );
    // K5: the choose_lord dialog (FUN_0069BE40) over `candidates` (best first, the first selected); the hero chosen, or -1 for
    // Cancel. H4_CHOOSE_LORD_SHOT=<file> saves it and chooses the first (tests).
    int32_t showChooseLordDialog( const std::string & faction, const std::string & townName, const std::vector<GovernorCandidate> & candidates,
                                  const std::function<const engine4heroes::Sprite *( int32_t )> & heroPortrait );
    // View Caravans (heroes4.exe t_dialog_caravan_view, FUN_00695FA0 / FUN_006962A0): `title` over the list,
    // three at a time with a scrollbar. With none it shows `emptyText` in the message box instead.
    // `heroPortrait`: a hero's 52 px portrait (by MapData::heroes index) for heroes riding along (B11e); empty: none drawn.
    void showCaravanView( const std::string & title, const std::string & emptyText, const std::vector<CaravanEntry> & caravans,
                          const std::function<const engine4heroes::Sprite *( int32_t )> & heroPortrait = {} );
    // Manage Arrivals (t_dialog_caravan_arrivals, TOWN_UI_PLAN.md B11c): the context's campedCaravans, each moved
    // whole into the garrison (context.town) or the army at the gate (context.visitors), then clearCampedCaravan.
    void showCaravanArrivals( const std::string & faction, const std::string & townName, const TownContext & context );

    // One of the eleven base hero classes (0 Knight .. 10 Barbarian) as the hire-hero dialog offers it
    // (heroes4.exe FUN_00743F40; ADVENTURE_MAP.md 56c).
    struct HireHeroClass
    {
        int32_t price{ 0 }; // 0: not offered (FUN_007373E0)
        std::string classLine; // "<Class>  <Alignment>" (FUN_00746DD0's "%s  %s")
        bool magic{ false }; // FUN_00737EC0: its ring gets Magic_Highlight, else Might_Highlight
        std::array<std::vector<std::string>, 2> heroes; // table.heroes keywords: [0] female, [1] male
        std::vector<engine4heroes::Sprite> skills; // its starting skills' 52 px icons (Skill_1..3)
    };

    struct HireHeroChoice
    {
        int32_t heroClass{ -1 };
        uint8_t gender{ 1 };
        std::string keyword;
    };

    // The hire-hero dialog (heroes4.exe FUN_00743F40, layers.dialog.hire_hero; ADVENTURE_MAP.md 56c):
    // the class wheel, one rolled hero per offered class, the Male / Female boxes, the scroll bar
    // through the class's heroes of that sex, and Buy while the price is within `gold`. `lcg` is the
    // random state the rolls draw from (s = s * 0x343FD + 0x269EC3). `portrait(keyword, size)` gives a
    // hero's 52 or 82 px portrait, `nameOf` / `biographyOf` its table.heroes texts. Returns the hero
    // bought, or heroClass -1 when closed.
    HireHeroChoice showHireHeroDialog( const std::string & title, const std::array<HireHeroClass, 11> & classes, int32_t gold, uint32_t & lcg,
                                       const std::function<const engine4heroes::Sprite *( const std::string & keyword, int32_t size )> & portrait,
                                       const std::function<std::string( const std::string & keyword )> & nameOf,
                                       const std::function<std::string( const std::string & keyword )> & biographyOf );

    // Paints the town screen's art onto any surface, which is what showTownScreen draws with. Kept
    // separate so the "--shot-town" diagnostic can render it headlessly, without a window.
    // `built` is the town's built mask (Game::Town bits); the buildings drawn are those it shows.
    void renderTownScreen( engine4heroes::Image & output, const std::string & faction, const std::string & terrain, const std::string & name = {},
                           uint64_t built = 0 );

    // A built mask for the diagnostics: "start" (the starting buildings of an owned town with a
    // fort), "all" (every building, one dwelling of each pair) or a hex mask.
    uint64_t sampleTownBuildings( const std::string & faction, const std::string & which );

    // Runs the garrison / visiting army moves on sample armies and prints them (--check-town-moves).
    bool checkTownMoves();

    // The Purchase Building dialog over `output`, for a town of that faction with these buildings
    // and materials (the "--shot-town-dialog" diagnostic's purchase_building).
    void renderBuyBuildingDialog( engine4heroes::Image & output, const std::string & faction, uint64_t built, const std::array<int32_t, H4Map::MATERIAL_COUNT> & materials );

    // The town's dialogs by action, in the town menu's order. `renderTownDialog` paints one over
    // whatever `output` holds, as the town screen opens it (for the "--shot-town-dialog"
    // diagnostic); false if the action is unknown or its art is missing.
    std::vector<std::string> townDialogActions();
    bool renderTownDialog( engine4heroes::Image & output, const std::string & faction, const std::string & action );
}
