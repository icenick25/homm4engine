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

namespace GameSave
{
    struct State;
}

namespace Game
{
    bool confirmReturnToMainMenu( const std::function<void()> & updateBackground = {} );
    // The Movement Reminder: "One or more of your armies can still move today..." - true to end the turn.
    bool confirmEndTurnWithMovementLeft( const std::function<void()> & updateBackground = {} );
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
    };
    // The adventure message with those statistics under the text (a Learning Stone's +1000
    // experience, an Arena's +3 Melee Defense).
    void showAdventureStatMessage( const std::string & title, const std::string & message, const std::vector<AdventureStat> & stats,
                                   const std::function<void()> & updateBackground = {} );
    // The same dialog asking a question (a vein's "build a mine here?"): Okay and Cancel, true for Okay.
    bool askAdventureQuestion( const std::string & title, const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials = {},
                               const std::function<void()> & updateBackground = {} );
    void previewQuestionDialog();
    void previewStatDialog();
    // An artifact's name as table.artifacts.h4d spells it ("artifacts.rings.Warlords Ring" ->
    // "Warlord's Ring"), or with its article from the "Name With Article" column ("a Warlord's Ring").
    std::string artifactDisplayName( const std::string & artifact, bool withArticle = false );
    // Its "Pick Up Text" column: what the message says when a hero picks it up (empty if none).
    std::string artifactPickUpText( const std::string & artifact );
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
    void showLoadGameDialog();
    bool showSaveGameDialog( const GameSave::State & state );
    void previewScenarioDialog();
    // Saves the new-game setup screen for that map as setup-preview.png.
    void previewScenarioSetupDialog( const std::string & h4cPath );
    void openMainMenu();
    void previewQuitDialog();
    void previewLoadGameDialog();
    void previewSaveGameDialog();
    void previewOptionsDialog();
    void previewOptionsScrollMenu();
}
