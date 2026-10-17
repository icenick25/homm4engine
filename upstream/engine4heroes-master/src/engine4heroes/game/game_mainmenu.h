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

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "image.h"
#include "math_base.h"

namespace GameSave
{
    struct State;
}

namespace engine4heroes
{
    class Image;
    class Sprite;
}

namespace Game
{
    bool confirmReturnToMainMenu( const std::function<void()> & updateBackground = {} );
    // The Movement Reminder: "One or more of your armies can still move today..." - true to end the turn.
    bool confirmEndTurnWithMovementLeft( const std::function<void()> & updateBackground = {} );
    // The army screen's Dismiss: "Are you sure you want to dismiss these creatures?" - true to dismiss.
    bool confirmDismissCreatures();
    // A Sanctuary's "exit" question ("Do you wish to leave this holy place?", heroes4.exe FUN_0080B890:
    // FUN_00844F60(text, 0, 0)) - true to leave.
    bool confirmLeaveSanctuary( const std::string & text );
    // heroes4.exe's plain message box (FUN_00844CE0 -> FUN_00844B80: a t_basic_dialog with the text
    // and the check mark, no title) - e.g. "The prison cells are empty.". `preview` saves the screen to
    // materials-dialog-preview.png and returns (--preview-info-dialog).
    void showInformationMessage( const std::string & text, bool preview = false );
    // heroes4.exe t_dialog_adv_spell_target (ADVENTURE_MAP.md §59b): which member of an army a spell goes to. Each target is a portrait (70x70 area), a
    // name and a health line; `titleFormat` is "Cast <spell> on %hero_name." and shows the selected name. Returns the index picked with Okay (Enter), or -1.
    struct SpellTarget
    {
        const engine4heroes::Sprite * portrait{ nullptr };
        std::string name;
        std::string health;
        // The army ring the portrait sits in (the army strip's: the highlighted look for the selected entry) and the portrait's offset inside it.
        const engine4heroes::Sprite * ring{ nullptr };
        const engine4heroes::Sprite * ringHighlight{ nullptr };
        engine4heroes::Point portraitInRing;
    };
    int32_t showSpellTargetDialog( const std::string & titleFormat, const std::vector<SpellTarget> & targets );
    bool confirmRestartGame( const std::function<void()> & updateBackground = {} );
    // An adventure-map message (heroes4.exe's t_basic_dialog) under a title, with what it gave:
    // materials as (material, amount) pairs in H4Map::Material order ids, then artifacts by their
    // "artifacts.<kind>.<Name>" names. Okay closes it.
    void showAdventureMessage( const std::string & title, const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials,
                               const std::vector<std::string> & artifacts = {}, const std::function<void()> & updateBackground = {} );
    // A hero statistic an adventure message shows as an icon: the image's name in
    // layers.icons.stats.44 ("experience", "melee_defense", "melee_attack", "speed", "spell_points"),
    // the amount, and the caption after it ("Melee Defense", strings.text "*.dialog").
    struct AdventureStat
    {
        std::string icon;
        int32_t amount{};
        std::string caption;
        // The whole line under the icon when the plain "%+i caption" does not fit it (FUN_0055B530's
        // "%+i%% damage", a luck icon's bare "%+i").
        std::string label;
        // Another icon set than layers.icons.stats.44 to find `icon` in by image name
        // ("layers.icons.morale.44.h4d" for "1 Luck" / "2 Morale").
        std::string iconSet;
    };
    // The luck or morale icon of that value with "%+i" under it (FUN_0055D680 / FUN_0055D770).
    AdventureStat luckStat( int32_t amount );
    AdventureStat moraleStat( int32_t amount );
    // The adventure message with those statistics under the text (a Learning Stone's +1000
    // experience, an Arena's +3 Melee Defense).
    void showAdventureStatMessage( const std::string & title, const std::string & message, const std::vector<AdventureStat> & stats,
                                   const std::function<void()> & updateBackground = {} );
    // A picture an adventure message shows over its caption, built of images drawn in order at their
    // offsets in a width x height cell (a creature: its portrait inside the ring, FUN_0055CB80). The
    // images must outlive the dialog.
    struct MessagePicture
    {
        std::vector<std::pair<const engine4heroes::Sprite *, engine4heroes::Point>> layers;
        int32_t width{};
        int32_t height{};
        std::string caption;
    };
    // M6: a script's `text` (t_script_display_text): the message with what its actions gave under it - materials, artifacts and
    // statistics (+3 damage, +1 luck, +2000 experience) in one dialog.
    struct MessagePicture;
    void showScriptMessage( const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials, const std::vector<std::string> & artifacts,
                            const std::vector<AdventureStat> & stats, const std::vector<MessagePicture> & pictures );
    // The adventure message with those pictures under the text (a dwelling's weekly growth).
    void showAdventurePictureMessage( const std::string & title, const std::string & message, const std::vector<MessagePicture> & pictures,
                                      const std::function<void()> & updateBackground = {} );
    // The same dialog asking a question (a vein's "build a mine here?"): Okay and Cancel, true for Okay.
    bool askAdventureQuestion( const std::string & title, const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials = {},
                               const std::function<void()> & updateBackground = {} );
    // The question with statistics under it (a Mana Vortex offering to double a hero's spell points).
    bool askAdventureStatQuestion( const std::string & title, const std::string & message, const std::vector<AdventureStat> & stats,
                                   const std::function<void()> & updateBackground = {} );
    // Right-click help (heroes4.exe t_window vtable +0x50, FUN_007200A0 -> FUN_00845290 ->
    // FUN_00844FD0): the t_basic_dialog with the text alone - no title, no button - its top centre
    // at the anchor (the clicked element's bottom centre), kept on the screen. It stays while the
    // right button is held. A `previewPath` saves the screen with it instead and returns.
    void showRightClickHelp( const std::string & text, int32_t anchorX, int32_t anchorY, const std::string & previewPath = {} );
    // K3b: the same with pictures in a row under the text (t_basic_dialog's picture rows: a creature, a skill's or spell's icon, a hero's
    // portrait, the artifacts an object holds), each with its caption under it.
    struct HelpPicture
    {
        engine4heroes::Sprite sprite;
        std::string caption;
    };
    void showRightClickHelp( const std::string & text, int32_t anchorX, int32_t anchorY, const std::vector<HelpPicture> & pictures,
                             const std::string & previewPath = {} );
    // An interface element's right-click text from table.interface.h4d (window, item; e.g.
    // "material_display", "gold"); empty when the table has no such row.
    std::string interfaceRightClickText( const std::string & window, const std::string & item );
    // A map file's texts for the Scenario Information window (the h4c header readScenarioInfo reads): its
    // name, description, map difficulty (0 easy .. 4 impossible) and victory / loss texts - the map's own,
    // else strings.text's default_victory_condition / default_loss_condition.
    struct ScenarioTexts
    {
        std::string name;
        std::string description;
        std::string victory;
        std::string loss;
        int32_t difficulty{ 1 };
    };
    ScenarioTexts scenarioTexts( const std::string & h4cPath );
    // The split dialog (heroes4.exe FUN_00872EF0, layers.dialog.split_creatures): a slider shares
    // sourceCount + destCount creatures between the two stacks, each keeping at least one. Its
    // bottom centre goes at the anchor (the cursor). Returns the right (destination) stack's count,
    // or -1 for Cancel. `previewPath` saves the screen with it and returns at once.
    // `paintBox`, when given, draws the creature into box 0 (left) or 1 (right) at `area` (screen
    // coordinates): with `force` always, else only when its picture moved on. It returns whether
    // it drew; the dialog shows `creature` in a box it does not draw. Called every frame, so the
    // figures animate.
    using CreatureBoxPainter = std::function<bool( int32_t box, const engine4heroes::Rect & area, bool force )>;
    int32_t showSplitDialog( const std::string & title, const engine4heroes::Sprite * creature, int32_t sourceCount, int32_t destCount, int32_t anchorX,
                             int32_t anchorY, const std::string & previewPath = {}, const CreatureBoxPainter & paintBox = {} );
    // The animated creature preview the army screen and the split dialog show (heroes4.exe's creature
    // model window, game_adventuremap): a painter for boxes 0 and 1 of that creature (engine id).
    CreatureBoxPainter creaturePreviewPainter( int32_t creature );
    // The same figures drawn onto `target` instead of the screen (the --shot-town-dialog diagnostic).
    CreatureBoxPainter creaturePreviewPainterOn( int32_t creature, engine4heroes::Image & target );
    // Saves the 171x171 recruit box with that creature's figures (--shot-creature-preview).
    bool shotCreaturePreview( const std::string & keyword, const std::string & path );
    // A creature's ability keywords in the original's order (the icon names of
    // layers.icons.skills.creature.*), as the army screen lists them; empty for none.
    const std::vector<const char *> & creatureAbilityKeywords( int32_t creature );
    // Draws the hover help balloon (t_help_balloon) for the cursor at (mouseX, mouseY) and returns
    // the screen rectangle it covers, which the caller restores to take it away.
    engine4heroes::Rect drawHelpBalloon( const std::string & text, int32_t mouseX, int32_t mouseY );
    // The battle's Options dialog (heroes4.exe FUN_006A7FC0, layers.dialog.combat.options, COMBAT.md 15b): the effects and
    // music volumes and the combat speed (saved with the game settings) and five checkboxes. True for Okay (`options`
    // updated). A preview path saves the dialog there and closes it.
    struct CombatOptions
    {
        bool damageNumbers{ true };
        bool deathNumbers{ true };
        bool otherNumbers{ true };
        bool movementShadow{ true };
        bool grid{ false };
    };
    bool showCombatOptionsDialog( CombatOptions & options, const std::string & previewPath = {} );
    // An interface element's balloon and right-click texts from table.interface (window, item), e.g. ("combat_screen", "defend").
    std::pair<std::string, std::string> interfaceHelpTexts( const std::string & window, const std::string & item );
    void previewQuestionDialog();
    void previewStatDialog();
    // An artifact's name as table.artifacts.h4d spells it ("artifacts.rings.Warlords Ring" ->
    // "Warlord's Ring"), or with its article from the "Name With Article" column ("a Warlord's Ring").
    std::string artifactDisplayName( const std::string & artifact, bool withArticle = false );
    // Its keyword in table.artifacts.h4d ("potion_of_luck", "chainmail"; empty without a row) and its
    // "Cost" column in gold (0 without a row).
    std::string artifactKeyword( const std::string & artifact );
    // Its "Slot" column ("Head", "Both Hands", "Potion" ..; empty without a row).
    std::string artifactSlotName( const std::string & artifact );
    // A parchment's or scroll's price is its spell level's (table.spell_artifact_costs) when higher.
    int32_t artifactCost( const std::string & artifact );
    // A parchment or scroll with its spell: the artifact's name, '|', the spell id ("artifacts.tomes-books-manuals.
    // Parchment|42"); artifactSpell gives the spell back, -1 for any other artifact. The other artifact helpers
    // take such names ("Parchment of Bless").
    std::string spellArtifact( const std::string & artifact, int32_t spell );
    int32_t artifactSpell( const std::string & artifact );
    // Its 44 px icon (empty when there is none).
    engine4heroes::Sprite artifactIcon( const std::string & artifact );
    // Its "Pick Up Text" column: what the message says when a hero picks it up (empty if none).
    std::string artifactPickUpText( const std::string & artifact );
    // Its "Help Text" column (what it does).
    std::string artifactHelpText( const std::string & artifact );
    // What an adventure message could not find for an artifact - its table.artifacts.h4d row, its
    // icon - or empty when it has both (for --check-random-tables).
    std::string artifactPresentationProblem( const std::string & artifact );
    void previewMaterialsDialog();
    void previewArtifactDialog();
    void previewWagonDialog();
    // One option of an adventure-map choice: an icon (resource, frame), the amount under it, and the
    // line shown while it is picked.
    struct AdventureChoice
    {
        int32_t iconResource{};
        uint32_t iconFrame{};
        std::string label;
        std::string description;
    };
    // An adventure-map choice (a treasure chest's keep or donate): returns the picked option's index.
    int32_t showAdventureChoice( const std::string & message, const std::vector<AdventureChoice> & choices,
                                 const std::function<void()> & updateBackground = {} );
    void previewChoiceDialog( bool interactive = false );
    bool confirmQuitFromAdventureMap( const std::function<void()> & updateBackground = {} );
    // Opens the same persistent settings dialog used by the main menu. Returns true when the
    // accepted settings require the caller to rebuild its resolution-dependent UI.
    bool showGameSettingsDialog( const std::function<void()> & updateBackground = {} );
    // The main menu's Load: a whole game's save (SAVE_PLAN S1) is played from where it was saved; true when that game ended in Quit.
    bool showLoadGameDialog();
    bool showSaveGameDialog( const GameSave::State & state );
    // SAVE_PLAN S1: the Load dialog alone - false when nothing was picked.
    bool chooseGameToLoad( GameSave::State & state );
    // A save that cannot be played (an original heroes4.exe one, an older engine one): says so.
    void reportUnreadableSave( const GameSave::State & state );
    void previewScenarioDialog();
    // Saves the new-game setup screen for that map as setup-preview.png.
    void previewScenarioSetupDialog( const std::string & h4cPath );
    void openMainMenu();
    void previewQuitDialog();
    void previewInformationMessage( const std::string & text );
    void previewLoadGameDialog();
    void previewSaveGameDialog();
    void previewOptionsDialog();
    void previewOptionsScrollMenu();
}
